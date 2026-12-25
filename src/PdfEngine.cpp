#include "PdfEngine.h"

#include "FileSource.h"

#include <QFileInfo>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include <fpdf_annot.h>
#include <fpdf_doc.h>
#include <fpdf_formfill.h>
#include <fpdf_fwlevent.h>
#include <fpdf_progressive.h>
#include <fpdf_save.h>
#include <fpdf_signature.h>
#include <fpdf_text.h>
#include <fpdfview.h>

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {

constexpr int kUnit = 1 << 20;             // resolution of normalised coordinates
constexpr size_t kLoadedPages = 40;        // parsed pages kept alive
constexpr size_t kBaseBitmaps = 6;         // form pages with instant repaint
constexpr uint64_t kKeepInMemory = 64ull * 1024 * 1024;
constexpr int kFieldReadOnly = 1 << 0;
constexpr int kFieldMultiline = 1 << 12;
constexpr int kAnnotHidden = 1 << 1;
constexpr int kAnnotNoView = 1 << 5;

// Text as the search compares it. PDFium has a search too, but that one ignores
// the case of the letters A to Z only.
struct SearchText {
    QString text;
    std::vector<int> index; // of the character each unit comes from

    template <class F>
    SearchText(int count, F&& character, bool matchCase)
    {
        bool joined = false;
        for (int i = 0; i < count; ++i) {
            const char32_t c = character(i);
            if (c == 2 || c == 0xAD || c == 0xFFFE) { // a hyphen that only divides a word at the end of a line
                joined = true;
                continue;
            }
            const bool space = !c || QChar::isSpace(c);
            if (space && (joined || text.endsWith(u' ')))
                continue; // a line break is as good as a space
            joined = false;
            text += QChar::fromUcs4(space ? U' ' : matchCase ? c : QChar::toCaseFolded(c));
            index.resize(text.size(), i);
        }
    }
};

// Calls a PDFium "fill this UTF-16 buffer" function twice: size, then content.
template <class F>
QString readUtf16(F&& f)
{
    const unsigned long bytes = f(nullptr, 0);
    if (bytes <= 2)
        return {};
    std::vector<char16_t> buf(bytes / 2 + 1, 0);
    f(buf.data(), bytes);
    return QString::fromUtf16(buf.data());
}

struct FileWriter : FPDF_FILEWRITE {
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::vector<char> buffer;
    bool ok = true;
    DWORD error = 0; // why Windows refused, if it did

    explicit FileWriter(const std::wstring& path)
    {
        version = 1;
        WriteBlock = [](FPDF_FILEWRITE* self, const void* data, unsigned long size) -> int {
            return static_cast<FileWriter*>(self)->append(data, size);
        };
        buffer.reserve(1 << 20);
        handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            fail();
    }
    ~FileWriter() { finish(); }

    void fail()
    {
        error = ok ? GetLastError() : error;
        ok = false;
    }
    int append(const void* data, unsigned long size)
    {
        if (buffer.size() + size > buffer.capacity())
            flush();
        if (size > buffer.capacity())
            return write(data, size);
        const char* p = static_cast<const char*>(data);
        buffer.insert(buffer.end(), p, p + size);
        return ok;
    }
    bool write(const void* data, unsigned long size)
    {
        DWORD done = 0;
        if (ok && !(WriteFile(handle, data, size, &done, nullptr) && done == size))
            fail();
        return ok;
    }
    void flush()
    {
        if (!buffer.empty())
            write(buffer.data(), static_cast<unsigned long>(buffer.size()));
        buffer.clear();
    }
    bool finish()
    {
        if (handle == INVALID_HANDLE_VALUE)
            return ok;
        flush();
        if (!FlushFileBuffers(handle))
            fail();
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
        return ok;
    }
};

// When a document uses cross-reference streams, PDFium appends one without the
// required /Type /XRef entry. It accepts that itself, but stricter readers call
// the file damaged. The stream is the last object, so nothing else moves when
// the entry is inserted.
bool completeXrefStream(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const auto readAt = [h](LONGLONG from, LONGLONG to) {
        std::string s(size_t(std::max(0ll, to - from)), 0);
        LARGE_INTEGER at;
        at.QuadPart = from;
        DWORD got = 0;
        if (!SetFilePointerEx(h, at, nullptr, FILE_BEGIN) || !ReadFile(h, s.data(), DWORD(s.size()), &got, nullptr))
            got = 0;
        s.resize(got);
        return s;
    };
    const auto work = [&]() -> bool {
        LARGE_INTEGER size{};
        GetFileSizeEx(h, &size);
        const std::string end = readAt(std::max(0ll, size.QuadPart - 64), size.QuadPart);
        const size_t mark = end.rfind("startxref");
        if (mark == end.npos)
            return false;
        const LONGLONG start = std::atoll(end.c_str() + mark + 9);
        if (start <= 0 || start >= size.QuadPart || size.QuadPart - start > 256 * 1024 * 1024)
            return false;
        std::string tail = readAt(start, size.QuadPart);
        if (tail.starts_with("xref"))
            return true; // an ordinary table
        const size_t dict = tail.find("<<"), stream = tail.find("stream");
        if (dict == tail.npos || stream == tail.npos || dict > stream)
            return false;
        if (tail.substr(dict, stream - dict).find("/Type") != std::string::npos)
            return true;
        tail.insert(dict + 2, "/Type/XRef");
        LARGE_INTEGER at;
        at.QuadPart = start;
        DWORD done = 0;
        return SetFilePointerEx(h, at, nullptr, FILE_BEGIN)
            && WriteFile(h, tail.data(), DWORD(tail.size()), &done, nullptr) && done == tail.size()
            && FlushFileBuffers(h);
    };
    const bool ok = work();
    CloseHandle(h);
    return ok;
}

// Forms that also carry an XFA copy of the data: Acrobat shows the XFA values
// and would ignore what was typed here. Renaming the key (same length, so no
// offset changes) makes every reader use the normal fields.
bool hideXfa(char* data, size_t size)
{
    const std::string_view bytes(data, size);
    bool changed = false;
    for (size_t at = bytes.find("/XFA"); at != bytes.npos; at = bytes.find("/XFA", at + 4)) {
        const char after = at + 4 < size ? bytes[at + 4] : 'x';
        if (std::string_view(" \t\r\n[0123456789").find(after) == std::string_view::npos)
            continue;
        const size_t from = at > 4096 ? at - 4096 : 0;
        if (bytes.substr(from, 8192).find("/Fields") == bytes.npos)
            continue;
        data[at + 3] = 'x';
        changed = true;
    }
    return changed;
}

bool hideXfaInFile(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    bool ok = size.QuadPart < 512ll * 1024 * 1024;
    if (ok) {
        std::vector<char> data(size_t(size.QuadPart));
        DWORD done = 0;
        ok = ReadFile(h, data.data(), DWORD(data.size()), &done, nullptr) && done == data.size()
            && hideXfa(data.data(), data.size()) && SetFilePointerEx(h, {}, nullptr, FILE_BEGIN)
            && WriteFile(h, data.data(), DWORD(data.size()), &done, nullptr) && done == data.size()
            && FlushFileBuffers(h);
    }
    CloseHandle(h);
    return ok;
}

FPDF_DOCUMENT loadFrom(FileSource& source, FPDF_FILEACCESS& access, const QByteArray& password)
{
    access.m_FileLen = static_cast<unsigned long>(source.size());
    access.m_GetBlock = [](void* param, unsigned long pos, unsigned char* buf, unsigned long size) -> int {
        return static_cast<FileSource*>(param)->read(pos, buf, size);
    };
    access.m_Param = &source;
    return FPDF_LoadCustomDocument(&access, password.isEmpty() ? nullptr : password.constData());
}

} // namespace

