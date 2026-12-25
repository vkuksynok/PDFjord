// engine_test <fixtures> <scratch> <test>...   runs the named tests
// engine_test --corpus <list file>             opens every file listed, prints timings
// engine_test --stress <list file>            opens, draws, clicks, types, turns, searches, saves
//                                              next to the file; for damaged files
// engine_test --fill <list file>               types into the first text field of every
//                                              file listed and saves it in place: use copies
#include "FileSource.h"
#include "PdfEngine.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <windows.h>

#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            ++g_failures;                                                                          \
            std::printf("    FAILED line %d: %s\n", __LINE__, #cond);                              \
        }                                                                                          \
    } while (0)

struct Client : EngineListener {
    PdfEngine engine;
    std::mutex m;
    std::condition_variable cv;
    bool woken = false;

    std::optional<DocInfo> info;
    std::optional<OpenError> openError;
    std::map<int, QImage> images;
    std::map<int, QSize> sizes;
    std::map<int, std::vector<FieldInfo>> fields;
    std::map<int, std::vector<LinkInfo>> links;
    std::map<int, PageText> text;
    std::vector<QSizeF> pageSizes;
    std::map<int, int> hits;
    bool searchDone = false;
    std::optional<std::vector<OutlineItem>> outlineItems;
    FocusInfo focus;
    bool dirty = false;
    std::optional<bool> savedOk;
    QString saveError;
    QString copied;
    int patches = 0, partials = 0, printed = -1;
    QString printError;
    std::set<int> patchedSizes;
    std::optional<std::pair<int, double>> arrived;

    Client()
    {
        engine.setWake([this] {
            std::lock_guard lock(m);
            woken = true;
            cv.notify_one();
        });
    }
    ~Client() override { engine.setWake(nullptr); }

    template <class F>
    bool wait(F&& done, int ms = 10000)
    {
        QElapsedTimer t;
        t.start();
        for (;;) {
            engine.drain(this);
            if (done())
                return true;
            const qint64 left = ms - t.elapsed();
            if (left <= 0)
                return false;
            std::unique_lock lock(m);
            cv.wait_for(lock, std::chrono::milliseconds(left), [this] { return woken; });
            woken = false;
        }
    }
    void settle(int ms = 150)
    {
        wait([] { return false; }, ms);
    }

    bool open(const QString& path, const QString& password = {}, QSize viewport = {1200, 900})
    {
        info.reset();
        openError.reset();
        ViewHint hint;
        hint.viewport = viewport;
        engine.open(path, password, hint);
        return wait([this] { return info || openError; }) && info;
    }
    RenderSpec spec(int page, double scale = 1.5)
    {
        const QSize full = ViewMath::pagePixels(info->firstPage, scale);
        return {page, full, QRect(QPoint(), full)};
    }
    bool render(int page, double scale = 1.5)
    {
        const RenderSpec s = spec(page, scale);
        images.erase(page);
        engine.setDemand({});
        engine.setDemand({s});
        return wait([&] { return images.contains(page) && sizes[page] == s.full; });
    }
    void click(int page, QPointF at)
    {
        engine.formMouse(MouseEvent::Down, page, at, 0);
        engine.formMouse(MouseEvent::Up, page, at, 0);
    }
    bool clickField(int page, size_t index)
    {
        click(page, fields[page].at(index).rect.center());
        return wait([&] { return focus.page == page; }, 2000);
    }
    // Where a link leads, as a height on the page.
    double jump(const LinkInfo& l)
    {
        arrived.reset();
        engine.jump(l.to);
        CHECK(wait([&] { return arrived.has_value(); }));
        CHECK(arrived && arrived->first == l.to.page);
        return arrived ? arrived->second : -1;
    }
    bool save(const QString& path)
    {
        savedOk.reset();
        engine.save(path);
        return wait([this] { return savedOk.has_value(); }, 20000) && *savedOk;
    }

