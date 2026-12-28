// window_test <fixtures> <scratch> <test>...
// Drives the real window and engine inside this process, without showing
// anything: Qt runs on its "offscreen" platform.
#include "Language.h"
#include "MainWindow.h"
#include "PdfView.h"
#include "Shell.h"
#include "Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QInputMethodEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QScrollBar>
#include <QSet>
#include <QRegularExpression>
#include <QSettings>
#include <QTest>
#include <QToolButton>
#include <QTreeView>

#include <windows.h>

#include <array>
#include <cstdio>
#include <map>
#include <optional>
#include <ranges>

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            ++g_failures;                                                                          \
            std::printf("    FAILED line %d: %s\n", __LINE__, #cond);                              \
        }                                                                                          \
    } while (0)

QString g_fixtures, g_scratch;

QString copyOf(const QString& name, const QString& as)
{
    const QString to = g_scratch + '/' + as;
    QFile::remove(to);
    QFile::copy(g_fixtures + '/' + name, to);
    return to;
}

template <class F>
bool until(F&& done, int ms = 8000)
{
    return QTest::qWaitFor(std::forward<F>(done), ms);
}

// Answers the next modal dialogs and remembers what they said.
struct Dialogs {
    QStringList seen, buttons;
    QMessageBox::StandardButton answer = QMessageBox::Cancel;
    QTimer timer;
    Dialogs()
    {
        timer.setInterval(20);
        QObject::connect(&timer, &QTimer::timeout, [this] {
            QWidget* w = QApplication::activeModalWidget();
            if (auto* box = qobject_cast<QMessageBox*>(w)) {
                seen << box->text();
                for (QAbstractButton* b : box->buttons())
                    buttons << b->text().remove(u'&');
                if (QAbstractButton* b = box->button(answer))
                    b->click();
                else
                    box->reject();
            } else if (auto* d = qobject_cast<QDialog*>(w)) {
                seen << d->windowTitle();
                d->reject();
            }
        });
        timer.start();
    }
};

struct Window {
    QSettings settings;
    PdfEngine engine;
    MainWindow w;
    PdfView* view;

    explicit Window(const QString& path, QSize size = {1100, 900})
        : settings(g_scratch + "/window_test.ini", QSettings::IniFormat), w(&engine, &settings, hint(size), path),
          view(w.findChild<PdfView*>())
    {
        engine.setWake([this] {
            QMetaObject::invokeMethod(view, [this] { engine.drain(view); }, Qt::QueuedConnection);
        });
        engine.open(path, {}, hint(size));
        w.setGeometry(QRect(QPoint(50, 50), size));
        w.show();
    }
    ~Window() { engine.setWake(nullptr); }
    static ViewHint hint(QSize size)
    {
        ViewHint h;
        h.viewport = size;
        return h;
    }

    bool ready()
    {
        return until([&] { return view->hasDocument(); }) && settle();
    }
    // Everything queued so far has been done and painted.
    bool settle(int ms = 250)
    {
        QTest::qWait(ms);
        return true;
    }
    bool dirty() const { return w.isWindowModified(); }

    // PDF points (from the bottom left) of a page to viewport coordinates.
    QPoint at(double x, double y, QSizeF page = {612, 792}, int pageTop = -1) const
    {
        const double s = view->zoom() * 96 / 72;
        const int width = view->viewport()->width();
        const int content = int(page.width() * s + .5);
        const int top = (pageTop < 0 ? 8 : pageTop) - view->verticalScrollBar()->value();
        return {int((width - content) / 2 + x * s), int(top + (page.height() - y) * s)};
    }
    void click(QPoint p) { QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, p); }
    void clickName() { click(at(300, 700)); }
    void type(const QString& text)
    {
        for (const QChar c : text) {
            QKeyEvent down(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
            QApplication::sendEvent(view, &down);
        }
    }
    void key(Qt::Key k, Qt::KeyboardModifiers m = {}) { QTest::keyClick(view, k, m); }
    QString fieldText()
    {
        const QString none = "nothing was copied";
        QString text = none;
        Win::setClipboardText(w.winId(), none);
        key(Qt::Key_A, Qt::ControlModifier);
        key(Qt::Key_C, Qt::ControlModifier);
        until([&] { return (text = Win::clipboardText(w.winId())) != none; }, 1500);
        return text == none ? QString() : text;
    }
};

// ---------------------------------------------------------------------------

// Text typed while a save is running belongs to the next save: the window must
// keep saying there are unsaved changes.
void typeWhileSaving()
{
    Dialogs dialogs;
    Window t(copyOf("form_big.pdf", "typing.pdf"));
    CHECK(t.ready());
    t.clickName();
    CHECK(until([&] { return t.view->fieldFocused(); }));
    t.type("one");
    CHECK(until([&] { return t.dirty(); }));
    t.settle();
    t.key(Qt::Key_S, Qt::ControlModifier);
    t.type("two");
    t.settle(1500);
    CHECK(t.dirty());
    t.w.close();
    CHECK(dialogs.seen.size() == 1);
    if (dialogs.seen.size() != 1)
        std::printf("    dialogs: %s\n", qUtf8Printable(dialogs.seen.join(" || ").replace('\n', ' ')));
}

