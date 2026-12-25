"""Opens every PDF below a folder and draws its first page, read-only.
python run_corpus.py <engine_test.exe> <folder> <work dir> [shard count]
Prints totals and file numbers, never names; a crash skips just that file."""
import concurrent.futures as cf
import os
import re
import subprocess
import sys

exe, root, work = sys.argv[1:4]
shards = int(sys.argv[4]) if len(sys.argv) > 4 else 3
files = sorted(os.path.join(d, f) for d, _, n in os.walk(root) for f in n if f.lower().endswith(".pdf"))
os.makedirs(work, exist_ok=True)


def run(shard):
    todo = list(range(shard, len(files), shards))
    results = {}
    while todo:
        name = os.path.join(work, "shard%d.txt" % shard)
        with open(name, "w", encoding="utf-8") as f:
            f.write("\n".join(files[i] for i in todo))
        out = subprocess.run([exe, "--corpus", name], capture_output=True, text=True).stdout
        last = -1
        for line in out.splitlines():
            n, rest = line.split(" ", 1)
            last = int(n)
            if rest != "start":
                results[todo[last]] = rest
        if last < 0 or todo[last] in results:
            break
        results[todo[last]] = "CRASH"
        todo = todo[last + 1:]
    return results


results = {}
with cf.ThreadPoolExecutor(shards) as pool:
    for r in pool.map(run, range(shards)):
        results.update(r)
first = sorted((int(m[1]), i) for i, r in results.items() if (m := re.search(r"first=(\d+) drawn=1", r)))
print("files", len(files), "answered", len(results), "drawn", len(first))
print("crashes", [i for i, r in results.items() if r == "CRASH"])
print("not drawn in time", [i for i, r in results.items() if "drawn=0" in r])
errors = {}
for i, r in results.items():
    if m := re.match(r"error=(-?\d+)", r):
        errors.setdefault({1: "password", 2: "file", 3: "format", 4: "security"}.get(int(m[1]), m[1]), []).append(i)
print("not opened", errors)
print("with form fields", sum("form=1" in r for r in results.values()),
      "of these XFA only", sum("xfa-only" in r for r in results.values()))
if first:
    ms = [x[0] for x in first]
    print("open + first page, ms: median %d, 90%% under %d, 99%% under %d, slowest %s"
          % (ms[len(ms) // 2], ms[len(ms) * 9 // 10], ms[len(ms) * 99 // 100], [(t, "#%d" % i) for t, i in first[-5:]]))