    void onOpened(const DocInfo& i) override { info = i; }
    void onOpenFailed(OpenError e, const QString&) override { openError = e; }
    void onPageSizes(int, const std::vector<QSizeF>& s) override { pageSizes.insert(pageSizes.end(), s.begin(), s.end()); }
    void onRendered(const RenderSpec& s, const QImage& i, bool partial) override
    {
        if (partial) {
            ++partials;
            return;
        }
        images[s.page] = i.copy();
        sizes[s.page] = s.full;
    }
    void onGoTo(int page, double y) override { arrived = {page, y}; }
    void onPatched(const RenderSpec& area, const QImage& patch) override
    {
        const int page = area.page;
        const QSize full = area.full;
        const QPoint at = area.clip.topLeft();
        ++patches;
        patchedSizes.insert(full.width());
        if (!images.contains(page) || sizes[page] != full)
            return;
        QImage& target = images[page];
        for (int y = 0; y < patch.height(); ++y)
            std::memcpy(target.scanLine(at.y() + y) + at.x() * 4, patch.constScanLine(y), size_t(patch.width()) * 4);
    }
    void onPageMeta(int p, const std::vector<FieldInfo>& f, const std::vector<LinkInfo>& l) override
    {
        fields[p] = f;
        links[p] = l;
    }
    void onPageText(int p, const PageText& t) override { text[p] = t; }
    void onSearchHits(int, int page, const std::vector<SearchHit>& h) override { hits[page] = int(h.size()); }
    void onSearchDone(int) override { searchDone = true; }
    void onOutline(const std::vector<OutlineItem>& o) override { outlineItems = o; }
    void onFocusChanged(const FocusInfo& f) override { focus = f; }
    void onDirtyChanged(bool d) override { dirty = d; }
    void onCopyText(const QString& t) override { copied = t; }
    void onSaved(bool ok, const QString&, const QString& e, qint64) override
    {
        savedOk = ok;
        saveError = e;
    }
    void onPrintProgress(int done, int total, const QString& e) override
    {
        printError = e;
        if (!e.isEmpty())
            printed = -2;
        else if (total == 0)
            printed = -3;
        else if (done == total)
            printed = total;
    }
};

// Largest per-channel difference between two bitmaps, ignoring the unused byte.
int difference(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return 999;
    int worst = 0;
    for (int y = 0; y < a.height(); ++y) {
        const auto* p = a.constScanLine(y);
        const auto* q = b.constScanLine(y);
        for (int x = 0; x < a.width() * 4; ++x) {
            if (x % 4 != 3)
                worst = std::max(worst, std::abs(int(p[x]) - int(q[x])));
        }
    }
    return worst;
}

QString g_fixtures, g_scratch;

QString fixture(const char* name) { return g_fixtures + '/' + name; }
QString scratchCopy(const char* name, const QString& as)
{
    const QString to = g_scratch + '/' + as;
    QFile::remove(to);
    QFile::copy(fixture(name), to);
    return to;
}

void fillForm(const QString& out, QImage* expected)
{
    Client c;
    CHECK(c.open(fixture("form.pdf")));
    CHECK(c.info->hasForm && c.info->pageCount == 2);
    CHECK(c.render(0));
    CHECK(c.fields[0].size() == 5);
    CHECK(c.links[0].size() == 1 && c.links[0][0].to.page == 1 && c.links[0][0].to.y == 400);
    const QImage empty = c.images[0];

    CHECK(c.clickField(0, 0));
    CHECK(c.focus.type == 6 && !c.focus.readOnly);
    c.engine.formText(QStringLiteral("Anna Smith-Jones"));
    CHECK(c.wait([&] { return c.dirty && c.patches > 0; }));
    c.settle();
    CHECK(difference(empty, c.images[0]) > 50);

    // Correct a typo with Backspace, then copy what is in the field.
    c.engine.formText(QStringLiteral("x\b"));
    c.engine.formEdit(EditOp::SelectAll);
    c.engine.formEdit(EditOp::Copy);
    CHECK(c.wait([&] { return !c.copied.isEmpty(); }));
    CHECK(c.copied == u"Anna Smith-Jones");

    // Tab: name -> notes (multi-line, Cyrillic) -> agree -> color -> next page.
    c.engine.formTab(false, 0);
    CHECK(c.wait([&] { return c.focus.multiline; }));
    c.engine.formText(QStringLiteral("Line one\rПривіт, Україно"));
    c.engine.formTab(false, 0);
    CHECK(c.wait([&] { return c.focus.type == 2; }));
    c.engine.formText(QStringLiteral(" "));
    c.engine.formTab(false, 0);
    CHECK(c.wait([&] { return c.focus.type == 4; }));
    c.engine.formKey(0x28, 0);
    c.engine.formKey(0x28, 0);
    c.engine.formTab(false, 0);
    CHECK(c.wait([&] { return c.focus.page == 1; })); // skipped the locked field
    c.engine.formPaste(QStringLiteral("Kyiv"));
    c.engine.formTab(true, 0);
    CHECK(c.wait([&] { return c.focus.page == 0 && c.focus.type == 4; }));
    c.engine.formLeave();
    CHECK(c.wait([&] { return !c.focus.active(); }));
    c.settle();

    // What was patched on screen must equal the page drawn from scratch.
    const QImage patched = c.images[0];
    CHECK(c.render(0));
    CHECK(difference(patched, c.images[0]) <= 2);

    QFile::remove(out);
    CHECK(c.save(out));
    CHECK(!c.dirty);
    *expected = c.images[0];
}

