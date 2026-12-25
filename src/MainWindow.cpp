#include "MainWindow.h"

#include "Icons.h"
#include "Language.h"
#include "PdfView.h"
#include "Shell.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QStyle>
#include <QStyleHints>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>

// The engine reports in English, or in the words of Windows, which stay as they are.
static QString fromEngine(const QString& text)
{
    return QCoreApplication::translate("PdfEngine", text.toUtf8().constData());
}

MainWindow::Saved MainWindow::load(QSettings& s)
{
    Saved v;
    v.geometry = s.value("window/geometry", v.geometry).toRect();
    v.maximized = s.value("window/maximized", false).toBool();
    v.hint.viewport = s.value("view/size").toSize();
    v.hint.pxPerPt = s.value("view/pxPerPt", v.hint.pxPerPt).toDouble();
    v.hint.mode = s.value("view/fitPage", false).toBool() ? ZoomMode::FitPage : ZoomMode::FitWidth;
    return v;
}

QRect MainWindow::placement(const QRect& saved, int others, const QRect& screen)
{
    const QRect area = screen.adjusted(8, 40, -8, -8); // the title bar is above the window's own area
    QRect g(saved.topLeft(), saved.size().boundedTo(area.size()));
    if (saved.x() < 0 && saved.y() < 0)
        g.moveCenter(area.center());
    // Past the edge it continues from the other side.
    const auto place = [others](int from, int room, int at) {
        const int x = std::clamp(at - from, 0, room) + 26 * others;
        return from + (x <= room ? x : x % (room + 1));
    };
    g.moveTo(place(area.left(), area.width() - g.width(), g.left()),
             place(area.top(), area.height() - g.height(), g.top()));
    return g;
}

MainWindow::MainWindow(PdfEngine* engine, QSettings* settings, const ViewHint& hint, const QString& path)
    : m_engine(engine), m_settings(settings), m_view(new PdfView(engine, hint)), m_path(path)
{
    // For Qt::Window, Qt's Windows plugin first asks Direct3D about the graphics
    // card (a workaround for OpenGL windows). That loads the whole display
    // driver, about 150 ms. The Dialog type skips it; the frame is the same.
    setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint
                   | Qt::WindowCloseButtonHint);
    setAcceptDrops(true);
    applyLanguage(settings->value("view/language").toString());
    m_themeChoice = themeFromSetting(settings->value("view/theme").toString());
    applyTheme(m_themeChoice);
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        chooseTheme(m_themeChoice);
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    buildMenus();
    layout->setMenuBar(m_menuBar);
    buildToolbar();
    layout->addWidget(m_toolbar);
    m_split = new QSplitter;
    m_split->setChildrenCollapsible(false);
    m_split->setHandleWidth(1);
    m_split->addWidget(m_view);
    layout->addWidget(m_split, 1);
    buildStatusBar();
    layout->addWidget(m_statusBar);

    m_notice = new QLabel(this);
    m_notice->setObjectName("notice");
    m_notice->setTextFormat(Qt::PlainText);
    m_notice->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_notice->hide();
    m_messageTimer.setSingleShot(true);
    connect(&m_messageTimer, &QTimer::timeout, this, &MainWindow::clearMessage);

    connect(m_view, &PdfView::opened, this, &MainWindow::onOpened);
    // Queued: these open dialogs, which must not run inside the engine callback.
    connect(m_view, &PdfView::openFailed, this, &MainWindow::onOpenFailed, Qt::QueuedConnection);
    connect(m_view, &PdfView::saved, this, &MainWindow::onSaved, Qt::QueuedConnection);
    connect(m_view, &PdfView::dirtyChanged, this, &MainWindow::setDirty);
    connect(m_view, &PdfView::zoomChanged, this, &MainWindow::updateZoomText);
    connect(m_view, &PdfView::uriActivated, this, &MainWindow::onUri);
    connect(m_view, &PdfView::currentPageChanged, this, [this](int page) {
        if (!m_pageEdit->hasFocus())
            m_pageEdit->setText(QString::number(page + 1));
    });
    connect(m_view, &PdfView::hoverText, this, [this, last = QString()](const QString& t) mutable {
        if (t == last)
            return;
        last = t;
        if (t.isEmpty())
            clearMessage();
        else
            message(t, 60000);
    });
    connect(m_view, &PdfView::printProgress, this, [this](int done, int total, const QString& error) {
        m_printing = error.isEmpty() && done < total;
        if (!error.isEmpty())
            QMessageBox::warning(this, tr("Print"), fromEngine(error));
        else if (total == 0) // the user changed their mind
            clearMessage();
        else
            message(m_printing ? tr("Printing page %1 of %2…").arg(done + 1).arg(total) : tr("Sent to the printer"));
        if (!m_printing && m_closeAfterPrint)
            close();
    }, Qt::QueuedConnection);

    m_pageEdit->setEnabled(false);
    m_saveButton->setEnabled(false);
    m_printButton->setEnabled(false);
    updateTitle();
    updateZoomText();
    m_view->setFocus();
}

// ------------------------------------------------------------------- controls

