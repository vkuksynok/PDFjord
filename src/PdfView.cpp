#include "PdfView.h"

#include "Shell.h"
#include "Theme.h"

#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>

#include <cmath>
#include <utility>

namespace {
// Every document is a process of its own, and drawing a page again is quick:
// keep what is around the window, not everything that was seen.
constexpr qint64 kImageBudget = 96ll * 1024 * 1024;
// On the page, which is white in both themes.
constexpr QColor kSelection(150, 222, 212), kMatch(255, 236, 130), kCurrentMatch(120, 200, 255);
constexpr int kCombo = 4, kList = 5, kText = 6;

int engineModifiers(Qt::KeyboardModifiers m)
{
    return (m & Qt::ShiftModifier ? 1 : 0) | (m & Qt::ControlModifier ? 2 : 0) | (m & Qt::AltModifier ? 4 : 0);
}

int virtualKey(int key)
{
    switch (key) {
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_End: return 0x23;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Delete: return 0x2E;
    default: return 0;
    }
}

bool isWordChar(char32_t c)
{
    return QChar::isLetterOrNumber(c) || c == U'_' || c == U'\'';
}
}

PdfView::PdfView(PdfEngine* engine, const ViewHint& initial, QWidget* parent)
    : QAbstractScrollArea(parent), m_engine(engine), m_scale(initial.zoom * initial.pxPerPt), m_mode(initial.mode)
{
    m_dpr = devicePixelRatioF();
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    // Always present, so the page width is known before the window is laid out.
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    // Nothing to scroll: the theme shows no handle then.
    verticalScrollBar()->setEnabled(false);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this,
            [this](int min, int max) { verticalScrollBar()->setEnabled(max > min); });
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setMouseTracking(true);

    m_demandTimer.setSingleShot(true);
    connect(&m_demandTimer, &QTimer::timeout, this, &PdfView::updateDemand);
    m_autoScroll.setInterval(30);
    connect(&m_autoScroll, &QTimer::timeout, this, [this] {
        const int y = int(m_lastPos.y());
        const int over = y < 0 ? y : std::max(0, y - viewport()->height());
        if (over) {
            verticalScrollBar()->setValue(verticalScrollBar()->value() + over);
            m_selCaret = spotAt(m_lastPos, true);
            viewport()->update();
        }
    });
}

// ------------------------------------------------------------------- geometry

QSize PdfView::viewSize() const
{
    const double dpr = devicePixelRatioF();
    return {qRound(viewport()->width() * dpr), qRound(viewport()->height() * dpr)};
}

ViewHint PdfView::viewHint() const
{
    return {viewSize(), pxPerPt(), m_mode, zoom()};
}

QPoint PdfView::offset() const
{
    return {horizontalScrollBar()->value(), verticalScrollBar()->value()};
}

QRect PdfView::pageRect(int page) const
{
    const Page& p = m_pages[page];
    const int width = std::max(m_content.width(), viewSize().width());
    return QRect(QPoint((width - p.px.width()) / 2, p.y) - offset(), p.px);
}

int PdfView::pageAt(int contentY) const
{
    const auto it = std::upper_bound(m_pages.begin(), m_pages.end(), contentY,
                                     [](int y, const Page& p) { return y < p.y; });
    return std::max(0, int(it - m_pages.begin()) - 1);
}

std::pair<int, int> PdfView::visiblePages() const
{
    const int top = verticalScrollBar()->value();
    return {pageAt(top), pageAt(top + viewSize().height() - 1)};
}

PdfView::Spot PdfView::spotAt(QPointF widgetPos, bool clamp) const
{
    if (m_pages.empty())
        return {};
    const QPointF pos = widgetPos * devicePixelRatioF();
    const int page = pageAt(int(pos.y()) + verticalScrollBar()->value());
    const QRect r = pageRect(page);
    QPointF n((pos.x() - r.x()) / r.width(), (pos.y() - r.y()) / r.height());
    if (clamp)
        n = {std::clamp(n.x(), 0., 1.), std::clamp(n.y(), 0., 1.)};
    else if (n.x() < 0 || n.y() < 0 || n.x() >= 1 || n.y() >= 1)
        return {};
    return {page, n};
}

void PdfView::updateArea(const QRect& r)
{
    const double dpr = devicePixelRatioF();
    viewport()->update(
        QRectF(r.x() / dpr, r.y() / dpr, r.width() / dpr, r.height() / dpr).toAlignedRect().adjusted(-1, -1, 1, 1));
}

void PdfView::relayout()
{
    const int gap = ViewMath::margin(pxPerPt());
    int y = gap, widest = 0;
    for (Page& p : m_pages) {
        p.px = ViewMath::pagePixels(p.points, m_scale);
        p.y = y;
        y += p.px.height() + gap;
        widest = std::max(widest, p.px.width());
    }
    m_content = {widest + 2 * gap, y};
    m_laidOutWidth = viewSize().width();
    updateScrollBars();
}