// Undo after a save is a change too.
void undoAfterSave()
{
    Dialogs dialogs;
    Window t(copyOf("form.pdf", "undo.pdf"));
    CHECK(t.ready());
    t.clickName();
    CHECK(until([&] { return t.view->fieldFocused(); }));
    t.type("abc");
    t.key(Qt::Key_S, Qt::ControlModifier);
    CHECK(until([&] { return !t.dirty(); }));
    t.settle();
    t.key(Qt::Key_Z, Qt::ControlModifier);
    t.settle();
    const QString now = t.fieldText();
    std::printf("    after undo: '%s'\n", qUtf8Printable(now));
    CHECK(now == u"abc" || t.dirty());
}

// Choices are only final when the field is left; closing must still ask.
void closeAfterChoice(QPointF field, QPointF choice, const QString& file)
{
    Dialogs dialogs;
    Window t(copyOf(file, "choice_" + file));
    CHECK(t.ready());
    t.click(t.at(field.x(), field.y()));
    t.settle();
    t.click(t.at(choice.x(), choice.y()));
    t.settle();
    std::printf("    dirty before closing: %d\n", t.dirty());
    t.w.close();
    CHECK(dialogs.seen.size() == 1);
}
void closeAfterDropDown() { closeAfterChoice({250, 490}, {180, 460}, "form.pdf"); }
void closeAfterList() { closeAfterChoice({180, 594}, {180, 580}, "kinds.pdf"); }
void closeAfterCheck() // at once, before the engine has answered
{
    Dialogs dialogs;
    Window t(copyOf("form.pdf", "check.pdf"));
    CHECK(t.ready());
    t.click(t.at(138, 528));
    t.w.close();
    CHECK(dialogs.seen.size() == 1);
}

void rotateDuringSearch()
{
    Window t(copyOf("pages.pdf", "rotate_search.pdf"));
    CHECK(t.ready());
    int total = 0;
    bool finished = false;
    QObject::connect(t.view, &PdfView::searchChanged, [&](int, int n, bool f) {
        total = n;
        finished = f;
    });
    t.view->find("needs no match but page number", false);
    t.view->find("page number", false);
    CHECK(until([&] { return total > 3; }));
    total = 0;
    t.view->rotateBy(1);
    CHECK(until([&] { return total > 0; }));
    t.view->findNext(1);
    t.view->findNext(-1);
    CHECK(until([&] { return finished; }, 15000));
    CHECK(total == 1000);
    std::printf("    matches after rotating: %d\n", total);
}

QMenu* menuNamed(MainWindow& w, const QString& title)
{
    for (QMenu* m : w.findChildren<QMenu*>()) {
        if (m->title() == title)
            return m;
    }
    return nullptr;
}

QAction* entry(QMenu* menu, const QString& text)
{
    for (QAction* a : menu->actions()) {
        if (a->text() == text)
            return a;
    }
    return nullptr;
}

// Entries that make no sense now are grey while the menu is open, but their
// keys must keep working afterwards.
void menuState()
{
    const QString path = copyOf("form.pdf", "menu.pdf");
    Window t(path);
    CHECK(t.ready());
    QMenu* file = menuNamed(t.w, "&File");
    CHECK(file && entry(file, "&Save"));
    file->popup(t.w.mapToGlobal(QPoint(0, 20)));
    CHECK(!entry(file, "&Save")->isEnabled() && entry(file, "Save &As…")->isEnabled());
    file->close();
    CHECK(entry(file, "&Save")->isEnabled());
    t.clickName();
    t.type("abc");
    file->popup(t.w.mapToGlobal(QPoint(0, 20))); // at once: the engine is asked for the news
    CHECK(entry(file, "&Save")->isEnabled());
    file->close();
    entry(file, "&Save")->trigger();
    CHECK(until([&] { return !t.dirty(); }));

    QMenu* view = menuNamed(t.w, "&View");
    view->popup(t.w.mapToGlobal(QPoint(0, 20)));
    CHECK(entry(view, "Fit &Width")->isChecked() && !entry(view, "Fit &Page")->isChecked());
    view->close();
    entry(view, "Fit &Page")->trigger();
    view->popup(t.w.mapToGlobal(QPoint(0, 20)));
    CHECK(!entry(view, "Fit &Width")->isChecked() && entry(view, "Fit &Page")->isChecked());
    view->close();
}

void themes()
{
    Window t(copyOf("form.pdf", "themes.pdf"));
    CHECK(t.ready());
    QMenu* menu = menuNamed(t.w, "&Theme");
    CHECK(menu);
    for (const auto& [name, setting] : {std::pair{"&Midnight", "dark"}, std::pair{"&Daylight", "light"}}) {
        entry(menu, name)->trigger();
        t.settle(50);
        CHECK(t.settings.value("view/theme").toString() == setting);
        CHECK((theme().canvas.lightness() < 128) == (setting == std::string_view("dark")));
        const QImage shot = t.w.grab().toImage();
        const double dpr = shot.devicePixelRatio();
        const QPoint corner = t.view->mapTo(&t.w, QPoint(3, 3));
        CHECK(shot.pixelColor(corner * dpr) == theme().canvas);
        CHECK(shot.pixelColor(QPoint(int(t.w.width() * dpr) - 4, int(5 * dpr))) == theme().panel); // menu bar
        bool named = false;
        for (QToolButton* b : t.w.findChildren<QToolButton*>())
            named = named || b->text() == QLatin1String(theme().name);
        CHECK(named);
    }
    entry(menu, "Same as &Windows")->trigger();
    CHECK(t.settings.value("view/theme").toString() == "system");
}

