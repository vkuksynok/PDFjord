#include "Shell.h"

#include "FileSource.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>

#include <windows.h>

#include <objbase.h>

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj_core.h>

#include <cstdio>

namespace {
constexpr wchar_t kTag[] = L"PDFjord.Document";

HANDLE tagFor(const QString& path)
{
    // FNV-1a; never 0, and 1 is reserved for "no document".
    uint64_t h = 1469598103934665603ull;
    for (const QChar c : QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toLower())
        h = (h ^ c.unicode()) * 1099511628211ull;
    return reinterpret_cast<HANDLE>(uintptr_t((h >> 1) | 2));
}

struct Search {
    HANDLE wanted;
    HWND found = nullptr;
    int count = 0;
};

Search enumerate(HANDLE wanted)
{
    Search s{wanted};
    EnumWindows(
        [](HWND w, LPARAM param) -> BOOL {
            auto* q = reinterpret_cast<Search*>(param);
            if (HANDLE tag = GetPropW(w, kTag)) {
                ++q->count;
                if (tag == q->wanted)
                    q->found = w;
            }
            return !q->found;
        },
        reinterpret_cast<LPARAM>(&s));
    return s;
}

bool setKey(const std::wstring& key, const wchar_t* name, const std::wstring& value)
{
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                           DWORD((value.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

std::vector<std::pair<const char*, double>> g_marks;
}

bool Win::activateWindowFor(const QString& path)
{
    const HWND w = enumerate(tagFor(path)).found;
    if (!w)
        return false;
    if (IsIconic(w))
        ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
    return true;
}

void Win::tagWindow(WId window, const QString& path)
{
    SetPropW(HWND(window), kTag, path.isEmpty() ? HANDLE(1) : tagFor(path));
}

int Win::windowCount()
{
    return enumerate(nullptr).count;
}

void Win::openInNewWindow(const QString& path)
{
    QProcess::startDetached(QCoreApplication::applicationFilePath(), path.isEmpty() ? QStringList() : QStringList{path});
}

// Windows' own clipboard calls. QClipboard hands a text over only when somebody
// asks for it. A program that watches the clipboard does so at once, and if the
// next copy starts right then, both wait for each other and the copy is lost.
static bool usesWindowsClipboard()
{
    return QGuiApplication::platformName() == u"windows"; // the tests also run without a screen
}

// Without a window Windows may let two programs in at once.
static bool openClipboard(WId window)
{
    for (int i = 0; i < 50; ++i) { // one program at a time
        if (OpenClipboard(HWND(window)))
            return true;
        Sleep(10);
    }
    return false;
}

QString Win::clipboardText(WId window)
{
    if (!usesWindowsClipboard())
        return QGuiApplication::clipboard()->text();
    QString text;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !openClipboard(window))
        return text;
    if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            text = QString::fromWCharArray(p, qsizetype(wcsnlen(p, GlobalSize(h) / sizeof(wchar_t))));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
}

void Win::setClipboardText(WId window, const QString& text)
{
    if (!usesWindowsClipboard())
        return QGuiApplication::clipboard()->setText(text);
    QString lines = text;
    lines.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(u'\n', QStringLiteral("\r\n"));
    const size_t bytes = size_t(lines.size() + 1) * sizeof(wchar_t);
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory)
        return;
    memcpy(GlobalLock(memory), lines.utf16(), bytes);
    GlobalUnlock(memory);
    bool given = false;
    if (openClipboard(window)) {
        EmptyClipboard();
        given = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        CloseClipboard();
    }
    if (!given)
        GlobalFree(memory);
}

qint64 Win::modifiedTime(const QString& path)
{
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(windowsPath(path).c_str(), GetFileExInfoStandard, &d))
        return 0;
    return (qint64(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
}

std::optional<Win::PrintChoice> Win::choosePrinter(WId owner, int pageCount, int currentPage, QString* error)
{
    PRINTPAGERANGE ranges[16]{};
    ranges[0] = {1, DWORD(pageCount)};
    PRINTDLGEXW dlg{sizeof(dlg)};
    dlg.hwndOwner = HWND(owner);
    dlg.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION | PD_ALLPAGES;
    dlg.nPageRanges = 1;
    dlg.nMaxPageRanges = 16;
    dlg.lpPageRanges = ranges;
    dlg.nMinPage = 1;
    dlg.nMaxPage = DWORD(pageCount);
    dlg.nCopies = 1;
    dlg.nStartPage = START_PAGE_GENERAL;
    const HRESULT hr = PrintDlgExW(&dlg);
    if (dlg.hDevMode)
        GlobalFree(dlg.hDevMode);
    if (dlg.hDevNames)
        GlobalFree(dlg.hDevNames);
    if (FAILED(hr))
        *error = QCoreApplication::translate("Win", "Windows cannot show the print dialog. Is a printer installed?");
    if (hr != S_OK || dlg.dwResultAction != PD_RESULT_PRINT || !dlg.hDC) {
        if (dlg.hDC)
            DeleteDC(dlg.hDC);
        return std::nullopt;
    }
    PrintChoice choice;
    choice.dc = dlg.hDC;
    if (dlg.Flags & PD_CURRENTPAGE) {
        choice.pages.push_back(currentPage);
    } else if (dlg.Flags & PD_PAGENUMS) {
        for (DWORD i = 0; i < dlg.nPageRanges; ++i) {
            const int from = int(std::min(ranges[i].nFromPage, ranges[i].nToPage));
            const int to = int(std::max(ranges[i].nFromPage, ranges[i].nToPage));
            for (int p = std::max(1, from); p <= std::min(pageCount, to); ++p)
                choice.pages.push_back(p - 1);
        }
    } else {
        for (int p = 0; p < pageCount; ++p)
            choice.pages.push_back(p);
    }
    return choice;
}

bool Win::registerAsPdfViewer()
{
    const std::wstring exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    const std::wstring type = L"Software\\Classes\\PDFjord.Document";
    const std::wstring caps = L"Software\\PDFjord\\Capabilities";
    const auto text = [](const char* s) { return QCoreApplication::translate("Win", s).toStdWString(); };
    const bool ok = setKey(type, nullptr, text(QT_TRANSLATE_NOOP("Win", "PDF Document")))
        && setKey(type + L"\\DefaultIcon", nullptr, exe + L",0")
        && setKey(type + L"\\shell\\open\\command", nullptr, L"\"" + exe + L"\" \"%1\"")
        && setKey(L"Software\\Classes\\.pdf\\OpenWithProgids", L"PDFjord.Document", L"")
        && setKey(caps, L"ApplicationName", L"PDFjord")
        && setKey(caps, L"ApplicationDescription", text(QT_TRANSLATE_NOOP("Win", "Fast PDF viewer with fillable forms")))
        && setKey(caps + L"\\FileAssociations", L".pdf", L"PDFjord.Document")
        && setKey(L"Software\\RegisteredApplications", L"PDFjord", caps);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (ok)
        ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
    return ok;
}

bool Win::traceEnabled()
{
    static const bool on = GetEnvironmentVariableW(L"PDFJORD_TRACE", nullptr, 0) > 0;
    return on;
}

void Win::traceMark(const char* name)
{
    if (!traceEnabled())
        return;
    FILETIME created{}, unused{}, now{};
    GetProcessTimes(GetCurrentProcess(), &created, &unused, &unused, &unused);
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    g_marks.emplace_back(name, double(ticks(now) - ticks(created)) / 10000.);
}

void Win::traceWrite()
{
    if (!traceEnabled())
        return;
    wchar_t path[MAX_PATH]{};
    GetEnvironmentVariableW(L"PDFJORD_TRACE", path, MAX_PATH);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"w") == 0) {
        for (const auto& [name, ms] : g_marks)
            std::fprintf(f, "%s=%.1f\n", name, ms);
        std::fclose(f);
    }
}
