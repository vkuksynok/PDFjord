#pragma once
#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

// All page positions that cross this interface are normalised: (0,0) is the
// top-left and (1,1) the bottom-right corner of the page as displayed.

enum class ZoomMode { Custom, FitWidth, FitPage };

struct ViewHint {
    QSize viewport;            // device pixels
    double pxPerPt = 96. / 72; // device pixels per PDF point at 100 %
    ZoomMode mode = ZoomMode::FitWidth;
    double zoom = 1.0;
};

namespace ViewMath {
inline int margin(double pxPerPt) { return int(8 * pxPerPt * 72 / 96 + .5); }

// Device pixels per PDF point for a page in the given viewport. Shared by the
// engine (first page, rendered before the window exists) and the view.
inline double scaleFor(const ViewHint& h, QSizeF page)
{
    if (h.mode == ZoomMode::Custom || page.isEmpty() || h.viewport.isEmpty())
        return h.zoom * h.pxPerPt;
    const double m = 2 * margin(h.pxPerPt);
    double s = (h.viewport.width() - m) / page.width();
    if (h.mode == ZoomMode::FitPage)
        s = std::min(s, (h.viewport.height() - m) / page.height());
    return std::clamp(s, 0.05 * h.pxPerPt, 2.0 * h.pxPerPt);
}
inline QSize pagePixels(QSizeF page, double scale)
{
    return {std::max(1, int(page.width() * scale + .5)), std::max(1, int(page.height() * scale + .5))};
}
constexpr qint64 kMaxFullPagePixels = 12'000'000; // above this only a region is rendered
}

// What to render: `clip` is the part of the page wanted, in pixels, when the
// whole page is `full` pixels in size.
struct RenderSpec {
    int page = -1;
    QSize full;
    QRect clip;
    int rotation = 0; // quarter turns, as given to setRotation()
    bool coversPage() const { return clip == QRect(QPoint(), full); }
    bool operator==(const RenderSpec&) const = default;
};

struct FieldInfo {
    QRectF rect;
    int type = 0; // FPDF_FORMFIELD_*
    bool readOnly = false;
};
// A place in the document. The point is in the page's own coordinates and may be
// missing (NaN); PdfEngine::jump() works out where that is on the screen.
struct Destination {
    int page = -1;
    double x = std::numeric_limits<double>::quiet_NaN();
    double y = std::numeric_limits<double>::quiet_NaN();
    bool wholePage() const { return std::isnan(x) && std::isnan(y); }
};
struct LinkInfo {
    QRectF rect;
    Destination to;
    QString uri;
};
struct TextChar {
    float x0, y0, x1, y1;
    char32_t ch;
};
using PageText = std::vector<TextChar>;
struct SearchHit {
    int first = 0;
    int count = 0;
    std::vector<QRectF> rects;
};
struct OutlineItem {
    QString title;
    int depth = 0;
    Destination to;
};
struct FocusInfo {
    int page = -1;
    int type = 0;
    bool readOnly = false;
    bool multiline = false;
    QRectF rect;
    bool active() const { return page >= 0; }
    bool acceptsText() const { return active() && !readOnly && (type == 6 || type == 4); }
    bool operator==(const FocusInfo&) const = default;
};
struct DocInfo {
    int pageCount = 0;
    QSizeF firstPage;
    bool hasForm = false;
    bool dynamicXfa = false;
    qint64 modifiedTime = 0;
};

enum class OpenError { None, Password, File, Format, Security };
enum class MouseEvent { Down, Up, Move, DoubleClick };
enum class EditOp { SelectAll, Undo, Redo, Cut, Copy };

// Called on the UI thread, from PdfEngine::drain().
class EngineListener {
public:
    virtual ~EngineListener() = default;
    virtual void onOpened(const DocInfo&) {}
    virtual void onOpenFailed(OpenError, const QString&) {}
    virtual void onPageSizes(int /*first*/, const std::vector<QSizeF>&) {}
    virtual void onRendered(const RenderSpec&, const QImage&, bool /*partial*/) {}
    virtual void onPatched(const RenderSpec& /*area*/, const QImage&) {}
    virtual void onPageMeta(int /*page*/, const std::vector<FieldInfo>&, const std::vector<LinkInfo>&) {}
    virtual void onPageText(int /*page*/, const PageText&) {}
    virtual void onSearchHits(int /*id*/, int /*page*/, const std::vector<SearchHit>&) {}
    virtual void onSearchDone(int /*id*/) {}
    virtual void onOutline(const std::vector<OutlineItem>&) {}
    // Also sent, unchanged, as the answer to every mouse press and Tab.
    virtual void onFocusChanged(const FocusInfo&) {}
    virtual void onDirtyChanged(bool) {}
    virtual void onCopyText(const QString&) {}
    virtual void onWheelIgnored(int /*dx*/, int /*dy*/) {}
    virtual void onGoTo(int /*page*/, double /*y*/) {}
    virtual void onOpenUri(const QString&) {}
    virtual void onSaved(bool /*ok*/, const QString& /*path*/, const QString& /*error*/, qint64 /*mtime*/) {}
    virtual void onPrintProgress(int /*done*/, int /*total*/, const QString& /*error*/) {}
};

// PDFium is single threaded, so everything that touches the document runs on
// one dedicated thread. Public methods only queue work and never block.
// PDFium is also process-wide, so there can be only one engine at a time.
class PdfEngine {
public:
    PdfEngine();
    ~PdfEngine();

    // Results are queued until a listener exists; `wake` is called from the
    // engine thread whenever drain() should be called on the UI thread.
    void setWake(std::function<void()> wake);
    void drain(EngineListener* listener);

    void open(const QString& path, const QString& password, const ViewHint& hint);

    // Replaces the list of wanted bitmaps, most important first. Work that is
    // no longer wanted is cancelled, even in the middle of a page.
    void setDemand(std::vector<RenderSpec> wanted);
    void requestText(int page);
    void requestOutline();
    void setRotation(int quarterTurns);
    void search(int id, const QString& text, bool matchCase, int startPage);
    void jump(const Destination& to); // answered with onGoTo()

    void formMouse(MouseEvent, int page, QPointF at, int modifiers);
    void formWheel(int page, QPointF at, int modifiers, int dx, int dy);
    void formKey(int virtualKey, int modifiers);
    void formText(const QString& text);
    void formPaste(const QString& text);
    void formEdit(EditOp);
    void formTab(bool backwards, int startPage);
    void formEnter(int startPage); // next field, or a new line where there are several
    void formLeave();

    // Waits until everything asked for so far has been done, so that drain()
    // delivers its outcome. False if that takes longer than `ms`.
    bool finishCommands(int ms);

    void save(const QString& path);

    // Takes ownership of the printer device context. With `outputFile`, drivers
    // that print to a file write there instead of asking. When the user cancels
    // that question, onPrintProgress() reports 0 of 0 pages and no error.
    void print(void* hdc, const QString& title, std::vector<int> pages, const QString& outputFile = {});

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
