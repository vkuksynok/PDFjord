"""End-to-end checks on the real program: python gui_test.py <PDFjord.exe> <fixtures> <work dir> <scenario>
Opens windows for a few seconds; the real mouse and keyboard are not used."""
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gui import App  # noqa: E402
from pypdf import PdfReader  # noqa: E402

exe, fixtures, work, scenario = (os.path.abspath(a) if i < 3 else a for i, a in enumerate(sys.argv[1:5]))
os.makedirs(work, exist_ok=True)
settings = os.path.join(work, scenario + ".ini")
with open(settings, "w") as f:
    f.write("[view]\nlanguage=en\n")  # positions below are those of the English interface
os.environ["PDFJORD_SETTINGS"] = settings  # also for programs started below
failed = 0
apps = []


def check(ok, what):
    global failed
    failed += not ok
    print("ok    " if ok else "FAILED", scenario + ":", what, flush=True)


def copy(name, to):
    to = os.path.join(work, to)
    shutil.copy(os.path.join(fixtures, name), to)
    return to


def start(*files):
    a = App(exe, settings, *files)
    apps.append(a)
    time.sleep(0.5)
    return a


def shot(a, name, h=None):
    return a.shot(os.path.join(work, "%s_%s.png" % (scenario, name)), h)


def value(path, field):
    return PdfReader(path).get_fields()[field].get("/V")


# Toolbar buttons at 100 % display scaling. Behind the page box they move with
# the number of digits in the page count.
SAVE, BOOKMARKS = (122, 46), (309, 46)
SHORT = {"zoom_in": (613, 46), "fit_width": (683, 46)}  # "/ 2"
LONG = {"zoom_in": (631, 46), "find": (896, 46)}  # "/ 1000"
TOP = 65  # where the page area begins
TINT = (218, 245, 240)  # of a field


def fit(a):  # known positions: 131 % at the default window size
    size = a.shot().size
    return lambda x, y: (int(x * size[0] / 1100), TOP + int((y - 36) * (size[0] - 12) / 1086))


def fill():
    doc = copy("form.pdf", "fill.pdf")
    a = start(doc)
    at = fit(a)
    a.click(*at(500, 202))
    a.type("Test Користувач")
    a.key("tab")
    a.type("Second field")
    a.click(*at(249, 505))
    a.click(*at(449, 571))
    time.sleep(0.2)
    shot(a, "dropdown")
    a.click(*at(300, 600))
    shot(a, "typed")
    check(a.title(a.main).startswith("*") or "*" in a.title(a.main), "title shows unsaved changes")
    a.click(*SAVE)
    a.wait(lambda: "*" not in a.title(a.main), "saved")
    check(value(doc, "name") == "Test Користувач", "typed name was saved")
    check(value(doc, "notes") == "Second field", "Tab moved to the next field")
    check(value(doc, "agree") == "/Yes", "checkbox was saved")
    check(value(doc, "color") in ("Red", "Green", "Blue"), "drop-down choice was saved: %r" % value(doc, "color"))
    a.close()
    check(a.exited(), "closes without asking when nothing is unsaved")


def unsaved():
    doc = copy("form.pdf", "unsaved.pdf")
    before = open(doc, "rb").read()
    a = start(doc)
    at = fit(a)
    a.click(*at(500, 202))
    a.type("abc")
    a.close()
    d = a.dialog()
    shot(a, "question", d)
    a.key("esc", d)
    check(not a.exited(0.5), "Cancel keeps the window open")
    check(open(doc, "rb").read() == before, "file untouched before saving")
    a.type("def")
    a.close()
    d = a.dialog()
    a.key("enter", d)  # Save is the default button
    check(a.exited(), "Save closes the window")
    check(value(doc, "name") == "abcdef", "text typed before and after Cancel is saved: %r" % value(doc, "name"))


def windows():
    one, two = copy("form.pdf", "one.pdf"), copy("pages.pdf", "two.pdf")
    a = start(one, two)
    from gui import u
    import ctypes
    import ctypes.wintypes as w
    from gui import PROC

    def pdfjord():
        found = {}

        def each(h, _):
            t = App.title(h)
            if u.IsWindowVisible(h) and t in ("one.pdf \u2013 PDFjord", "two.pdf \u2013 PDFjord"):
                pid = w.DWORD()
                u.GetWindowThreadProcessId(h, ctypes.byref(pid))
                found.setdefault(t[:3], []).append((h, pid.value))
            return True

        u.EnumWindows(PROC(each), 0)
        return found

    found = a.wait(lambda: (f := pdfjord()) and len(f) == 2 and f, "two windows")
    check(found["one"][0][1] != found["two"][0][1], "each document has its own window and process")
    again = __import__("subprocess").Popen([exe, two])
    check(again.wait(4) == 0 and len(pdfjord()["two"]) == 1, "opening a document twice reuses its window")
    again = __import__("subprocess").Popen([exe, one, two])
    check(again.wait(4) == 0 and [len(x) for x in pdfjord().values()] == [1, 1], "also when several are opened at once")
    a.close()
    check(a.exited(), "first window closes")
    check("two" in pdfjord(), "the other document stays open")
    for h, _ in pdfjord()["two"]:
        u.PostMessageW(h, 0x10, 0, 0)
    a.wait(lambda: not pdfjord(), "second window closes")