void PdfView::updateScrollBars()
{
    const QSize v = viewSize();
    const double dpr = devicePixelRatioF();
    QScrollBar* h = horizontalScrollBar();
    QScrollBar* s = verticalScrollBar();
    s->setPageStep(int(v.height() * 0.92));
    s->setSingleStep(int(48 * dpr));
    s->setRange(0, m_pages.empty() ? 0 : std::max(0, m_content.height() - v.height()));
    h->setPageStep(v.width());
    h->setSingleStep(int(48 * dpr));
    // Fit width follows one page; wider pages elsewhere must not bring up a
    // horizontal bar that changes the size being fitted.
    const bool wide = !m_pages.empty() && m_content.width() > v.width() + 1;
    h->setRange(0, wide ? m_content.width() - v.width() : 0);
}

void PdfView::applyScale(double scale, std::optional<QPointF> anchor)
{
    if (m_pages.empty()) {
        m_scale = scale;
        return;
    }
    const QPointF at = anchor.value_or(QPointF(viewport()->width() / 2., 0));
    const QPointF px = at * devicePixelRatioF();
    const int page = pageAt(int(px.y()) + verticalScrollBar()->value());
    const QRect before = pageRect(page);
    const double nx = (px.x() - before.x()) / before.width();
    const double ny = (px.y() - before.y()) / before.height();

    m_layoutBusy = true;
    m_scale = scale;
    relayout();
    const QRect after = pageRect(page);
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + qRound(after.x() + nx * after.width() - px.x()));
    verticalScrollBar()->setValue(verticalScrollBar()->value() + qRound(after.y() + ny * after.height() - px.y()));
    m_layoutBusy = false;
    updateCurrentPage();
    viewport()->update();
    emit zoomChanged();
}

void PdfView::refit()
{
    if (m_pages.empty())
        return;
    QScrollBar* h = horizontalScrollBar();
    if (m_mode == ZoomMode::Custom) {
        // Pages are centred, so keep the same distance from the middle.
        const int shift = h->value() + (m_laidOutWidth - std::max(m_content.width(), m_laidOutWidth)) / 2;
        relayout();
        h->setValue(h->maximum() / 2 + shift);
    } else {
        const double scale = ViewMath::scaleFor(viewHint(), m_pages[m_current].points);
        if (std::abs(scale - m_scale) > 1e-9)
            applyScale(scale, {});
        else
            relayout();
        h->setValue(h->maximum() / 2);
    }
    viewport()->update();
}

// The final size is known only now; earlier requests were held back.
void PdfView::showEvent(QShowEvent*)
{
    refit();
    updateDemand();
}

void PdfView::resizeEvent(QResizeEvent*)
{
    refit();
    if (m_firstShown)
        demandSoon();
    else
        updateDemand();
}

bool PdfView::viewportEvent(QEvent* e)
{
    if (e->type() == QEvent::DevicePixelRatioChange) { // moved to a display with another scaling
        const double was = std::exchange(m_dpr, devicePixelRatioF());
        if (m_mode == ZoomMode::Custom)
            applyScale(m_scale * m_dpr / was, {});
        refit();
        demandSoon();
    }
    if (e->type() == QEvent::Leave)
        emit hoverText({});
    return QAbstractScrollArea::viewportEvent(e);
}

// ------------------------------------------------------------------ rendering

void PdfView::updateDemand()
{
    if (m_pages.empty() || !viewport()->isVisible())
        return;
    const auto [first, last] = visiblePages();
    const QSize view = viewSize();
    std::vector<RenderSpec> wanted;

    const auto add = [&](int page, bool visible) {
        if (page < 0 || page >= pageCount())
            return;
        const QSize full = m_pages[page].px;
        const auto it = m_images.find(page);
        const Images* have = it == m_images.end() ? nullptr : &it->second;
        if (qint64(full.width()) * full.height() <= ViewMath::kMaxFullPagePixels) {
            if (!have || have->full.isNull() || have->partial || have->fullSize != full)
                wanted.push_back({page, full, QRect(QPoint(), full), m_rotation});
            return;
        }
        // Zoomed in far: render the visible part sharply, on a coarse grid so
        // that scrolling does not change the request at every step.
        if (visible) {
            const QRect r = pageRect(page);
            const QRect seen = (QRect(QPoint(), view) & r).translated(-r.topLeft());
            const QRect clipNow = have ? have->regionSpec.clip : QRect();
            if (!seen.isEmpty()
                && (!have || have->region.isNull() || have->regionSpec.full != full || !clipNow.contains(seen))) {
                const int gx = std::max(64, view.width() / 2), gy = std::max(64, view.height() / 2);
                const QPoint a((seen.left() / gx) * gx, (seen.top() / gy) * gy);
                const QPoint b((seen.right() / gx + 1) * gx - 1, (seen.bottom() / gy + 1) * gy - 1);
                wanted.push_back({page, full, QRect(a, b) & QRect(QPoint(), full), m_rotation});
            }
        }
        if (!have || have->full.isNull()) {
            const double k = std::sqrt(2'000'000. / (double(full.width()) * full.height()));
            const QSize small(std::max(1, int(full.width() * k)), std::max(1, int(full.height() * k)));
            wanted.push_back({page, small, QRect(QPoint(), small), m_rotation});
        }
    };

    for (int i = first; i <= last; ++i)
        add(i, true);
    const bool visibleReady = wanted.empty();
    add(last + 1, false);
    add(first - 1, false);
    add(last + 2, false);
    m_engine->setDemand(std::move(wanted));

    if (visibleReady) {
        for (int i = first; i <= last; ++i) {
            if (m_textRequested.insert(i).second)
                m_engine->requestText(i);
        }
    }
}

