#!/usr/bin/env python3
"""
Local web frontend for the plagiarism checker.

Run inside WSL from the Project folder:
    python3 web/server.py
then open http://localhost:5000 in your browser.

Uses only the Python standard library. It runs the real checker_seq,
checker_omp and checker_mpi binaries and turns their output into JSON.
"""
import json
import os
import re
import shutil
import subprocess
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

WEB_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.dirname(WEB_DIR)
PORT = int(os.environ.get("PORT", "5000"))
UPLOAD_DIR = os.path.join(PROJECT_DIR, "uploads")
RUN_TIMEOUT = 600  # seconds
MAX_UPLOAD = 200 * 1024 * 1024  # bytes per upload request

# one run at a time, so benchmark timings never overlap
run_lock = threading.Lock()


# ---------------------------------------------------------------- helpers
def dataset_dir(ds):
    """'default' is the project's own filelist.txt; others live in uploads/<id>/."""
    if not ds or ds == "default":
        return PROJECT_DIR
    if not re.fullmatch(r"[a-z0-9-]{1,64}", ds):
        raise ValueError("bad dataset id")
    d = os.path.join(UPLOAD_DIR, ds)
    if not os.path.isdir(d):
        raise ValueError("dataset not found")
    return d


def read_filelist(d=PROJECT_DIR):
    path = os.path.join(d, "filelist.txt")
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return [line.strip() for line in f if line.strip()]


def list_datasets():
    out = [{"id": "default", "name": "Project data (filelist.txt)",
            "files": len(read_filelist()), "builtin": True}]
    if os.path.isdir(UPLOAD_DIR):
        items = []
        for ds in os.listdir(UPLOAD_DIR):
            d = os.path.join(UPLOAD_DIR, ds)
            meta_path = os.path.join(d, "meta.json")
            if not os.path.exists(meta_path):
                continue
            with open(meta_path) as f:
                meta = json.load(f)
            items.append({"id": ds, "name": meta.get("name", ds), "created": meta.get("created", 0),
                          "files": len(read_filelist(d)), "builtin": False})
        out += sorted(items, key=lambda x: -x["created"])
    return out


def safe_name(name):
    name = name.replace("\\", "/").strip("/")
    name = name.replace("/", "__")                 # keep sub-folder info, flatten it
    name = re.sub(r"[^A-Za-z0-9._-]", "_", name).lstrip("._")[:120]
    return name or "file"


def create_dataset(name, files):
    files = [f for f in files if isinstance(f, dict) and f.get("name") and isinstance(f.get("text"), str)]
    if len(files) < 2:
        raise ValueError("need at least 2 text files")
    ds = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:6]
    d = os.path.join(UPLOAD_DIR, ds)
    os.makedirs(os.path.join(d, "docs"))
    used, lines = set(), []
    for f in files:
        base = safe_name(f["name"])
        fn, k = base, 1
        while fn in used:
            stem, ext = os.path.splitext(base)
            fn = f"{stem}_{k}{ext}"
            k += 1
        used.add(fn)
        with open(os.path.join(d, "docs", fn), "w", encoding="utf-8") as out:
            out.write(f["text"])
        lines.append("docs/" + fn)
    lines.sort()
    with open(os.path.join(d, "filelist.txt"), "w") as out:
        out.write("\n".join(lines) + "\n")
    with open(os.path.join(d, "meta.json"), "w") as out:
        json.dump({"name": (name or "Uploaded set")[:80], "created": time.time()}, out)
    return ds


def clean_words(path):
    """Same cleaning as readAndClean() in the C++ code."""
    with open(path, "rb") as f:
        raw = f.read().decode("latin-1")
    out = []
    for c in raw:
        if "A" <= c <= "Z":
            c = c.lower()
        out.append(c if "a" <= c <= "z" else " ")
    return "".join(out).split()


def clamp(value, lo, hi, cast):
    try:
        v = cast(value)
    except (TypeError, ValueError):
        v = lo
    return max(lo, min(hi, v))


PAIR_RE = re.compile(r"^(\S+) vs (\S+) : (\d+)% similar$")
BLOCK_RE = re.compile(r"^=== (\S+) vs (\S+) ===$")
PASSAGE_RE = re.compile(r"^\s+\[(\d+) words\]\s+A: word (\d+)\s+B: word (\d+)$")
NUM = r"([0-9.eE+-]+)"