def page_edges(img):
    """Left and right edge of the white page, in the middle of the window."""
    row = [img.getpixel((x, img.height - 100)) for x in range(img.width - 16)]
    white = [x for x, c in enumerate(row) if c == (255, 255, 255)]
    return (white[0], white[-1]) if white else (0, 0)


def centred(img):
    left, right = page_edges(img)
    return abs(left - (img.width - 12 - right)) < 12 and left > 0


def reading():  # page 4 of this document is wider than the others
    a = start(copy("pages.pdf", "reading.pdf"))
    first = shot(a, "first")
    check(centred(first), "page is centred although a later page is wider: %s" % (page_edges(first),))
    a.wheel(500, 500, -5)
    check(shot(a, "scrolled").tobytes() != first.tobytes(), "mouse wheel scrolls")
    a.key("end")
    time.sleep(0.5)
    shot(a, "end")
    a.key("home")
    a.click(*LONG["find"])
    a.type("page number 500")
    time.sleep(2.2)
    found = shot(a, "find")
    orange = sum(1 for c in found.get_flattened_data() if c[0] > 240 and 140 < c[1] < 190 and c[2] < 90)
    check(orange > 200, "search jumps to the match and marks it")
    a.key("esc")
    a.click(*BOOKMARKS)
    time.sleep(0.4)
    shot(a, "bookmarks")
    a.click(*BOOKMARKS)
    check(centred(shot(a, "after_bookmarks")), "page is centred again after closing the bookmarks")
    a.drag((150, 300), (450, 360))
    shot(a, "selection")
    for _ in range(9):
        a.click(*LONG["zoom_in"])
    time.sleep(0.8)
    shot(a, "zoomed")
    a.close()
    check(a.exited(), "closes")
    check(centred(shot(start(copy("pages.pdf", "reading2.pdf")), "next")), "the next document opens at fit width again")
    apps[-1].close()
    check(apps[-1].exited(), "closes again")


def zoom():  # far zoom draws only the visible part of the page
    a = start(copy("form.pdf", "zoom.pdf"))
    for _ in range(9):  # 800 %
        a.click(*SHORT["zoom_in"])
    a.wheel(500, 500, -7)
    time.sleep(0.3)
    img = shot(a, "field")
    tint = sum(1 for c in img.get_flattened_data() if c == TINT)
    check(tint > 100000, "a field fills the window at high zoom")
    tinted = [y for y in range(TOP + 30, img.height - 60) if img.getpixel((500, y)) == TINT]
    name = [y for i, y in enumerate(tinted) if y - tinted[0] == i]  # the first of the two boxes
    a.click(500, name[len(name) // 2])
    after = shot(a, "clicked")
    moved = sum(1 for y in range(TOP + 30, img.height - 60, 7) if after.getpixel((900, y)) != img.getpixel((900, y)))
    check(moved == 0, "clicking a field does not move the page")
    a.type("Zoomed")
    time.sleep(0.3)
    a.key("home")
    a.type("X")
    time.sleep(0.3)
    img = shot(a, "typed")
    a.click(*SAVE)
    a.wait(lambda: "*" not in a.title(a.main), "saved")
    check(value(os.path.join(work, "zoom.pdf"), "name") == "XZoomed", "typing at high zoom works")
    a.click(*SHORT["fit_width"])
    a.wheel(500, 500, 9)
    time.sleep(0.3)
    img = shot(a, "back")
    dark = sum(1 for x in range(236, 340) for y in range(TOP + 150, TOP + 183) if sum(img.getpixel((x, y))) < 200)
    check(dark > 80, "text is there after going back to fit width")
    a.close()
    check(a.exited(), "closes")


try:
    globals()[scenario]()
finally:
    for a in apps:
        if a.p.poll() is None:
            print("       still running, stopped:", scenario)
            a.p.kill()
sys.exit(bool(failed))
