"""Runs all tests, independent parts at the same time.  python tests/run_all.py
Build first with  .\\build.ps1 -Tests"""
import concurrent.futures as cf
import os
import shutil
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")  # some texts are in Ukrainian
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
qt = os.environ.get("QT_KIT", r"C:\Qt\6.12.0\msvc2022_64")
work = os.path.join(root, "build", "tests")
fixtures = os.path.join(work, "fixtures")
engine = os.path.join(root, "build", "release", "engine_test.exe")
window = os.path.join(root, "build", "release", "window_test.exe")
app = os.path.join(root, "dist", "PDFjord.exe")
env = dict(os.environ, PYTHONIOENCODING="utf-8", QT_PLUGIN_PATH=qt + r"\plugins",
           PATH=os.pathsep.join([qt + r"\bin", root + r"\third_party\pdfium\bin", os.environ["PATH"]]))


def script(name, *args):
    return [sys.executable, os.path.join(root, "tests", name), *args]


def run(cmd):
    extra = {}
    while "=" in cmd[0]:  # NAME=value before the program
        extra.update([cmd[0].split("=", 1)])
        cmd = cmd[1:]
    p = subprocess.run(cmd, env=env | extra, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=100)
    return p.returncode, p.stdout + p.stderr


def stage(jobs):
    ok = True
    with cf.ThreadPoolExecutor(3) as pool:
        for code, text in pool.map(run, jobs):
            print(text, end="", flush=True)
            ok = ok and code == 0
    return ok


shutil.rmtree(work, ignore_errors=True)
good = stage([script("make_fixtures.py", fixtures)])
a, b, c, d = (os.path.join(work, n) for n in "abcd")
good &= stage([
    [engine, fixtures, a, "fill", "locked_field", "undo_cut", "rotation", "region", "password", "bad_files", "print",
     "print_cancelled", "kinds", "jumps", "ask_again"],
    [engine, fixtures, b, "save", "save_big", "save_locked", "save_aes", "save_xref", "save_xfa", "save_xfa_packed",
     "save_shifted", "save_failure", "not_locked", "long_path", "cut_short"],
    [engine, fixtures, c, "many_pages", "heavy", "two_sizes", "idle"],
])
# Without a screen, and with real Windows keys and clipboard out of the way of the person at this PC.
good &= stage([["QT_SCALE_FACTOR=" + s, window, fixtures, d + s] for s in ("1", "1.5")]
              + [["QT_QPA_PLATFORM=windows",
                  *script("own_desktop.py", *script("busy_clipboard.py", window, fixtures, d))]])
good &= stage([script("check_translations.py", qt), script("check_saved.py", a, b)]
              + [script("gui_test.py", app, fixtures, os.path.join(work, "gui"), s)
                 for s in ("fill", "unsaved", "windows", "reading", "zoom")])
print("ALL PASSED" if good else "SOME TESTS FAILED")
sys.exit(not good)
