#include "Icons.h"
#include "Theme.h"

#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>

namespace {
class GlyphEngine : public QIconEngine {
public:
    explicit GlyphEngine(Glyph g) : m_glyph(g) {}
    QIconEngine* clone() const override { return new GlyphEngine(*this); }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), size), mode, state);
        return pm;
    }

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        const Theme& t = theme();
        const QColor color = mode == QIcon::Disabled ? t.disabled : state == QIcon::On ? t.accent : t.text;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->translate(rect.topLeft());
        p->scale(rect.width() / 24., rect.height() / 24.);
        p->setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        draw(*p);
        p->restore();
    }

private:
    static void line(QPainter& p, std::initializer_list<QPointF> pts) { p.drawPolyline(pts.begin(), int(pts.size())); }

    void draw(QPainter& p) const
    {
        switch (m_glyph) {
        case Glyph::Open:
            line(p, {{3, 19}, {3, 5}, {9, 5}, {11, 8}, {19, 8}, {19, 11}});
            line(p, {{3, 19}, {6, 11}, {22, 11}, {19, 19}, {3, 19}});
            break;
        case Glyph::Save:
            line(p, {{4, 4}, {16, 4}, {20, 8}, {20, 20}, {4, 20}, {4, 4}});
            line(p, {{8, 4}, {8, 9}, {15, 9}, {15, 4}});
            line(p, {{7, 20}, {7, 13}, {17, 13}, {17, 20}});
            break;
        case Glyph::Print:
            line(p, {{7, 9}, {7, 3}, {17, 3}, {17, 9}});
            line(p, {{7, 17}, {4, 17}, {4, 9}, {20, 9}, {20, 17}, {17, 17}});
            p.drawRect(QRectF(7, 14, 10, 7));
            break;
        case Glyph::ZoomOut: line(p, {{5, 12}, {19, 12}}); break;
        case Glyph::ZoomIn:
            line(p, {{5, 12}, {19, 12}});
            line(p, {{12, 5}, {12, 19}});
            break;
        case Glyph::FitWidth:
            line(p, {{3, 4}, {3, 20}});
            line(p, {{21, 4}, {21, 20}});
            line(p, {{6, 12}, {18, 12}});
            line(p, {{9, 9}, {6, 12}, {9, 15}});
            line(p, {{15, 9}, {18, 12}, {15, 15}});
            break;
        case Glyph::FitPage:
            p.drawRect(QRectF(5, 3, 14, 18));
            line(p, {{9, 10}, {12, 7}, {15, 10}});
            line(p, {{9, 14}, {12, 17}, {15, 14}});
            break;
        case Glyph::Find:
            p.drawEllipse(QPointF(10.5, 10.5), 6.5, 6.5);
            line(p, {{15.5, 15.5}, {21, 21}});
            break;
        case Glyph::Outline:
            for (const double y : {6., 12., 18.}) {
                line(p, {{4, y}, {4.5, y}});
                line(p, {{8, y}, {20, y}});
            }
            break;
        case Glyph::Menu:
            for (const double y : {6., 12., 18.})
                line(p, {{4, y}, {20, y}});
            break;
        case Glyph::Previous: line(p, {{5, 15}, {12, 8}, {19, 15}}); break;
        case Glyph::Next: line(p, {{5, 9}, {12, 16}, {19, 9}}); break;
        case Glyph::Down: line(p, {{6, 9}, {12, 15}, {18, 9}}); break;
        case Glyph::Close:
            line(p, {{6, 6}, {18, 18}});
            line(p, {{18, 6}, {6, 18}});
            break;
        }
    }

    Glyph m_glyph;
};
}

QIcon glyphIcon(Glyph g)
{
    return QIcon(new GlyphEngine(g));
}