void testFill()
{
    const QString out = g_scratch + "/filled.pdf";
    QImage expected;
    fillForm(out, &expected);
    Client again; // after the first engine is gone: PDFium allows one at a time
    CHECK(again.open(out));
    CHECK(again.render(0));
    CHECK(difference(expected, again.images[0]) <= 2);
    again.images[0].save(g_scratch + "/filled.png");
}

void testLockedField()
{
    Client c;
    CHECK(c.open(fixture("form.pdf")) && c.render(0));
    CHECK(c.fields[0].size() == 5 && c.fields[0][4].readOnly);
    c.click(0, c.fields[0][4].rect.center());
    c.engine.formText(QStringLiteral("hack"));
    c.settle();
    CHECK(!c.dirty);
}

void testUndoAndCut()
{
    Client c;
    CHECK(c.open(fixture("form.pdf")) && c.render(0) && c.clickField(0, 0));
    c.engine.formPaste(QStringLiteral("first"));
    c.engine.formEdit(EditOp::SelectAll);
    c.engine.formEdit(EditOp::Cut);
    CHECK(c.wait([&] { return c.copied == u"first"; }));
    c.copied.clear();
    c.engine.formEdit(EditOp::Undo);
    c.engine.formEdit(EditOp::SelectAll);
    c.engine.formEdit(EditOp::Copy);
    CHECK(c.wait([&] { return c.copied == u"first"; }, 2000));
}

// Save over the open file, keep typing, save again.
void saveInPlace(const char* name, const QString& as, const QString& password = {})
{
    const QString path = scratchCopy(name, as);
    {
        Client c;
        CHECK(c.open(path, password) && c.render(0) && c.clickField(0, 0));
        c.engine.formText(QStringLiteral("One"));
        CHECK(c.save(path));
        CHECK(c.focus.active()); // the cursor stays in the field
        c.engine.formKey(0x23, 0);
        c.engine.formText(QStringLiteral(" Two"));
        CHECK(c.wait([&] { return c.dirty; }));
        CHECK(c.save(path));
        CHECK(c.saveError.isEmpty());
    }
    Client again;
    CHECK(again.open(path, password) && again.render(0) && again.clickField(0, 0));
    again.engine.formEdit(EditOp::SelectAll);
    again.engine.formEdit(EditOp::Copy);
    CHECK(again.wait([&] { return again.copied == u"One Two"; }, 2000));
    if (again.copied != u"One Two")
        std::printf("    field holds '%s'\n", qPrintable(again.copied));
}
void testSaveInPlace() { saveInPlace("form.pdf", "inplace.pdf"); }
void testSaveBig() { saveInPlace("form_big.pdf", "inplace_big.pdf"); }
void testSaveLocked() { saveInPlace("locked.pdf", "inplace_locked.pdf", "secret"); }
void testSaveXrefStream() { saveInPlace("form_xref.pdf", "inplace_xref.pdf"); }
void testSaveXfa() { saveInPlace("form_xfa.pdf", "inplace_xfa.pdf"); }
void testSaveXfaPacked() { saveInPlace("form_xfa_xref.pdf", "inplace_xfa_xref.pdf"); }
void testSaveAes()
{
    saveInPlace("locked_aes128.pdf", "inplace_aes128.pdf", "secret");
    saveInPlace("locked_aes256.pdf", "inplace_aes256.pdf", "secret");
}
void testSaveShifted()
{
    saveInPlace("shifted.pdf", "inplace_shifted.pdf");
    saveInPlace("shifted_xref.pdf", "inplace_shifted_xref.pdf");
}