void PdfView::onRendered(const RenderSpec& spec, const QImage& img, bool partial)
{
    if (spec.page >= pageCount() || spec.rotation != m_rotation || (partial && !spec.coversPage()))
        return;
    Images& i = m_images[spec.page];
    if (spec.coversPage()) {
        // A half-drawn page must not replace a finished one at another zoom.
        if (partial && !i.full.isNull() && !i.partial)
            return;
        i.full = img;
        i.fullSize = spec.full;
        i.partial = partial;
        if (spec.full == m_pages[spec.page].px)
            i.region = {};
    } else {
        i.region = img;
        i.regionSpec = spec;
    }
    updateArea(pageRect(spec.page));
    if (!partial) {
        trimImages();
        updateDemand();
    }
}

void PdfView::onPatched(const RenderSpec& area, const QImage& patch)
{
    const auto it = m_images.find(area.page);
    if (it == m_images.end() || area.rotation != m_rotation)
        return;
    const QSize full = area.full;
    const QPoint at = area.clip.topLeft();
    Images& i = it->second;
    const auto apply = [&](QImage& target, QPoint origin) {
        QPainter p(&target);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(at - origin, patch);
    };
    if (i.fullSize == full && !i.full.isNull())
        apply(i.full, {});
    if (i.regionSpec.full == full && !i.region.isNull())
        apply(i.region, i.regionSpec.clip.topLeft());
    const QRect r = pageRect(area.page);
    const double k = double(r.width()) / full.width();
    updateArea(QRectF(r.x() + at.x() * k, r.y() + at.y() * k, patch.width() * k, patch.height() * k).toAlignedRect());
}

void PdfView::trimImages()
{
    qint64 total = 0;
    for (const auto& [page, i] : m_images)
        total += i.full.sizeInBytes() + i.region.sizeInBytes();
    const auto [first, last] = visiblePages();
    while (total > kImageBudget) {
        int victim = -1, distance = 2;
        for (const auto& [page, i] : m_images) {
            const int d = std::max(first - page, page - last);
            if (d > distance) {
                distance = d;
                victim = page;
            }
        }
        if (victim < 0)
            return;
        const Images& i = m_images[victim];
        total -= i.full.sizeInBytes() + i.region.sizeInBytes();
        m_images.erase(victim);
    }
}

void PdfView::paintEvent(QPaintEvent* e)
{
    QPainter p(viewport());
    const double dpr = devicePixelRatioF();
    const QColor canvas = theme().canvas;
    if (m_pages.empty()) {
        p.fillRect(e->rect(), canvas);
        if (!m_placeholder.isEmpty()) {
            p.setPen(theme().muted);
            p.drawText(viewport()->rect(), Qt::AlignCenter, m_placeholder);
        }
        return;
    }
    p.scale(1 / dpr, 1 / dpr);
    const QRect exposed = QRectF(e->rect().x() * dpr, e->rect().y() * dpr, e->rect().width() * dpr,
                                 e->rect().height() * dpr)
                              .toAlignedRect();

    // Background: only the parts no page covers.
    QRegion background(exposed);
    const auto [first, last] = visiblePages();
    for (int i = first; i <= last; ++i)
        background -= pageRect(i);
    for (const QRect& r : background)
        p.fillRect(r, canvas);
    p.setPen(theme().border);
    for (int i = first; i <= last; ++i)
        p.drawRect(pageRect(i).adjusted(-1, -1, 0, 0));

    bool complete = true;
    for (int i = first; i <= last; ++i) {
        const QRect r = pageRect(i);
        if (!r.intersects(exposed))
            continue;
        const auto it = m_images.find(i);
        const Images* img = it == m_images.end() ? nullptr : &it->second;
        const bool sharpRegion = img && !img->region.isNull() && img->regionSpec.full == m_pages[i].px;
        if (!img || img->full.isNull()) {
            p.fillRect(r, Qt::white);
        } else if (img->fullSize == m_pages[i].px) {
            const QRect part = exposed & r;
            p.drawImage(part.topLeft(), img->full, part.translated(-r.topLeft()));
        } else {
            p.setRenderHint(QPainter::SmoothPixmapTransform, !m_demandTimer.isActive());
            p.drawImage(r, img->full);
        }
        if (sharpRegion) {
            p.drawImage(r.topLeft() + img->regionSpec.clip.topLeft(), img->region);
        } else if (img && !img->region.isNull() && !img->regionSpec.clip.isEmpty()) {
            const double k = double(r.width()) / img->regionSpec.full.width();
            const QRect c = img->regionSpec.clip;
            p.drawImage(QRectF(r.x() + c.x() * k, r.y() + c.y() * k, c.width() * k, c.height() * k), img->region);
        }
        complete = complete && img && !img->partial && (sharpRegion || img->fullSize == m_pages[i].px);
        paintMarks(p, i, r);
    }
    if (complete && !m_firstShown) {
        m_firstShown = true;
        QMetaObject::invokeMethod(this, &PdfView::firstPageShown, Qt::QueuedConnection);
    }
}

void PdfView::setPlaceholder(const QString& text)
{
    m_placeholder = text;
    viewport()->update();
}