// Texts of all menus, buttons, tooltips and labels, without the zoom and the folder of the file.
QStringList allTexts(QWidget& w)
{
    QStringList texts;
    for (QAction* a : w.findChildren<QAction*>())
        texts << a->text();
    for (QMenu* m : w.findChildren<QMenu*>())
        texts << m->title();
    for (QWidget* x : w.findChildren<QWidget*>()) {
        texts << x->toolTip();
        if (auto* b = qobject_cast<QAbstractButton*>(x))
            texts << b->text();
        else if (auto* l = qobject_cast<QLabel*>(x))
            texts << l->text();
    }
    texts.removeIf([](const QString& s) { return s.isEmpty() || s.endsWith(u'%') || s.contains(u'\\'); });
    return texts;
}

// Letters to press with Alt: each menu entry has one of its own.
void checkLetters(const QString& name, const QList<QAction*>& actions)
{
    QString letters;
    for (QAction* a : actions) {
        if (a->isSeparator() || a->text().isEmpty())
            continue;
        const qsizetype at = a->text().indexOf(u'&');
        const QChar c = at < 0 ? QChar() : a->text().at(at + 1).toLower();
        if (!c.isLetter() || letters.contains(c)) {
            ++g_failures;
            std::printf("    FAILED %s: '%s' has no letter of its own\n", qUtf8Printable(name), qUtf8Printable(a->text()));
        }
        letters += c;
        if (a->menu() && !entry(a->menu(), "English")) // names of languages have none
            checkLetters(name, a->menu()->actions());
    }
}

void languageChoice()
{
    Window t(copyOf("form.pdf", "languages.pdf"));
    CHECK(t.ready());
    entry(menuNamed(t.w, "&Edit"), "&Find…")->trigger();
    entry(menuNamed(t.w, "&View"), "&Bookmarks")->trigger();
    t.settle();
    QMenuBar* bar = t.w.findChild<QMenuBar*>();
    QMenu* menu = menuNamed(t.w, "Lan&guage");
    CHECK(menu);
    CHECK(menu->actions().size() == qsizetype(1 + languages().size()) && languages().size() == 6); // all are tried below
    checkLetters("English", bar->actions());
    const QStringList english = allTexts(t.w);
    const auto keys = [&] {
        QStringList all;
        for (QAction* a : t.w.findChildren<QAction*>())
            for (const QKeySequence& k : a->shortcuts())
                all << k.toString();
        return all;
    };
    const QStringList before = keys();
    const QRegularExpression names("PDFjord|PDF|Windows|(Ctrl|Shift)\\+(Shift\\+)?\\S+|F\\d+|Esc|English|Deutsch|Español|Français"
                                   "|Português \\(Brasil\\)|&");
    for (const auto& [name, code, cancel, fit] : {std::array{"Deutsch", "de", "Abbrechen", "Breite"},
                                                  std::array{"Español", "es", "Cancelar", "Ancho"},
                                                  std::array{"Français", "fr", "Annuler", "Largeur"},
                                                  std::array{"Português (Brasil)", "pt", "Cancelar", "Largura"},
                                                  std::array{"Українська", "uk", "Скасувати", "За шириною"}}) {
        entry(menu, name)->trigger();
        t.settle(50);
        CHECK(t.settings.value("view/language").toString() == code);
        CHECK(entry(menu, name) && entry(menu, name)->isChecked());
        checkLetters(name, bar->actions());
        CHECK(keys() == before);
        const QString control = QKeySequence("Ctrl+S").toString(QKeySequence::NativeText);
        CHECK(control == (code == std::string_view("de") ? "Strg+S" : "Ctrl+S"));
        const QStringList now = allTexts(t.w);
        CHECK(now.size() == english.size());
        CHECK(now.contains(u' ' + QString(fit)));
        if (code == std::string_view("uk")) {
            for (QString s : now) { // nothing was forgotten
                const QString text = s;
                if (s.remove(names).contains(QRegularExpression("[A-Za-z]"))) {
                    ++g_failures;
                    std::printf("    FAILED not translated: '%s'\n", qUtf8Printable(text));
                }
            }
        }
        // All buttons fit, also after the change.
        for (const int width : {1500, 700}) {
            t.w.resize(width, 700);
            t.settle(50);
            for (QToolButton* b : t.w.findChild<QWidget*>("toolbar")->findChildren<QToolButton*>())
                CHECK(b->width() >= b->sizeHint().width());
        }
        t.w.resize(1500, 700);
        t.clickName();
        t.type("x");
        CHECK(until([&] { return t.dirty(); }));
        Dialogs dialogs;
        t.w.close();
        CHECK(dialogs.seen.size() == 1 && dialogs.buttons.contains(QString(cancel)));
        CHECK(!dialogs.buttons.contains("Save") && !dialogs.buttons.contains("Discard"));
        dialogs.timer.stop();
        t.key(Qt::Key_Z, Qt::ControlModifier);
    }
    entry(menu, "English")->trigger();
    t.settle(50);
    CHECK(allTexts(t.w) == english);
}