void MainWindow::buildMenus()
{
    m_menuBar = new QMenuBar(this);
    const auto menu = [this](const char* title) {
        QMenu* m = m_menuBar->addMenu(QString());
        say([=] { m->setTitle(tr(title)); });
        connect(m, &QMenu::aboutToShow, this, [this, m] { setMenuState(m, true); });
        connect(m, &QMenu::aboutToHide, this, [this, m] { setMenuState(m, false); });
        return m;
    };
    // %1 in a text is the name of the program.
    const auto add = [this](QMenu* menu, const char* text, const QList<QKeySequence>& keys, auto&& f) {
        auto* a = new QAction(this);
        say([=] { a->setText(tr(text).replace(QStringLiteral("%1"), QStringLiteral(APP_NAME))); });
        a->setShortcuts(keys);
        connect(a, &QAction::triggered, this, f);
        menu->addAction(a);
        addAction(a); // the keys also work in full screen, where the menu bar is hidden
        return a;
    };
    const auto addForDocument = [&](QMenu* menu, const char* text, const QList<QKeySequence>& keys, auto&& f) {
        QAction* a = add(menu, text, keys, f);
        m_documentActions << a;
        return a;
    };
    // Editing keys belong to the page; text boxes of the window keep theirs.
    const auto addForPage = [this](QMenu* menu, const char* text, const char* keys, auto method) {
        auto* a = new QAction(m_view);
        say([=] { a->setText(tr(text)); });
        a->setShortcut(QKeySequence(keys));
        a->setShortcutContext(Qt::WidgetShortcut);
        connect(a, &QAction::triggered, m_view, method);
        menu->addAction(a);
        m_view->addAction(a);
        m_documentActions << a;
    };

    QMenu* file = menu(QT_TR_NOOP("&File"));
    add(file, QT_TR_NOOP("&Open…"), {QKeySequence("Ctrl+O")}, [this] { openDialog(); });
    QMenu* recent = file->addMenu(QString());
    say([=] { recent->setTitle(tr("Open &Recent")); });
    connect(recent, &QMenu::aboutToShow, this, [this, recent] {
        recent->clear();
        const QStringList files = m_settings->value("recent").toStringList();
        for (const QString& f : files) // a single & would underline the next letter
            recent->addAction(QDir::toNativeSeparators(f).replace(u'&', QStringLiteral("&&")), this,
                              [this, f] { openPath(f); });
        if (files.isEmpty())
            recent->addAction(tr("Nothing yet"))->setEnabled(false);
    });
    file->addSeparator();
    m_saveAction = add(file, QT_TR_NOOP("&Save"), {QKeySequence("Ctrl+S")}, [this] { save(); });
    addForDocument(file, QT_TR_NOOP("Save &As…"), {QKeySequence("Ctrl+Shift+S")}, [this] { saveAs(); });
    file->addSeparator();
    m_printAction = add(file, QT_TR_NOOP("&Print…"), {QKeySequence("Ctrl+P")}, [this] { print(); });
    file->addSeparator();
    add(file, QT_TR_NOOP("&Make %1 the Default PDF Viewer…"), {}, [this] {
        if (Win::registerAsPdfViewer())
            message(tr("In the Windows settings, choose %1 for .pdf files").arg(QStringLiteral(APP_NAME)), 10000);
        else
            QMessageBox::warning(this, QStringLiteral(APP_NAME), tr("Windows did not accept the registration."));
    });
    file->addSeparator();
    add(file, QT_TR_NOOP("&Close"), {QKeySequence("Ctrl+W"), QKeySequence("Ctrl+Q")}, [this] { close(); });

    QMenu* edit = menu(QT_TR_NOOP("&Edit"));
    addForPage(edit, QT_TR_NOOP("&Undo"), "Ctrl+Z", &PdfView::undo);
    addForPage(edit, QT_TR_NOOP("&Redo"), "Ctrl+Y", &PdfView::redo);
    edit->addSeparator();
    addForPage(edit, QT_TR_NOOP("Cu&t"), "Ctrl+X", &PdfView::cut);
    addForPage(edit, QT_TR_NOOP("&Copy"), "Ctrl+C", &PdfView::copy);
    addForPage(edit, QT_TR_NOOP("&Paste"), "Ctrl+V", &PdfView::paste);
    addForPage(edit, QT_TR_NOOP("Select &All"), "Ctrl+A", &PdfView::selectAll);
    edit->addSeparator();
    addForDocument(edit, QT_TR_NOOP("&Find…"), {QKeySequence("Ctrl+F")}, [this] { showFind(); });
    addForDocument(edit, QT_TR_NOOP("Find &Next"), {QKeySequence("F3")}, [this] { m_view->findNext(1); });
    addForDocument(edit, QT_TR_NOOP("Find Pre&vious"), {QKeySequence("Shift+F3")}, [this] { m_view->findNext(-1); });

    QMenu* view = menu(QT_TR_NOOP("&View"));
    m_outlineAction = addForDocument(view, QT_TR_NOOP("&Bookmarks"), {QKeySequence("F4")}, [this] { toggleOutline(); });
    view->addSeparator();
    addForDocument(view, QT_TR_NOOP("Zoom &In"), {QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")},
                   [this] { m_view->zoomStep(1); });
    addForDocument(view, QT_TR_NOOP("Zoom &Out"), {QKeySequence("Ctrl+-")}, [this] { m_view->zoomStep(-1); });
    addForDocument(view, QT_TR_NOOP("&Actual Size"), {QKeySequence("Ctrl+0")}, [this] { m_view->setZoom(1); });
    m_fitWidthAction = addForDocument(view, QT_TR_NOOP("Fit &Width"), {QKeySequence("Ctrl+1")},
                                      [this] { m_view->setZoomMode(ZoomMode::FitWidth); });
    m_fitPageAction = addForDocument(view, QT_TR_NOOP("Fit &Page"), {QKeySequence("Ctrl+2")},
                                     [this] { m_view->setZoomMode(ZoomMode::FitPage); });
    view->addSeparator();
    addForDocument(view, QT_TR_NOOP("&Rotate Right"), {QKeySequence("Ctrl+R")}, [this] { m_view->rotateBy(1); });
    addForDocument(view, QT_TR_NOOP("Rotate &Left"), {QKeySequence("Ctrl+Shift+R")}, [this] { m_view->rotateBy(-1); });
    view->addSeparator();
    QMenu* themes = view->addMenu(QString());
    say([=, this] {
        themes->setTitle(tr("&Theme"));
        fillThemes(themes);
    });
    connect(themes, &QMenu::aboutToShow, this, [=, this] { fillThemes(themes); });
    QMenu* language = view->addMenu(QString());
    say([=, this] {
        language->setTitle(tr("Lan&guage"));
        fillLanguages(language);
    });
    add(view, QT_TR_NOOP("&Full Screen"), {QKeySequence("F11")}, [this] { toggleFullScreen(); });
    for (QAction* a : {m_outlineAction, m_fitWidthAction, m_fitPageAction})
        a->setCheckable(true);

    QMenu* go = menu(QT_TR_NOOP("&Go"));
    addForDocument(go, QT_TR_NOOP("&Previous Page"), {}, [this] { m_view->goTo(m_view->currentPage() - 1, 0, false); });
    addForDocument(go, QT_TR_NOOP("&Next Page"), {}, [this] { m_view->goTo(m_view->currentPage() + 1, 0, false); });
    addForDocument(go, QT_TR_NOOP("&Go to Page…"), {QKeySequence("Ctrl+G")}, [this] {
        m_pageEdit->setFocus();
        m_pageEdit->selectAll();
    });
    addForDocument(go, QT_TR_NOOP("&Back"), {}, [this] { m_view->goBack(); });

    add(menu(QT_TR_NOOP("&Help")), QT_TR_NOOP("&About %1"), {}, [this] { about(); });
}

// Entries are grey only while the menu is open. Their keys always stay alive:
// Ctrl+S has to work even if the engine has not reported the last change yet.
void MainWindow::setMenuState(QMenu* menu, bool open)
{
    const QList<QAction*> actions = menu->actions();
    if (open && actions.contains(m_saveAction))
        finishInput();
    const bool doc = m_view->hasDocument();
    for (QAction* a : actions) {
        if (m_documentActions.contains(a))
            a->setEnabled(!open || doc);
    }
    m_saveAction->setEnabled(!open || (doc && m_dirty));
    m_printAction->setEnabled(!open || (doc && !m_printing));
    m_outlineAction->setChecked(m_outlinePanel && m_outlinePanel->isVisible());
    m_fitWidthAction->setChecked(m_view->zoomMode() == ZoomMode::FitWidth);
    m_fitPageAction->setChecked(m_view->zoomMode() == ZoomMode::FitPage);
}

// A list of alternatives, of which the present one is ticked.
template <class T>
static void fillChoices(QMenu* menu, const std::vector<std::pair<QString, T>>& all, const T& now, auto choose)
{
    menu->clear();
    delete menu->findChild<QActionGroup*>();
    auto* group = new QActionGroup(menu);
    for (const auto& [name, value] : all) {
        QAction* a = menu->addAction(name, menu, [choose, v = value] { choose(v); });
        a->setCheckable(true);
        a->setChecked(value == now);
        group->addAction(a);
    }
}

void MainWindow::fillThemes(QMenu* menu)
{
    fillChoices<ThemeChoice>(menu,
                             {{tr("Same as &Windows"), ThemeChoice::System},
                              {tr("&Daylight"), ThemeChoice::Light},
                              {tr("&Midnight"), ThemeChoice::Dark}},
                             m_themeChoice, [this](ThemeChoice c) { chooseTheme(c); });
}

void MainWindow::fillLanguages(QMenu* menu)
{
    std::vector<std::pair<QString, QString>> all{{tr("Same as &Windows"), QStringLiteral("system")}};
    for (const auto& [code, name] : languages())
        all.emplace_back(name, code);
    const QString now = m_settings->value("view/language", QStringLiteral("system")).toString();
    // Queued: the change fills this very menu again.
    fillChoices<QString>(menu, all, now, [this](const QString& code) {
        QMetaObject::invokeMethod(this, [this, code] { chooseLanguage(code); }, Qt::QueuedConnection);
    });
}

void MainWindow::chooseLanguage(const QString& code)
{
    m_settings->setValue("view/language", code);
    applyLanguage(code);
    for (const auto& text : m_texts)
        text();
    updateTitle();
    clearMessage();
    for (QToolButton* b : m_labelled)
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_toolbar->setMinimumWidth(1);
    fitToolbar(); // the new words have other widths
}

void MainWindow::chooseTheme(ThemeChoice choice)
{
    if (std::exchange(m_themeChoice, choice) != choice)
        m_settings->setValue("view/theme", themeToSetting(choice));
    applyTheme(choice);
    m_themeButton->setText(tr(theme().name));
}

void MainWindow::buildToolbar()
{
    m_toolbar = new QWidget;
    m_toolbar->setObjectName("toolbar");
    auto* row = new QHBoxLayout(m_toolbar);
    row->setContentsMargins(6, 5, 6, 5);
    row->setSpacing(3);

    const auto button = [&](Glyph g, const char* text, const char* tip, auto&& slot) {
        auto* b = new QToolButton;
        b->setIcon(glyphIcon(g));
        b->setIconSize({16, 16});
        b->setAutoRaise(true);
        say([=] { b->setToolTip(tr(tip)); });
        b->setFocusPolicy(Qt::NoFocus);
        if (text) {
            say([=] { b->setText(u' ' + tr(text)); }); // some air after the icon
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            m_labelled.push_back(b);
        }
        connect(b, &QToolButton::clicked, this, slot);
        row->addWidget(b);
        return b;
    };
    const auto separator = [&] {
        auto* line = new QWidget;
        line->setObjectName("separator");
        line->setFixedSize(1, 24);
        row->addSpacing(5);
        row->addWidget(line);
        row->addSpacing(5);
    };

    button(Glyph::Open, QT_TR_NOOP("Open"), QT_TR_NOOP("Open (Ctrl+O)"), [this] { openDialog(); });
    m_saveButton = button(Glyph::Save, QT_TR_NOOP("Save"), QT_TR_NOOP("Save (Ctrl+S)"), [this] { save(); });
    m_printButton = button(Glyph::Print, QT_TR_NOOP("Print"), QT_TR_NOOP("Print (Ctrl+P)"), [this] { print(); });
    separator();
    m_outlineButton = button(Glyph::Outline, QT_TR_NOOP("Bookmarks"), QT_TR_NOOP("Bookmarks (F4)"), [this] { toggleOutline(); });
    m_outlineButton->setCheckable(true);
    separator();
    button(Glyph::Previous, nullptr, QT_TR_NOOP("Previous page"), [this] { m_view->goTo(m_view->currentPage() - 1, 0, false); });
    button(Glyph::Next, nullptr, QT_TR_NOOP("Next page"), [this] { m_view->goTo(m_view->currentPage() + 1, 0, false); });
    m_pageEdit = new QLineEdit;
    m_pageEdit->setFixedWidth(52);
    m_pageEdit->setAlignment(Qt::AlignRight);
    m_pageEdit->setFocusPolicy(Qt::ClickFocus);
    say([this] { m_pageEdit->setToolTip(tr("Go to page (Ctrl+G)")); });
    connect(m_pageEdit, &QLineEdit::returnPressed, this, [this] {
        bool ok;
        const int page = m_pageEdit->text().toInt(&ok);
        if (ok)
            m_view->goTo(std::clamp(page, 1, std::max(1, m_view->pageCount())) - 1);
        m_view->setFocus();
        m_pageEdit->setText(QString::number(m_view->currentPage() + 1));
    });
    row->addWidget(m_pageEdit);
    auto* leave = new QAction(m_pageEdit);
    leave->setShortcut(Qt::Key_Escape);
    leave->setShortcutContext(Qt::WidgetShortcut);
    connect(leave, &QAction::triggered, this, [this] {
        m_view->setFocus();
        m_pageEdit->setText(QString::number(m_view->currentPage() + 1));
    });
    m_pageEdit->addAction(leave);
    m_pageCount = new QLabel;
    row->addWidget(m_pageCount);
    separator();
    button(Glyph::ZoomOut, nullptr, QT_TR_NOOP("Zoom out (Ctrl+-)"), [this] { m_view->zoomStep(-1); });
    button(Glyph::ZoomIn, nullptr, QT_TR_NOOP("Zoom in (Ctrl++)"), [this] { m_view->zoomStep(1); });
    const auto fit = [this](ZoomMode mode) {
        m_view->setZoomMode(mode);
        updateZoomText(); // the click has flipped the button
    };
    m_fitWidthButton
        = button(Glyph::FitWidth, QT_TR_NOOP("Fit Width"), QT_TR_NOOP("Fit width (Ctrl+1)"), [fit] { fit(ZoomMode::FitWidth); });
    m_fitPageButton
        = button(Glyph::FitPage, QT_TR_NOOP("Fit Page"), QT_TR_NOOP("Fit page (Ctrl+2)"), [fit] { fit(ZoomMode::FitPage); });
    m_fitWidthButton->setCheckable(true);
    m_fitPageButton->setCheckable(true);
    separator();
    button(Glyph::Find, QT_TR_NOOP("Find"), QT_TR_NOOP("Find (Ctrl+F)"), [this] { showFind(); });
    row->addStretch(1);
    m_toolbar->setMinimumWidth(1); // see fitToolbar()
}

// In a narrow window the buttons show only their icons.
void MainWindow::fitToolbar()
{
    const auto label = [this](bool on) {
        for (QToolButton* b : m_labelled)
            b->setToolButtonStyle(on ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
    };
    const bool labelled = m_labelled.front()->toolButtonStyle() != Qt::ToolButtonIconOnly;
    if (labelled)
        m_fullToolbarWidth = m_toolbar->sizeHint().width();
    if (labelled == (width() >= m_fullToolbarWidth))
        return;
    label(!labelled);
    m_toolbar->setMinimumWidth(labelled ? m_toolbar->sizeHint().width() : 1);
}

void MainWindow::buildStatusBar()
{
    m_statusBar = new QWidget;
    m_statusBar->setObjectName("statusbar");
    auto* row = new QHBoxLayout(m_statusBar);
    row->setContentsMargins(4, 3, 6, 3);
    row->setSpacing(3);
    m_message = new QLabel;
    m_message->setTextFormat(Qt::PlainText); // shows addresses from the document: no markup
    m_message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_message, 1);
    m_formInfo = new QLabel;
    say([this] { m_formInfo->setText(tr("Fillable form")); });
    m_formInfo->setObjectName("form");
    m_formInfo->hide();
    row->addWidget(m_formInfo);

    const auto button = [&](const char* tip, auto&& slot) {
        auto* b = new QToolButton;
        b->setIcon(glyphIcon(Glyph::Down));
        b->setIconSize({10, 10});
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setLayoutDirection(Qt::RightToLeft); // the arrow comes after the text
        b->setAutoRaise(true);
        say([=] { b->setToolTip(tr(tip)); });
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, slot);
        row->addWidget(b);
        return b;
    };
    m_zoomText = button(QT_TR_NOOP("Zoom"), [this] {
        QMenu menu;
        for (const int percent : {50, 75, 100, 125, 150, 200, 300, 400})
            menu.addAction(QString::number(percent) + u'%', this, [this, percent] { m_view->setZoom(percent / 100.); });
        menu.addSeparator();
        menu.addAction(m_fitWidthAction);
        menu.addAction(m_fitPageAction);
        popUp(menu, m_zoomText);
    });
    m_themeButton = button(QT_TR_NOOP("Theme"), [this] {
        QMenu menu;
        fillThemes(&menu);
        popUp(menu, m_themeButton);
    });
    say([this] { m_themeButton->setText(tr(theme().name)); });
}

