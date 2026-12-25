"""Runs a program while reading the clipboard after every change of it, as clipboard managers do:
python tests/busy_clipboard.py program arguments...   Use it through own_desktop.py."""
import ctypes
import ctypes.wintypes as w
import subprocess
import sys
import time

u = ctypes.WinDLL("user32")
u.GetClipboardData.restype = w.HANDLE
p = subprocess.Popen(sys.argv[1:])
last = reads = 0
while p.poll() is None:
    now = u.GetClipboardSequenceNumber()
    if now != last and u.OpenClipboard(None):
        last = now
        u.GetClipboardData(13)  # CF_UNICODETEXT
        reads += 1
        time.sleep(0.003)
        u.CloseClipboard()
    time.sleep(0.0005)
print("    clipboard read %d times meanwhile" % reads)
sys.exit(p.returncode or not reads)