// Everything that can be opened in the window, for looking at all its texts.
void openAllParts(Window& t)
{
    const auto part = [&](int menu, int item) {
        const QList<QAction*> menus = t.w.findChild<QMenuBar*>()->actions();
        QList<QAction*> all = menus.at(menu)->menu()->actions();
        all.removeIf([](QAction* a) { return a->isSeparator(); });
        all.at(item)->trigger();
    };
    part(1, 6); // Find
    part(2, 0); // Bookmarks
    t.settle();
}

// No test: the pictures for the Microsoft Store, for tools/make_store_screenshots.py.
void storePictures()
{
    const QString to = qEnvironmentVariable("PDFJORD_STORE");
    if (to.isEmpty())
        return;
    const QSizeF page(595.28, 841.89);
    for (const QString& code : languages() | std::views::keys) {
        QFile file(g_fixtures + '/' + code + ".json");
        if (!file.open(QIODevice::ReadOnly)) // another process does this language
            continue;
        const QJsonObject words = QJsonDocument::fromJson(file.readAll()).object();
        const auto picture = [&](int number, const QString& theme, const QString& document, auto&& prepare) {
            {
                QSettings s(g_scratch + "/window_test.ini", QSettings::IniFormat);
                s.setValue("view/language", code);
                s.setValue("view/theme", theme);
            }
            Window t(copyOf(code + document, "picture.pdf"), {1280, 720});
            CHECK(t.ready());
            t.w.setWindowFlag(Qt::FramelessWindowHint); // else the screen is too small for it
            t.w.setGeometry(0, 0, 1280, 720);
            t.w.show();
            t.settle();
            prepare(t);
            t.settle(600);
            const QPixmap p = t.w.grab();
            CHECK(p.size() == QSize(1920, 1080));
            CHECK(p.save(QStringLiteral("%1/%2_%3.png").arg(to, code).arg(number)));
        };
        const auto choose = [](Window& t, const QKeySequence& key) {
            for (QAction* a : t.w.findChildren<QAction*>()) {
                if (a->shortcuts().contains(key))
                    return a->trigger();
            }
            CHECK(!"no such command");
        };
        const auto scrollTo = [&](Window& t, double y) {
            t.view->verticalScrollBar()->setValue(int(y * t.view->zoom() * 96 / 72 * t.view->devicePixelRatio()));
            t.settle();
        };
        picture(1, "dark", "_form.pdf", [&](Window& t) {
            t.click(t.at(100, page.height() - 155, page));
            t.settle();
            t.type(words["name"].toString());
        });
        picture(2, "light", "_guide.pdf", [&](Window& t) {
            choose(t, Qt::Key_F4);
            t.settle();
            t.w.findChild<QTreeView*>()->expandAll();
        });
        picture(3, "dark", "_guide.pdf", [&](Window& t) {
            choose(t, Qt::CTRL | Qt::Key_F);
            t.w.findChild<QWidget*>("findbar")->findChild<QLineEdit*>()->setText(words["word"].toString());
            t.settle(600);
            scrollTo(t, page.height() + 10);
        });
        picture(4, "light", "_form.pdf", [&](Window& t) {
            scrollTo(t, 262);
            const double s = t.view->zoom() * 96 / 72;
            t.click(QPoint(int(100 * s), int((500 - 262) * s)));
            t.settle();
            t.type(words["wish"].toString());
        });
    }
}

// A window whose language was changed has to look like one started in that language.
void languageAtStart()
{
    const QString file = g_scratch + "/window_test.ini";
    const auto use = [&](const QString& code) {
        QSettings(file, QSettings::IniFormat).setValue("view/language", code);
    };
    const auto keys = [](Window& t) {
        QStringList all;
        for (QAction* a : t.w.findChildren<QAction*>())
            for (const QKeySequence& k : a->shortcuts())
                all << k.toString();
        return all;
    };
    std::map<QString, QStringList> changed;
    QStringList englishKeys;
    {
        Window t(copyOf("form.pdf", "start.pdf"), {1500, 700});
        CHECK(t.ready());
        openAllParts(t);
        englishKeys = keys(t);
        QMenu* menu = menuNamed(t.w, "Lan&guage");
        for (const auto& [code, name] : languages()) {
            entry(menu, name)->trigger();
            t.settle(50);
            changed[code] = allTexts(t.w);
        }
    }
    CHECK(englishKeys.size() > 20);
    for (const auto& [code, texts] : changed) {
        use(code);
        Window t(copyOf("form.pdf", "start.pdf"), {1500, 700});
        CHECK(t.ready());
        openAllParts(t);
        const QStringList now = allTexts(t.w);
        CHECK(keys(t) == englishKeys);
        CHECK(now == texts);
        for (qsizetype i = 0; now != texts && i < std::min(now.size(), texts.size()); ++i) {
            if (now[i] != texts[i])
                std::printf("    %s: started '%s', changed '%s'\n", qUtf8Printable(code), qUtf8Printable(now[i]), qUtf8Printable(texts[i]));
        }
        if (qEnvironmentVariableIsSet("PDFJORD_PICTURES"))
            t.w.grab().save(qEnvironmentVariable("PDFJORD_PICTURES") + "/parts_" + code + ".png");
        if (QGuiApplication::platformName() == "windows") // elsewhere the font is wide
            CHECK(t.w.minimumSizeHint().width() < 600);   // half of a small screen
        t.clickName();
        t.type("x");
        CHECK(until([&] { return t.dirty(); }));
        t.key(Qt::Key_S, Qt::ControlModifier);
        CHECK(until([&] { return !t.dirty(); }));
    }
    use("en");
}

