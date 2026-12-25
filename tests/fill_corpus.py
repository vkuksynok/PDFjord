"""Types into copies of every PDF form below a folder, saves them with PDFjord's
engine, and compares the result with the original using pypdf.
python fill_corpus.py <engine_test.exe> <folder> <work dir>
Originals are only read, the copies are deleted, no names or contents are printed."""
import concurrent.futures as cf
import logging
import os
import shutil
import subprocess
import sys
import tempfile

from pypdf import PdfReader

logging.disable(logging.CRITICAL)
exe, root, work = sys.argv[1:4]
os.makedirs(work, exist_ok=True)
tmp = tempfile.mkdtemp(dir=work)
files = sorted(os.path.join(d, f) for d, _, n in os.walk(root) for f in n if f.lower().endswith(".pdf")
               and 0 < os.path.getsize(os.path.join(d, f)) < 100_000_000)


def with_form(shard):  # the engine knows; the text /AcroForm may be compressed
    name = os.path.join(tmp, "all%d.txt" % shard)
    with open(name, "w", encoding="utf-8") as f:
        f.write("\n".join(files[shard::3]))
    out = subprocess.run([exe, "--corpus", name], capture_output=True, text=True).stdout
    return [files[shard::3][int(line.split()[0])] for line in out.splitlines() if "form=1" in line]


with cf.ThreadPoolExecutor(3) as pool:
    originals = [p for part in pool.map(with_form, range(3)) for p in part]


def fields(path):
    r = PdfReader(path, strict=False)
    if r.is_encrypted:
        r.decrypt("")
    return len(r.pages), {k: str(v.get("/V", "")) for k, v in (r.get_fields() or {}).items()}


def run(shard):
    todo = list(range(shard, len(originals), 3))
    out = {}
    while todo:
        name = os.path.join(tmp, "list%d.txt" % shard)
        with open(name, "w", encoding="utf-8") as f:
            f.write("\n".join(os.path.join(tmp, "%d.pdf" % i) for i in todo))
        last = -1
        for line in subprocess.run([exe, "--fill", name], capture_output=True, text=True).stdout.splitlines():
            n, result = line.split(" ", 1)
            last = int(n)
            out[todo[last]] = "CRASH" if result == "start" else result
        if last < 0 or out[todo[last]] != "CRASH":
            break
        todo = todo[last + 1:]
    return out


try:
    for i, p in enumerate(originals):
        shutil.copy(p, os.path.join(tmp, "%d.pdf" % i))
    results = {}
    with cf.ThreadPoolExecutor(3) as pool:
        for r in pool.map(run, range(3)):
            results.update(r)
    summary, problems = {}, []
    for i, result in sorted(results.items()):
        if result == "saved":
            try:
                pages, old = fields(originals[i])
                new_pages, new = fields(os.path.join(tmp, "%d.pdf" % i))
                changed = [k for k in new if new[k] != old.get(k, "")]
                typed = [k for k in changed if new[k].startswith("Z")]
                if pages != new_pages or set(old) != set(new) or not typed or len(changed) > len(typed):
                    result = "WRONG"
                    problems.append((i, "pages %d->%d, fields %d->%d, changed %d, typed %d"
                                     % (pages, new_pages, len(old), len(new), len(changed), len(typed))))
                else:
                    result = "saved and verified"
            except Exception as e:  # noqa: BLE001  the second reader has limits too
                result = "saved, pypdf cannot compare: " + type(e).__name__
        summary[result] = summary.get(result, 0) + 1
    print("forms:", len(originals), summary)
    for p in problems:
        print("  #%d %s" % p)
finally:
    shutil.rmtree(tmp)
