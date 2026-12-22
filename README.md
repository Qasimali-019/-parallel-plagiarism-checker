# Parallel Plagiarism Checker (Sequential · OpenMP · MPI)

A document similarity / plagiarism detector written in C++, implemented three ways so the speed-up from parallelism can be measured directly:

| Version | File | Parallelism |
|---|---|---|
| Sequential | `checker_seq.cpp` | none, the baseline |
| OpenMP | `checker_omp.cpp` | shared-memory multithreading |
| MPI + OpenMP | `checker_mpi.cpp` | master/worker across processes, threads inside each worker, **with fault tolerance** |

It also includes a local **web dashboard** (`web/`) for running any version, browsing the documents, viewing copied passages and benchmarking the three versions against each other.

Built as the semester project for the *Parallel & Distributed Computing* course.

---

## How it works

1. **Clean.** Each file is lowercased, and everything except letters becomes a space.
2. **Fingerprint.** Every run of 3 consecutive words (a word 3-gram, or *shingle*) is hashed. The sorted, de-duplicated set of hashes is the document's fingerprint.
3. **Remove boilerplate** (OpenMP/MPI). Shingles found in more than a set share of the files (default 50%) are dropped. Text that every file shares, such as an assignment question, then doesn't count as copying.
4. **Compare.** Every pair of documents is scored with the **Jaccard similarity** of their fingerprints:

   `similarity = shared shingles / total unique shingles of both files`

   Pairs at or above the threshold (default 30%) are flagged.
5. **Show evidence** (OpenMP/MPI). For the top 3 pairs, the matching passages of 8 or more words are found and printed with their word positions.

Comparing all pairs is O(n²), so the pair comparisons are where parallelism pays off.

### Parallel design

- **OpenMP.** Fingerprinting runs as a `parallel for`, since each file is independent. Pair comparison uses `schedule(dynamic)` because the rows of the upper triangle get shorter. Each thread collects its matches locally and merges them once in a `critical` section, which avoids lock contention.
- **MPI.** Rank 0 is the **master** and hands out work one *row* at a time: "compare file *i* with every later file". Each **worker** builds all fingerprints itself, so no fingerprint data is sent over the network. It then uses OpenMP threads to process its row and sends back only the matches. Because work is handed out on demand, faster workers get more rows.

### Fault tolerance (MPI)

The master polls with a non-blocking `MPI_Iprobe` and records when each row was sent. If a worker stays silent longer than the timeout, its row goes to another worker. A late duplicate answer is ignored. If every worker fails, the run stops cleanly. You can simulate a crash with the `failRank` argument: that worker stops answering after 5 jobs.

---

## Requirements

- Linux or **WSL** (Windows Subsystem for Linux)
- `g++` with OpenMP support
- An MPI implementation, such as **Open MPI** (`mpic++`, `mpirun`)
- Python 3.8+ for the data generator and the web UI (standard library only)

```bash
sudo apt install build-essential openmpi-bin libopenmpi-dev python3
```

## Build

```bash
g++    -O2           -o checker_seq checker_seq.cpp
g++    -O2 -fopenmp  -o checker_omp checker_omp.cpp
mpic++ -O2 -fopenmp  -o checker_mpi checker_mpi.cpp
```

## Generate test data

The `data/` folder is not committed. To generate it:

```bash
python3 make_data.py
```

This makes 400 documents of 3,000 words each in `data/`. It plants **10 near-copies** (file `100+k` is file `k` with about 10% of its words changed) and writes the expected pairs to `answer.txt`. `filelist.txt` lists the files to check, one path per line.

`make_hdr.py` makes a smaller set where every file starts with the same 300-word header. Use it to test the boilerplate-removal step.

## Usage

All versions read `filelist.txt` from the current directory.

```bash
# Sequential:   ./checker_seq [threshold]
./checker_seq 0.30

# OpenMP:       ./checker_omp [threshold] [threads] [commonLimit]
./checker_omp 0.30 8 0.5

# MPI:          mpirun -np <procs> ./checker_mpi [threshold] [threads] [commonLimit] [failRank] [timeout]
mpirun -np 4 ./checker_mpi 0.30 2 0.5

# MPI with a simulated crash of worker 2 and a 2-second timeout
mpirun -np 4 ./checker_mpi 0.30 2 0.5 2 2.0
```

| Argument | Default | Meaning |
|---|---|---|
| `threshold` | `0.30` | Minimum similarity (0–1) for a pair to be flagged |
| `threads` | `4` (OMP), `1` (MPI) | OpenMP threads per process |
| `commonLimit` | `0.5` | Drop shingles found in more than this share of files |
| `failRank` | `0` | Worker rank that simulates a crash (`0` = none) |
| `timeout` | `2.0` | Seconds of silence before a worker counts as failed |

`mpirun` needs at least 2 processes (1 master and 1 worker). Add `--oversubscribe` to run more processes than you have cores.

### Example output

```
data/doc_008.txt vs data/doc_108.txt : 61% similar
data/doc_009.txt vs data/doc_109.txt : 59% similar
...
data/doc_000.txt vs data/doc_100.txt : 54% similar
Files: 400, flagged pairs: 10
Threads: 4, common groups removed: 0
Fingerprint time: 1.15016 s
Compare time:     1.31915 s
Total time:       2.46931 s

=== data/doc_008.txt vs data/doc_108.txt ===
Copied passages found: 123 (showing the longest 5)
  [76 words]  A: word 2176   B: word 2176
    "tib mnnlrggce gyfog rokqzrafk xzhrwmar texj fnnsitx ..."
```

---

## Web dashboard

```bash
python3 web/server.py
# open http://localhost:5000
```

The dashboard runs the real compiled binaries and shows:

- **Overview.** Pick an implementation (Sequential / OpenMP / MPI), set its parameters and run it. Flagged pairs appear with their copied passages highlighted.
- **Documents.** Browse every file in the dataset.
- **Upload.** Drop a folder or a set of `.txt` files to check your own documents. Each set is stored in `uploads/`.
- **Benchmark.** Run all configurations on the same data and compare their run times in a chart.
- **Console.** See the exact command and the raw program output.
- **Rebuild.** Compile all three programs from the browser.

The server listens only on `127.0.0.1` and runs one check at a time, so benchmark timings never overlap. Set `PORT` to change the port.

---

## Project structure

```
.
├── checker_seq.cpp     # sequential baseline
├── checker_omp.cpp     # OpenMP version + boilerplate filter + passage finder
├── checker_mpi.cpp     # MPI master/worker version with fault tolerance
├── make_data.py        # generates data/ and answer.txt
├── make_hdr.py         # generates a shared-header test set
├── filelist.txt        # files to check (one path per line)
├── answer.txt          # planted copies, the expected result
└── web/
    ├── server.py       # local HTTP server / JSON API (stdlib only)
    └── index.html      # dashboard UI
```

## Checking correctness

The flagged pairs should match `answer.txt` exactly, and all three versions should report the same pairs. For each version, compare its output with `answer.txt`:

```bash
./checker_omp 0.30 8 | grep "% similar" | sed 's/ : .*//; s#data/##g' | sort > found.txt
diff found.txt <(sort answer.txt) && echo "all planted copies found"
```