// What the engine reports is translated too.
void errorsInUkrainian()
{
    const QString file = g_scratch + "/window_test.ini";
    QSettings(file, QSettings::IniFormat).setValue("view/language", "uk");
    QFile nothing(g_scratch + "/nothing.pdf");
    CHECK(nothing.open(QIODevice::WriteOnly | QIODevice::Truncate));
    nothing.close();
    const QString used = copyOf("form.pdf", "used.pdf");
    const HANDLE user = CreateFileW(used.toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    for (const QString& path : {copyOf("empty.pdf", "no_pages.pdf"), copyOf("broken.pdf", "damaged.pdf"),
                                nothing.fileName(), g_scratch + "/missing.pdf", used}) {
        Dialogs dialogs;
        Window t(path);
        CHECK(until([&] { return !dialogs.seen.isEmpty(); }, 5000));
        const QString text = dialogs.seen.value(0);
        std::printf("    %s\n", qUtf8Printable(QString(text).replace(u'\n', u' ')));
        CHECK(!text.section(u'\n', 1).remove("PDF").contains(QRegularExpression("[A-Za-z]")));
        CHECK(dialogs.buttons.value(0) == "OK");
    }
    CloseHandle(user);
    QSettings(file, QSettings::IniFormat).setValue("view/language", "en");
}

void narrowWindow()
{
    Window t(copyOf("form.pdf", "narrow.pdf"));
    CHECK(t.ready());
    const auto labels = [&] {
        int n = 0;
        for (QToolButton* b : t.w.findChild<QWidget*>("toolbar")->findChildren<QToolButton*>())
            n += b->toolButtonStyle() == Qt::ToolButtonTextBesideIcon;
        return n;
    };
    t.w.resize(1500, 700); // the font of the offscreen platform is wide
    t.settle(50);
    CHECK(labels() == 7);
    t.w.resize(650, 500);
    t.settle(50);
    CHECK(t.w.width() == 650 && labels() == 0);
    t.w.resize(1500, 700);
    t.settle(50);
    CHECK(labels() == 7);
}

void fullScreen()
{
    if (QGuiApplication::platformName() != "windows") { // the offscreen platform loses track of the state
        std::printf("    skipped: needs QT_QPA_PLATFORM=windows\n");
        return;
    }
    Window t(copyOf("form.pdf", "full.pdf"));
    CHECK(t.ready());
    t.w.activateWindow();
    CHECK(until([&] { return t.w.isActiveWindow(); }, 2000));
    QTest::keyClick(t.view, Qt::Key_F11);
    t.settle(100);
    CHECK(t.w.isFullScreen() && !t.w.findChild<QMenuBar*>()->isVisible());
    CHECK(!t.w.findChild<QWidget*>("statusbar")->isVisible());
    t.clickName();
    t.type("abc");
    CHECK(until([&] { return t.dirty(); }));
    QTest::keyClick(t.view, Qt::Key_S, Qt::ControlModifier); // without the menu bar
    CHECK(until([&] { return !t.dirty(); }));
    QLabel* notice = t.w.findChild<QLabel*>("notice");
    CHECK(until([&] { return notice->isVisible() && notice->text() == "Saved"; }, 2000));
    QTest::keyClick(t.view, Qt::Key_F11);
    t.settle(100);
    CHECK(!t.w.isFullScreen() && t.w.findChild<QMenuBar*>()->isVisible() && !notice->isVisible());
}

void linkText()
{
    Window t(copyOf("links.pdf", "links.pdf"));
    CHECK(t.ready());
    const QPoint p = t.at(150, 700);
    QTest::mouseMove(t.view->viewport(), p - QPoint(0, 200));
    QMouseEvent move(QEvent::MouseMove, p, t.view->viewport()->mapToGlobal(p), Qt::NoButton, Qt::NoButton, {});
    QApplication::sendEvent(t.view->viewport(), &move);
    t.settle(50);
    bool shown = false;
    for (QLabel* l : t.w.findChildren<QLabel*>()) {
        if (l->isVisible() && l->text().contains("evil")) {
            shown = true;
            CHECK(l->textFormat() == Qt::PlainText); // never fetch what the address asks for
        }
    }
    CHECK(shown);
}

void pasteKeepsSpaces()
{
    Window t(copyOf("form.pdf", "paste.pdf"));
    CHECK(t.ready());
    t.clickName();
    CHECK(until([&] { return t.view->fieldFocused(); }));
    Win::setClipboardText(t.w.winId(), "A  B\nC\n"); // Qt can lose it when another program reads at the same time
    t.key(Qt::Key_V, Qt::ControlModifier);
    t.settle();
    const QString now = t.fieldText();
    std::printf("    pasted: '%s'\n", qUtf8Printable(now));
    CHECK(now == u"A  B C");
}

// What other programs find on the clipboard, and what we make of theirs.
void clipboardText()
{
    if (QGuiApplication::platformName() != u"windows") {
        std::printf("    skipped: needs QT_QPA_PLATFORM=windows\n");
        return;
    }
    QWidget w;
    const QString text = QString::fromUtf8("one\ntwo\r\nїжак 😀 € ");
    Win::setClipboardText(w.winId(), text);
    CHECK(OpenClipboard(HWND(w.winId())));
    const HANDLE h = GetClipboardData(CF_UNICODETEXT);
    CHECK(QString::fromWCharArray(static_cast<const wchar_t*>(GlobalLock(h)))
          == QString::fromUtf8("one\r\ntwo\r\nїжак 😀 € "));
    GlobalUnlock(h);
    CloseClipboard();
    const QString ours = QString::fromUtf8("one\ntwo\nїжак 😀 € ");
    CHECK(Win::clipboardText(w.winId()) == ours);
    CHECK(QGuiApplication::clipboard()->text() == ours);
    QGuiApplication::clipboard()->setText(text); // as programs do that hand it over later
    CHECK(Win::clipboardText(w.winId()) == ours);
    QGuiApplication::clipboard()->setPixmap(QPixmap(4, 4));
    CHECK(Win::clipboardText(w.winId()).isEmpty());
}

// The program's own icon stands next to its name and author, large and sharp.
void aboutBox()
{
    Window t(copyOf("form.pdf", "about.pdf"));
    CHECK(t.ready());
    bool seen = false;
    QTimer::singleShot(300, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        seen = box && box->text().contains(APP_AUTHOR) && box->iconPixmap().deviceIndependentSize() == QSizeF(128, 128);
        if (box && qEnvironmentVariableIsSet("PDFJORD_PICTURES"))
            box->grab().save(qEnvironmentVariable("PDFJORD_PICTURES") + "/about.png");
        if (box)
            box->button(QMessageBox::Ok)->click();
    });
    menuNamed(t.w, "&Help")->actions().last()->trigger();
    CHECK(seen);
}

