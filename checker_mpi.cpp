#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>
#include <cstdlib>
#include <mpi.h>
#include <omp.h>
#include <map>
#include <unistd.h>
using namespace std;

const int TAG_JOB = 1;
const int TAG_RESULT = 2;
const int TAG_STOP = 3;
const int TAG_READY = 4;

struct Match {
    int i;
    int j;
    double sim;
};

bool bySimilarity(const Match& a, const Match& b) {
    return a.sim > b.sim;
}

string readAndClean(string filename) {
    ifstream file(filename.c_str());
    if (!file) {
        cout << "Cannot open file: " << filename << endl;
        return "";
    }
    string text = "";
    char c;
    while (file.get(c)) {
        if (c >= 'A' && c <= 'Z') c = c + 32;
        if (c >= 'a' && c <= 'z') text += c;
        else text += ' ';
    }
    return text;
}

vector<size_t> makeFingerprint(string text) {
    vector<string> words;
    istringstream stream(text);
    string w;
    while (stream >> w) words.push_back(w);

    vector<size_t> hashes;
    hash<string> hasher;
    for (int i = 0; i + 2 < (int)words.size(); i++) {
        string group = words[i] + " " + words[i + 1] + " " + words[i + 2];
        hashes.push_back(hasher(group));
    }
    sort(hashes.begin(), hashes.end());
    hashes.erase(unique(hashes.begin(), hashes.end()), hashes.end());
    return hashes;
}

double similarity(const vector<size_t>& a, const vector<size_t>& b) {
    int i = 0, j = 0, shared = 0;
    while (i < (int)a.size() && j < (int)b.size()) {
        if (a[i] == b[j]) { shared++; i++; j++; }
        else if (a[i] < b[j]) i++;
        else j++;
    }
    int total = (int)a.size() + (int)b.size() - shared;
    if (total == 0) return 0;
    return (double)shared / total;
}

vector<size_t> commonHashes;      // filled by removeCommon, also used when showing passages

// Remove 3-word groups that appear in more than (maxShare * number of files) files.
// Returns how many such common groups were found.
int removeCommon(vector< vector<size_t> >& prints, double maxShare) {
    int n = prints.size();
    if (n < 10) return 0;                       // too few files to judge what is "common"

    // put every hash of every file into one big sorted list
    vector<size_t> all;
    for (int f = 0; f < n; f++) {
        for (int k = 0; k < (int)prints[f].size(); k++) all.push_back(prints[f][k]);
    }
    sort(all.begin(), all.end());

    // a hash that repeats many times appears in many files (each file lists it only once)
    vector<size_t> common;
    int i = 0;
    while (i < (int)all.size()) {
        int j = i;
        while (j < (int)all.size() && all[j] == all[i]) j++;
        int filesWithIt = j - i;
        if (filesWithIt > maxShare * n) common.push_back(all[i]);
        i = j;
    }

    commonHashes = common;

    if (common.size() == 0) return 0;

    // keep only the hashes that are not common
    #pragma omp parallel for
    for (int f = 0; f < n; f++) {
        vector<size_t> kept;
        for (int k = 0; k < (int)prints[f].size(); k++) {
            if (!binary_search(common.begin(), common.end(), prints[f][k])) {
                kept.push_back(prints[f][k]);
            }
        }
        prints[f] = kept;
    }
    return common.size();
}
// ---------------- MASTER ----------------

// ---------- Add-on 1: show the copied passages of one pair ----------
struct Passage {
    int startA;      // word position in file A
    int startB;      // word position in file B
    int len;         // number of words in the copied passage
};

bool byLength(const Passage& a, const Passage& b) {
    return a.len > b.len;
}

vector<string> readWords(string filename) {
    string text = readAndClean(filename);
    vector<string> words;
    istringstream stream(text);
    string w;
    while (stream >> w) words.push_back(w);
    return words;
}