void MainWindow::popUp(QMenu& menu, QWidget* above)
{
    const QSize size = menu.sizeHint();
    menu.exec(above->mapToGlobal(QPoint(above->width() - size.width(), -size.height())));
}

void MainWindow::about()
{
    QMessageBox::about(this, tr("About %1").arg(QStringLiteral(APP_NAME)),
                       tr("<b>%1</b> %2<p>A fast PDF reader that fills in forms.</p>"
                          "<p>Pages are drawn by PDFium (BSD and Apache licenses).<br>"
                          "The interface uses Qt %3 (LGPL v3).</p>"
                          "<p>Author: %4<br>© 2026 %4</p>"
                          "<p>Free software under the GNU GPL v3, without any warranty.<br>"
                          "The license texts are in the folder of the program.</p>")
                           .arg(QStringLiteral(APP_NAME), QStringLiteral(APP_VERSION),
                                QString::fromLatin1(qVersion()), QStringLiteral(APP_AUTHOR)));
}

void MainWindow::message(const QString& text, int ms, MessageKind kind)
{
    m_messageText = text;
    for (QLabel* l : {m_message, m_notice}) {
        if (l->property("warning").toBool() != (kind == Warning)) {
            l->setProperty("warning", kind == Warning);
            l->style()->unpolish(l);
            l->style()->polish(l);
        }
    }
    m_notice->setText(text);
    m_notice->setVisible(isFullScreen());
    placeMessage();
    m_messageTimer.start(ms);
}