void PdfView::paintMarks(QPainter& p, int page, const QRect& r)
{
    const auto mark = [&](const QRectF& n, QColor c) {
        p.fillRect(QRectF(r.x() + n.x() * r.width(), r.y() + n.y() * r.height(), n.width() * r.width(),
                          n.height() * r.height())
                       .toAlignedRect(),
                   c);
    };
    p.setCompositionMode(QPainter::CompositionMode_Multiply);
    if (const auto hits = m_hits.find(page); hits != m_hits.end()) {
        for (size_t i = 0; i < hits->second.size(); ++i) {
            const bool current = page == m_hitPage && int(i) == m_hitIndex;
            for (const QRectF& n : hits->second[i].rects)
                mark(n, current ? kCurrentMatch : kMatch);
        }
    }
    const auto text = m_text.find(page);
    if (hasSelection() && text != m_text.end()) {
        const auto [from, to] = selection();
        if (page >= from.page && page <= to.page) {
            const PageText& t = text->second;
            const int begin = page == from.page ? from.index : 0;
            const int end = page == to.page ? std::min(to.index, int(t.size())) : int(t.size());
            QRectF line;
            for (int i = begin; i < end; ++i) {
                const TextChar& c = t[i];
                if (c.x1 <= c.x0)
                    continue;
                const QRectF box(QPointF(c.x0, c.y0), QPointF(c.x1, c.y1));
                const double overlap = std::min(line.bottom(), box.bottom()) - std::max(line.top(), box.top());
                if (!line.isNull() && overlap > 0.5 * std::min(line.height(), box.height())
                    && box.left() >= line.left() - 1e-6 && box.left() - line.right() < 0.08) {
                    line |= box;
                } else {
                    if (!line.isNull())
                        mark(line, kSelection);
                    line = box;
                }
            }
            if (!line.isNull())
                mark(line, kSelection);
        }
    }
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
}

// ----------------------------------------------------------- document changes

void PdfView::onOpened(const DocInfo& info)
{
    m_images.clear();
    m_meta.clear();
    m_text.clear();
    m_textRequested.clear();
    m_hits.clear();
    m_history.clear();
    m_hitPage = -1;
    m_searchText.clear();
    m_searchDone = true;
    m_focus = {};
    m_awaitFocus = false;
    m_hasForm = info.hasForm;
    m_firstShown = false;
    m_rotation = 0;
    m_current = 0;
    clearSelection();
    // Until the real sizes arrive every page is assumed to look like the first.
    m_pages.assign(info.pageCount, Page{info.firstPage, {}, 0});
    verticalScrollBar()->setValue(0);
    if (!m_pages.empty()) {
        m_scale = ViewMath::scaleFor(viewHint(), info.firstPage);
        relayout();
        horizontalScrollBar()->setValue(horizontalScrollBar()->maximum() / 2);
    }
    emit opened(info);
    emit zoomChanged();
    emit currentPageChanged(0);
    viewport()->update();
    updateDemand();
}

void PdfView::onPageSizes(int first, const std::vector<QSizeF>& sizes)
{
    bool changed = false;
    for (size_t i = 0; i < sizes.size() && first + i < m_pages.size(); ++i) {
        changed = changed || m_pages[first + i].points != sizes[i];
        m_pages[first + i].points = sizes[i];
    }
    if (!changed)
        return;
    applyScale(m_scale, QPointF(viewport()->width() / 2., 0));
    updateDemand();
}

void PdfView::onPageMeta(int page, const std::vector<FieldInfo>& fields, const std::vector<LinkInfo>& links)
{
    m_meta[page] = {fields, links};
}

void PdfView::onFocusChanged(const FocusInfo& f)
{
    m_awaitFocus = false;
    if (f == m_focus)
        return;
    const FocusInfo old = m_focus;
    m_focus = f;
    viewport()->setAttribute(Qt::WA_InputMethodEnabled, f.acceptsText());
    setAttribute(Qt::WA_InputMethodEnabled, f.acceptsText());
    if (f.active() && std::exchange(m_scrollToFocus, false))
        showRect(f.page, f.rect);
    if (old.active()) {
        // The same field can appear on other pages: redraw those when needed.
        const auto [first, last] = visiblePages();
        std::erase_if(m_images, [&, a = first, b = last](const auto& e) {
            const auto meta = m_meta.find(e.first);
            return (e.first < a - 1 || e.first > b + 1) && meta != m_meta.end() && !meta->second.fields.empty();
        });
    }
}

// ----------------------------------------------------------------- navigation

void PdfView::updateCurrentPage()
{
    if (m_pages.empty())
        return;
    const QScrollBar* v = verticalScrollBar();
    const bool atEnd = v->maximum() > 0 && v->value() == v->maximum();
    setCurrentPage(atEnd ? pageCount() - 1 : pageAt(v->value() + viewSize().height() / 3));
}

void PdfView::setCurrentPage(int page)
{
    if (page != m_current) {
        m_current = page;
        emit currentPageChanged(page);
    }
}

void PdfView::scrollContentsBy(int, int)
{
    if (m_layoutBusy)
        return;
    viewport()->update();
    updateCurrentPage();
    updateDemand();
}

