#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>
#include <cstdlib>
#include <omp.h>
#include <map>
using namespace std;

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

int main(int argc, char* argv[]) {
    double threshold = 0.30;
    int threads = 4;
    double commonLimit = 0.5;

    if (argc > 1) threshold = atof(argv[1]);
    if (argc > 2) threads = atoi(argv[2]);
    if (argc > 3) commonLimit = atof(argv[3]);
    omp_set_num_threads(threads);

    ifstream list("filelist.txt");
    vector<string> names;
    string line;

    while (getline(list, line)) {
        if (line != "") names.push_back(line);
    }
    int n = names.size();
    if (n == 0) {
        cout << "filelist.txt is empty or missing" << endl;
        return 1;
    }

    // Step 1: fingerprint every file (files are independent, so threads can share them)
    double t0 = omp_get_wtime();
    vector< vector<size_t> > prints(n);
    #pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; i++) {
        prints[i] = makeFingerprint(readAndClean(names[i]));
    }

    int removed = removeCommon(prints, commonLimit);

    double t1 = omp_get_wtime();

    // Step 2: compare pairs; each thread keeps its own list of matches
    vector<Match> matches;
    #pragma omp parallel
    {
        vector<Match> mine;

        #pragma omp for schedule(dynamic)
        for (int i = 0; i < n; i++) {
            for (int j = i + 1; j < n; j++) {
                double sim = similarity(prints[i], prints[j]);
                if (sim >= threshold) {
                    Match m;
                    m.i = i;
                    m.j = j;
                    m.sim = sim;
                    mine.push_back(m);
                }
            }
        }

        // add this thread's list to the shared list, one thread at a time
        #pragma omp critical
        {
            for (int k = 0; k < (int)mine.size(); k++) {
                matches.push_back(mine[k]);
            }
        }
    }
    double t2 = omp_get_wtime();

    sort(matches.begin(), matches.end(), bySimilarity);
    for (int k = 0; k < (int)matches.size(); k++) {
        cout << names[matches[k].i] << " vs " << names[matches[k].j] << " : "
             << (int)(matches[k].sim * 100) << "% similar" << endl;
    }

    cout << "Files: " << n << ", flagged pairs: " << matches.size() << endl;
    cout << "Threads: " << threads << ", common groups removed: " << removed << endl;
    cout << "Fingerprint time: " << (t1 - t0) << " s" << endl;
    cout << "Compare time:     " << (t2 - t1) << " s" << endl;
    cout << "Total time:       " << (t2 - t0) << " s" << endl;

    // Add-on 1: show the copied passages of the top 3 pairs
    int toShow = matches.size() < 3 ? matches.size() : 3;
    for (int k = 0; k < toShow; k++) {
        showPassages(names[matches[k].i], names[matches[k].j]);
    }

    return 0;
}