void altIsNotText()
{
    Window t(copyOf("form.pdf", "alt.pdf"));
    CHECK(t.ready());
    t.clickName();
    CHECK(until([&] { return t.view->fieldFocused(); }));
    QKeyEvent alt(QEvent::KeyPress, Qt::Key_F, Qt::AltModifier, "f");
    QApplication::sendEvent(t.view, &alt);
    QKeyEvent altGr(QEvent::KeyPress, Qt::Key_At, Qt::AltModifier | Qt::ControlModifier, "@");
    QApplication::sendEvent(t.view, &altGr);
    t.settle();
    CHECK(t.fieldText() == u"@");
}

// Keys pressed right after a click or Tab, while the engine is still busy.
void typeAhead()
{
    Window t(copyOf("heavy.pdf", "ahead.pdf"));
    CHECK(until([&] { return t.view->hasDocument(); }));
    until([&] { return false; }, 2500); // drawn
    t.view->setZoom(1.4);
    t.settle(100); // drawing again
    t.clickName();
    t.type("first");
    until([&] { return false; }, 2500);
    CHECK(t.fieldText() == u"first");
}
void typeAfterTab()
{
    Window t(copyOf("form.pdf", "tab.pdf"));
    CHECK(t.ready());
    t.key(Qt::Key_Tab);
    t.type("one");
    t.key(Qt::Key_Tab);
    t.type("two");
    t.key(Qt::Key_Return); // a new line in the second box
    t.type("three");
    t.settle();
    const QString now = t.fieldText().replace("\r\n", "\n").replace('\r', '\n');
    std::printf("    second box: '%s'\n", qUtf8Printable(QString(now).replace('\n', '|')));
    CHECK(now == u"two\nthree");
}

void lastPageNumber()
{
    Window t(copyOf("small_pages.pdf", "small_pages.pdf"));
    CHECK(t.ready());
    t.view->setZoom(1);
    t.settle();
    t.view->goTo(t.view->pageCount() - 1);
    CHECK(t.view->currentPage() == t.view->pageCount() - 1);
    t.view->goTo(4);
    CHECK(t.view->currentPage() == 4);
    t.key(Qt::Key_Right);
    CHECK(t.view->currentPage() == 5);
    t.key(Qt::Key_Left);
    t.key(Qt::Key_Left);
    CHECK(t.view->currentPage() == 3);
}

void emptyDocument()
{
    Dialogs dialogs;
    Window t(copyOf("empty.pdf", "empty.pdf"));
    CHECK(until([&] { return !dialogs.seen.isEmpty(); }, 2000));
}