void showPassages(string fileA, string fileB) {
    const int MIN_WORDS = 8;      // ignore copied runs shorter than this
    const int MAX_SHOWN = 5;      // show only the longest few passages
    vector<string> a = readWords(fileA);
    vector<string> b = readWords(fileB);
    hash<string> hasher;

    // where does each 3-word group first appear in file B?
    map<string, int> posInB;
    for (int j = 0; j + 2 < (int)b.size(); j++) {
        string g = b[j] + " " + b[j + 1] + " " + b[j + 2];
        if (posInB.find(g) == posInB.end()) posInB[g] = j;
    }

    // walk through file A and collect runs of identical words
    vector<Passage> found;
    int i = 0;
    while (i + 2 < (int)a.size()) {
        string g = a[i] + " " + a[i + 1] + " " + a[i + 2];
        map<string, int>::iterator it = posInB.find(g);
        bool isCommon = binary_search(commonHashes.begin(), commonHashes.end(), hasher(g));
        if (it == posInB.end() || isCommon) { i++; continue; }

        int startB = it->second;
        int len = 3;
        while (i + len < (int)a.size() && startB + len < (int)b.size() && a[i + len] == b[startB + len]) {
            len++;
        }
        if (len >= MIN_WORDS) {
            Passage p;
            p.startA = i;
            p.startB = startB;
            p.len = len;
            found.push_back(p);
        }
        i = i + len;
    }

    sort(found.begin(), found.end(), byLength);

    cout << endl << "=== " << fileA << " vs " << fileB << " ===" << endl;
    cout << "Copied passages found: " << found.size() << " (showing the longest "
         << (found.size() < MAX_SHOWN ? found.size() : MAX_SHOWN) << ")" << endl;
    for (int k = 0; k < (int)found.size() && k < MAX_SHOWN; k++) {
        cout << "  [" << found[k].len << " words]  A: word " << found[k].startA
             << "   B: word " << found[k].startB << endl;
        cout << "    \"";
        for (int w = 0; w < found[k].len && w < 25; w++) {
            cout << a[found[k].startA + w];
            if (w + 1 < found[k].len && w + 1 < 25) cout << " ";
        }
        if (found[k].len > 25) cout << " ...";
        cout << "\"" << endl;
    }
}

void runMaster(int size, vector<string>& names, double threshold, double commonLimit, double timeout) {
    int n = names.size();
    double startTime = MPI_Wtime();

    vector<Match> matches;
    vector<bool> rowDone(n, false);     // which rows have been finished
    int rowsDone = 0;
    int nextRow = 0;                    // next row that was never given to anyone
    vector<int> retryRows;              // rows lost with a worker that stopped answering
    vector<int> idle;                   // workers that are ready and have no job
    vector<int> rowOf(size, -1);        // row each worker is working on (-1 = none)
    vector<double> sentAt(size, 0.0);   // when that row was sent
    vector<bool> failed(size, false);   // workers that stopped answering
    int reassigned = 0;

    while (rowsDone < n) {

        // 1. give a job to every idle worker (lost rows first)
        while (!idle.empty()) {
            int row = -1;
            while (!retryRows.empty() && row == -1) {
                int r = retryRows.back();
                retryRows.pop_back();
                if (!rowDone[r]) row = r;          // skip rows that got finished meanwhile
            }
            if (row == -1 && nextRow < n) {
                row = nextRow;
                nextRow++;
            }
            if (row == -1) break;                  // nothing to give right now

            int w = idle.back();
            idle.pop_back();
            MPI_Send(&row, 1, MPI_INT, w, TAG_JOB, MPI_COMM_WORLD);
            rowOf[w] = row;
            sentAt[w] = MPI_Wtime();
        }

        // 2. is there a message waiting? (Iprobe does not block)
        MPI_Status status;
        int flag;
        MPI_Iprobe(MPI_ANY_SOURCE, MPI_ANY_TAG, MPI_COMM_WORLD, &flag, &status);

        if (flag) {
            int worker = status.MPI_SOURCE;

            if (status.MPI_TAG == TAG_READY) {
                int dummy;
                MPI_Recv(&dummy, 1, MPI_INT, worker, TAG_READY, MPI_COMM_WORLD, &status);
                idle.push_back(worker);
            } else {
                int count;
                MPI_Get_count(&status, MPI_DOUBLE, &count);
                vector<double> buf(count);
                MPI_Recv(&buf[0], count, MPI_DOUBLE, worker, TAG_RESULT, MPI_COMM_WORLD, &status);

                // buf = [row, j1, sim1, j2, sim2, ...]
                int row = (int)buf[0];
                if (!rowDone[row]) {               // ignore a late duplicate answer
                    rowDone[row] = true;
                    rowsDone++;
                    for (int k = 1; k + 1 < count; k += 2) {
                        Match m;
                        m.i = row;
                        m.j = (int)buf[k];
                        m.sim = buf[k + 1];
                        matches.push_back(m);
                    }
                }
                rowOf[worker] = -1;
                failed[worker] = false;            // it answered after all
                idle.push_back(worker);
            }
        } else {
            usleep(1000);                          // nothing arrived: wait 1 ms
        }

        // 3. has any worker been silent for too long?
        double now = MPI_Wtime();
        for (int w = 1; w < size; w++) {
            if (rowOf[w] != -1 && now - sentAt[w] > timeout) {
                cout << "Worker " << w << " did not answer for row " << rowOf[w]
                     << " -> giving that row to another worker" << endl;
                retryRows.push_back(rowOf[w]);
                rowOf[w] = -1;
                failed[w] = true;
                reassigned++;
            }
        }

        // 4. give up if every worker has failed
        int usable = 0;
        for (int w = 1; w < size; w++) {
            if (!failed[w]) usable++;
        }
        if (usable == 0) {
            cout << "All workers have failed, stopping." << endl;
            break;
        }
    }

    // tell every worker to stop (a worker that "crashed" is still listening for this)
    for (int w = 1; w < size; w++) {
        int dummy = 0;
        MPI_Send(&dummy, 1, MPI_INT, w, TAG_STOP, MPI_COMM_WORLD);
    }

    double endTime = MPI_Wtime();

    sort(matches.begin(), matches.end(), bySimilarity);
    for (int k = 0; k < (int)matches.size(); k++) {
        cout << names[matches[k].i] << " vs " << names[matches[k].j] << " : "
             << (int)(matches[k].sim * 100) << "% similar" << endl;
    }
    cout << "Files: " << n << ", flagged pairs: " << matches.size() << endl;
    cout << "Processes: " << size << " (1 master + " << size - 1 << " workers)" << endl;
    cout << "Rows finished: " << rowsDone << " of " << n << ", rows reassigned: " << reassigned << endl;
    cout << "Total time: " << (endTime - startTime) << " s" << endl;

    // Add-on 1: show the copied passages of the top 3 pairs.
    // The master never fingerprinted the files, so it rebuilds the common-group list first.
    if (matches.size() > 0) {
        vector< vector<size_t> > prints(n);
        #pragma omp parallel for schedule(dynamic)
        for (int f = 0; f < n; f++) {
            prints[f] = makeFingerprint(readAndClean(names[f]));
        }
        removeCommon(prints, commonLimit);

        int toShow = matches.size() < 3 ? matches.size() : 3;
        for (int k = 0; k < toShow; k++) {
            showPassages(names[matches[k].i], names[matches[k].j]);
        }
    }
}