void PdfView::goTo(int page, double y, bool remember)
{
    if (page < 0 || page >= pageCount())
        return;
    if (remember)
        m_history.push_back(spotAt({viewport()->width() / 2., 0}, true));
    const Page& p = m_pages[page];
    const int gap = y > 0 ? 0 : ViewMath::margin(pxPerPt());
    verticalScrollBar()->setValue(p.y + int(y * p.px.height()) - gap);
    // Short pages, and those near the end, do not reach the top of the window.
    setCurrentPage(page);
}

void PdfView::follow(const Destination& to)
{
    if (to.wholePage())
        goTo(to.page);
    else
        m_engine->jump(to); // comes back as onGoTo()
}

void PdfView::goBack()
{
    if (m_history.empty())
        return;
    const Spot s = m_history.back();
    m_history.pop_back();
    goTo(s.page, s.at.y(), false);
}

void PdfView::showRect(int page, const QRectF& n)
{
    if (page < 0 || page >= pageCount())
        return;
    const QRect r = pageRect(page);
    const QRectF target(r.x() + n.x() * r.width(), r.y() + n.y() * r.height(), n.width() * r.width(),
                        n.height() * r.height());
    const QSize v = viewSize();
    if (target.height() > v.height() * 0.6) // too big to centre: show where it begins
        verticalScrollBar()->setValue(verticalScrollBar()->value() + int(target.top() - v.height() / 10.));
    else if (target.top() < 0 || target.bottom() > v.height())
        verticalScrollBar()->setValue(verticalScrollBar()->value() + int(target.center().y() - v.height() / 3.));
    if (target.left() < 0 || target.right() > v.width())
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + int(target.left() - v.width() / 5.));
}

void PdfView::setZoom(double zoom, std::optional<QPointF> anchor)
{
    m_mode = ZoomMode::Custom;
    applyScale(std::clamp(zoom, 0.1, 16.0) * pxPerPt(), anchor);
    demandSoon();
}

void PdfView::setZoomMode(ZoomMode mode)
{
    m_mode = mode;
    refit();
    emit zoomChanged();
    demandSoon();
}

void PdfView::zoomStep(int direction)
{
    static constexpr double steps[] = {.1, .25, .33, .5, .67, .75, .9, 1, 1.1, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5, 6, 8, 12, 16};
    const double now = zoom();
    double next = now;
    if (direction > 0) {
        for (const double s : steps) {
            if (s > now * 1.01) {
                next = s;
                break;
            }
        }
    } else {
        for (const double s : steps) {
            if (s < now * 0.99)
                next = s;
        }
    }
    setZoom(next);
}

void PdfView::rotateBy(int quarterTurns)
{
    if (m_pages.empty())
        return;
    m_rotation = (m_rotation + quarterTurns) & 3;
    const int page = m_current;
    if (quarterTurns & 1) {
        for (Page& p : m_pages)
            p.points.transpose();
    }
    m_images.clear();
    m_meta.clear();
    m_text.clear();
    m_textRequested.clear();
    clearSelection();
    m_engine->setRotation(m_rotation);
    if (!m_searchText.isEmpty()) // the marks have moved: look again
        find(m_searchText, m_searchCase);
    refit();
    goTo(page, 0, false);
    updateDemand();
}

// --------------------------------------------------------------------- search

void PdfView::find(const QString& text, bool matchCase)
{
    m_hits.clear();
    m_hitPage = -1;
    m_hitIndex = 0;
    m_searchText = text;
    m_searchCase = matchCase;
    m_searchDone = text.isEmpty();
    m_engine->search(++m_searchId, text, matchCase, m_current);
    viewport()->update();
    emit searchChanged(0, 0, m_searchDone);
}

void PdfView::onSearchHits(int id, int page, const std::vector<SearchHit>& hits)
{
    if (id != m_searchId)
        return;
    m_hits[page] = hits;
    if (m_hitPage < 0) {
        m_hitPage = page;
        m_hitIndex = -1;
        findNext(1);
    } else {
        findNext(0);
    }
}

void PdfView::onSearchDone(int id)
{
    if (id != m_searchId)
        return;
    m_searchDone = true;
    findNext(0);
}

void PdfView::findNext(int direction)
{
    int total = 0, before = 0;
    for (const auto& [page, hits] : m_hits) {
        if (page < m_hitPage)
            before += int(hits.size());
        total += int(hits.size());
    }
    if (total == 0) {
        emit searchChanged(0, 0, m_searchDone);
        return;
    }
    auto it = m_hits.find(m_hitPage);
    if (it == m_hits.end())
        return;
    if (direction) {
        m_hitIndex += direction;
        if (m_hitIndex >= int(it->second.size())) {
            if (++it == m_hits.end())
                it = m_hits.begin();
            m_hitIndex = 0;
        } else if (m_hitIndex < 0) {
            it = it == m_hits.begin() ? std::prev(m_hits.end()) : std::prev(it);
            m_hitIndex = int(it->second.size()) - 1;
        }
        if (it->first != m_hitPage) {
            m_hitPage = it->first;
            before = 0;
            for (const auto& [page, hits] : m_hits) {
                if (page < m_hitPage)
                    before += int(hits.size());
            }
        }
        const SearchHit& hit = it->second[m_hitIndex];
        if (!hit.rects.empty())
            showRect(m_hitPage, hit.rects.front());
    }
    viewport()->update();
    emit searchChanged(before + m_hitIndex + 1, total, m_searchDone);
}