void testSaveFailure()
{
    const QString path = scratchCopy("form.pdf", "held.pdf");
    Client c;
    CHECK(c.open(path) && c.render(0) && c.clickField(0, 0));
    c.engine.formText(QStringLiteral("keep me"));
    // Another program holds the file exclusively: saving must fail cleanly.
    HANDLE h = CreateFileW(path.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(!c.save(path));
    CHECK(!c.saveError.isEmpty());
    CHECK(c.dirty);
    CHECK(!c.save(g_scratch + "/no/such/folder/x.pdf"));
    CloseHandle(h);
    CHECK(c.save(path));
    CHECK(QFileInfo(g_scratch).dir().exists());
    CHECK(QDir(g_scratch).entryList({"~pdfjord*"}).isEmpty()); // no leftovers
}

void testFileNotLocked()
{
    const QString path = scratchCopy("form.pdf", "unlocked.pdf");
    Client c;
    CHECK(c.open(path) && c.render(0));
    CHECK(QFile::rename(path, path + ".moved"));
    CHECK(QFile::remove(path + ".moved"));
    CHECK(c.render(1));
}

// Radio buttons, lists, length limits, and a field that is on two pages.
void testKinds()
{
    const QString out = g_scratch + "/kinds_filled.pdf";
    QFile::remove(out);
    {
        Client c;
        CHECK(c.open(fixture("kinds.pdf")) && c.render(0));
        const auto& f = c.fields[0];
        CHECK(f.size() == 7);
        const QImage untouched = c.images[0];
        CHECK(c.clickField(0, 0)); // twice
        c.engine.formText(QStringLiteral("Both pages"));
        CHECK(c.clickField(0, 1)); // prefilled: replaced, nothing of the old text stays
        c.engine.formEdit(EditOp::SelectAll);
        c.engine.formText(QStringLiteral("\b"));
        c.engine.formLeave();
        c.settle();
        {
            const QRectF r = f[1].rect;
            const QSize size = c.images[0].size();
            const QRect inner = QRectF(r.x() * size.width(), r.y() * size.height(), r.width() * size.width(),
                                       r.height() * size.height()).toRect().adjusted(4, 4, -4, -4);
            int dark = 0, was = 0;
            for (int y = inner.top(); y < inner.bottom(); ++y) {
                for (int x = inner.left(); x < inner.right(); ++x) {
                    dark += c.images[0].pixelColor(x, y).lightness() < 128;
                    was += untouched.pixelColor(x, y).lightness() < 128;
                }
            }
            CHECK(was > 20);
            CHECK(dark == 0);
        }
        CHECK(c.clickField(0, 2)); // short
        c.engine.formText(QStringLiteral("12345"));
        c.engine.formLeave();
        const QRectF list = f[3].rect;
        c.click(0, {list.center().x(), list.top() + list.height() * 0.35}); // second line
        c.engine.formLeave();
        c.click(0, f[6].rect.center()); // the second radio button
        c.engine.formLeave();
        c.settle();
        CHECK(c.dirty);
        CHECK(c.save(out));
        CHECK(c.render(1)); // never shown before saving
        c.images[1].save(g_scratch + "/kinds_page2.png");
    }
    Client again;
    CHECK(again.open(out) && again.render(0) && again.render(1));
    again.images[0].save(g_scratch + "/kinds_page1.png");
    again.images[1].save(g_scratch + "/kinds_page2_again.png");
    CHECK(again.clickField(1, 0));
    again.engine.formEdit(EditOp::SelectAll);
    again.engine.formEdit(EditOp::Copy);
    CHECK(again.wait([&] { return again.copied == u"Both pages"; }, 2000));
}

// With nothing to do the engine must sleep, also when no document is open.
void testIdle()
{
    const auto cpuTime = [] {
        FILETIME a, b, kernel, user;
        GetProcessTimes(GetCurrentProcess(), &a, &b, &kernel, &user);
        return (qint64(kernel.dwLowDateTime) + user.dwLowDateTime) / 10000;
    };
    Client c;
    CHECK(!c.open(fixture("broken.pdf")));
    c.engine.setDemand({{0, {600, 800}, {0, 0, 600, 800}}});
    c.engine.requestText(0);
    c.settle(50);
    qint64 before = cpuTime();
    c.settle(400);
    CHECK(cpuTime() - before < 100);

    CHECK(c.open(fixture("form.pdf")) && c.render(0) && c.clickField(0, 0));
    c.settle(100);
    before = cpuTime();
    c.settle(600); // the cursor blinks
    CHECK(cpuTime() - before < 100);
}

// The same picture asked for again the moment it arrives, many times over.
void testAskAgain()
{
    Client c;
    CHECK(c.open(fixture("square.pdf"), {}, {}));
    int lost = 0;
    for (int i = 0; i < 3000 && !lost; ++i)
        lost += !c.render(0, 0.02);
    CHECK(lost == 0);
}

// The file shrinks while it is being read: an error, not an endless retry.
void testFileCutShort()
{
    const QString path = scratchCopy("form_big.pdf", "cut_short.pdf");
    FileSource s;
    CHECK(s.open(path, nullptr));
    CHECK(QFile::resize(path, 12 * 1024 * 1024));
    int steps = 0;
    while (!s.loadMore(4 * 1024 * 1024) && !s.failed() && steps < 50)
        ++steps;
    CHECK(s.failed());
    char byte;
    CHECK(s.read(1000, &byte, 1));
    CHECK(!s.read(19 * 1024 * 1024, &byte, 1));
}

// Jumps into a page whose corner is not at (0,0), and into a turned page.
void testJumps()
{
    Client c;
    CHECK(c.open(fixture("links.pdf")) && c.render(0));
    CHECK(c.links[0].size() == 5);
    const auto target = [&](size_t i) { return c.jump(c.links[0].at(i)); };
    // Both pages have a black box from (150,380) to (190,400) in PDF points.
    CHECK(std::abs(target(1) - (692 - 400) / 592.) < 0.01);
    CHECK(std::abs(target(2) - 150 / 612.) < 0.01); // turned right: x runs downwards
    CHECK(target(4) == 0);
    c.engine.setRotation(1); // now the turned page is upside down
    c.settle();
    CHECK(std::abs(target(2) - (792 - 400) / 792.) < 0.03 || std::abs(target(2) - (1 - 400 / 792.)) < 0.03);
}

// Typing while the page is being drawn at another size must reach the picture
// that is on the screen.
void testTwoSizes()
{
    Client c;
    CHECK(c.open(fixture("heavy.pdf"), {}, {}) && c.render(0, 1.5) && c.clickField(0, 0));
    const int small = c.spec(0, 1.5).full.width();
    const QSize big = ViewMath::pagePixels(c.info->firstPage, 6);
    c.engine.setDemand({{0, big, QRect(700, 200, 1200, 1000)}});
    c.settle(80);
    c.patchedSizes.clear();
    c.engine.formText(QStringLiteral("a"));
    CHECK(c.wait([&] { return c.patchedSizes.contains(small); }, 5000));
}

// More characters than Windows allows without special care.
void testLongPath()
{
    QString dir = g_scratch;
    while (dir.size() < 300)
        dir += QStringLiteral("/a folder with quite a long name");
    CHECK(QDir().mkpath(dir));
    const QString path = dir + "/" + QString(200, 'x') + ".pdf"; // no room for a longer name either
    QFile::remove(path);
    CHECK(QFile::copy(fixture("form.pdf"), path));
    {
        Client c;
        CHECK(c.open(path) && c.render(0) && c.clickField(0, 0));
        c.engine.formText(QStringLiteral("deep"));
        CHECK(c.save(path));
    }
    CHECK(QDir(dir).entryList(QDir::Files).size() == 1);
    QDir(g_scratch + "/a folder with quite a long name").removeRecursively(); // Explorer could not
}

void testPassword()
{
    Client c;
    CHECK(!c.open(fixture("locked.pdf")) && c.openError == OpenError::Password);
    CHECK(!c.open(fixture("locked.pdf"), "wrong") && c.openError == OpenError::Password);
    CHECK(c.open(fixture("locked.pdf"), "secret") && c.render(0));
}

void testBadFiles()
{
    Client c;
    CHECK(!c.open(fixture("broken.pdf")) && c.openError == OpenError::Format);
    CHECK(!c.open(fixture("missing.pdf")) && c.openError == OpenError::File);
    CHECK(c.open(fixture("form.pdf")) && c.render(0)); // still usable afterwards
}

void testManyPages()
{
    Client c;
    QElapsedTimer t;
    t.start();
    CHECK(c.open(fixture("pages.pdf")));
    CHECK(c.wait([&] { return c.images.contains(0); }));
    const qint64 first = t.elapsed();
    CHECK(c.wait([&] { return c.pageSizes.size() == 1000; }));
    CHECK(c.pageSizes[3] == QSizeF(842, 595));
    CHECK(c.render(999));
    c.engine.requestText(999);
    CHECK(c.wait([&] { return c.text.contains(999); }));
    QString text;
    for (const TextChar& ch : c.text[999])
        text += QChar(char16_t(ch.ch));
    CHECK(text.startsWith(u"Page number 1000"));
    c.engine.requestOutline();
    CHECK(c.wait([&] { return c.outlineItems.has_value(); }));
    CHECK(c.outlineItems->size() == 1 && c.outlineItems->front().to.page == 500);
    t.restart();
    c.engine.search(1, "page number 77", false, 5);
    CHECK(c.wait([&] { return c.searchDone; }, 30000));
    CHECK(c.hits.size() == 11 && c.hits.contains(76) && c.hits.contains(769)); // 77, 770..779
    std::printf("    1000 pages: first page %lld ms, full search %lld ms\n", first, t.elapsed());
}

// "Match Case" switched off has to work for every alphabet.
void testSearch()
{
    Client c;
    CHECK(c.open(fixture("letters.pdf")));
    int id = 0;
    const auto count = [&](const QString& what, bool matchCase) {
        c.hits.clear();
        c.searchDone = false;
        c.engine.search(++id, what, matchCase, 0);
        CHECK(c.wait([&] { return c.searchDone; }));
        return c.hits.contains(0) ? c.hits[0] : 0;
    };
    const auto is = [&](const char* what, int anyCase, int sameCase) {
        const int any = count(QString::fromUtf8(what), false), same = count(QString::fromUtf8(what), true);
        if (any != anyCase || same != sameCase)
            std::printf("    '%s': %d and %d, not %d and %d\n", what, any, same, anyCase, sameCase);
        CHECK(any == anyCase && same == sameCase);
    };
    is("стежка", 3, 1);
    is("СТЕЖКА", 3, 1);
    is("été", 3, 1);
    is("Über", 2, 1);
    is("needle", 2, 1);
    is("first second", 1, 1); // over the end of a line
    is("example", 1, 1);      // divided there
    is("nowhere", 0, 0);
}

void testRotation()
{
    Client c;
    CHECK(c.open(fixture("form.pdf")) && c.render(0));
    const QRectF before = c.fields[0][0].rect;
    c.fields.clear();
    c.engine.setRotation(1);
    CHECK(c.wait([&] { return c.fields.contains(0); }));
    const QRectF after = c.fields[0][0].rect; // clockwise: x' = 1 - y, y' = x
    CHECK(std::abs(after.left() - (1 - before.bottom())) < 0.001 && std::abs(after.top() - before.left()) < 0.001);
    const QSize full(1188, 918);
    c.images.clear();
    c.engine.setDemand({{0, full, QRect(QPoint(), full), 1}});
    CHECK(c.wait([&] { return c.images.contains(0); }));
    CHECK(c.clickField(0, 0));
    CHECK(c.focus.type == 6);
}

void testRegionMatchesPage()
{
    Client c;
    CHECK(c.open(fixture("form.pdf")) && c.render(0, 2));
    const QImage whole = c.images[0];
    const QRect clip(300, 200, 500, 400);
    c.images.clear();
    c.engine.setDemand({{0, whole.size(), clip}});
    CHECK(c.wait([&] { return c.images.contains(0); }));
    CHECK(difference(whole.copy(clip), c.images[0]) <= 2);
}

// A slow page must not hold up cancelling, or typing on an already drawn one.
void testHeavyPage()
{
    Client c;
    QElapsedTimer t;
    CHECK(c.open(fixture("heavy.pdf"), {}, {}));
    t.start();
    CHECK(c.render(0, 2.5));
    const qint64 full = t.elapsed();
    CHECK(c.partials > 0);

    CHECK(c.clickField(0, 0));
    qint64 worst = 0;
    for (int i = 0; i < 20; ++i) {
        const int before = c.patches;
        t.restart();
        c.engine.formText(QStringLiteral("a"));
        CHECK(c.wait([&] { return c.patches > before; }));
        worst = std::max(worst, t.elapsed());
    }
    CHECK(worst < 30);

    c.images.clear();
    c.engine.setDemand({c.spec(0, 2.6)});
    c.settle(60);
    t.restart();
    c.engine.setDemand({});
    c.engine.requestOutline();
    CHECK(c.wait([&] { return c.outlineItems.has_value(); }));
    c.settle(30);
    CHECK(c.images.empty());
    std::printf("    slow page: full draw %lld ms, slowest keystroke %lld ms\n", full, worst);
}

void testPrint()
{
    const QString out = g_scratch + "/printed.pdf";
    QFile::remove(out);
    HDC dc = CreateDCW(L"WINSPOOL", L"Microsoft Print to PDF", nullptr, nullptr);
    if (!dc) {
        std::printf("    skipped: no 'Microsoft Print to PDF' printer\n");
        return;
    }
    QImage screen;
    {
        Client c;
        CHECK(c.open(fixture("form.pdf")) && c.render(0) && c.clickField(0, 0));
        c.engine.formText(QStringLiteral("Printed name"));
        c.engine.formLeave();
        c.engine.print(dc, "test", {0, 1}, QDir::toNativeSeparators(QFileInfo(out).absoluteFilePath()));
        CHECK(c.wait([&] { return c.printed != -1; }, 20000));
        CHECK(c.printed == 2);
    }
    // The driver writes the file after the job is handed over.
    QElapsedTimer t;
    t.start();
    qint64 size = -1;
    while (t.elapsed() < 15000 && (size <= 0 || size != QFileInfo(out).size())) {
        size = QFileInfo(out).size();
        Sleep(300);
    }
    Client again;
    CHECK(again.open(out));
    CHECK(again.info && again.info->pageCount == 2);
    CHECK(again.render(0));
    again.images[0].save(g_scratch + "/printed.png");
    // The typed name must be on paper, without the blue field colour.
    const QImage& page = again.images[0];
    // The page is centred on the paper, and shrunk if the paper is smaller.
    const QSizeF paper = again.info->firstPage;
    const double k = std::min({1.0, paper.width() / 612, paper.height() / 792});
    const double px = page.width() / paper.width();
    const auto toX = [&](double x) { return int(((paper.width() - 612 * k) / 2 + x * k) * px); };
    const auto toY = [&](double y) { return int(((paper.height() - 792 * k) / 2 + y * k) * px); };
    int dark = 0, blue = 0;
    for (int y = toY(85); y < toY(98); ++y) {
        for (int x = toX(135); x < toX(210); ++x) {
            const QColor c = page.pixelColor(x, y);
            dark += c.lightness() < 90;
            blue += c.blue() - c.red() > 20 && c.lightness() > 200;
        }
    }
    CHECK(dark > 40);
    CHECK(blue < 40);
}

// "Microsoft Print to PDF" asks for a file name. Cancelling that is not an error,
// and the document must stay usable while the question is open.
void testPrintCancelled()
{
    HDC dc = CreateDCW(L"WINSPOOL", L"Microsoft Print to PDF", nullptr, nullptr);
    if (!dc) {
        std::printf("    skipped: no 'Microsoft Print to PDF' printer\n");
        return;
    }
    Client c;
    CHECK(c.open(fixture("form.pdf")) && c.render(0));
    c.engine.print(dc, "test", {0});
    HWND dialog = nullptr;
    CHECK(c.wait([&] {
        EnumWindows(
            [](HWND w, LPARAM found) -> BOOL {
                DWORD process = 0;
                wchar_t name[32]{};
                GetWindowThreadProcessId(w, &process);
                GetClassNameW(w, name, 32);
                if (process == GetCurrentProcessId() && IsWindowVisible(w) && !wcscmp(name, L"#32770"))
                    *reinterpret_cast<HWND*>(found) = w;
                return TRUE;
            },
            LPARAM(&dialog));
        Sleep(20);
        c.woken = true;
        return dialog != nullptr;
    }));
    if (!dialog)
        return;
    c.settle(300);
    const bool usable = c.engine.finishCommands(1000);
    CHECK(usable);
    PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    CHECK(c.wait([&] { return c.printed != -1; }));
    std::printf("    answer after cancelling: %d '%s'\n", c.printed, qPrintable(c.printError));
    CHECK(c.printed == -3);
}

const std::map<std::string, void (*)()> kTests{
    {"print_cancelled", testPrintCancelled},
    {"fill", testFill},           {"locked_field", testLockedField}, {"undo_cut", testUndoAndCut},
    {"save", testSaveInPlace},    {"save_big", testSaveBig},         {"save_locked", testSaveLocked},
    {"save_xref", testSaveXrefStream}, {"save_xfa", testSaveXfa},    {"save_failure", testSaveFailure}, {"not_locked", testFileNotLocked},
    {"password", testPassword},   {"bad_files", testBadFiles},       {"many_pages", testManyPages},
    {"search", testSearch}, {"rotation", testRotation},   {"region", testRegionMatchesPage}, {"heavy", testHeavyPage},
    {"print", testPrint},         {"kinds", testKinds},              {"idle", testIdle},
    {"cut_short", testFileCutShort}, {"jumps", testJumps},           {"two_sizes", testTwoSizes},     {"long_path", testLongPath}, {"ask_again", testAskAgain},
    {"save_aes", testSaveAes},    {"save_shifted", testSaveShifted}, {"save_xfa_packed", testSaveXfaPacked},
};

int corpus(const QString& listFile)
{
    QFile list(listFile);
    if (!list.open(QIODevice::ReadOnly))
        return 2;
    const QList<QByteArray> lines = list.readAll().split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString path = QString::fromUtf8(lines[i]).trimmed();
        if (path.isEmpty())
            continue;
        std::printf("%lld start\n", i);
        std::fflush(stdout);
        QElapsedTimer t;
        t.start();
        Client c;
        if (!c.open(path)) {
            std::printf("%lld error=%d ms=%lld\n", i, c.openError ? int(*c.openError) : -1, t.elapsed());
            continue;
        }
        const qint64 opened = t.elapsed();
        const bool drawn = c.wait([&] { return c.images.contains(0); }, 20000);
        std::printf("%lld ok pages=%d open=%lld first=%lld drawn=%d form=%d%s\n", i, c.info->pageCount, opened, t.elapsed(),
                    drawn, c.info->hasForm, c.info->dynamicXfa ? " xfa-only" : "");
        std::fflush(stdout);
    }
    return 0;
}