// Without news the status bar shows where the file is: windows of files with
// the same name are easy to mix up.
void MainWindow::clearMessage()
{
    message(m_path.isEmpty() ? QString() : QDir::toNativeSeparators(QFileInfo(m_path).path()), 0);
    m_messageTimer.stop();
    m_notice->hide();
}

void MainWindow::placeMessage()
{
    m_statusBar->layout()->activate(); // its neighbours may have changed
    m_message->setText(m_message->fontMetrics().elidedText(m_messageText, Qt::ElideMiddle, m_message->width() - 18));
    if (m_notice->isHidden())
        return;
    m_notice->resize(std::min(m_notice->sizeHint().width(), width() - 40), m_notice->sizeHint().height());
    m_notice->move(12, height() - m_notice->height() - 12);
    m_notice->raise();
}

void MainWindow::resizeEvent(QResizeEvent*)
{
    fitToolbar();
    layout()->activate(); // the message is cut to the new width
    placeMessage();
}

void MainWindow::updateTitle()
{
    setWindowModified(m_dirty);
    setWindowTitle(m_path.isEmpty() ? QStringLiteral(APP_NAME)
                                    : QFileInfo(m_path).fileName() + QStringLiteral("[*] – " APP_NAME));
    m_view->setPlaceholder(m_path.isEmpty() ? tr("Drop a PDF here, or press Ctrl+O") : QString());
}