// ------------------------------------------------------------- text selection

void PdfView::onPageText(int page, const PageText& text)
{
    m_text[page] = text;
    if (hasSelection())
        viewport()->update();
    if (m_copyWhenReady)
        copySelection();
}

PdfView::TextPos PdfView::textPosAt(const Spot& s) const
{
    const auto it = m_text.find(s.page);
    if (it == m_text.end())
        return {s.page, 0};
    const QSizeF size = m_pages[s.page].points;
    double best = 1e30;
    int index = 0;
    for (size_t i = 0; i < it->second.size(); ++i) {
        const TextChar& c = it->second[i];
        if (c.x1 <= c.x0)
            continue;
        const double dx = std::max({0., c.x0 - s.at.x(), s.at.x() - c.x1}) * size.width();
        const double dy = std::max({0., c.y0 - s.at.y(), s.at.y() - c.y1}) * size.height();
        const double cost = dx + 6 * dy;
        if (cost < best) {
            best = cost;
            index = int(i) + (s.at.x() > (c.x0 + c.x1) / 2 ? 1 : 0);
        }
    }
    return {s.page, index};
}

bool PdfView::hasSelection() const
{
    return m_fixedSelection || (m_selAnchor.page >= 0 && m_selCaret.page >= 0);
}

std::pair<PdfView::TextPos, PdfView::TextPos> PdfView::selection() const
{
    if (m_fixedSelection)
        return *m_fixedSelection;
    TextPos a = textPosAt(m_selAnchor), b = textPosAt(m_selCaret);
    if (b < a)
        std::swap(a, b);
    return {a, b};
}

void PdfView::clearSelection()
{
    if (hasSelection())
        viewport()->update();
    m_selAnchor = {};
    m_selCaret = {};
    m_fixedSelection.reset();
    m_copyWhenReady = false;
}

void PdfView::selectAll()
{
    if (inField()) {
        m_engine->formEdit(EditOp::SelectAll);
    } else if (hasDocument()) {
        clearSelection();
        m_fixedSelection = {TextPos{0, 0}, TextPos{pageCount() - 1, INT_MAX}};
        viewport()->update();
    }
}

void PdfView::copySelection()
{
    if (!hasSelection())
        return;
    const auto [from, to] = selection();
    bool missing = false;
    for (int page = from.page; page <= to.page; ++page) {
        if (!m_text.contains(page)) {
            missing = true;
            if (m_textRequested.insert(page).second)
                m_engine->requestText(page);
        }
    }
    m_copyWhenReady = missing;
    if (missing)
        return;
    QString out;
    for (int page = from.page; page <= to.page; ++page) {
        const PageText& t = m_text[page];
        const int begin = page == from.page ? from.index : 0;
        const int end = page == to.page ? std::min(to.index, int(t.size())) : int(t.size());
        for (int i = begin; i < end; ++i) {
            const char32_t c = t[i].ch;
            if (c == 2 || c == 0xFFFE)
                out += u'-';
            else if (c)
                out += QString::fromUcs4(&c, 1);
        }
        if (page != to.page)
            out += QStringLiteral("\r\n");
    }
    if (!out.isEmpty())
        Win::setClipboardText(window()->winId(), out);
}

void PdfView::copy()
{
    if (inField()) {
        m_awaitCopy = true;
        m_engine->formEdit(EditOp::Copy);
    } else {
        copySelection();
    }
}

void PdfView::cut()
{
    if (!inField())
        return;
    m_awaitCopy = true;
    m_engine->formEdit(EditOp::Cut);
}

void PdfView::paste()
{
    if (!m_focus.acceptsText() && !m_awaitFocus)
        return;
    if (std::exchange(m_awaitCopy, false)) { // the text just cut or copied is still on its way
        m_engine->finishCommands(2000);
        m_engine->drain(this);
    }
    if (const QString text = Win::clipboardText(window()->winId()); !text.isEmpty())
        m_engine->formPaste(text);
}

void PdfView::undo()
{
    m_engine->formEdit(EditOp::Undo);
}

void PdfView::redo()
{
    m_engine->formEdit(EditOp::Redo);
}

void PdfView::onCopyText(const QString& text)
{
    m_awaitCopy = false;
    Win::setClipboardText(window()->winId(), text);
}

// ---------------------------------------------------------------------- input

const FieldInfo* PdfView::fieldAt(const Spot& s) const
{
    const auto it = m_meta.find(s.page);
    if (it == m_meta.end())
        return nullptr;
    for (const FieldInfo& f : it->second.fields) {
        if (!f.readOnly && f.type != 7 && f.rect.contains(s.at))
            return &f;
    }
    return nullptr;
}

const LinkInfo* PdfView::linkAt(const Spot& s) const
{
    const auto it = m_meta.find(s.page);
    if (it == m_meta.end())
        return nullptr;
    for (const LinkInfo& l : it->second.links) {
        if (l.rect.contains(s.at))
            return &l;
    }
    return nullptr;
}

// Lists and open drop-downs scroll by themselves; a drop-down hangs below or
// above its field, so the whole column counts.
bool PdfView::overFocusedList(const Spot& s) const
{
    if (!m_focus.active() || s.page != m_focus.page)
        return false;
    if (m_focus.type == kCombo)
        return s.at.x() >= m_focus.rect.left() && s.at.x() <= m_focus.rect.right()
            && std::abs(s.at.y() - m_focus.rect.center().y()) < 0.3;
    return (m_focus.type == kList || m_focus.multiline) && m_focus.rect.contains(s.at);
}

