#pragma once
#include "PdfEngine.h"

#include <QAbstractScrollArea>
#include <QTimer>

#include <map>
#include <optional>
#include <set>
#include <unordered_map>

// Continuous page view. Layout and scrolling are in device pixels, so page
// bitmaps are copied to the screen 1:1 at any display scaling.
class PdfView : public QAbstractScrollArea, public EngineListener {
    Q_OBJECT
public:
    PdfView(PdfEngine* engine, const ViewHint& initial, QWidget* parent = nullptr);

    bool hasDocument() const { return !m_pages.empty(); }
    int pageCount() const { return int(m_pages.size()); }
    int currentPage() const { return m_current; }
    double zoom() const { return m_scale / pxPerPt(); }
    ZoomMode zoomMode() const { return m_mode; }
    ViewHint viewHint() const;
    // Shown in the middle while no document is open.
    void setPlaceholder(const QString& text);
    bool fieldFocused() const { return m_focus.active(); }

    void goTo(int page, double y = 0, bool remember = true);
    void goBack();
    void follow(const Destination& to); // a link or bookmark
    void setZoom(double zoom, std::optional<QPointF> anchor = {});
    void setZoomMode(ZoomMode mode);
    void zoomStep(int direction);
    void rotateBy(int quarterTurns);

    void copy();
    void cut();
    void paste();
    void undo();
    void redo();
    void selectAll();

    void find(const QString& text, bool matchCase);
    void findNext(int direction);

signals:
    void opened(const DocInfo& info);
    void openFailed(OpenError error, const QString& detail);
    void currentPageChanged(int page);
    void zoomChanged();
    void dirtyChanged(bool dirty);
    void saved(bool ok, const QString& path, const QString& error, qint64 mtime);
    void printProgress(int done, int total, const QString& error);
    void outlineReady(const std::vector<OutlineItem>& items);
    void searchChanged(int current, int total, bool finished);
    void hoverText(const QString& text);
    void uriActivated(const QString& uri);
    void firstPageShown();

protected:
    void paintEvent(QPaintEvent*) override;
    void showEvent(QShowEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void inputMethodEvent(QInputMethodEvent*) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery) const override;
    bool focusNextPrevChild(bool) override { return false; }
    bool viewportEvent(QEvent*) override;

private:
    // EngineListener
    void onOpened(const DocInfo&) override;
    void onOpenFailed(OpenError e, const QString& s) override { emit openFailed(e, s); }
    void onPageSizes(int first, const std::vector<QSizeF>&) override;
    void onRendered(const RenderSpec&, const QImage&, bool partial) override;
    void onPatched(const RenderSpec& area, const QImage&) override;
    void onPageMeta(int page, const std::vector<FieldInfo>&, const std::vector<LinkInfo>&) override;
    void onPageText(int page, const PageText&) override;
    void onSearchHits(int id, int page, const std::vector<SearchHit>&) override;
    void onSearchDone(int id) override;
    void onOutline(const std::vector<OutlineItem>& o) override { emit outlineReady(o); }
    void onFocusChanged(const FocusInfo&) override;
    void onDirtyChanged(bool d) override { emit dirtyChanged(d); }
    void onCopyText(const QString&) override;
    void onWheelIgnored(int dx, int dy) override;
    void onGoTo(int page, double y) override { goTo(page, y); }
    void onOpenUri(const QString& uri) override { emit uriActivated(uri); }
    void onSaved(bool ok, const QString& p, const QString& e, qint64 t) override { emit saved(ok, p, e, t); }
    void onPrintProgress(int d, int t, const QString& e) override { emit printProgress(d, t, e); }

    QString m_placeholder;

    struct Page {
        QSizeF points;
        QSize px;
        int y = 0;
    };
    struct Images {
        QImage full; // the whole page, possibly at another zoom
        QSize fullSize;
        bool partial = false;
        QImage region; // sharp part of the page when zoomed in far
        RenderSpec regionSpec;
    };
    struct Meta {
        std::vector<FieldInfo> fields;
        std::vector<LinkInfo> links;
    };
    struct Spot { // a point on a page, normalised
        int page = -1;
        QPointF at;
    };
    struct TextPos {
        int page = -1;
        int index = 0;
        auto operator<=>(const TextPos&) const = default;
    };

    double pxPerPt() const { return devicePixelRatioF() * 96. / 72; }
    QSize viewSize() const;
    QPoint offset() const;
    QRect pageRect(int page) const; // in viewport device pixels
    int pageAt(int contentY) const;
    std::pair<int, int> visiblePages() const;
    Spot spotAt(QPointF widgetPos, bool clamp) const;
    void updateArea(const QRect& deviceRect);

    void relayout();
    void updateScrollBars();
    void applyScale(double scale, std::optional<QPointF> anchor);
    void refit();
    void updateDemand();
    void demandSoon() { m_demandTimer.start(70); }
    void updateCurrentPage();
    void setCurrentPage(int page);
    bool inField() const { return m_focus.active() || m_awaitFocus; }
    void trimImages();
    void showRect(int page, const QRectF& rect);

    const FieldInfo* fieldAt(const Spot&) const;
    const LinkInfo* linkAt(const Spot&) const;
    bool overFocusedList(const Spot&) const;
    void updateHover(QPointF widgetPos);
    void typed(const QString& text);

    TextPos textPosAt(const Spot&) const;
    std::pair<TextPos, TextPos> selection() const;
    bool hasSelection() const;
    void clearSelection();
    void copySelection();
    void paintMarks(QPainter& p, int page, const QRect& r);

    PdfEngine* m_engine;
    std::vector<Page> m_pages;
    std::unordered_map<int, Images> m_images;
    std::unordered_map<int, Meta> m_meta;
    std::unordered_map<int, PageText> m_text;
    std::set<int> m_textRequested;
    QSize m_content;
    int m_laidOutWidth = 0; // viewport width the layout was made for
    double m_scale; // device pixels per PDF point
    double m_dpr;   // the display scaling m_scale was made for
    ZoomMode m_mode;
    int m_rotation = 0;
    int m_current = 0;
    bool m_hasForm = false;
    bool m_layoutBusy = false;
    bool m_firstShown = false;
    QTimer m_demandTimer;
    std::vector<Spot> m_history;

    FocusInfo m_focus;
    // A field was clicked, or Tab pressed, and the engine has not answered yet.
    // Keys pressed meanwhile are meant for the field.
    bool m_awaitFocus = false;
    bool m_awaitCopy = false; // text for the clipboard was asked for
    bool m_formCapture = false;
    bool m_scrollToFocus = false; // after Tab; a clicked field is in view already
    bool m_selecting = false;
    bool m_moved = false;
    bool m_panning = false;
    QPointF m_pressPos;
    QPointF m_lastPos;
    QTimer m_autoScroll;
    Spot m_selAnchor, m_selCaret;
    std::optional<std::pair<TextPos, TextPos>> m_fixedSelection; // word or everything
    bool m_copyWhenReady = false;

    int m_searchId = 0;
    QString m_searchText;
    bool m_searchCase = false;
    std::map<int, std::vector<SearchHit>> m_hits;
    bool m_searchDone = true;
    int m_hitPage = -1;
    int m_hitIndex = 0;
};