def parse_output(text):
    res = {"pairs": [], "passages": [], "events": [], "times": {}}
    block = None
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        line = lines[i]
        m = PAIR_RE.match(line)
        if m and block is None:
            res["pairs"].append({"a": m.group(1), "b": m.group(2), "sim": int(m.group(3))})
        elif (m := BLOCK_RE.match(line)):
            block = {"a": m.group(1), "b": m.group(2), "count": 0, "items": []}
            res["passages"].append(block)
        elif block is not None and (m := re.match(r"^Copied passages found: (\d+)", line)):
            block["count"] = int(m.group(1))
        elif block is not None and (m := PASSAGE_RE.match(line)):
            preview = ""
            if i + 1 < len(lines):
                preview = lines[i + 1].strip().strip('"')
                i += 1
            block["items"].append({"len": int(m.group(1)), "startA": int(m.group(2)),
                                   "startB": int(m.group(3)), "preview": preview})
        elif (m := re.match(r"^Files: (\d+), flagged pairs: (\d+)", line)):
            res["files"] = int(m.group(1))
            res["flagged"] = int(m.group(2))
        elif (m := re.match(r"^Time: " + NUM + " seconds", line)):
            res["times"]["total"] = float(m.group(1))
        elif (m := re.match(r"^Total time:\s+" + NUM + " s", line)):
            res["times"]["total"] = float(m.group(1))
        elif (m := re.match(r"^Fingerprint time:\s+" + NUM + " s", line)):
            res["times"]["fingerprint"] = float(m.group(1))
        elif (m := re.match(r"^Compare time:\s+" + NUM + " s", line)):
            res["times"]["compare"] = float(m.group(1))
        elif (m := re.match(r"^Threads: (\d+), common groups removed: (\d+)", line)):
            res["threads"] = int(m.group(1))
            res["commonRemoved"] = int(m.group(2))
        elif (m := re.match(r"^Processes: (\d+) \(1 master \+ (\d+) workers\)", line)):
            res["processes"] = int(m.group(1))
            res["workers"] = int(m.group(2))
        elif (m := re.match(r"^Rows finished: (\d+) of (\d+), rows reassigned: (\d+)", line)):
            res["rowsDone"] = int(m.group(1))
            res["rowsTotal"] = int(m.group(2))
            res["reassigned"] = int(m.group(3))
        elif line.startswith("Worker ") or line.startswith("(worker ") or line.startswith("All workers"):
            res["events"].append(line.strip())
        i += 1
    return res


def build_command(p):
    version = p.get("version", "omp")
    thr = clamp(p.get("threshold", 0.30), 0.01, 1.0, float)
    threads = clamp(p.get("threads", 4), 1, 64, int)
    common = clamp(p.get("commonLimit", 0.5), 0.01, 1.0, float)
    exe = lambda b: os.path.join(PROJECT_DIR, b)   # absolute: runs happen inside the dataset folder
    if version == "seq":
        return [exe("checker_seq"), f"{thr}"]
    if version == "omp":
        return [exe("checker_omp"), f"{thr}", str(threads), f"{common}"]
    if version == "mpi":
        procs = clamp(p.get("procs", 4), 2, 32, int)
        fail = clamp(p.get("failRank", 0), 0, procs - 1, int)
        timeout = clamp(p.get("timeout", 2.0), 0.1, 60.0, float)
        cmd = ["mpirun", "--oversubscribe"]
        if os.geteuid() == 0:
            cmd.append("--allow-run-as-root")
        return cmd + ["-np", str(procs), exe("checker_mpi"), f"{thr}", str(threads),
                      f"{common}", str(fail), f"{timeout}"]
    raise ValueError("unknown version")


BINARIES = {"seq": "checker_seq", "omp": "checker_omp", "mpi": "checker_mpi"}
BUILD = {
    "seq": ["g++", "-O2", "-o", "checker_seq", "checker_seq.cpp"],
    "omp": ["g++", "-O2", "-fopenmp", "-o", "checker_omp", "checker_omp.cpp"],
    "mpi": ["mpic++", "-O2", "-fopenmp", "-o", "checker_mpi", "checker_mpi.cpp"],
}


def info():
    return {
        "files": len(read_filelist()),
        "datasets": list_datasets(),
        "cores": os.cpu_count(),
        "binaries": {k: os.path.exists(os.path.join(PROJECT_DIR, v)) for k, v in BINARIES.items()},
        "mpirun": shutil.which("mpirun") is not None,
    }