// ---------------- WORKER ----------------
void runWorker(int rank, vector<string>& names, double threshold, double commonLimit, int failRank) {
    const int FAIL_AFTER = 5;     // the simulated crash happens when this worker gets its 6th job
    int n = names.size();

    // every worker builds the fingerprints of all files itself
    vector< vector<size_t> > prints(n);
    #pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; i++) {
        prints[i] = makeFingerprint(readAndClean(names[i]));
    }
    removeCommon(prints, commonLimit);     // same result on every worker, no messages needed

    // tell the master we are ready for jobs
    int one = 1;
    MPI_Send(&one, 1, MPI_INT, 0, TAG_READY, MPI_COMM_WORLD);

    int jobsDone = 0;
    while (true) {
        int row;
        MPI_Status status;
        MPI_Recv(&row, 1, MPI_INT, 0, MPI_ANY_TAG, MPI_COMM_WORLD, &status);
        if (status.MPI_TAG == TAG_STOP) break;

        // simulated crash: from now on this worker never answers anything
        if (rank == failRank && jobsDone == FAIL_AFTER) {
            cout << "(worker " << rank << " is now simulating a crash)" << endl;
            while (true) {
                MPI_Recv(&row, 1, MPI_INT, 0, MPI_ANY_TAG, MPI_COMM_WORLD, &status);
                if (status.MPI_TAG == TAG_STOP) break;
            }
            break;
        }

        // compare this row against every later file, using OpenMP threads
        vector<double> out;
        out.push_back(row);

        #pragma omp parallel
        {
            vector<double> mine;

            #pragma omp for schedule(dynamic)
            for (int j = row + 1; j < n; j++) {
                double sim = similarity(prints[row], prints[j]);
                if (sim >= threshold) {
                    mine.push_back(j);
                    mine.push_back(sim);
                }
            }

            #pragma omp critical
            {
                for (int k = 0; k < (int)mine.size(); k++) out.push_back(mine[k]);
            }
        }

        MPI_Send(&out[0], out.size(), MPI_DOUBLE, 0, TAG_RESULT, MPI_COMM_WORLD);
        jobsDone++;
    }
}

int main(int argc, char* argv[]) {
    MPI_Init(&argc, &argv);

    int rank, size;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    double threshold = 0.30;
    int threads = 1;
    double commonLimit = 0.5;
    int failRank = 0;             // worker that pretends to crash (0 = nobody)
    double timeout = 2.0;         // seconds of silence before a worker counts as failed

    if (argc > 1) threshold = atof(argv[1]);
    if (argc > 2) threads = atoi(argv[2]);
    if (argc > 3) commonLimit = atof(argv[3]);
    if (argc > 4) failRank = atoi(argv[4]);
    if (argc > 5) timeout = atof(argv[5]);

    omp_set_num_threads(threads);

    if (size < 2) {
        if (rank == 0) cout << "Need at least 2 processes (1 master + 1 worker)" << endl;
        MPI_Finalize();
        return 1;
    }

    ifstream list("filelist.txt");
    vector<string> names;
    string line;
    while (getline(list, line)) {
        if (line != "") names.push_back(line);
    }
    if (names.size() == 0) {
        if (rank == 0) cout << "filelist.txt is empty or missing" << endl;
        MPI_Finalize();
        return 1;
    }

     if (rank == 0) runMaster(size, names, threshold, commonLimit, timeout);
    else runWorker(rank, names, threshold, commonLimit, failRank);

    MPI_Finalize();
    return 0;
}