// The window hides while the last pages go to the printer, then ends.
void closeWhilePrinting()
{
    bool quit = false;
    Window t(copyOf("form.pdf", "printing.pdf"));
    CHECK(t.ready());
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, [&] { quit = true; });
    emit t.view->printProgress(1, 3, {});
    t.settle(50);
    t.w.close();
    CHECK(!t.w.isVisible());
    QTimer::singleShot(100, [&] { emit t.view->printProgress(3, 3, {}); });
    QTimer tooLong;
    tooLong.setSingleShot(true);
    QObject::connect(&tooLong, &QTimer::timeout, [] { QCoreApplication::exit(7); });
    tooLong.start(3000);
    CHECK(QCoreApplication::exec() == 0);
}

void squareRotation() // the picture must turn even though its size stays the same
{
    Window t(copyOf("square.pdf", "square.pdf"));
    CHECK(t.ready());
    const auto corner = [&](double x, double y) {
        const QImage i = t.view->viewport()->grab().toImage();
        return i.pixelColor(t.at(x, y, {400, 400}) * i.devicePixelRatio()).lightness() < 100;
    };
    CHECK(corner(50, 350)); // the mark is top left
    t.view->rotateBy(1);
    t.settle(500);
    CHECK(corner(350, 350)); // top right
    for (int i = 0; i < 3; ++i) { // quickly, back to where it was
        t.view->rotateBy(1);
        QCoreApplication::processEvents();
    }
    t.settle(500);
    CHECK(corner(50, 350));
}

// New windows are always completely on the screen, whatever was saved.
void windowPlacement()
{
    for (const QRect screen : {QRect(0, 0, 1920, 1040), QRect(0, 0, 1366, 728), QRect(-1920, 30, 1920, 1040)}) {
        for (const QRect saved : {QRect(-1, -1, 1100, 900), QRect(1700, 800, 1100, 900), QRect(100, 100, 3000, 2000),
                                  QRect(-1800, 200, 700, 500), QRect(8, 31, 1900, 1000)}) {
            QSet<QPoint> places;
            for (int others = 0; others < 40; ++others) {
                const QRect g = MainWindow::placement(saved, others, screen);
                CHECK(screen.contains(g.adjusted(0, -32, 0, 0)));
                CHECK(g.width() > 600 && g.height() > 400);
                places << g.topLeft();
            }
            if (saved.width() == 700)
                CHECK(places.size() > 30);
        }
    }
    const QRect kept(300, 100, 800, 700);
    CHECK(MainWindow::placement(kept, 0, {0, 0, 1920, 1040}) == kept);
}

// A drop-down choice can be saved at once, and its Save button works.
void saveAfterChoice()
{
    const QString file = copyOf("form.pdf", "choice_saved.pdf");
    const QByteArray before = [&] { QFile f(file); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); }();
    Window t(file);
    CHECK(t.ready());
    t.click(t.at(250, 490));
    t.settle();
    t.click(t.at(180, 460));
    t.key(Qt::Key_S, Qt::ControlModifier);
    CHECK(until([&] { return QFileInfo(file).size() > before.size(); }, 4000));
    t.settle();
    CHECK(!t.dirty());
}

// Looking at a list or drop-down without choosing changes nothing.
void lookOnly()
{
    Window t(copyOf("form.pdf", "look.pdf"));
    CHECK(t.ready());
    t.click(t.at(250, 490));
    t.settle();
    t.key(Qt::Key_Escape);
    t.clickName();
    t.key(Qt::Key_Tab);
    t.key(Qt::Key_Z, Qt::ControlModifier);
    t.settle();
    CHECK(!t.dirty());
}

