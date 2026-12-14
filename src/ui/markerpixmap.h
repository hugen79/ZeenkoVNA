#pragma once
#include <QPointF>

class QPixmap;
class QColor;

// A cached marker triangle: equilateral, pointing down (base at the top, apex at
// the bottom, side 18 px) with the marker number in the middle.
//
// Colours follow WebVNA's RectChart: the triangle is drawn in the *trace colour*
// (`outline` is the trace colour, so the marker always looks like its curve); the
// active marker is filled with it, an inactive one is filled with `bg` (the chart
// background) so only its outline and number carry the colour. `delta` shows a Δ
// instead of the number (the Δ reference marker).
const QPixmap &markerTrianglePixmap(int number, const QColor &traceColor, const QColor &bg,
                                    bool active, bool delta = false);

// Geometry of that pixmap. The triangle points down, so its *apex* - not the middle of
// the pixmap - is what has to sit on the curve: `kMarkerApexFromTop` is the distance
// from the pixmap's top edge down to the apex.
inline constexpr int kMarkerPixmapWidth = 22;
inline constexpr int kMarkerPixmapHeight = 20;
inline constexpr double kMarkerSide = 18.0;
inline constexpr double kMarkerTriangleHeight = kMarkerSide * 1.73205080756887729 / 2.0;
inline constexpr double kMarkerApexFromTop = (kMarkerPixmapHeight - kMarkerTriangleHeight) / 2.0
                                             + kMarkerTriangleHeight;

// Top-left corner for a marker pixmap whose apex must sit exactly on (tipX, tipY): the
// whole triangle hangs above the point, with only its tip touching the curve.
inline QPointF markerTriangleTopLeft(qreal tipX, qreal tipY)
{
    return QPointF(tipX - kMarkerPixmapWidth / 2.0, tipY - kMarkerApexFromTop);
}
