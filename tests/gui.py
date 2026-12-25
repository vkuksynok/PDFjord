"""Drives real PDFjord windows with window messages (the mouse is not touched).
Used by gui_test.py."""
import ctypes
import ctypes.wintypes as w
import os
import subprocess
import time

from PIL import Image

u = ctypes.WinDLL("user32", use_last_error=True)
g = ctypes.WinDLL("gdi32")
u.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
for f, res, args in [
    (u.GetWindowDC, w.HDC, [w.HWND]), (u.ReleaseDC, ctypes.c_int, [w.HWND, w.HDC]),
    (u.PrintWindow, w.BOOL, [w.HWND, w.HDC, w.UINT]),
    (u.PostMessageW, w.BOOL, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
    (u.GetPropW, w.HANDLE, [w.HWND, w.LPCWSTR]),
    (g.CreateCompatibleDC, w.HDC, [w.HDC]), (g.CreateCompatibleBitmap, w.HBITMAP, [w.HDC, ctypes.c_int, ctypes.c_int]),
    (g.SelectObject, w.HGDIOBJ, [w.HDC, w.HGDIOBJ]), (g.DeleteObject, w.BOOL, [w.HGDIOBJ]), (g.DeleteDC, w.BOOL, [w.HDC]),
    (g.GetDIBits, ctypes.c_int, [w.HDC, w.HBITMAP, w.UINT, w.UINT, ctypes.c_void_p, ctypes.c_void_p, w.UINT]),
]:
    f.restype, f.argtypes = res, args
PROC = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)

VK = {"tab": 9, "enter": 13, "esc": 27, "pgdn": 34, "pgup": 33, "end": 35, "home": 36, "down": 40, "f3": 114, "f4": 115}


class App:
    def __init__(self, exe, settings, *files):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("PDFJORD", "QT_"))}
        env["PDFJORD_SETTINGS"] = settings
        self.p = subprocess.Popen([exe, *files], env=env)
        try:
            self.main = self.wait(lambda: next(iter(self.windows()), None), "main window")
        except TimeoutError:
            self.p.kill()  # nobody else knows about it
            raise

    def windows(self):
        found = []

        def each(h, _):
            pid = w.DWORD()
            u.GetWindowThreadProcessId(h, ctypes.byref(pid))
            if pid.value == self.p.pid and u.IsWindowVisible(h):
                found.append(h)
            return True

        u.EnumWindows(PROC(each), 0)
        return found

    def wait(self, what, name, seconds=6):
        end = time.time() + seconds
        while time.time() < end:
            if r := what():
                return r
            time.sleep(0.02)
        raise TimeoutError(name)

    @staticmethod
    def title(h):
        b = ctypes.create_unicode_buffer(512)
        u.GetWindowTextW(h, b, 512)
        return b.value

    def dialog(self, seconds=3):
        return self.wait(lambda: next((h for h in self.windows() if h != self.main), None), "dialog", seconds)

    def click(self, x, y, h=None, double=False):
        h = h or self.main
        at = (y << 16) | x
        u.PostMessageW(h, 0x200, 0, at)
        u.PostMessageW(h, 0x201, 1, at)
        u.PostMessageW(h, 0x202, 0, at)
        if double:
            u.PostMessageW(h, 0x203, 1, at)
            u.PostMessageW(h, 0x202, 0, at)
        time.sleep(0.12)

    def drag(self, a, b):
        u.PostMessageW(self.main, 0x200, 0, (a[1] << 16) | a[0])
        u.PostMessageW(self.main, 0x201, 1, (a[1] << 16) | a[0])
        for i in range(1, 6):
            x, y = a[0] + (b[0] - a[0]) * i // 5, a[1] + (b[1] - a[1]) * i // 5
            u.PostMessageW(self.main, 0x200, 1, (y << 16) | x)
            time.sleep(0.02)
        u.PostMessageW(self.main, 0x202, 0, (b[1] << 16) | b[0])
        time.sleep(0.1)

    def wheel(self, x, y, notches):
        p = w.POINT(x, y)
        u.ClientToScreen(self.main, ctypes.byref(p))
        for _ in range(abs(notches)):
            delta = 120 if notches > 0 else -120
            u.PostMessageW(self.main, 0x20A, (delta & 0xFFFF) << 16, ((p.y & 0xFFFF) << 16) | (p.x & 0xFFFF))
            time.sleep(0.01)
        time.sleep(0.25)

    def type(self, text, h=None):
        for c in text:
            u.PostMessageW(h or self.main, 0x102, ord(c), 1)
        time.sleep(0.15)

    def key(self, name, h=None):
        u.PostMessageW(h or self.main, 0x100, VK[name], 1)
        u.PostMessageW(h or self.main, 0x101, VK[name], 0xC0000001)
        time.sleep(0.15)

    def close(self):
        u.PostMessageW(self.main, 0x10, 0, 0)

    def exited(self, seconds=4):
        try:
            return self.p.wait(seconds) is not None
        except subprocess.TimeoutExpired:
            return False

    def shot(self, path=None, h=None):
        h = h or self.main
        r = w.RECT()
        u.GetClientRect(h, ctypes.byref(r))
        width, height = r.right, r.bottom
        dc = u.GetWindowDC(h)
        mem = g.CreateCompatibleDC(dc)
        bmp = g.CreateCompatibleBitmap(dc, width, height)
        g.SelectObject(mem, bmp)
        u.PrintWindow(h, mem, 3)  # client area, as composed on screen
        head = (ctypes.c_uint32 * 10)(40, width, (-height) & 0xFFFFFFFF, 1 | 32 << 16, 0, 0, 0, 0, 0, 0)
        data = ctypes.create_string_buffer(width * height * 4)
        g.GetDIBits(mem, bmp, 0, height, data, head, 0)
        g.DeleteObject(bmp)
        g.DeleteDC(mem)
        u.ReleaseDC(h, dc)
        img = Image.frombuffer("RGB", (width, height), data, "raw", "BGRX", 0, 1).copy()
        if path:
            img.save(path)
        return img
