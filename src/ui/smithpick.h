#pragma once
// Hit testing for the markers drawn on a Smith / polar chart. Kept out of SmithChart (a QWidget)
// so the maths can be unit-tested without a GUI: the marker pick area follows the same triangle
// geometry as the rect charts (markerpixmap.h), and the drag target is the sweep point whose Γ is
// closest to the cursor.
#include "sweep.h"
#include "markerpixmap.h"
#include <QPointF>
#include <QRectF>
#include <QVector>
#include <limits>

// Inverse of smithPixel(): the reflection coefficient under `pos`. The pixel map is affine
// (centre + radius*Re, centre - radius*Im), so this is exact, not an approximation.
inline Complex smithGammaAt(const QPointF &center, double radius, const QPointF &pos)
{
    if (radius <= 0.0)
        return {};
    return Complex((pos.x() - center.x()) / radius, (center.y() - pos.y()) / radius);
}

// Index of the sweep point whose Γ is closest to `pos`, over every trace given to it (one Γ list
// per trace). -1 when there is nothing to drag onto.
inline int smithNearestIndex(const QPointF &center, double radius,
                             const QVector<QVector<Complex>> &traces, const QPointF &pos)
{
    const Complex want = smithGammaAt(center, radius, pos);
    int best = -1;
    double bestDistance = std::numeric_limits<double>::infinity();
    for (const QVector<Complex> &trace : traces) {
        for (int i = 0; i < trace.size(); ++i) {
            const double d = std::norm(trace[i] - want);
            if (d < bestDistance) {
                bestDistance = d;
                best = i;
            }
        }
    }
    return best;
}

// Marker number whose triangle hangs over `pos` (0 = none). `tips` are the apex positions of the
// markers, so the hit box is the pixmap rectangle above each tip - the same shape the user sees.
inline int smithMarkerAt(const QVector<QPointF> &tips, const QVector<int> &numbers,
                         const QPointF &pos, double pad = 3.0)
{
    const int count = std::min(tips.size(), numbers.size());
    for (int i = 0; i < count; ++i) {
        const QRectF box(tips[i].x() - kMarkerPixmapWidth / 2.0 - pad,
                         tips[i].y() - kMarkerApexFromTop - pad,
                         kMarkerPixmapWidth + 2.0 * pad,
                         kMarkerPixmapHeight + 2.0 * pad);
        if (box.contains(pos))
            return numbers[i];
    }
    return 0;
}