void MainWindow::updateZoomText()
{
    m_zoomText->setText(QString::number(qRound(m_view->zoom() * 100)) + u'%');
    m_fitWidthButton->setChecked(m_view->zoomMode() == ZoomMode::FitWidth);
    m_fitPageButton->setChecked(m_view->zoomMode() == ZoomMode::FitPage);
}

void MainWindow::setDirty(bool dirty)
{
    if (m_dirty == dirty)
        return;
    m_dirty = dirty;
    m_saveButton->setEnabled(dirty);
    updateTitle();
}

// The engine may still be busy with the last clicks and keys. Whether there is
// something to save is certain only after that.
void MainWindow::finishInput()
{
    if (m_hasForm && !m_dirty) {
        m_engine->finishCommands(10000);
        m_engine->drain(m_view);
    }
}

void MainWindow::toggleFullScreen()
{
    const bool on = !isFullScreen();
    clearMessage();
    for (QWidget* w : {static_cast<QWidget*>(m_menuBar), m_toolbar, m_statusBar})
        w->setVisible(!on);
    setWindowState(windowState() ^ Qt::WindowFullScreen);
}

void MainWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && isFullScreen())
        toggleFullScreen();
    else
        QWidget::keyPressEvent(e);
}

// -------------------------------------------------------------------- opening

