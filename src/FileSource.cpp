#include "FileSource.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace {
constexpr uint64_t kReadAtOnce = 8ull * 1024 * 1024;
}

QString windowsErrorText(unsigned long code)
{
    // The usual reasons in our own words: Windows has its texts in few of the
    // languages it can be set to, and answers in English otherwise.
    switch (code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The file or its folder was not found."));
    case ERROR_ACCESS_DENIED:
    case ERROR_NETWORK_ACCESS_DENIED:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "Windows denied access to it."));
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_USER_MAPPED_FILE:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "Another program is using it."));
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_QUOTA_EXCEEDED:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "There is no room left on the disk."));
    case ERROR_WRITE_PROTECT:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The disk is write-protected."));
    case ERROR_NOT_READY:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_NETNAME_DELETED:
    case ERROR_UNEXP_NET_ERR:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_NETWORK_UNREACHABLE:
        return QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The drive or the network folder is not available."));
    }
    wchar_t* text = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                                       | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    const QString s = QString::fromWCharArray(text, int(n)).trimmed();
    LocalFree(text);
    return s;
}

std::wstring windowsPath(const QString& path)
{
    std::wstring s = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    if (s.size() < 240 || s.starts_with(L"\\\\?\\"))
        return s;
    return s.starts_with(L"\\\\") ? L"\\\\?\\UNC" + s.substr(1) : L"\\\\?\\" + s;
}

FileSource::~FileSource()
{
    close();
}

void FileSource::close()
{
    if (m_handle)
        CloseHandle(m_handle);
    if (m_base)
        VirtualFree(m_base, 0, MEM_RELEASE);
    m_handle = nullptr;
    m_base = nullptr;
    m_size = 0;
    m_failed = false;
    m_missing = 0;
    m_cursor = 0;
    m_have.clear();
}

bool FileSource::open(const QString& path, QString* error)
{
    close();
    const std::wstring wide = windowsPath(path);
    HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error)
            *error = windowsErrorText(GetLastError());
        return false;
    }
    m_handle = h;

    LARGE_INTEGER size{};
    FILETIME mtime{};
    GetFileSizeEx(h, &size);
    GetFileTime(h, nullptr, nullptr, &mtime);
    m_size = uint64_t(size.QuadPart);
    m_mtime = (int64_t(mtime.dwHighDateTime) << 32) | mtime.dwLowDateTime;
    if (m_size == 0) {
        if (error)
            *error = QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The file is empty."));
        close();
        return false;
    }

    // Only address space is taken here; memory is committed chunk by chunk.
    m_base = static_cast<unsigned char*>(VirtualAlloc(nullptr, m_size, MEM_RESERVE, PAGE_READWRITE));
    if (!m_base) {
        if (error)
            *error = windowsErrorText(GetLastError());
        close();
        return false;
    }
    const size_t chunks = size_t((m_size + kChunk - 1) / kChunk);
    m_have.assign(chunks, false);
    m_missing = chunks;

    if (m_size <= kReadAtOnce && !loadAll()) {
        if (error)
            *error = windowsErrorText(GetLastError());
        close();
        return false;
    }
    return true;
}

bool FileSource::ensureRange(size_t first, size_t last)
{
    // Reads chunks [first, last] with a single system call.
    const uint64_t begin = uint64_t(first) * kChunk;
    const uint64_t end = std::min(m_size, (uint64_t(last) + 1) * kChunk);
    if (!m_handle || !VirtualAlloc(m_base + begin, end - begin, MEM_COMMIT, PAGE_READWRITE))
        return false;
    uint64_t pos = begin;
    while (pos < end) {
        OVERLAPPED at{};
        at.Offset = DWORD(pos);
        at.OffsetHigh = DWORD(pos >> 32);
        DWORD got = 0;
        const DWORD want = DWORD(std::min<uint64_t>(end - pos, 64u * 1024 * 1024));
        if (!ReadFile(m_handle, m_base + pos, want, &got, &at) || got == 0)
            return false;
        pos += got;
    }
    for (size_t i = first; i <= last; ++i) {
        if (!m_have[i]) {
            m_have[i] = true;
            --m_missing;
        }
    }
    if (m_missing == 0) {
        CloseHandle(m_handle);
        m_handle = nullptr;
    }
    return true;
}

bool FileSource::ensureChunk(size_t index)
{
    return m_have[index] || ensureRange(index, index);
}

bool FileSource::read(uint64_t offset, void* dst, size_t bytes)
{
    if (offset > m_size || bytes > m_size - offset)
        return false;
    if (bytes == 0)
        return true;
    if (m_missing) {
        const size_t last = size_t((offset + bytes - 1) / kChunk);
        for (size_t i = size_t(offset / kChunk); i <= last; ++i) {
            if (!ensureChunk(i))
                return false;
        }
    }
    std::memcpy(dst, m_base + offset, bytes);
    return true;
}

bool FileSource::loadMore(uint64_t budget)
{
    while (m_missing && budget) {
        while (m_have[m_cursor])
            ++m_cursor;
        size_t last = m_cursor;
        uint64_t planned = kChunk;
        while (last + 1 < m_have.size() && !m_have[last + 1] && planned < budget) {
            ++last;
            planned += kChunk;
        }
        if (!ensureRange(m_cursor, last)) {
            m_failed = true;
            return false;
        }
        budget -= std::min(budget, planned);
    }
    return m_missing == 0;
}