struct PdfEngine::Impl {
    // ---- shared with the UI thread, guarded by `mutex` ----
    struct Command {
        std::function<void()> run;
        bool exclusive; // must not run while a page render is suspended
    };
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Command> commands;
    std::vector<RenderSpec> demand;
    std::deque<int> textWanted;
    std::vector<std::pair<uint64_t, std::function<void(EngineListener*)>>> outbox;
    std::vector<std::pair<uint64_t, RenderSpec>> recentlyDone;
    uint64_t lastSeq = 0;
    uint64_t processedSeq = 0;
    std::function<void()> wake;
    std::atomic<bool> interrupt{false}; // something new arrived: pause rendering
    std::atomic<bool> quit{false};

    // ---- engine thread only ----
    struct FormInfo : FPDF_FORMFILLINFO {
        Impl* self;
    };
    struct LoadedPage {
        FPDF_PAGE handle = nullptr;
        int widgets = 0;
        std::vector<QRectF> fillable; // tinted, so they are easy to spot
        uint64_t used = 0;
    };
    struct Shown {
        RenderSpec spec;
        QImage base; // page content without form fields
    };
    struct Timer {
        int id;
        milliseconds interval;
        TimerCallback callback;
        Clock::time_point next;
    };
    struct Bounds {
        double l, t, r, b;
    };
    struct Pause : IFSDK_PAUSE {
        Impl* self;
        Clock::time_point publishAt;
    };
    struct PrintJob {
        HDC dc = nullptr;
        std::vector<int> pages;
        size_t next = 0;
    };
    struct SearchJob {
        int id = 0;
        QString text;
        bool matchCase = false;
        int start = 0;
        int done = 0;
        bool active = false;
    };

    FileSource source;
    FPDF_FILEACCESS access{};
    QString path;
    QByteArray password;
    FPDF_DOCUMENT doc = nullptr;
    FPDF_FORMHANDLE form = nullptr;
    FormInfo formInfo{};
    int pageCount = 0;
    int rotation = 0;
    int renderFlags = FPDF_ANNOT;
    std::map<int, LoadedPage> pages;
    std::map<int, bool> metaSent;
    uint64_t useCounter = 0;
    int renderingPage = -1;
    std::vector<Shown> shown;
    std::map<int, Bounds> dirtyAreas;
    std::vector<Timer> timers;
    int nextTimerId = 1;
    FocusInfo focus;
    bool dirty = false;
    bool packedXfa = false;
    int sizesSent = 0;
    PrintJob printJob;
    SearchJob searchJob;

    std::thread thread;
    std::thread printStarter; // see PdfEngine::print()
    std::atomic<bool> printing{false};

    // ------------------------------------------------------------------ queue

    void post(std::function<void(EngineListener*)> f)
    {
        std::lock_guard lock(mutex);
        postLocked(std::move(f));
    }

    // `wake` only posts an event. Calling it under the lock means that nobody
    // is woken any more once setWake(nullptr) has returned.
    void postLocked(std::function<void(EngineListener*)> f)
    {
        const bool first = outbox.empty();
        outbox.emplace_back(++lastSeq, std::move(f));
        if (first && wake)
            wake();
    }

    void enqueue(std::function<void()> f, bool exclusive = false)
    {
        {
            std::lock_guard lock(mutex);
            commands.push_back({std::move(f), exclusive});
            interrupt = true;
        }
        cv.notify_one();
    }

    void run()
    {
        FPDF_LIBRARY_CONFIG config{};
        config.version = 2;
        FPDF_InitLibraryWithConfig(&config);
        while (!quit) {
            if (!step())
                sleep();
        }
        closeDocument();
        FPDF_DestroyLibrary();
    }

    void sleep()
    {
        std::unique_lock lock(mutex);
        const auto ready = [this] {
            return quit || !commands.empty() || (doc && (!demand.empty() || !textWanted.empty()));
        };
        if (timers.empty()) {
            cv.wait(lock, ready);
            return;
        }
        auto next = timers.front().next;
        for (const Timer& t : timers)
            next = std::min(next, t.next);
        cv.wait_until(lock, next, ready);
    }

    // Runs the single most urgent piece of work; false when there is none.
    bool step()
    {
        if (runCommand(true)) {
            bool more;
            {
                std::lock_guard lock(mutex);
                more = !commands.empty();
            }
            if (!more)
                flushDirtyAreas();
            return true;
        }
        if (runTimers()) {
            flushDirtyAreas();
            return true;
        }
        if (!doc)
            return false;

        RenderSpec spec;
        int textPage = -1;
        {
            std::lock_guard lock(mutex);
            interrupt = !commands.empty();
            std::erase_if(demand, [this](const RenderSpec& s) { return s.rotation != rotation; }); // out of date
            if (!demand.empty()) {
                spec = demand.front();
            } else if (!textWanted.empty()) {
                textPage = textWanted.front();
                textWanted.pop_front();
            }
        }
        if (spec.page >= 0) {
            render(spec);
            return true;
        }
        if (textPage >= 0) {
            sendText(textPage);
            return true;
        }
        return printStep() || searchStep() || sizesStep() || loadStep();
    }

    bool runCommand(bool allowExclusive)
    {
        Command c;
        {
            std::lock_guard lock(mutex);
            if (commands.empty() || (commands.front().exclusive && !allowExclusive))
                return false;
            c = std::move(commands.front());
            commands.pop_front();
        }
        c.run();
        return true;
    }

    bool runTimers()
    {
        bool any = false;
        const auto now = Clock::now();
        for (size_t i = 0; i < timers.size(); ++i) {
            if (timers[i].next > now)
                continue;
            timers[i].next = now + timers[i].interval;
            any = true;
            timers[i].callback(timers[i].id); // may add or remove timers
        }
        return any;
    }

    // --------------------------------------------------------------- document

    void closeDocument()
    {
        if (form)
            FORM_ForceToKillFocus(form);
        while (!pages.empty())
            unloadPage(pages.begin());
        if (form)
            FPDFDOC_ExitFormFillEnvironment(form);
        if (doc)
            FPDF_CloseDocument(doc);
        form = nullptr;
        doc = nullptr;
        timers.clear();
        shown.clear();
        dirtyAreas.clear();
        metaSent.clear();
        focus = {};
        dirty = false;
        packedXfa = false;
        sizesSent = 0;
        searchJob = {};
        if (printJob.dc) {
            AbortDoc(printJob.dc);
            DeleteDC(printJob.dc);
            printJob = {};
            printing = false;
        }
        source.close();
    }

