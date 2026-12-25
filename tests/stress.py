"""Damages PDFs at random and uses everything on them: python stress.py <seconds> <pdf>...
Works on copies in build/stress. Reports crashes and hangs of the engine."""
import concurrent.futures as cf
import os
import random
import shutil
import subprocess
import sys
import time

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
qt = os.environ.get("QT_KIT", r"C:\Qt\6.12.0\msvc2022_64")
env = dict(os.environ, PATH=os.pathsep.join([qt + r"\bin", root + r"\third_party\pdfium\bin", os.environ["PATH"]]))
engine = os.path.join(root, "build", "release", "engine_test.exe")
work = os.path.join(root, "build", "stress")
end = time.time() + float(sys.argv[1])
sources = [open(p, "rb").read() for p in sys.argv[2:]]
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)


def damage(data, rnd):
    data = bytearray(data)
    for _ in range(rnd.choice([1, 3, 10, 40])):
        at = rnd.randrange(len(data))
        kind = rnd.randrange(5)
        if kind == 0:
            data[at] = rnd.randrange(256)
        elif kind == 1:
            del data[at:at + rnd.randrange(1, 60)]
        elif kind == 2:
            data[at:at] = data[(b := rnd.randrange(len(data))):b + rnd.randrange(1, 200)]
        elif kind == 3:  # a number becomes another one
            digits = [i for i in range(at, min(at + 400, len(data))) if 48 <= data[i] < 58]
            for i in digits[:rnd.randrange(1, 6)]:
                data[i] = 48 + rnd.randrange(10)
        else:
            del data[rnd.randrange(len(data) // 2, len(data)):]
        if len(data) < 100:
            break
    return bytes(data)


def worker(number):
    rnd = random.Random(number)
    done = opened = 0
    problems = []
    slowest = 0
    batch = 0
    while time.time() < end:
        batch += 1
        folder = os.path.join(work, "%d_%d" % (number, batch))
        os.makedirs(folder)
        files = []
        for i in range(12):
            files.append(os.path.join(folder, "%d.pdf" % i))
            with open(files[-1], "wb") as f:
                f.write(damage(rnd.choice(sources), rnd))
        names = os.path.join(folder, "list.txt")
        with open(names, "w", encoding="utf-8") as f:
            f.write("\n".join(files))
        try:
            p = subprocess.run([engine, "--stress", names], env=env, capture_output=True, text=True, timeout=90)
            out, code = p.stdout, p.returncode
        except subprocess.TimeoutExpired as e:
            out, code = (e.stdout or b"").decode(), "timeout"
        lines = out.split("\n")
        keep = False
        for line in lines:
            part = line.split()
            if len(part) == 3:
                done += 1
                opened += part[1] != "refused"
                slowest = max(slowest, int(part[2][3:]))
                if "STUCK" in part[1]:
                    problems.append((part[1], files[int(part[0])]))
                    keep = True
        if code != 0:
            started = [li.split()[0] for li in lines if li.endswith("start")]
            problems.append(("exit %s" % code, files[int(started[-1])] if started else folder))
            keep = True
        if not keep:
            shutil.rmtree(folder, ignore_errors=True)
    return done, opened, slowest, problems


with cf.ThreadPoolExecutor(3) as pool:
    results = list(pool.map(worker, range(3)))
print("damaged files used: %d, of these opened: %d, slowest %d ms" % (
    sum(r[0] for r in results), sum(r[1] for r in results), max(r[2] for r in results)))
bad = [p for r in results for p in r[3]]
for what, where in bad:
    print("PROBLEM", what, where)
sys.exit(bool(bad))
