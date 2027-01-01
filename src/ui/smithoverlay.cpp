#include "smithoverlay.h"
#include "theme.h"
#include "smithpick.h"

// Same circle the draw() pass uses (the plot's axis rect, 8 px margin).
SmithGeometry SmithOverlayLayer::geometry() const
{
    QCPAxisRect *rect = mParentPlot ? mParentPlot->axisRect() : nullptr;
    return smithGeometry(QRectF(rect ? rect->rect() : QRect()), 8.0);
}

int SmithOverlayLayer::markerAt(const QPointF &pos) const
{
    const SmithGeometry g = geometry();
    QVector<QPointF> tips;
    QVector<int> numbers;
    for (const SmithTrace &t : m_traces) {
        if (t.dashed || t.gamma.isEmpty())
            continue;
        for (const SmithMarker &m : m_markers) {
            if (m.index < 0 || m.index >= t.gamma.size() || m.number <= 0)
                continue;
            tips << smithPixel(g, t.gamma[m.index]);
            numbers << m.number;
        }
    }
    return smithMarkerAt(tips, numbers, pos);
}

int SmithOverlayLayer::nearestIndex(const QPointF &pos) const
{
    const SmithGeometry g = geometry();
    QVector<QVector<Complex>> traces;
    for (const SmithTrace &t : m_traces) {
        if (!t.dashed && !t.gamma.isEmpty())
            traces << t.gamma;
    }
    return smithNearestIndex(g.center, g.radius, traces, pos);
}

SmithOverlayLayer::SmithOverlayLayer(QCustomPlot *plot, const QString &layerName)
    : QCPLayerable(plot, layerName)
{
}

void SmithOverlayLayer::setMarkers(const QVector<SmithMarker> &marks, int activeNumber)
{
    m_markers = marks;
    m_activeNumber = activeNumber;
}

QRect SmithOverlayLayer::clipRect() const
{
    if (mParentPlot && mParentPlot->axisRect())
        return mParentPlot->axisRect()->rect();
    return QCPLayerable::clipRect();
}

void SmithOverlayLayer::applyDefaultAntialiasingHint(QCPPainter *painter) const
{
    applyAntialiasingHint(painter, mAntialiased, QCP::aePlottables);
}

void SmithOverlayLayer::draw(QCPPainter *painter)
{
    QCPAxisRect *rect = mParentPlot ? mParentPlot->axisRect() : nullptr;
    if (!rect)
        return;
    // Inscribe the circle in the rectangular plot area, like the browser's overlay canvas.
    const SmithGeometry g = smithGeometry(QRectF(rect->rect()), 8.0);
    smithPaintGrid(*painter, g, m_polar, m_admittance, m_constants);
    for (const SmithTrace &t : m_traces)
        smithPaintTrace(*painter, g, t.gamma, t.color, t.dashed);
    // One marker triangle per trace, in the trace colour (memory overlays are not marked).
    for (const SmithTrace &t : m_traces) {
        if (t.dashed || t.gamma.isEmpty())
            continue;
        for (const SmithMarker &m : m_markers) {
            if (m.index < 0 || m.index >= t.gamma.size())
                continue;
            smithPaintMarker(*painter, g, t.gamma[m.index], m.number, t.color,
                             m.number == m_activeNumber, themeColors().chartBg);
        }
    }
    smithPaintReadout(*painter, QRectF(rect->rect()), m_readout);
}