void PdfView::wheelEvent(QWheelEvent* e)
{
    const QPointF pos = e->position();
    if (e->modifiers() & Qt::ControlModifier) {
        setZoom(zoom() * std::pow(1.15, e->angleDelta().y() / 120.), pos);
        e->accept();
        return;
    }
    const double dpr = devicePixelRatioF();
    QPoint d = e->pixelDelta().isNull() ? QPoint(int(e->angleDelta().x() * dpr), int(e->angleDelta().y() * dpr))
                                        : e->pixelDelta() * dpr;
    if (e->modifiers() & Qt::ShiftModifier)
        d = d.transposed();
    if (const Spot s = spotAt(pos, false); overFocusedList(s))
        m_engine->formWheel(s.page, s.at, engineModifiers(e->modifiers()), d.x(), d.y());
    else
        onWheelIgnored(d.x(), d.y());
    e->accept();
}

void PdfView::onWheelIgnored(int dx, int dy)
{
    if (dx)
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - dx);
    if (dy)
        verticalScrollBar()->setValue(verticalScrollBar()->value() - dy);
}

void PdfView::mousePressEvent(QMouseEvent* e)
{
    m_pressPos = m_lastPos = e->position();
    m_moved = false;
    if (e->button() == Qt::MiddleButton) {
        m_panning = true;
        viewport()->setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (e->button() != Qt::LeftButton || m_pages.empty())
        return;
    const Spot s = spotAt(e->position(), false);
    const bool onField = s.page >= 0 && fieldAt(s);
    if (m_hasForm && (onField || m_focus.active())) {
        clearSelection();
        m_scrollToFocus = false;
        if (s.page < 0) {
            m_engine->formLeave();
            return;
        }
        m_engine->formMouse(MouseEvent::Down, s.page, s.at, engineModifiers(e->modifiers()));
        m_awaitFocus = onField;
        if (onField || m_focus.type == kCombo) {
            m_formCapture = true;
            return;
        }
        m_engine->formMouse(MouseEvent::Up, s.page, s.at, engineModifiers(e->modifiers()));
    }
    if (e->modifiers() & Qt::ShiftModifier && m_selAnchor.page >= 0) {
        m_selCaret = spotAt(e->position(), true);
        m_fixedSelection.reset();
        viewport()->update();
    } else {
        clearSelection();
        m_selAnchor = spotAt(e->position(), true);
    }
    m_selecting = true;
}

void PdfView::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (m_panning) {
        const QPointF d = (pos - m_lastPos) * devicePixelRatioF();
        m_lastPos = pos;
        onWheelIgnored(qRound(d.x()), qRound(d.y()));
        return;
    }
    m_lastPos = pos;
    m_moved = m_moved || (pos - m_pressPos).manhattanLength() > 4;
    if (m_formCapture) {
        const Spot s = spotAt(pos, true);
        m_engine->formMouse(MouseEvent::Move, s.page, s.at, engineModifiers(e->modifiers()) | 1 << 6);
        return;
    }
    if (m_selecting) {
        if (m_moved) {
            m_selCaret = spotAt(pos, true);
            viewport()->update();
            const bool outside = pos.y() < 0 || pos.y() > viewport()->height();
            if (outside && !m_autoScroll.isActive())
                m_autoScroll.start();
            else if (!outside)
                m_autoScroll.stop();
        }
        return;
    }
    updateHover(pos);
}

void PdfView::updateHover(QPointF pos)
{
    const Spot s = spotAt(pos, false);
    Qt::CursorShape shape = Qt::ArrowCursor;
    QString hint;
    if (s.page >= 0) {
        if (const FieldInfo* f = fieldAt(s)) {
            shape = f->type == kText ? Qt::IBeamCursor : Qt::PointingHandCursor;
        } else if (const LinkInfo* l = linkAt(s)) {
            shape = Qt::PointingHandCursor;
            hint = l->to.page >= 0 ? tr("Go to page %1").arg(l->to.page + 1) : l->uri;
        } else if (const auto t = m_text.find(s.page); t != m_text.end()) {
            for (const TextChar& c : t->second) {
                if (s.at.x() >= c.x0 && s.at.x() <= c.x1 && s.at.y() >= c.y0 && s.at.y() <= c.y1) {
                    shape = Qt::IBeamCursor;
                    break;
                }
            }
        }
        if (overFocusedList(s))
            m_engine->formMouse(MouseEvent::Move, s.page, s.at, 0);
    }
    if (viewport()->cursor().shape() != shape)
        viewport()->setCursor(shape);
    emit hoverText(hint);
}

void PdfView::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton) {
        m_panning = false;
        updateHover(e->position());
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    m_autoScroll.stop();
    if (m_formCapture) {
        const Spot s = spotAt(e->position(), true);
        m_engine->formMouse(MouseEvent::Up, s.page, s.at, engineModifiers(e->modifiers()));
        m_formCapture = false;
        return;
    }
    if (!m_selecting)
        return;
    m_selecting = false;
    if (m_moved)
        return;
    if (const LinkInfo* l = linkAt(spotAt(e->position(), false))) {
        const LinkInfo link = *l;
        if (link.to.page >= 0)
            follow(link.to);
        else
            emit uriActivated(link.uri);
    }
}