void MainWindow::openDialog()
{
    const QString dir = m_path.isEmpty() ? m_settings->value("lastDir").toString() : QFileInfo(m_path).path();
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Open PDF"), dir, tr("PDF files (*.pdf);;All files (*)"));
    for (const QString& f : files)
        openPath(f);
}

void MainWindow::openPath(const QString& path)
{
    if (Win::activateWindowFor(path))
        return;
    if (m_view->hasDocument() || !m_path.isEmpty())
        Win::openInNewWindow(path);
    else
        loadHere(path);
}

void MainWindow::loadHere(const QString& path)
{
    m_path = path;
    m_passwordTries = 0;
    Win::tagWindow(winId(), path);
    updateTitle();
    m_engine->open(path, {}, m_view->viewHint());
}

void MainWindow::onOpened(const DocInfo& info)
{
    m_modifiedTime = info.modifiedTime;
    m_hasForm = info.hasForm;
    m_dirty = false;
    m_pageEdit->setEnabled(true);
    m_printButton->setEnabled(true);
    m_saveButton->setEnabled(false);
    m_pageCount->setText(QStringLiteral(" / %1 ").arg(info.pageCount));
    m_formInfo->setVisible(info.hasForm && !info.dynamicXfa);
    fitToolbar(); // the number of pages needs room
    updateTitle();
    clearMessage();
    if (info.dynamicXfa)
        message(tr("This form uses Adobe's XFA format, which only Acrobat can fill in"), 60000, Warning);
    // Registry work can wait until the page is on screen.
    QTimer::singleShot(500, this, [this] { rememberRecent(m_path); });
}

void MainWindow::onOpenFailed(OpenError error, const QString& detail)
{
    const QString name = QFileInfo(m_path).fileName();
    if (error == OpenError::Password) {
        bool ok = false;
        const QString prompt = m_passwordTries++ ? tr("That password is not correct.\nPassword for %1:").arg(name)
                                                 : tr("%1 is protected.\nPassword:").arg(name);
        const QString password = QInputDialog::getText(this, tr("Password"), prompt, QLineEdit::Password, {}, &ok);
        if (ok) {
            m_engine->open(m_path, password, m_view->viewHint());
            return;
        }
    } else {
        const QString why = !detail.isEmpty() ? fromEngine(detail)
            : error == OpenError::Security           ? tr("It uses a protection method that is not supported.")
                                                     : tr("It is not a valid PDF file, or it is damaged.");
        QMessageBox::warning(this, QStringLiteral(APP_NAME), tr("%1 cannot be opened.\n%2").arg(name, why));
    }
    m_path.clear();
    Win::tagWindow(winId(), {});
    updateTitle();
}

void MainWindow::rememberRecent(const QString& path)
{
    if (path.isEmpty())
        return;
    QStringList files = m_settings->value("recent").toStringList();
    files.removeAll(path);
    files.prepend(path);
    m_settings->setValue("recent", files.mid(0, 12));
    m_settings->setValue("lastDir", QFileInfo(path).path());
}

void MainWindow::onUri(const QString& uri)
{
    QUrl url(uri, QUrl::TolerantMode);
    if (url.isRelative() && uri.startsWith(u"www.", Qt::CaseInsensitive))
        url = QUrl(QStringLiteral("http://") + uri, QUrl::TolerantMode);
    const QString scheme = url.scheme().toLower();
    if (scheme == u"http" || scheme == u"https" || scheme == u"mailto")
        QDesktopServices::openUrl(url);
    else
        message(tr("Blocked a link of an unusual type: %1").arg(uri));
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e)
{
    for (const QUrl& url : e->mimeData()->urls()) {
        if (url.isLocalFile())
            openPath(url.toLocalFile());
    }
}

// --------------------------------------------------------------------- saving