    void open(const QString& file, const QString& pass, const ViewHint& hint)
    {
        closeDocument();
        path = file;
        password = pass.toUtf8();
        rotation = 0;
        QString error;
        if (!source.open(file, &error)) {
            post([error](EngineListener* l) { l->onOpenFailed(OpenError::File, error); });
            return;
        }
        if (source.size() > 0xFFFFFFFFull) {
            post([](EngineListener* l) {
                l->onOpenFailed(OpenError::File, QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "Files over 4 GB are not supported.")));
            });
            return;
        }
        doc = loadFrom(source, access, password);
        if (!doc) {
            const unsigned long code = FPDF_GetLastError();
            const OpenError e = code == FPDF_ERR_PASSWORD ? OpenError::Password
                : code == FPDF_ERR_SECURITY               ? OpenError::Security
                                                          : OpenError::Format;
            post([e](EngineListener* l) { l->onOpenFailed(e, {}); });
            return;
        }
        int formType = FPDF_GetFormType(doc);
        if (formType == FORMTYPE_XFA_FOREGROUND) {
            if (source.loadAll() && hideXfa(reinterpret_cast<char*>(source.data()), source.size())) {
                FPDF_CloseDocument(doc);
                doc = loadFrom(source, access, password);
                formType = FPDF_GetFormType(doc);
            }
            packedXfa = formType == FORMTYPE_XFA_FOREGROUND; // compressed: dealt with when saving
        }
        pageCount = FPDF_GetPageCount(doc);
        if (pageCount <= 0) {
            closeDocument();
            post([](EngineListener* l) { l->onOpenFailed(OpenError::Format, QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "It has no pages."))); });
            return;
        }
        if (formType != FORMTYPE_NONE)
            initForm();

        DocInfo info;
        info.pageCount = pageCount;
        info.hasForm = form != nullptr;
        info.dynamicXfa = formType == FORMTYPE_XFA_FULL;
        info.modifiedTime = source.modifiedTime();
        info.firstPage = pageSize(0);
        post([info](EngineListener* l) { l->onOpened(info); });

        // Start on the first page right away, before the UI asks for it.
        if (pageCount > 0 && !hint.viewport.isEmpty()) {
            const QSize full = ViewMath::pagePixels(info.firstPage, ViewMath::scaleFor(hint, info.firstPage));
            if (qint64(full.width()) * full.height() <= ViewMath::kMaxFullPagePixels) {
                std::lock_guard lock(mutex);
                if (demand.empty())
                    demand.push_back({0, full, QRect(QPoint(), full), rotation});
            }
        }
    }

    QSizeF pageSize(int index) const
    {
        FS_SIZEF s{};
        if (!FPDF_GetPageSizeByIndexF(doc, index, &s) || s.width <= 0 || s.height <= 0)
            return {612, 792};
        return rotation % 2 ? QSizeF(s.height, s.width) : QSizeF(s.width, s.height);
    }

    // ------------------------------------------------------------------ forms

    void initForm()
    {
        formInfo = {};
        formInfo.version = 1;
        formInfo.self = this;
        formInfo.FFI_Invalidate = [](FPDF_FORMFILLINFO* f, FPDF_PAGE page, double l, double t, double r, double b) {
            of(f)->invalidate(page, l, t, r, b);
        };
        formInfo.FFI_OutputSelectedRect = [](FPDF_FORMFILLINFO*, FPDF_PAGE, double, double, double, double) {};
        formInfo.FFI_SetCursor = [](FPDF_FORMFILLINFO*, int) {};
        formInfo.FFI_SetTimer = [](FPDF_FORMFILLINFO* f, int ms, TimerCallback cb) {
            Impl* s = of(f);
            const milliseconds interval(std::max(ms, 10));
            s->timers.push_back({s->nextTimerId, interval, cb, Clock::now() + interval});
            return s->nextTimerId++;
        };
        formInfo.FFI_KillTimer = [](FPDF_FORMFILLINFO* f, int id) {
            std::erase_if(of(f)->timers, [id](const Timer& t) { return t.id == id; });
        };
        formInfo.FFI_GetLocalTime = [](FPDF_FORMFILLINFO*) {
            SYSTEMTIME s;
            GetLocalTime(&s);
            return FPDF_SYSTEMTIME{s.wYear, s.wMonth, s.wDayOfWeek, s.wDay, s.wHour, s.wMinute, s.wSecond, s.wMilliseconds};
        };
        formInfo.FFI_OnChange = [](FPDF_FORMFILLINFO* f) { of(f)->setDirty(true); };
        formInfo.FFI_GetPage = [](FPDF_FORMFILLINFO* f, FPDF_DOCUMENT, int index) { return of(f)->page(index); };
        formInfo.FFI_GetCurrentPage = [](FPDF_FORMFILLINFO* f, FPDF_DOCUMENT) {
            Impl* s = of(f);
            return s->page(std::max(0, s->focus.page));
        };
        formInfo.FFI_GetRotation = [](FPDF_FORMFILLINFO* f, FPDF_PAGE) { return of(f)->rotation; };
        formInfo.FFI_ExecuteNamedAction = [](FPDF_FORMFILLINFO*, FPDF_BYTESTRING) {};
        formInfo.FFI_SetTextFieldFocus = [](FPDF_FORMFILLINFO*, FPDF_WIDESTRING, FPDF_DWORD, FPDF_BOOL) {};
        formInfo.FFI_DoURIAction = [](FPDF_FORMFILLINFO* f, FPDF_BYTESTRING uri) {
            const QString s = QString::fromUtf8(uri);
            of(f)->post([s](EngineListener* l) { l->onOpenUri(s); });
        };
        formInfo.FFI_DoGoToAction = [](FPDF_FORMFILLINFO* f, int index, int, float*, int) {
            of(f)->post([index](EngineListener* l) { l->onGoTo(index, 0); });
        };
        form = FPDFDOC_InitFormFillEnvironment(doc, &formInfo);
        if (form) // PDFium paints its highlight over the text; see drawFields()
            FPDF_SetFormFieldHighlightAlpha(form, 0);
    }

    static Impl* of(FPDF_FORMFILLINFO* f) { return static_cast<FormInfo*>(f)->self; }

    void setDirty(bool on)
    {
        if (dirty == on)
            return;
        dirty = on;
        post([on](EngineListener* l) { l->onDirtyChanged(on); });
    }

    void invalidate(FPDF_PAGE handle, double l, double t, double r, double b)
    {
        for (const auto& [index, p] : pages) {
            if (p.handle != handle)
                continue;
            if (l > r)
                std::swap(l, r);
            if (b > t)
                std::swap(b, t);
            const auto [it, fresh] = dirtyAreas.try_emplace(index, Bounds{l, t, r, b});
            if (!fresh) {
                Bounds& all = it->second;
                all = {std::min(all.l, l), std::max(all.t, t), std::max(all.r, r), std::min(all.b, b)};
            }
            return;
        }
    }

    // Choices in lists and drop-downs reach the document only when the field is
    // left. Compares what is shown with what the document has, to know earlier.
    bool choicePending(FPDF_ANNOTATION annot, FPDF_PAGE p)
    {
        const int count = FPDFAnnot_GetOptionCount(form, annot);
        for (int i = 0; i < count; ++i) {
            if (bool(FORM_IsIndexSelected(form, p, i)) != bool(FPDFAnnot_IsOptionSelected(form, annot, i)))
                return true;
        }
        return false;
    }

    void syncFocus(bool answer = false)
    {
        FocusInfo now;
        int index = -1;
        FPDF_ANNOTATION annot = nullptr;
        if (form && FORM_GetFocusedAnnot(form, &index, &annot) && annot && index >= 0) {
            now.page = index;
            now.type = FPDFAnnot_GetFormFieldType(form, annot);
            const int flags = FPDFAnnot_GetFormFieldFlags(form, annot);
            now.readOnly = flags & kFieldReadOnly;
            now.multiline = now.type == FPDF_FORMFIELD_TEXTFIELD && (flags & kFieldMultiline);
            FS_RECTF r{};
            FPDFAnnot_GetRect(annot, &r);
            now.rect = normalised(page(index), r.left, r.top, r.right, r.bottom);
            if (!dirty && !now.readOnly && (now.type == FPDF_FORMFIELD_COMBOBOX || now.type == FPDF_FORMFIELD_LISTBOX)
                && choicePending(annot, page(index)))
                setDirty(true);
        }
        if (annot)
            FPDFPage_CloseAnnot(annot);
        if (now == focus && !answer)
            return;
        focus = now;
        post([now](EngineListener* l) { l->onFocusChanged(now); });
    }

    // Index of the focused annotation on its page, or -1.
    int focusedIndex(int* pageIndex)
    {
        int p = -1;
        FPDF_ANNOTATION annot = nullptr;
        if (!form || !FORM_GetFocusedAnnot(form, &p, &annot) || !annot)
            return -1;
        *pageIndex = p;
        const int i = FPDFPage_GetAnnotIndex(page(p), annot);
        FPDFPage_CloseAnnot(annot);
        return i;
    }

    bool focusAnnot(int pageIndex, int annotIndex)
    {
        FPDF_ANNOTATION annot = FPDFPage_GetAnnot(page(pageIndex), annotIndex);
        const bool ok = annot && FORM_SetFocusedAnnot(form, annot);
        if (annot)
            FPDFPage_CloseAnnot(annot);
        return ok;
    }

    bool isFillable(FPDF_ANNOTATION annot)
    {
        if (!annot || FPDFAnnot_GetSubtype(annot) != FPDF_ANNOT_WIDGET
            || (FPDFAnnot_GetFlags(annot) & (kAnnotHidden | kAnnotNoView)))
            return false;
        const int type = FPDFAnnot_GetFormFieldType(form, annot);
        return type >= FPDF_FORMFIELD_CHECKBOX && type <= FPDF_FORMFIELD_TEXTFIELD
            && !(FPDFAnnot_GetFormFieldFlags(form, annot) & kFieldReadOnly);
    }

    // Moves to the next fillable field, continuing on later pages.
    void tab(bool backwards, int startPage)
    {
        if (!form)
            return;
        int p = startPage;
        const int current = focusedIndex(&p);
        const int dir = backwards ? -1 : 1;
        const auto deadline = Clock::now() + milliseconds(1500);
        for (int visited = 0; visited <= pageCount && Clock::now() < deadline; ++visited) {
            FPDF_PAGE h = page(p);
            const int count = h && pages[p].widgets ? FPDFPage_GetAnnotCount(h) : 0;
            int i = visited == 0 && current >= 0 ? current + dir : (backwards ? count - 1 : 0);
            for (; i >= 0 && i < count; i += dir) {
                FPDF_ANNOTATION annot = FPDFPage_GetAnnot(h, i);
                const bool ok = isFillable(annot) && FORM_SetFocusedAnnot(form, annot);
                if (annot)
                    FPDFPage_CloseAnnot(annot);
                if (ok) {
                    FORM_SelectAllText(form, h);
                    syncFocus(true);
                    return;
                }
            }
            p = (p + dir + pageCount) % pageCount;
        }
        syncFocus(true);
    }

    // ------------------------------------------------------------------ pages

    FPDF_PAGE page(int index)
    {
        if (!doc || index < 0 || index >= pageCount)
            return nullptr;
        LoadedPage& p = pages[index];
        p.used = ++useCounter;
        if (!p.handle) {
            p.handle = FPDF_LoadPage(doc, index);
            if (!p.handle)
                return nullptr;
            if (form)
                FORM_OnAfterLoadPage(p.handle, form);
            sendMeta(index, p);
            trimPages(index);
        }
        return pages[index].handle;
    }

    void unloadPage(std::map<int, LoadedPage>::iterator it)
    {
        if (it->second.handle) {
            if (form)
                FORM_OnBeforeClosePage(it->second.handle, form);
            FPDF_ClosePage(it->second.handle);
        }
        pages.erase(it);
    }

    void trimPages(int keep)
    {
        while (pages.size() > kLoadedPages) {
            auto oldest = pages.end();
            for (auto it = pages.begin(); it != pages.end(); ++it) {
                if (it->first == keep || it->first == renderingPage || it->first == focus.page)
                    continue;
                if (oldest == pages.end() || it->second.used < oldest->second.used)
                    oldest = it;
            }
            if (oldest == pages.end())
                return;
            unloadPage(oldest);
        }
    }

    QPointF normalised(FPDF_PAGE p, double x, double y) const
    {
        int dx = 0, dy = 0;
        FPDF_PageToDevice(p, 0, 0, kUnit, kUnit, rotation, x, y, &dx, &dy);
        return {double(dx) / kUnit, double(dy) / kUnit};
    }
    QRectF normalised(FPDF_PAGE p, double l, double t, double r, double b) const
    {
        return QRectF(normalised(p, l, t), normalised(p, r, b)).normalized();
    }
    void toPage(FPDF_PAGE p, QPointF n, double* x, double* y) const
    {
        FPDF_DeviceToPage(p, 0, 0, kUnit, kUnit, rotation, int(n.x() * kUnit), int(n.y() * kUnit), x, y);
    }

    Destination destination(FPDF_DEST dest) const
    {
        Destination to;
        if (!dest)
            return to;
        to.page = FPDFDest_GetDestPageIndex(doc, dest);
        FPDF_BOOL hasX = 0, hasY = 0, hasZoom = 0;
        FS_FLOAT x = 0, y = 0, zoom = 0;
        if (FPDFDest_GetLocationInPage(dest, &hasX, &hasY, &hasZoom, &x, &y, &zoom)) {
            if (hasX)
                to.x = x;
            if (hasY)
                to.y = y;
            return to;
        }
        unsigned long count = 0;
        FS_FLOAT v[4]{};
        const unsigned long view = FPDFDest_GetView(dest, &count, v);
        if ((view == PDFDEST_VIEW_FITH || view == PDFDEST_VIEW_FITBH) && count >= 1) {
            to.y = v[0];
        } else if (view == PDFDEST_VIEW_FITR && count >= 4) {
            to.x = v[0];
            to.y = v[3];
        }
        return to;
    }

    // Pages may be cropped or turned, so the page itself has to say where the
    // point is.
    void jump(const Destination& to)
    {
        double y = 0;
        if (FPDF_PAGE p = to.wholePage() ? nullptr : page(to.page)) {
            const bool sideways = std::abs(normalised(p, 0, 0).y() - normalised(p, 0, 100).y()) < 1e-6;
            if (!std::isnan(sideways ? to.x : to.y))
                y = std::clamp(normalised(p, std::isnan(to.x) ? 0 : to.x, std::isnan(to.y) ? 0 : to.y).y(), 0., 1.);
        }
        post([index = to.page, y](EngineListener* l) { l->onGoTo(index, y); });
    }

    // Collects the fields of a loaded page; reports fields and links once.
    void sendMeta(int index, LoadedPage& loaded)
    {
        FPDF_PAGE p = loaded.handle;
        std::vector<FieldInfo> fields;
        std::vector<LinkInfo> links;
        loaded.widgets = 0;
        loaded.fillable.clear();
        if (form) {
            const int count = FPDFPage_GetAnnotCount(p);
            for (int i = 0; i < count; ++i) {
                FPDF_ANNOTATION a = FPDFPage_GetAnnot(p, i);
                if (!a)
                    continue;
                if (FPDFAnnot_GetSubtype(a) == FPDF_ANNOT_WIDGET) {
                    ++loaded.widgets;
                    FS_RECTF r{};
                    if (!(FPDFAnnot_GetFlags(a) & (kAnnotHidden | kAnnotNoView)) && FPDFAnnot_GetRect(a, &r)) {
                        fields.push_back({normalised(p, r.left, r.top, r.right, r.bottom),
                                          FPDFAnnot_GetFormFieldType(form, a),
                                          bool(FPDFAnnot_GetFormFieldFlags(form, a) & kFieldReadOnly)});
                        const FieldInfo& f = fields.back();
                        if (!f.readOnly && f.type >= FPDF_FORMFIELD_CHECKBOX && f.type <= FPDF_FORMFIELD_TEXTFIELD)
                            loaded.fillable.push_back(f.rect);
                    }
                }
                FPDFPage_CloseAnnot(a);
            }
        }
        if (metaSent[index])
            return;
        metaSent[index] = true;

        int pos = 0;
        FPDF_LINK link = nullptr;
        while (FPDFLink_Enumerate(p, &pos, &link)) {
            FS_RECTF r{};
            if (!FPDFLink_GetAnnotRect(link, &r))
                continue;
            LinkInfo info;
            info.rect = normalised(p, r.left, r.top, r.right, r.bottom);
            FPDF_DEST dest = FPDFLink_GetDest(doc, link);
            FPDF_ACTION action = dest ? nullptr : FPDFLink_GetAction(link);
            if (action && FPDFAction_GetType(action) == PDFACTION_GOTO)
                dest = FPDFAction_GetDest(doc, action);
            if (dest) {
                info.to = destination(dest);
            } else if (action && FPDFAction_GetType(action) == PDFACTION_URI) {
                QByteArray uri(int(FPDFAction_GetURIPath(doc, action, nullptr, 0)), 0);
                FPDFAction_GetURIPath(doc, action, uri.data(), static_cast<unsigned long>(uri.size()));
                info.uri = QString::fromUtf8(uri.constData());
            }
            if (info.to.page >= 0 || !info.uri.isEmpty())
                links.push_back(std::move(info));
        }
        if (!fields.empty() || !links.empty()) {
            post([index, fields = std::move(fields), links = std::move(links)](EngineListener* l) {
                l->onPageMeta(index, fields, links);
            });
        }
    }

    // -------------------------------------------------------------- rendering

    // Draws `area` (pixels of a page `full` in size) into a new image.
    QImage drawPage(FPDF_PAGE p, QSize full, QRect area)
    {
        QImage img(area.size(), QImage::Format_RGB32);
        FPDF_BITMAP bmp = wrap(img);
        FPDFBitmap_FillRect(bmp, 0, 0, img.width(), img.height(), 0xFFFFFFFF);
        FPDF_RenderPageBitmap(bmp, p, -area.x(), -area.y(), full.width(), full.height(), rotation, renderFlags);
        FPDFBitmap_Destroy(bmp);
        return img;
    }
    void drawFields(QImage& img, const LoadedPage& page, QSize full, QPoint origin)
    {
        FPDF_BITMAP bmp = wrap(img);
        FPDF_FFLDraw(form, bmp, page.handle, -origin.x(), -origin.y(), full.width(), full.height(), rotation,
                     renderFlags);
        FPDFBitmap_Destroy(bmp);
        // Multiply with light teal: white becomes tinted, black text stays black.
        for (const QRectF& n : page.fillable) {
            const QRect r = QRectF(n.x() * full.width(), n.y() * full.height(), n.width() * full.width(),
                                   n.height() * full.height())
                                .toRect()
                                .translated(-origin)
                & img.rect();
            for (int y = r.top(); y <= r.bottom(); ++y) {
                uchar* px = img.scanLine(y) + r.left() * 4;
                for (int x = 0; x < r.width(); ++x, px += 4) {
                    px[0] = uchar(px[0] * 240 / 255);
                    px[1] = uchar(px[1] * 245 / 255);
                    px[2] = uchar(px[2] * 218 / 255);
                }
            }
        }
    }
    static FPDF_BITMAP wrap(QImage& img)
    {
        return FPDFBitmap_CreateEx(img.width(), img.height(), FPDFBitmap_BGRx, img.bits(), int(img.bytesPerLine()));
    }

    bool stillWanted(const RenderSpec& spec)
    {
        std::lock_guard lock(mutex);
        return std::find(demand.begin(), demand.end(), spec) != demand.end();
    }

    void finishDemand(const RenderSpec& spec, const QImage& img)
    {
        // In one go: once the result is out, the same bitmap may be asked for
        // again, and that new request must not be crossed off here.
        std::lock_guard lock(mutex);
        std::erase(demand, spec);
        postLocked([spec, img](EngineListener* l) { l->onRendered(spec, img, false); });
        std::erase_if(recentlyDone, [this](const auto& e) { return e.first <= processedSeq; });
        recentlyDone.emplace_back(lastSeq, spec);
    }

    void render(const RenderSpec& spec)
    {
        FPDF_PAGE p = page(spec.page);
        QImage img(spec.clip.size(), QImage::Format_RGB32);
        if (img.isNull()) {
            std::lock_guard lock(mutex);
            std::erase(demand, spec);
            return;
        }
        if (!p) { // damaged page: show it blank rather than retrying forever
            img.fill(Qt::white);
            finishDemand(spec, img);
            return;
        }

        FPDF_BITMAP bmp = wrap(img);
        FPDFBitmap_FillRect(bmp, 0, 0, img.width(), img.height(), 0xFFFFFFFF);
        renderingPage = spec.page;

        Pause pause{};
        pause.version = 1;
        pause.self = this;
        pause.publishAt = Clock::now() + milliseconds(150);
        pause.NeedToPauseNow = [](IFSDK_PAUSE* base) -> FPDF_BOOL {
            auto* q = static_cast<Pause*>(base);
            return q->self->interrupt || q->self->quit || Clock::now() >= q->publishAt;
        };
        int status = FPDF_RenderPageBitmap_Start(bmp, p, -spec.clip.x(), -spec.clip.y(), spec.full.width(),
                                                 spec.full.height(), rotation, renderFlags, &pause);
        bool cancelled = false;
        while (status == FPDF_RENDER_TOBECONTINUED) {
            interrupt = false;
            if (quit || !stillWanted(spec)) {
                cancelled = true;
                break;
            }
            // Typing and clicking stay responsive while a slow page renders.
            while (runCommand(false)) { }
            flushDirtyAreas();
            {
                std::lock_guard lock(mutex);
                cancelled = !commands.empty(); // an exclusive one is next
            }
            if (cancelled)
                break;
            if (Clock::now() >= pause.publishAt) {
                const QImage copy = img.copy();
                post([spec, copy](EngineListener* l) { l->onRendered(spec, copy, true); });
                pause.publishAt = Clock::now() + milliseconds(300);
            }
            status = FPDF_RenderPage_Continue(p, &pause);
        }
        FPDF_RenderPage_Close(p);
        FPDFBitmap_Destroy(bmp);
        renderingPage = -1;
        if (cancelled) {
            flushDirtyAreas();
            return;
        }

        if (form && pages[spec.page].widgets) {
            QImage base = img;
            img = base.copy();
            drawFields(img, pages[spec.page], spec.full, spec.clip.topLeft());
            remember(spec, base);
        }
        finishDemand(spec, img);
        flushDirtyAreas(); // typed meanwhile: other pictures of this page need it too
    }

    void remember(const RenderSpec& spec, const QImage& base)
    {
        std::erase_if(shown, [&](const Shown& s) {
            return s.spec.page == spec.page && s.spec.coversPage() == spec.coversPage();
        });
        shown.push_back({spec, base});
        if (shown.size() > kBaseBitmaps)
            shown[shown.size() - 1 - kBaseBitmaps].base = {};
        if (shown.size() > 200)
            shown.erase(shown.begin());
    }

    // Repaints only what changed in form fields, on top of the cached page.
    void flushDirtyAreas()
    {
        for (auto it = dirtyAreas.begin(); it != dirtyAreas.end();) {
            const int index = it->first;
            const auto loaded = pages.find(index);
            if (index == renderingPage) { // its fields are drawn when it finishes
                ++it;
                continue;
            }
            const Bounds b = it->second;
            it = dirtyAreas.erase(it);
            if (loaded == pages.end() || !loaded->second.handle || !loaded->second.widgets)
                continue;
            FPDF_PAGE p = loaded->second.handle;
            const QRectF n = normalised(p, b.l, b.t, b.r, b.b);
            for (const Shown& s : shown) {
                if (s.spec.page != index)
                    continue;
                const QSize full = s.spec.full;
                QRect area = QRectF(n.x() * full.width(), n.y() * full.height(), n.width() * full.width(),
                                    n.height() * full.height())
                                 .toAlignedRect()
                                 .adjusted(-3, -3, 3, 3)
                    & s.spec.clip;
                if (area.isEmpty())
                    continue;
                QImage patch = s.base.isNull() ? drawPage(p, full, area)
                                               : s.base.copy(area.translated(-s.spec.clip.topLeft()));
                drawFields(patch, loaded->second, full, area.topLeft());
                post([where = RenderSpec{index, full, area, rotation}, patch](EngineListener* l) {
                    l->onPatched(where, patch);
                });
            }
        }
    }

    // ------------------------------------------------------- background tasks

    bool sizesStep()
    {
        if (sizesSent >= pageCount)
            return false;
        const int first = sizesSent;
        const int last = std::min(pageCount, first + 100);
        std::vector<QSizeF> sizes;
        sizes.reserve(last - first);
        for (int i = first; i < last; ++i)
            sizes.push_back(pageSize(i));
        sizesSent = last;
        post([first, sizes = std::move(sizes)](EngineListener* l) { l->onPageSizes(first, sizes); });
        return true;
    }

    bool loadStep()
    {
        if (source.fullyLoaded() || source.failed() || source.size() > kKeepInMemory)
            return false;
        source.loadMore(4 * 1024 * 1024);
        return true;
    }

    // Uses the cached page if there is one, else a temporary copy, so walking
    // through a long document does not push visible pages out of the cache.
    template <class F>
    void withTextPage(int index, F&& f)
    {
        const auto it = pages.find(index);
        const bool cached = it != pages.end() && it->second.handle;
        FPDF_PAGE p = cached ? it->second.handle : FPDF_LoadPage(doc, index);
        if (!p)
            return;
        if (FPDF_TEXTPAGE t = FPDFText_LoadPage(p)) {
            f(p, t);
            FPDFText_ClosePage(t);
        }
        if (!cached)
            FPDF_ClosePage(p);
    }

    void sendText(int index)
    {
        PageText text;
        withTextPage(index, [&](FPDF_PAGE p, FPDF_TEXTPAGE t) {
            const int n = FPDFText_CountChars(t);
            text.reserve(std::max(0, n));
            for (int i = 0; i < n; ++i) {
                FS_RECTF r{};
                FPDFText_GetLooseCharBox(t, i, &r);
                const QRectF q = r.left == r.right ? QRectF() : normalised(p, r.left, r.top, r.right, r.bottom);
                text.push_back({float(q.left()), float(q.top()), float(q.right()), float(q.bottom()),
                                char32_t(FPDFText_GetUnicode(t, i))});
            }
        });
        post([index, text = std::move(text)](EngineListener* l) { l->onPageText(index, text); });
    }

    bool searchStep()
    {
        if (!searchJob.active)
            return false;
        const int id = searchJob.id;
        if (searchJob.done >= pageCount) {
            searchJob.active = false;
            post([id](EngineListener* l) { l->onSearchDone(id); });
            return true;
        }
        const int index = (searchJob.start + searchJob.done++) % pageCount;
        const QString what = SearchText(int(searchJob.text.size()), [this](int i) { return char32_t(searchJob.text[i].unicode()); },
                                        searchJob.matchCase).text;
        std::vector<SearchHit> hits;
        withTextPage(index, [&](FPDF_PAGE p, FPDF_TEXTPAGE t) {
            const SearchText page(FPDFText_CountChars(t), [t](int i) { return char32_t(FPDFText_GetUnicode(t, i)); },
                                  searchJob.matchCase);
            for (qsizetype at = 0; !what.isEmpty() && (at = page.text.indexOf(what, at)) >= 0; at += what.size()) {
                SearchHit hit;
                hit.first = page.index[at];
                hit.count = page.index[at + what.size() - 1] - hit.first + 1;
                const int rects = FPDFText_CountRects(t, hit.first, hit.count);
                for (int i = 0; i < rects; ++i) {
                    double l, top, r, b;
                    if (FPDFText_GetRect(t, i, &l, &top, &r, &b))
                        hit.rects.push_back(normalised(p, l, top, r, b));
                }
                hits.push_back(std::move(hit));
            }
        });
        if (!hits.empty())
            post([id, index, hits = std::move(hits)](EngineListener* l) { l->onSearchHits(id, index, hits); });
        return true;
    }

    void outline()
    {
        std::vector<OutlineItem> items;
        const std::function<void(FPDF_BOOKMARK, int)> walk = [&](FPDF_BOOKMARK parent, int depth) {
            for (FPDF_BOOKMARK b = FPDFBookmark_GetFirstChild(doc, parent); b && items.size() < 20000 && depth < 32;
                 b = FPDFBookmark_GetNextSibling(doc, b)) {
                OutlineItem item;
                item.depth = depth;
                item.title = readUtf16([b](void* buf, unsigned long n) { return FPDFBookmark_GetTitle(b, buf, n); });
                FPDF_DEST dest = FPDFBookmark_GetDest(doc, b);
                if (!dest) {
                    if (FPDF_ACTION a = FPDFBookmark_GetAction(b); a && FPDFAction_GetType(a) == PDFACTION_GOTO)
                        dest = FPDFAction_GetDest(doc, a);
                }
                item.to = destination(dest);
                items.push_back(std::move(item));
                walk(b, depth + 1);
            }
        };
        if (doc)
            walk(nullptr, 0);
        post([items = std::move(items)](EngineListener* l) { l->onOutline(items); });
    }

    // ----------------------------------------------------------------- saving

    // Page count of the file just written, or -1 if it cannot be read back.
    int verify(const QString& file) const
    {
        FileSource written;
        FPDF_FILEACCESS a{};
        if (!written.open(file, nullptr))
            return -1;
        FPDF_DOCUMENT check = loadFrom(written, a, password);
        const int n = check ? FPDF_GetPageCount(check) : -1;
        if (check)
            FPDF_CloseDocument(check);
        return n;
    }

    void save(const QString& target)
    {
        const auto fail = [&](const QString& why) {
            post([target, why](EngineListener* l) { l->onSaved(false, target, why, 0); });
        };
        if (!doc)
            return fail(QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "No document is open.")));

        // Leaving the field commits the text being typed.
        int focusPage = -1;
        const int focusIndex = focusedIndex(&focusPage);
        if (form)
            FORM_ForceToKillFocus(form);

        const std::wstring to = windowsPath(target);
        const QString tempName
            = QFileInfo(target).absolutePath() + QStringLiteral("/~pdfjord%1.tmp").arg(GetCurrentProcessId());
        const std::wstring temp = windowsPath(tempName);

        // Appending changes keeps signatures valid. Rewriting is the fallback
        // for files whose structure is too damaged to append to, and the way to
        // reach an XFA copy that is packed inside a compressed object.
        bool written = false;
        DWORD writeError = 0;
        const bool rewriteXfa = packedXfa && FPDF_GetSignatureCount(doc) <= 0;
        const bool canAppend = FPDF_DocumentHasValidCrossReferenceTable(doc);
        const auto attempt = [&](bool append, bool withoutXfa) {
            FileWriter out(temp);
            const bool ok = out.ok && FPDF_SaveAsCopy(doc, &out, append ? FPDF_INCREMENTAL : FPDF_NO_INCREMENTAL);
            written = out.finish() && ok && completeXrefStream(temp) && (!withoutXfa || hideXfaInFile(temp))
                && verify(tempName) == pageCount;
            writeError = out.error;
        };
        if (rewriteXfa)
            attempt(false, true);
        if (!written && canAppend)
            attempt(true, false);
        if (!written)
            attempt(false, false);
        if (!written) {
            DeleteFileW(temp.c_str());
            restoreFocus(focusPage, focusIndex);
            return fail(writeError ? windowsErrorText(writeError)
                                   : QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The document could not be written.")));
        }

        // The old file is about to disappear: keep its contents in memory.
        const bool overwriting = GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (overwriting && target.compare(path, Qt::CaseInsensitive) == 0 && !source.loadAll()) {
            DeleteFileW(temp.c_str());
            restoreFocus(focusPage, focusIndex);
            return fail(QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The original file can no longer be read.")));
        }
        BOOL moved = overwriting
            && ReplaceFileW(to.c_str(), temp.c_str(), nullptr,
                            REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr);
        if (!moved)
            moved = MoveFileExW(temp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        const DWORD moveError = GetLastError();
        restoreFocus(focusPage, focusIndex);
        if (!moved) {
            DeleteFileW(temp.c_str());
            return fail(windowsErrorText(moveError));
        }

        WIN32_FILE_ATTRIBUTE_DATA data{};
        GetFileAttributesExW(to.c_str(), GetFileExInfoStandard, &data);
        const qint64 mtime = (qint64(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
        path = target;
        dirty = false; // always reported: the window may have been ahead of us
        post([](EngineListener* l) { l->onDirtyChanged(false); });
        post([target, mtime](EngineListener* l) { l->onSaved(true, target, {}, mtime); });
    }

    void restoreFocus(int pageIndex, int annotIndex)
    {
        if (annotIndex >= 0)
            focusAnnot(pageIndex, annotIndex);
        syncFocus();
    }

    // --------------------------------------------------------------- printing

    bool printStep()
    {
        PrintJob& job = printJob;
        if (!job.dc)
            return false;
        const auto finish = [&](const QString& error) {
            const int done = int(job.next), total = int(job.pages.size());
            error.isEmpty() ? EndDoc(job.dc) : AbortDoc(job.dc);
            DeleteDC(job.dc);
            job = {};
            printing = false;
            post([=](EngineListener* l) { l->onPrintProgress(error.isEmpty() ? total : done, total, error); });
            return true;
        };
        if (job.next >= job.pages.size())
            return finish({});
        if (StartPage(job.dc) <= 0)
            return finish(QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The printer stopped responding.")));
        printPage(job.dc, job.pages[job.next]);
        if (EndPage(job.dc) <= 0)
            return finish(QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The printer stopped responding.")));
        ++job.next;
        const int done = int(job.next), total = int(job.pages.size());
        if (done < total)
            post([=](EngineListener* l) { l->onPrintProgress(done, total, {}); });
        return true;
    }

    void printPage(HDC dc, int index)
    {
        FPDF_PAGE p = page(index);
        if (!p)
            return;
        const double dpiX = GetDeviceCaps(dc, LOGPIXELSX), dpiY = GetDeviceCaps(dc, LOGPIXELSY);
        const int areaW = GetDeviceCaps(dc, HORZRES), areaH = GetDeviceCaps(dc, VERTRES);
        double w = FPDF_GetPageWidthF(p), h = FPDF_GetPageHeightF(p);
        const bool turn = (w > h) != (areaW / dpiX > areaH / dpiY);
        if (turn)
            std::swap(w, h);
        const double shrink = std::min({1.0, areaW / (w / 72 * dpiX), areaH / (h / 72 * dpiY)});
        const int pw = int(w / 72 * dpiX * shrink), ph = int(h / 72 * dpiY * shrink);
        const int x = (areaW - pw) / 2, y = (areaH - ph) / 2;
        const int rotate = turn ? 1 : 0;

        if (!form || !pages[index].widgets) { // text and lines go to the printer as vectors
            FPDF_RenderPage(dc, p, x, y, pw, ph, rotate, FPDF_ANNOT | FPDF_PRINTING);
            return;
        }
        // Current field contents are only available as a bitmap.
        const double k = std::min(1.0, 300.0 / std::max(dpiX, dpiY));
        QImage img(std::max(1, int(pw * k)), std::max(1, int(ph * k)), QImage::Format_RGB32);
        if (img.isNull())
            return;
        FPDF_BITMAP bmp = wrap(img);
        FPDFBitmap_FillRect(bmp, 0, 0, img.width(), img.height(), 0xFFFFFFFF);
        FPDF_RenderPageBitmap(bmp, p, 0, 0, img.width(), img.height(), rotate, FPDF_ANNOT | FPDF_PRINTING);
        FPDF_FFLDraw(form, bmp, p, 0, 0, img.width(), img.height(), rotate, FPDF_ANNOT | FPDF_PRINTING);
        FPDFBitmap_Destroy(bmp);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), img.width(), -img.height(), 1, 32, BI_RGB};
        SetStretchBltMode(dc, HALFTONE);
        StretchDIBits(dc, x, y, pw, ph, 0, 0, img.width(), img.height(), img.constBits(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }
};

// ----------------------------------------------------------------- interface

static std::atomic<bool> g_engineExists{false};

PdfEngine::PdfEngine() : d(std::make_unique<Impl>())
{
    if (g_engineExists.exchange(true))
        qFatal("PDFium is process-wide: only one PdfEngine may exist at a time");
    BOOL smooth = FALSE;
    UINT type = 0;
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &type, 0);
    if (smooth && type == FE_FONTSMOOTHINGCLEARTYPE)
        d->renderFlags |= FPDF_LCD_TEXT;
    d->thread = std::thread([impl = d.get()] { impl->run(); });
}

PdfEngine::~PdfEngine()
{
    {
        std::lock_guard lock(d->mutex);
        d->quit = true;
        d->wake = nullptr;
    }
    d->cv.notify_one();
    if (d->printStarter.joinable())
        d->printStarter.join();
    d->thread.join();
    g_engineExists = false;
}

void PdfEngine::setWake(std::function<void()> wake)
{
    bool pending;
    {
        std::lock_guard lock(d->mutex);
        d->wake = wake;
        pending = !d->outbox.empty();
    }
    if (pending && wake)
        wake();
}

void PdfEngine::drain(EngineListener* listener)
{
    decltype(d->outbox) batch;
    {
        std::lock_guard lock(d->mutex);
        batch.swap(d->outbox);
    }
    for (auto& [seq, call] : batch) {
        {
            std::lock_guard lock(d->mutex);
            d->processedSeq = seq;
        }
        call(listener);
    }
}

void PdfEngine::open(const QString& path, const QString& password, const ViewHint& hint)
{
    d->enqueue([=, this] { d->open(path, password, hint); }, true);
}

void PdfEngine::setDemand(std::vector<RenderSpec> wanted)
{
    {
        std::lock_guard lock(d->mutex);
        // Skip bitmaps that are finished but still on their way to the UI.
        std::erase_if(wanted, [this](const RenderSpec& w) {
            return std::any_of(d->recentlyDone.begin(), d->recentlyDone.end(),
                               [&](const auto& e) { return e.first > d->processedSeq && e.second == w; });
        });
        if (wanted == d->demand)
            return;
        d->demand = std::move(wanted);
        d->interrupt = true;
    }
    d->cv.notify_one();
}

void PdfEngine::requestText(int page)
{
    {
        std::lock_guard lock(d->mutex);
        if (std::find(d->textWanted.begin(), d->textWanted.end(), page) != d->textWanted.end())
            return;
        d->textWanted.push_back(page);
    }
    d->cv.notify_one();
}

void PdfEngine::requestOutline()
{
    d->enqueue([this] { d->outline(); });
}

void PdfEngine::setRotation(int quarterTurns)
{
    d->enqueue(
        [=, this] {
            d->rotation = quarterTurns & 3;
            d->shown.clear();
            d->dirtyAreas.clear();
            d->metaSent.clear();
            d->sizesSent = 0;
            for (auto& [index, p] : d->pages) {
                if (p.handle)
                    d->sendMeta(index, p);
            }
            d->syncFocus();
            d->searchJob = {}; // its marks were placed for the old direction
        },
        true);
}

void PdfEngine::search(int id, const QString& text, bool matchCase, int startPage)
{
    d->enqueue([=, this] { d->searchJob = {id, text, matchCase, startPage, 0, d->doc && !text.isEmpty()}; });
}

void PdfEngine::jump(const Destination& to)
{
    d->enqueue([=, this] { d->jump(to); });
}

bool PdfEngine::finishCommands(int ms)
{
    struct Mark {
        std::mutex mutex;
        std::condition_variable cv;
        bool reached = false;
    };
    const auto mark = std::make_shared<Mark>();
    d->enqueue([mark] {
        std::lock_guard lock(mark->mutex);
        mark->reached = true;
        mark->cv.notify_one();
    });
    std::unique_lock lock(mark->mutex);
    return mark->cv.wait_for(lock, milliseconds(ms), [&] { return mark->reached; });
}

void PdfEngine::formMouse(MouseEvent event, int page, QPointF at, int modifiers)
{
    d->enqueue([=, this] {
        FPDF_PAGE p = d->form ? d->page(page) : nullptr;
        if (!p) {
            d->syncFocus(event == MouseEvent::Down);
            return;
        }
        double x, y;
        d->toPage(p, at, &x, &y);
        switch (event) {
        case MouseEvent::Down:
            FORM_OnMouseMove(d->form, p, modifiers, x, y);
            FORM_OnLButtonDown(d->form, p, modifiers, x, y);
            break;
        case MouseEvent::Up:
            FORM_OnLButtonUp(d->form, p, modifiers, x, y);
            break;
        case MouseEvent::Move:
            FORM_OnMouseMove(d->form, p, modifiers, x, y);
            break;
        case MouseEvent::DoubleClick:
            FORM_OnLButtonDoubleClick(d->form, p, modifiers, x, y);
            break;
        }
        d->syncFocus(event == MouseEvent::Down);
    });
}

void PdfEngine::formWheel(int page, QPointF at, int modifiers, int dx, int dy)
{
    d->enqueue([=, this] {
        FPDF_PAGE p = d->form ? d->page(page) : nullptr;
        double x = 0, y = 0;
        if (p)
            d->toPage(p, at, &x, &y);
        const FS_POINTF pt{float(x), float(y)};
        if (!p || !FORM_OnMouseWheel(d->form, p, modifiers, &pt, dx, dy))
            d->post([=](EngineListener* l) { l->onWheelIgnored(dx, dy); });
    });
}

void PdfEngine::formKey(int virtualKey, int modifiers)
{
    d->enqueue([=, this] {
        if (!d->focus.active())
            return;
        FPDF_PAGE p = d->page(d->focus.page);
        FORM_OnKeyDown(d->form, p, virtualKey, modifiers);
        if (virtualKey == FWL_VKEY_Delete && d->focus.acceptsText())
            d->setDirty(true);
        d->syncFocus();
    });
}

void PdfEngine::formText(const QString& text)
{
    d->enqueue([=, this] {
        if (!d->focus.active())
            return;
        for (const QChar c : text) {
            if (!d->focus.active())
                break;
            FORM_OnChar(d->form, d->page(d->focus.page), c.unicode(), 0);
            if (d->focus.acceptsText() && c != u'\x1b')
                d->setDirty(true);
            d->syncFocus();
        }
    });
}

void PdfEngine::formPaste(const QString& pasted)
{
    d->enqueue([this, text = pasted]() mutable {
        if (!d->focus.acceptsText())
            return;
        if (!d->focus.multiline) { // several lines become one
            while (text.endsWith(u'\n') || text.endsWith(u'\r'))
                text.chop(1);
            text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
            for (QChar& c : text) {
                if (c == u'\n' || c == u'\r' || c == u'\t')
                    c = u' ';
            }
        }
        if (text.isEmpty())
            return;
        FORM_ReplaceSelection(d->form, d->page(d->focus.page), reinterpret_cast<FPDF_WIDESTRING>(text.utf16()));
        d->setDirty(true);
    });
}

void PdfEngine::formEdit(EditOp op)
{
    d->enqueue([=, this] {
        if (!d->focus.active())
            return;
        FPDF_PAGE p = d->page(d->focus.page);
        switch (op) {
        case EditOp::SelectAll:
            FORM_SelectAllText(d->form, p);
            break;
        case EditOp::Undo:
            if (FORM_CanUndo(d->form, p) && FORM_Undo(d->form, p) && d->focus.acceptsText())
                d->setDirty(true);
            break;
        case EditOp::Redo:
            if (FORM_CanRedo(d->form, p) && FORM_Redo(d->form, p) && d->focus.acceptsText())
                d->setDirty(true);
            break;
        case EditOp::Cut:
        case EditOp::Copy: {
            const QString s = readUtf16(
                [&](void* buf, unsigned long n) { return FORM_GetSelectedText(d->form, p, buf, n); });
            if (s.isEmpty())
                return;
            d->post([s](EngineListener* l) { l->onCopyText(s); });
            if (op == EditOp::Cut && d->focus.acceptsText()) {
                const char16_t none = 0;
                FORM_ReplaceSelection(d->form, p, reinterpret_cast<FPDF_WIDESTRING>(&none));
                d->setDirty(true);
            }
            break;
        }
        }
    });
}

void PdfEngine::formTab(bool backwards, int startPage)
{
    d->enqueue([=, this] { d->tab(backwards, startPage); });
}

void PdfEngine::formEnter(int startPage)
{
    d->enqueue([=, this] {
        if (d->focus.active() && d->focus.type == FPDF_FORMFIELD_TEXTFIELD && !d->focus.multiline) {
            d->tab(false, startPage);
            return;
        }
        if (d->focus.active()) {
            FORM_OnChar(d->form, d->page(d->focus.page), '\r', 0);
            if (d->focus.acceptsText())
                d->setDirty(true);
        }
        d->syncFocus(true);
    });
}

void PdfEngine::formLeave()
{
    d->enqueue([this] {
        if (d->form)
            FORM_ForceToKillFocus(d->form);
        d->syncFocus();
    });
}

void PdfEngine::save(const QString& path)
{
    d->enqueue([=, this] { d->save(path); }, true);
}

void PdfEngine::print(void* hdc, const QString& title, std::vector<int> pages, const QString& outputFile)
{
    if (d->printing.exchange(true)) {
        DeleteDC(HDC(hdc));
        d->post([](EngineListener* l) {
            l->onPrintProgress(0, 0, QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "Another print job is still running.")));
        });
        return;
    }
    if (d->printStarter.joinable())
        d->printStarter.join();
    // Drivers that print to a file ask for its name in StartDoc, which returns
    // only after the answer. The document must stay usable until then.
    d->printStarter = std::thread([impl = d.get(), dc = HDC(hdc), name = title.toStdWString(),
                                   output = outputFile.toStdWString(), pages = std::move(pages)]() mutable {
        DOCINFOW info{sizeof(info)};
        info.lpszDocName = name.c_str();
        if (!output.empty())
            info.lpszOutput = output.c_str();
        if (StartDocW(dc, &info) <= 0) {
            const DWORD code = GetLastError();
            const bool cancelled = code == ERROR_CANCELLED || code == ERROR_PRINT_CANCELLED;
            DeleteDC(dc);
            impl->printing = false;
            impl->post([cancelled](EngineListener* l) {
                l->onPrintProgress(0, 0, cancelled ? QString()
                                                   : QStringLiteral(QT_TRANSLATE_NOOP("PdfEngine", "The printer did not accept the document.")));
            });
            return;
        }
        impl->enqueue([impl, dc, pages = std::move(pages)]() mutable { impl->printJob = {dc, std::move(pages), 0}; }, true);
    });
}
