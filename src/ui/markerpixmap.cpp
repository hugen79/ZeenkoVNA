#include "markerpixmap.h"
#include <QColor>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPolygon>
#include <QRectF>
#include <cmath>

static QPixmap renderMarkerTriangle(int number, const QColor &traceColor, const QColor &bg, bool active, bool delta)
{
    const int w = kMarkerPixmapWidth, h = kMarkerPixmapHeight;
    QPixmap pm(w, h);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const double side = kMarkerSide;
    const double triH = kMarkerTriangleHeight;
    const double top = (h - triH) / 2.0;
    const double cx = w / 2.0;
    QPolygonF tri;
    tri << QPointF(cx - side / 2.0, top) << QPointF(cx + side / 2.0, top) << QPointF(cx, top + triH);

    // Outline always in the trace colour; the fill tells the active marker apart (WebVNA).
    p.setPen(QPen(traceColor, active ? 1.8 : 1.2));
    p.setBrush(active ? QBrush(traceColor) : QBrush(bg));
    p.drawPolygon(tri);

    QFont f = p.font();
    f.setPixelSize(8);
    f.setBold(true);
    p.setFont(f);
    p.setPen(active ? bg : traceColor);
    // The Δ reference marker shows a delta instead of its number (WebVNA RectChart).
    p.drawText(QRectF(0, top, w, triH * 0.55), Qt::AlignHCenter | Qt::AlignVCenter,
               delta ? QStringLiteral("Δ") : QString::number(number));
    p.end();
    return pm;
}

const QPixmap &markerTrianglePixmap(int number, const QColor &traceColor, const QColor &bg,
                                    bool active, bool delta)
{
    static QHash<quint64, QPixmap> cache;
    const int n = qBound(1, number, 8);
    const quint64 key = (quint64(traceColor.rgb()) << 32) | (quint64(bg.rgb()) << 8)
                        | (quint64(n) << 3) | (active ? 4ull : 0ull) | (delta ? 1ull : 0ull);
    auto it = cache.find(key);
    if (it == cache.end())
        it = cache.insert(key, renderMarkerTriangle(n, traceColor, bg, active, delta));
    return it.value();
}