int fillAll(const QString& listFile)
{
    QFile list(listFile);
    if (!list.open(QIODevice::ReadOnly))
        return 2;
    const QList<QByteArray> lines = list.readAll().split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString path = QString::fromUtf8(lines[i]).trimmed();
        if (path.isEmpty())
            continue;
        std::printf("%lld start\n", i);
        std::fflush(stdout);
        const char* result = "saved";
        Client c;
        if (!c.open(path)) {
            result = "not-opened";
        } else if (!c.info->hasForm) {
            result = "no-form";
        } else {
            bool found = false;
            for (int tabs = 0; tabs < 25 && !found; ++tabs) {
                const FocusInfo before = c.focus;
                c.engine.formTab(false, 0);
                if (!c.wait([&] { return !(c.focus == before); }, 2000))
                    break;
                found = c.focus.type == 6 && !c.focus.readOnly;
            }
            if (!found)
                result = "no-text-field";
            else {
                c.engine.formText(QStringLiteral("Zq7"));
                if (!c.save(path))
                    result = "save-failed";
            }
        }
        std::printf("%lld %s\n", i, result);
        std::fflush(stdout);
    }
    return 0;
}

// Uses everything on files that may be damaged. The only wrong outcomes are a
// crash (the caller sees the last "start") and an answer that never comes.
int stressAll(const QString& listFile)
{
    QFile list(listFile);
    if (!list.open(QIODevice::ReadOnly))
        return 2;
    const QList<QByteArray> lines = list.readAll().split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString path = QString::fromUtf8(lines[i]).trimmed();
        if (path.isEmpty())
            continue;
        std::printf("%lld start\n", i);
        std::fflush(stdout);
        QElapsedTimer t;
        t.start();
        const char* result = "ok";
        Client c;
        if (!c.open(path)) {
            result = c.openError ? "refused" : "STUCK-open";
        } else {
            const int last = c.info->pageCount - 1;
            c.engine.requestOutline();
            for (const int page : {0, last / 2, last}) {
                if (qint64(c.spec(page).full.width()) * c.spec(page).full.height() < 20'000'000 && !c.render(page))
                    result = "STUCK-render";
                c.engine.requestText(page);
            }
            for (int n = 0; n < 4; ++n) {
                c.engine.formTab(false, 0);
                c.engine.formText(QStringLiteral("ab \b"));
                c.engine.formKey(0x28, 0);
                c.click(0, {0.1 + 0.2 * n, 0.15 + 0.2 * n});
                c.engine.formEdit(EditOp::Undo);
            }
            for (const auto& l : c.links[0])
                c.engine.jump(l.to);
            c.engine.setRotation(1);
            c.engine.search(1, "a", false, last / 2);
            c.engine.jump({last, 100, 100});
            if (!c.engine.finishCommands(10000))
                result = "STUCK-commands";
            c.settle(20);
            c.savedOk.reset();
            c.engine.save(path + ".saved");
            if (!c.wait([&] { return c.savedOk.has_value(); }, 15000))
                result = "STUCK-save";
        }
        std::printf("%lld %s ms=%lld\n", i, result, t.elapsed());
        std::fflush(stdout);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    QCoreApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    if (args.value(1) == u"--corpus")
        return corpus(args.value(2));
    if (args.value(1) == u"--stress")
        return stressAll(args.value(2));
    if (args.value(1) == u"--fill")
        return fillAll(args.value(2));
    g_fixtures = args.value(1);
    g_scratch = args.value(2);
    QDir().mkpath(g_scratch);
    QStringList names = args.mid(3);
    if (names.isEmpty()) {
        for (const auto& [name, f] : kTests)
            names << QString::fromStdString(name);
    }
    for (const QString& name : names) {
        const auto it = kTests.find(name.toStdString());
        if (it == kTests.end()) {
            std::printf("unknown test %s\n", qPrintable(name));
            ++g_failures;
            continue;
        }
        const int before = g_failures;
        QElapsedTimer t;
        t.start();
        it->second();
        std::printf("%s %s (%lld ms)\n", g_failures == before ? "ok    " : "FAILED", qPrintable(name), t.elapsed());
        std::fflush(stdout);
    }
    return g_failures ? 1 : 0;
}