void failedSaveOffersAnotherName()
{
    Dialogs dialogs;
    dialogs.answer = QMessageBox::Cancel;
    const QString file = copyOf("form.pdf", "refused.pdf");
    Window t(file);
    CHECK(t.ready());
    t.clickName();
    CHECK(until([&] { return t.view->fieldFocused(); }));
    t.type("x");
    HANDLE h = CreateFileW(QDir::toNativeSeparators(file).toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    t.key(Qt::Key_S, Qt::ControlModifier);
    CHECK(until([&] { return !dialogs.seen.isEmpty(); }));
    CloseHandle(h);
    std::printf("    said: %s\n", qUtf8Printable(dialogs.seen.value(0).section('\n', 1, 1)));
    CHECK(t.dirty());
    until([] { return !QApplication::activeModalWidget(); });
    t.w.activateWindow(); // the offscreen platform does not do this by itself
    CHECK(until([&] { return t.w.isActiveWindow(); }));
    t.key(Qt::Key_S, Qt::ControlModifier);
    CHECK(until([&] { return !t.dirty(); }, 3000));
    if (dialogs.seen.size() != 1)
        std::printf("    dialogs: %s\n", qUtf8Printable(dialogs.seen.join(" || ").replace('\n', ' ')));
}

// Shortcuts must work whatever language the keyboard is set to. Needs real
// Windows key handling: QT_QPA_PLATFORM=windows.
void otherKeyboard()
{
    if (QGuiApplication::platformName() != u"windows") {
        std::printf("    skipped: needs QT_QPA_PLATFORM=windows\n");
        return;
    }
    HKL installed[32]{};
    int count = GetKeyboardLayoutList(32, installed);
    if (!count) { // a desktop of our own starts without any
        for (const wchar_t* name : {L"00000422", L"00000409"})
            installed[count++] = LoadKeyboardLayoutW(name, 0);
    }
    const HKL original = GetKeyboardLayout(0);
    const QString file = copyOf("form.pdf", "keyboard.pdf");
    Window t(file);
    CHECK(t.ready());
    const HWND h = HWND(t.w.winId());
    const auto press = [&](UINT vk, bool control) {
        BYTE state[256]{};
        if (control)
            state[VK_CONTROL] = state[VK_LCONTROL] = 0x80;
        const LPARAM scan = LPARAM(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16 | 1;
        // Sent, not posted: handled before the made-up key state is taken back.
        SetKeyboardState(state);
        SendMessageW(h, WM_KEYDOWN, vk, scan);
        SendMessageW(h, WM_KEYUP, vk, scan | 0xC0000000);
        SetKeyboardState(std::array<BYTE, 256>{}.data());
        QCoreApplication::processEvents();
    };
    for (int i = 0; i < count; ++i) {
        ActivateKeyboardLayout(installed[i], 0);
        t.settle(100);
        const int language = LOWORD(quintptr(GetKeyboardLayout(0)));
        const int before = g_failures;
        t.clickName();
        CHECK(until([&] { return t.view->fieldFocused(); }));
        for (int round = 0; round < 5; ++round) {
            press('A', true); // select everything
            press('Q', false);
            press('S', false);
            CHECK(until([&] { return t.dirty(); }, 1000));
            const QString text = t.fieldText();
            if (!round)
                std::printf("    layout %04x typed '%s'\n", language, qUtf8Printable(text));
            CHECK(text.size() == 2);
            press('X', true);
            press('V', true); // at once: the text just cut
            press('Z', true);
            press('Y', true);
            CHECK(t.fieldText() == text);
            press('S', true);
            CHECK(until([&] { return !t.dirty(); }, 2000));
        }
        press('F', true);
        CHECK(t.w.findChild<QLineEdit*>() && until([&] { return !t.view->hasFocus(); }, 1000));
        press(VK_ESCAPE, false);
        CHECK(until([&] { return t.view->hasFocus(); }, 1000));
        const double zoom = t.view->zoom();
        press(VK_OEM_PLUS, true);
        CHECK(t.view->zoom() > zoom);
        press(VK_OEM_MINUS, true);
        press('1', true);
        CHECK(t.view->zoomMode() == ZoomMode::FitWidth);
        std::printf("    layout %04x: %s\n", language, g_failures == before ? "ok" : "FAILED");
        if (!t.w.isActiveWindow())
            std::printf("    another window came to the front: do not use the PC during this test\n");
    }
    ActivateKeyboardLayout(original, 0);
}

const std::map<std::string, void (*)()> kTests{
    {"other_keyboard", otherKeyboard},
    {"placement", windowPlacement},
    {"save_after_choice", saveAfterChoice},
    {"look_only", lookOnly},
    {"failed_save", failedSaveOffersAnotherName},
    {"type_while_saving", typeWhileSaving},
    {"undo_after_save", undoAfterSave},
    {"close_after_dropdown", closeAfterDropDown},
    {"close_after_list", closeAfterList},
    {"close_after_check", closeAfterCheck},
    {"rotate_during_search", rotateDuringSearch},
    {"link_text", linkText},
    {"paste_spaces", pasteKeepsSpaces},
    {"about", aboutBox},
    {"clipboard", clipboardText},
    {"store_pictures", storePictures},
    {"menu_state", menuState},
    {"themes", themes},
    {"languages", languageChoice},
    {"language_start", languageAtStart},
    {"errors_uk", errorsInUkrainian},
    {"narrow_window", narrowWindow},
    {"full_screen", fullScreen},
    {"alt_key", altIsNotText},
    {"type_ahead", typeAhead},
    {"type_after_tab", typeAfterTab},
    {"last_page", lastPageNumber},
    {"empty_document", emptyDocument},
    {"close_while_printing", closeWhilePrinting},
    {"square_rotation", squareRotation},
};

} // namespace

int main(int argc, char** argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    QApplication::setStyle("Fusion");
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    const QStringList args = QCoreApplication::arguments();
    g_fixtures = args.value(1);
    g_scratch = args.value(2);
    QDir().mkpath(g_scratch);
    // Whatever the language of this PC is, the tests look for English texts.
    QSettings(g_scratch + "/window_test.ini", QSettings::IniFormat).setValue("view/language", "en");
    QStringList names = args.mid(3);
    if (names.isEmpty()) {
        for (const auto& [name, f] : kTests)
            names << QString::fromStdString(name);
    }
    for (const QString& name : names) {
        const auto it = kTests.find(name.toStdString());
        if (it == kTests.end()) {
            std::printf("unknown test %s\n", qUtf8Printable(name));
            ++g_failures;
            continue;
        }
        const int before = g_failures;
        std::printf("%s ...\n", qUtf8Printable(name));
        std::fflush(stdout);
        it->second();
        std::printf("%s %s\n", g_failures == before ? "ok    " : "FAILED", qUtf8Printable(name));
        std::fflush(stdout);
    }
    return g_failures ? 1 : 0;
}
