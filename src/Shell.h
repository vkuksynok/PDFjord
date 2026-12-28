#pragma once
#include <QPixmap>
#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

// Everything that talks to Windows directly.
namespace Win {

// Each document lives in its own process and window. These find the window
// that already shows a file, so opening it twice brings that one forward.
bool activateWindowFor(const QString& path);
void tagWindow(WId window, const QString& path);
int windowCount();

void openInNewWindow(const QString& path);

// `window` is one of our own.
QString clipboardText(WId window);
void setClipboardText(WId window, const QString& text);
qint64 modifiedTime(const QString& path);

struct PrintChoice {
    void* dc = nullptr;
    std::vector<int> pages;
};
// Nothing when the user cancels, or when printing is impossible: see `error`.
std::optional<PrintChoice> choosePrinter(WId owner, int pageCount, int currentPage, QString* error);

// The icon of the program file, `size` large on a screen with this pixel ratio.
QPixmap appIcon(int size, qreal ratio);

// Startup timing, written to the file named by PDFJORD_TRACE.
void traceMark(const char* name);
bool traceEnabled();
void traceWrite();
}