void PdfView::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_pages.empty())
        return;
    const Spot s = spotAt(e->position(), false);
    if (s.page < 0)
        return;
    if (fieldAt(s)) {
        m_engine->formMouse(MouseEvent::DoubleClick, s.page, s.at, engineModifiers(e->modifiers()));
        m_formCapture = true;
        return;
    }
    const auto it = m_text.find(s.page);
    if (it == m_text.end())
        return;
    const PageText& t = it->second;
    int from = -1;
    for (size_t i = 0; i < t.size(); ++i) {
        if (s.at.x() >= t[i].x0 && s.at.x() <= t[i].x1 && s.at.y() >= t[i].y0 && s.at.y() <= t[i].y1)
            from = int(i);
    }
    if (from < 0)
        return;
    int to = from + 1;
    if (isWordChar(t[from].ch)) {
        while (from > 0 && isWordChar(t[from - 1].ch))
            --from;
        while (to < int(t.size()) && isWordChar(t[to].ch))
            ++to;
    }
    clearSelection();
    m_fixedSelection = {TextPos{s.page, from}, TextPos{s.page, to}};
    viewport()->update();
}

void PdfView::typed(const QString& text)
{
    m_engine->formText(text);
    // Known here already, so closing the window right away still asks to save.
    if (m_focus.acceptsText())
        emit dirtyChanged(true);
}

void PdfView::keyPressEvent(QKeyEvent* e)
{
    const int key = e->key();
    const auto mods = e->modifiers();
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        if (m_hasForm) {
            m_scrollToFocus = true;
            m_awaitFocus = true;
            m_engine->formTab(key == Qt::Key_Backtab || mods & Qt::ShiftModifier, m_current);
        }
        return;
    }
    QScrollBar* v = verticalScrollBar();
    if (inField()) {
        const bool scrollKey = (key == Qt::Key_PageUp || key == Qt::Key_PageDown)
            && (!m_focus.active() || (m_focus.type == kText && !m_focus.multiline));
        if (key == Qt::Key_Escape) {
            m_engine->formLeave();
            return;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            // Finishes a one-line field; in others it has a meaning.
            m_scrollToFocus = m_awaitFocus = true;
            m_engine->formEnter(m_current);
            return;
        }
        if (key == Qt::Key_Backspace) {
            typed(QStringLiteral("\b"));
            return;
        }
        if (const int vk = virtualKey(key); vk && !scrollKey) {
            m_engine->formKey(vk, engineModifiers(mods));
            if (key == Qt::Key_Delete && m_focus.acceptsText())
                emit dirtyChanged(true);
            return;
        }
        const QString text = e->text();
        const bool command = bool(mods & Qt::ControlModifier) != bool(mods & Qt::AltModifier); // AltGr is both
        if (!text.isEmpty() && text[0] >= u' ' && text[0] != u'\x7f' && !command) {
            typed(text);
            return;
        }
        if (!scrollKey) {
            e->ignore();
            return;
        }
    }

    switch (key) {
    case Qt::Key_Down: v->triggerAction(QScrollBar::SliderSingleStepAdd); break;
    case Qt::Key_Up: v->triggerAction(QScrollBar::SliderSingleStepSub); break;
    case Qt::Key_PageDown: v->triggerAction(QScrollBar::SliderPageStepAdd); break;
    case Qt::Key_PageUp: v->triggerAction(QScrollBar::SliderPageStepSub); break;
    case Qt::Key_Space:
        v->triggerAction(mods & Qt::ShiftModifier ? QScrollBar::SliderPageStepSub : QScrollBar::SliderPageStepAdd);
        break;
    case Qt::Key_Home: v->setValue(0); break;
    case Qt::Key_End: v->setValue(v->maximum()); break;
    case Qt::Key_Left:
        if (mods & Qt::AltModifier)
            goBack();
        else if (horizontalScrollBar()->maximum())
            horizontalScrollBar()->triggerAction(QScrollBar::SliderSingleStepSub);
        else
            goTo(m_current - 1, 0, false);
        break;
    case Qt::Key_Right:
        if (horizontalScrollBar()->maximum())
            horizontalScrollBar()->triggerAction(QScrollBar::SliderSingleStepAdd);
        else
            goTo(m_current + 1, 0, false);
        break;
    default: e->ignore();
    }
}

void PdfView::inputMethodEvent(QInputMethodEvent* e)
{
    if (!e->commitString().isEmpty() && m_focus.acceptsText())
        typed(e->commitString());
    e->accept();
}

QVariant PdfView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled)
        return m_focus.acceptsText();
    if (query == Qt::ImCursorRectangle && m_focus.active() && m_focus.page < pageCount()) {
        const QRect r = pageRect(m_focus.page);
        const double dpr = devicePixelRatioF();
        return QRectF((r.x() + m_focus.rect.x() * r.width()) / dpr, (r.y() + m_focus.rect.y() * r.height()) / dpr,
                      m_focus.rect.width() * r.width() / dpr, m_focus.rect.height() * r.height() / dpr);
    }
    return QAbstractScrollArea::inputMethodQuery(query);
}
