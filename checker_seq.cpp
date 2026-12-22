#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>
#include <cstdlib>
#include <chrono>
using namespace std;

// Read a file and clean it: lowercase letters only, everything else becomes a space
string readAndClean(string filename) {
    ifstream file(filename.c_str());
    string text = "";
    char c;
    while (file.get(c)) {
        if (c >= 'A' && c <= 'Z') c = c + 32;   // make lowercase
        if (c >= 'a' && c <= 'z') text += c;
        else text += ' ';
    }
    return text;
}

// Turn cleaned text into a sorted list of hashes of every 3-word group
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
    hashes.erase(unique(hashes.begin(), hashes.end()), hashes.end());  // remove duplicates
    return hashes;
}

// Similarity = shared hashes / total unique hashes of both files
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

int main(int argc, char* argv[]) {
    double threshold = 0.30;
    if (argc > 1) threshold = atof(argv[1]);

    // read the file names from filelist.txt
    ifstream list("filelist.txt");
    vector<string> names;
    string line;
    while (getline(list, line)) {
        if (line != "") names.push_back(line);
    }
    int n = names.size();

    chrono::steady_clock::time_point start = chrono::steady_clock::now();

    // Step 1: fingerprint every file
    vector< vector<size_t> > prints(n);
    for (int i = 0; i < n; i++) {
        prints[i] = makeFingerprint(readAndClean(names[i]));
    }

    // Step 2: compare every pair (i, j) with j after i
    int flagged = 0;
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            double sim = similarity(prints[i], prints[j]);
            if (sim >= threshold) {
                cout << names[i] << " vs " << names[j] << " : "
                     << (int)(sim * 100) << "% similar" << endl;
                flagged++;
            }
        }
    }

    chrono::steady_clock::time_point end = chrono::steady_clock::now();
    chrono::duration<double> elapsed = end - start;

    cout << "Files: " << n << ", flagged pairs: " << flagged << endl;
    cout << "Time: " << elapsed.count() << " seconds" << endl;
    return 0;
}