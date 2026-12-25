"""Runs a program on a Windows desktop of its own that nobody sees:
python tests/own_desktop.py program arguments...
Its windows cannot come in front of those of the person at the PC, nobody can take the
keyboard away from them, and they have a clipboard of their own."""
import ctypes
import ctypes.wintypes as w
import os
import shutil
import subprocess
import sys

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
ALL = 0x10000000  # GENERIC_ALL


class Startup(ctypes.Structure):
    _fields_ = [("size", w.DWORD), ("reserved", w.LPWSTR), ("desktop", w.LPWSTR), ("title", w.LPWSTR),
                ("numbers", w.DWORD * 7), ("flags", w.DWORD), ("show", w.WORD), ("reserved2", w.WORD),
                ("reserved3", w.LPVOID), ("stdin", w.HANDLE), ("stdout", w.HANDLE), ("stderr", w.HANDLE)]


class Process(ctypes.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]


def call(lib, name, result, args, *values):
    f = getattr(lib, name)
    f.restype, f.argtypes = result, args
    r = f(*values)
    if not r:
        raise ctypes.WinError(ctypes.get_last_error(), name)
    return r


def text(handle):
    b = ctypes.create_unicode_buffer(256)
    call(u, "GetUserObjectInformationW", w.BOOL, [w.HANDLE, ctypes.c_int, w.LPVOID, w.DWORD, w.LPVOID],
         handle, 2, b, ctypes.sizeof(b), None)
    return b.value


station = call(u, "CreateWindowStationW", w.HANDLE, [w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID], None, 0, ALL, None)
call(u, "SetProcessWindowStation", w.BOOL, [w.HANDLE], station)
desktop = call(u, "CreateDesktopW", w.HANDLE, [w.LPCWSTR, w.LPCWSTR, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID],
               "tests", None, None, 0, ALL, None)

std = [k.GetStdHandle(ctypes.c_uint(n & 0xFFFFFFFF)) for n in (-10, -11, -12)]
for h in std:
    k.SetHandleInformation(w.HANDLE(h), 1, 1)  # the program writes where we would
# When this script ends, whatever the reason, nothing stays behind where nobody can see it.
job = call(k, "CreateJobObjectW", w.HANDLE, [w.LPVOID, w.LPCWSTR], None, None)
limits = (ctypes.c_uint64 * 18)()
limits[2] = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
call(k, "SetInformationJobObject", w.BOOL, [w.HANDLE, ctypes.c_int, w.LPVOID, w.DWORD], job, 9, limits, 144)
start = Startup(size=ctypes.sizeof(Startup), desktop=text(station) + "\\" + text(desktop), flags=0x100,
                stdin=std[0], stdout=std[1], stderr=std[2])
exe = shutil.which(sys.argv[1]) or os.path.abspath(sys.argv[1])
made = Process()
call(k, "CreateProcessW", w.BOOL, [w.LPCWSTR, w.LPWSTR, w.LPVOID, w.LPVOID, w.BOOL, w.DWORD, w.LPVOID, w.LPCWSTR,
                                   w.LPVOID, w.LPVOID],
     exe, ctypes.create_unicode_buffer(subprocess.list2cmdline([exe, *sys.argv[2:]])), None, None, True, 4, None, None,  # suspended
     ctypes.byref(start), ctypes.byref(made))
call(k, "AssignProcessToJobObject", w.BOOL, [w.HANDLE, w.HANDLE], job, made.process)
k.ResumeThread(w.HANDLE(made.thread))
k.WaitForSingleObject(w.HANDLE(made.process), 0xFFFFFFFF)
code = w.DWORD()
k.GetExitCodeProcess(w.HANDLE(made.process), ctypes.byref(code))
sys.exit(code.value)