# ---------------------------------------------------------------- server
class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        print("  " + (fmt % args))

    def send_json(self, obj, status=200):
        body = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def read_json(self):
        length = int(self.headers.get("Content-Length") or 0)
        if length > MAX_UPLOAD:
            self.rfile.read(length)
            return {}
        if not length:
            return {}
        try:
            return json.loads(self.rfile.read(length))
        except json.JSONDecodeError:
            return {}

    def do_GET(self):
        url = urlparse(self.path)
        if url.path in ("/", "/index.html"):
            with open(os.path.join(WEB_DIR, "index.html"), "rb") as f:
                body = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif url.path == "/api/info":
            self.send_json(info())
        elif url.path == "/api/datasets":
            self.send_json(list_datasets())
        elif url.path == "/api/files":
            q = parse_qs(url.query)
            try:
                d = dataset_dir(q.get("dataset", ["default"])[0])
            except ValueError as e:
                return self.send_json({"error": str(e)}, 404)
            files = []
            for name in read_filelist(d):
                path = os.path.join(d, name)
                files.append({"name": name, "bytes": os.path.getsize(path) if os.path.exists(path) else None})
            self.send_json({"files": files})
        elif url.path == "/api/doc":
            q = parse_qs(url.query)
            name = q.get("name", [""])[0]
            try:
                d = dataset_dir(q.get("dataset", ["default"])[0])
            except ValueError as e:
                return self.send_json({"error": str(e)}, 404)
            if name not in read_filelist(d):          # only files the checker knows about
                return self.send_json({"error": "unknown file"}, 404)
            path = os.path.join(d, name)
            if not os.path.exists(path):
                return self.send_json({"error": "file missing"}, 404)
            if q.get("raw", ["0"])[0] == "1":
                with open(path, "rb") as f:
                    data = f.read(300_000)
                return self.send_json({"name": name, "text": data.decode("utf-8", "replace"),
                                       "truncated": os.path.getsize(path) > len(data),
                                       "words": len(clean_words(path))})
            self.send_json({"name": name, "words": clean_words(path)})
        else:
            self.send_json({"error": "not found"}, 404)

    def do_POST(self):
        url = urlparse(self.path)
        params = self.read_json()
        if url.path == "/api/run":
            try:
                cmd = build_command(params)
            except ValueError as e:
                return self.send_json({"error": str(e)}, 400)
            try:
                cwd = dataset_dir(params.get("dataset"))
            except ValueError as e:
                return self.send_json({"error": str(e)}, 400)
            if len(read_filelist(cwd)) < 2:
                return self.send_json({"error": "dataset needs at least 2 files"}, 400)
            binary = BINARIES[params.get("version", "omp")]
            if not os.path.exists(os.path.join(PROJECT_DIR, binary)):
                return self.send_json({"error": f"{binary} is not built yet - use Rebuild"}, 400)
            with run_lock:
                try:
                    proc = subprocess.run(cmd, cwd=cwd, capture_output=True,
                                          text=True, timeout=RUN_TIMEOUT)
                except subprocess.TimeoutExpired:
                    return self.send_json({"error": "run timed out"}, 504)
                except FileNotFoundError as e:
                    return self.send_json({"error": f"command not found: {e.filename}"}, 500)
            out = proc.stdout + (("\n" + proc.stderr) if proc.stderr.strip() else "")
            res = parse_output(proc.stdout)
            res.update({"ok": proc.returncode == 0, "code": proc.returncode,
                        "command": " ".join(cmd).replace(PROJECT_DIR + "/", "./"), "raw": out, "version": params.get("version")})
            self.send_json(res)
        elif url.path == "/api/upload":
            try:
                ds = create_dataset(params.get("name"), params.get("files") or [])
            except ValueError as e:
                return self.send_json({"error": str(e)}, 400)
            self.send_json({"ok": True, "id": ds, "datasets": list_datasets()})
        elif url.path == "/api/delete":
            ds = params.get("dataset")
            if not ds or ds == "default":
                return self.send_json({"error": "the project dataset cannot be removed here"}, 400)
            try:
                d = dataset_dir(ds)
            except ValueError as e:
                return self.send_json({"error": str(e)}, 404)
            with run_lock:
                shutil.rmtree(d)
            self.send_json({"ok": True, "datasets": list_datasets()})
        elif url.path == "/api/build":
            logs, ok = [], True
            with run_lock:
                for key, cmd in BUILD.items():
                    if shutil.which(cmd[0]) is None:
                        logs.append(f"$ {' '.join(cmd)}\n  skipped: {cmd[0]} not installed")
                        continue
                    p = subprocess.run(cmd, cwd=PROJECT_DIR, capture_output=True, text=True)
                    ok = ok and p.returncode == 0
                    logs.append(f"$ {' '.join(cmd)}\n" + (p.stdout + p.stderr).strip()
                                + ("  ok" if p.returncode == 0 else f"\n  failed ({p.returncode})"))
            self.send_json({"ok": ok, "log": "\n".join(logs), "info": info()})
        else:
            self.send_json({"error": "not found"}, 404)


if __name__ == "__main__":
    os.chdir(PROJECT_DIR)
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print(f"Plagiarism checker UI running at http://localhost:{PORT}  (Ctrl+C to stop)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nstopped")