void MainWindow::save()
{
    finishInput();
    if (!m_view->hasDocument() || !m_dirty)
        return;
    if (!QFileInfo(m_path).isWritable() && QFileInfo::exists(m_path)) {
        QMessageBox::information(this, tr("Save"), tr("This file is read-only. Choose another name for your copy."));
        saveAs();
        return;
    }
    if (const qint64 now = Win::modifiedTime(m_path); now && now != m_modifiedTime) {
        if (QMessageBox::warning(this, tr("Save"),
                                 tr("Another program changed %1 after you opened it.\nReplace it with your version?")
                                     .arg(QFileInfo(m_path).fileName()),
                                 QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Save) {
            m_closeAfterSave = false;
            return;
        }
    }
    writeTo(m_path);
}

void MainWindow::saveAs()
{
    if (!m_view->hasDocument())
        return;
    QFileDialog dialog(this, tr("Save as"), QFileInfo(m_path).path(), tr("PDF files (*.pdf)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("pdf"));
    dialog.selectFile(QFileInfo(m_path).fileName());
    if (dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty())
        writeTo(dialog.selectedFiles().first());
    else
        m_closeAfterSave = false;
}

void MainWindow::writeTo(const QString& path)
{
    message(tr("Saving…"), 60000);
    m_engine->save(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()));
}

void MainWindow::onSaved(bool ok, const QString& path, const QString& error, qint64 mtime)
{
    if (!ok) {
        clearMessage();
        QMessageBox box(QMessageBox::Warning, tr("Save"),
                        tr("%1 was not saved.\n%2\n\nYour changes are still open in this window.")
                            .arg(QFileInfo(path).fileName(), fromEngine(error)),
                        QMessageBox::Cancel, this);
        QAbstractButton* other = box.addButton(tr("Save as…"), QMessageBox::AcceptRole);
        box.exec();
        if (box.clickedButton() == other)
            saveAs();
        else
            m_closeAfterSave = false;
        return;
    }
    const bool renamed = QDir::fromNativeSeparators(path) != QDir::fromNativeSeparators(m_path);
    m_path = path;
    m_modifiedTime = mtime;
    // Not setDirty(false): the engine reports that itself, in the right order
    // with anything typed while the file was being written.
    updateTitle();
    if (renamed) {
        Win::tagWindow(winId(), path);
        rememberRecent(QDir::fromNativeSeparators(path));
    }
    message(tr("Saved"));
    if (m_closeAfterSave)
        close();
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    finishInput();
    if (m_dirty) {
        QMessageBox box(QMessageBox::Question, QStringLiteral(APP_NAME),
                        tr("Save your changes to %1?").arg(QFileInfo(m_path).fileName()),
                        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
        box.setDefaultButton(QMessageBox::Save);
        const int answer = box.exec();
        if (answer != QMessageBox::Discard) {
            e->ignore();
            if (answer == QMessageBox::Save) {
                m_closeAfterSave = true;
                save();
            }
            return;
        }
        m_dirty = false;
    }
    if (m_printing) {
        m_closeAfterPrint = true;
        Win::tagWindow(winId(), {}); // opening the file again needs a new window
        hide();
        e->ignore();
        return;
    }
    const ViewHint hint = m_view->viewHint();
    if (!isFullScreen()) {
        m_settings->setValue("window/geometry", QRect(normalGeometry()));
        m_settings->setValue("window/maximized", isMaximized());
        if ((!m_outlinePanel || !m_outlinePanel->isVisible()) && (!m_findBar || !m_findBar->isVisible()))
            m_settings->setValue("view/size", hint.viewport);
        m_settings->setValue("view/pxPerPt", hint.pxPerPt);
    }
    // A one-off zoom belongs to this document only.
    if (m_view->hasDocument() && hint.mode != ZoomMode::Custom)
        m_settings->setValue("view/fitPage", hint.mode == ZoomMode::FitPage);
    e->accept();
    QApplication::quit();
}

void MainWindow::print()
{
    if (!m_view->hasDocument() || m_printing)
        return;
    m_engine->formLeave(); // print the text being typed, without the cursor
    QString error;
    auto choice = Win::choosePrinter(winId(), m_view->pageCount(), m_view->currentPage(), &error);
    if (!error.isEmpty())
        QMessageBox::warning(this, tr("Print"), error);
    if (!choice || choice->pages.empty())
        return;
    m_printing = true;
    message(tr("Printing…"), 60000);
    m_engine->print(choice->dc, QFileInfo(m_path).fileName(), std::move(choice->pages));
}

// --------------------------------------------------------- find and bookmarks

void MainWindow::buildFindBar()
{
    m_findBar = new QWidget;
    m_findBar->setObjectName("findbar");
    auto* row = new QHBoxLayout(m_findBar);
    row->setContentsMargins(8, 6, 8, 6);
    auto* label = new QLabel;
    say([=] { label->setText(tr("Find:")); });
    row->addWidget(label);
    m_findEdit = new QLineEdit;
    m_findEdit->setMaximumWidth(520);
    row->addWidget(m_findEdit, 1);
    const auto button = [&](const char* text, const char* tip, auto&& f) {
        auto* b = new QPushButton;
        say([=] {
            b->setText(tr(text));
            b->setToolTip(tr(tip));
        });
        b->setAutoDefault(false); // Enter belongs to the text box
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, f);
        row->addWidget(b);
    };
    button(QT_TR_NOOP("Previous"), QT_TR_NOOP("Previous match (Shift+F3)"), [this] { m_view->findNext(-1); });
    button(QT_TR_NOOP("Next"), QT_TR_NOOP("Next match (F3)"), [this] { m_view->findNext(1); });
    m_findCase = new QToolButton;
    m_findCase->setObjectName("toggle");
    say([this] { m_findCase->setText(tr("Match Case")); });
    m_findCase->setCheckable(true);
    m_findCase->setFocusPolicy(Qt::NoFocus);
    row->addWidget(m_findCase);
    row->addSpacing(6);
    m_findInfo = new QLabel;
    row->addWidget(m_findInfo);
    row->addStretch(1);
    button(QT_TR_NOOP("Close"), QT_TR_NOOP("Close (Esc)"), [this] { hideFind(); });
    static_cast<QVBoxLayout*>(layout())->insertWidget(2, m_findBar); // below the page

    m_findTimer.setSingleShot(true);
    m_findTimer.setInterval(120);
    const auto start = [this] { m_view->find(m_findEdit->text(), m_findCase->isChecked()); };
    connect(&m_findTimer, &QTimer::timeout, this, start);
    connect(m_findEdit, &QLineEdit::textChanged, &m_findTimer, qOverload<>(&QTimer::start));
    connect(m_findCase, &QToolButton::toggled, this, start);
    connect(m_findEdit, &QLineEdit::returnPressed, this, [this, start] {
        if (m_findTimer.isActive()) {
            m_findTimer.stop();
            start();
        } else {
            m_view->findNext(QApplication::keyboardModifiers() & Qt::ShiftModifier ? -1 : 1);
        }
    });
    auto* esc = new QAction(m_findBar);
    esc->setShortcut(Qt::Key_Escape);
    esc->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(esc, &QAction::triggered, this, &MainWindow::hideFind);
    m_findBar->addAction(esc);
    connect(m_view, &PdfView::searchChanged, this, [this](int current, int total, bool finished) {
        m_found = {current, total, finished};
        updateFindInfo();
    });
    say([this] { updateFindInfo(); });
}

void MainWindow::updateFindInfo()
{
    const auto [current, total, finished] = m_found;
    const bool nothing = !m_findEdit->text().isEmpty() && !total && finished;
    if (m_findInfo->property("warning").toBool() != nothing) {
        m_findInfo->setProperty("warning", nothing);
        m_findInfo->style()->unpolish(m_findInfo);
        m_findInfo->style()->polish(m_findInfo);
    }
    if (m_findEdit->text().isEmpty())
        m_findInfo->clear();
    else if (total)
        m_findInfo->setText(tr("%1 of %2%3").arg(current).arg(total).arg(finished ? "" : "…"));
    else
        m_findInfo->setText(finished ? tr("Not found") : tr("Searching…"));
}

void MainWindow::showFind()
{
    if (!m_view->hasDocument())
        return;
    if (!m_findBar)
        buildFindBar();
    const bool restart = !m_findBar->isVisible() && !m_findEdit->text().isEmpty();
    m_findBar->show();
    m_findEdit->setFocus();
    m_findEdit->selectAll();
    if (restart)
        m_findTimer.start();
}

void MainWindow::hideFind()
{
    m_findBar->hide();
    m_view->find({}, false);
    m_view->setFocus();
}

void MainWindow::toggleOutline()
{
    const bool show = m_view->hasDocument() && !(m_outlinePanel && m_outlinePanel->isVisible());
    m_outlineButton->setChecked(show);
    if (m_outlinePanel)
        m_outlinePanel->setVisible(show);
    if (!show || m_outlinePanel)
        return;
    // A header that looks like the active tab of MarkPad++.
    auto* tab = new QWidget;
    tab->setObjectName("tab");
    auto* tabRow = new QHBoxLayout(tab);
    tabRow->setContentsMargins(9, 5, 6, 5);
    auto* tabName = new QLabel;
    tabRow->addWidget(tabName);
    auto* closeButton = new QToolButton;
    say([=, this] {
        tabName->setText(tr("Bookmarks"));
        closeButton->setToolTip(tr("Close (F4)"));
        if (m_noBookmarks)
            m_noBookmarks->setText(0, tr("This document has no bookmarks"));
    });
    closeButton->setObjectName("tabClose");
    closeButton->setIcon(glyphIcon(Glyph::Close));
    closeButton->setIconSize({9, 9});
    closeButton->setFixedSize(16, 16);
    closeButton->setFocusPolicy(Qt::NoFocus);
    connect(closeButton, &QToolButton::clicked, this, &MainWindow::toggleOutline);
    tabRow->addWidget(closeButton);
    auto* tabs = new QWidget;
    tabs->setObjectName("tabs");
    auto* tabsRow = new QHBoxLayout(tabs);
    tabsRow->setContentsMargins(0, 0, 0, 0);
    tabsRow->addWidget(tab);
    tabsRow->addStretch(1);
    m_outlinePanel = new QWidget;
    auto* column = new QVBoxLayout(m_outlinePanel);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(tabs);
    m_outline = new QTreeWidget;
    m_outline->setHeaderHidden(true);
    m_outline->setFrameShape(QFrame::NoFrame);
    column->addWidget(m_outline, 1);
    m_split->insertWidget(0, m_outlinePanel);
    m_split->setStretchFactor(1, 1);
    m_split->setSizes({260, std::max(200, width() - 260)});
    const auto go = [this](QTreeWidgetItem* item) {
        if (item && item->data(0, Qt::UserRole).isValid() && item->data(0, Qt::UserRole).toInt() >= 0)
            m_view->follow({item->data(0, Qt::UserRole).toInt(), item->data(0, Qt::UserRole + 1).toDouble(),
                            item->data(0, Qt::UserRole + 2).toDouble()});
    };
    connect(m_outline, &QTreeWidget::itemClicked, this, go);
    connect(m_outline, &QTreeWidget::itemActivated, this, go);
    connect(m_view, &PdfView::outlineReady, this, [this](const std::vector<OutlineItem>& items) {
        m_outline->clear();
        m_noBookmarks = nullptr;
        std::vector<QTreeWidgetItem*> path;
        QList<QTreeWidgetItem*> top;
        for (const OutlineItem& i : items) {
            path.resize(std::min(path.size(), size_t(i.depth)));
            auto* item = path.empty() ? new QTreeWidgetItem : new QTreeWidgetItem(path.back());
            item->setText(0, i.title);
            item->setData(0, Qt::UserRole, i.to.page);
            item->setData(0, Qt::UserRole + 1, i.to.x);
            item->setData(0, Qt::UserRole + 2, i.to.y);
            if (path.empty())
                top.append(item);
            path.push_back(item);
        }
        if (top.isEmpty()) {
            m_noBookmarks = new QTreeWidgetItem({tr("This document has no bookmarks")});
            m_noBookmarks->setDisabled(true);
            top.append(m_noBookmarks);
        }
        m_outline->addTopLevelItems(top);
        if (top.size() == 1)
            top.first()->setExpanded(true);
    });
    m_engine->requestOutline();
}
