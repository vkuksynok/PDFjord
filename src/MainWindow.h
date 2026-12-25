#pragma once
#include "PdfEngine.h"
#include "Theme.h"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <vector>

class PdfView;
class QAction;
class QLabel;
class QLineEdit;
class QMenu;
class QMenuBar;
class QSettings;
class QSplitter;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

class MainWindow : public QWidget {
    Q_OBJECT
public:
    MainWindow(PdfEngine* engine, QSettings* settings, const ViewHint& hint, const QString& path);

    // Window size and zoom of the last session; read before Qt starts.
    struct Saved {
        QRect geometry{QPoint(-1, -1), QSize(1100, 900)};
        bool maximized = false;
        ViewHint hint;
    };
    static Saved load(QSettings& settings);

    // Where the next window goes: a little beside the `others` that are open,
    // and always completely on the screen, title bar included.
    static QRect placement(const QRect& saved, int others, const QRect& screen);

protected:
    void closeEvent(QCloseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    void buildMenus();
    void buildToolbar();
    void buildStatusBar();
    void buildFindBar();
    void fitToolbar();
    void setMenuState(QMenu* menu, bool open);
    void fillThemes(QMenu* menu);
    void chooseTheme(ThemeChoice choice);
    void fillLanguages(QMenu* menu);
    void chooseLanguage(const QString& code);
    // Texts of the window are set in here, so that another language can set them again.
    template <class F>
    void say(F f)
    {
        f();
        m_texts.emplace_back(std::move(f));
    }
    void popUp(QMenu& menu, QWidget* above);
    void about();
    void openDialog();
    void openPath(const QString& path);
    void loadHere(const QString& path);
    void save();
    void saveAs();
    void writeTo(const QString& path);
    void print();
    void showFind();
    void hideFind();
    void updateFindInfo();
    void toggleOutline();
    void toggleFullScreen();

    void onOpened(const DocInfo& info);
    void onOpenFailed(OpenError error, const QString& detail);
    void onSaved(bool ok, const QString& path, const QString& error, qint64 mtime);
    void onUri(const QString& uri);
    void setDirty(bool dirty);
    void finishInput();
    void updateTitle();
    void updateZoomText();
    enum MessageKind { Info, Warning };
    void message(const QString& text, int ms = 4000, MessageKind kind = Info);
    void clearMessage();
    void placeMessage();
    void rememberRecent(const QString& path);

    PdfEngine* m_engine;
    QSettings* m_settings;
    PdfView* m_view;
    QString m_path;
    qint64 m_modifiedTime = 0;
    bool m_dirty = false;
    bool m_hasForm = false;
    bool m_closeAfterSave = false;
    bool m_printing = false;
    bool m_closeAfterPrint = false;
    int m_passwordTries = 0;

    QMenuBar* m_menuBar;
    QWidget *m_toolbar, *m_statusBar;
    QSplitter* m_split;
    QToolButton *m_saveButton, *m_printButton, *m_outlineButton, *m_fitWidthButton, *m_fitPageButton;
    QToolButton *m_zoomText, *m_themeButton;
    std::vector<QToolButton*> m_labelled; // lose their text when the window is narrow
    int m_fullToolbarWidth = 0;
    QAction *m_saveAction, *m_printAction, *m_outlineAction, *m_fitWidthAction, *m_fitPageAction;
    QList<QAction*> m_documentActions; // of no use without a document
    ThemeChoice m_themeChoice;
    std::vector<std::function<void()>> m_texts;
    QLineEdit* m_pageEdit;
    QLabel* m_pageCount;
    QWidget* m_outlinePanel = nullptr;
    QTreeWidget* m_outline = nullptr;
    QTreeWidgetItem* m_noBookmarks = nullptr;
    QWidget* m_findBar = nullptr;
    QLineEdit* m_findEdit = nullptr;
    QToolButton* m_findCase = nullptr;
    QLabel* m_findInfo = nullptr;
    struct {
        int current = 0, total = 0;
        bool finished = false;
    } m_found;
    QTimer m_findTimer;
    QString m_messageText;
    QLabel *m_message, *m_formInfo;
    QLabel* m_notice; // takes the place of the status bar in full screen
    QTimer m_messageTimer;
};
