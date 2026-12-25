#pragma once
#include <QString>
#include <cstdint>
#include <string>
#include <vector>

// Why Windows refused something, for the user. Texts marked for translation are
// translated by the window.
QString windowsErrorText(unsigned long code);

// Absolute path in the form Windows accepts at any length.
std::wstring windowsPath(const QString& path);

// Read-only view of a file that is pulled into memory lazily, in chunks.
//
// - Small files are read in one go and the handle is closed at once, so the
//   PDF is never locked while it is on screen.
// - Large files are read on demand; the handle is shared for read, write and
//   delete, so other programs can still replace the file.
//
// Not thread safe: used only from the engine thread.
class FileSource {
public:
    FileSource() = default;
    ~FileSource();
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    bool open(const QString& path, QString* error);
    void close();

    uint64_t size() const { return m_size; }
    int64_t modifiedTime() const { return m_mtime; }
    bool read(uint64_t offset, void* dst, size_t bytes);

    // Reads up to `budget` further bytes. Returns true when everything is in
    // memory (the file handle is closed at that point).
    bool loadMore(uint64_t budget);
    bool loadAll() { return loadMore(UINT64_MAX); }
    // The file became unreadable (cut short, drive removed).
    bool failed() const { return m_failed; }
    bool fullyLoaded() const { return m_missing == 0; }

    // Direct access, valid only when fullyLoaded().
    unsigned char* data() { return m_base; }

private:
    bool ensureChunk(size_t index);
    bool ensureRange(size_t first, size_t last);

    static constexpr uint64_t kChunk = 256 * 1024;
    void* m_handle = nullptr;
    unsigned char* m_base = nullptr;
    uint64_t m_size = 0;
    int64_t m_mtime = 0;
    bool m_failed = false;
    size_t m_missing = 0;
    size_t m_cursor = 0;
    std::vector<bool> m_have;
};
