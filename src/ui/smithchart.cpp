#include "smithchart.h"
#include "theme.h"
#include "markerpixmap.h"
#include "smithpick.h"
#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <algorithm>
#include <cmath>

// Recessive tone of the admittance grid (WebVNA --grid): the theme's grid colour, faded.
static QColor admittanceGridColor()
{
    QColor c = themeColors().grid;
    c.setAlpha(120);
    return c;
}

SmithGeometry smithGeometry(const QRectF &area, double margin)
{
    SmithGeometry g;
    // The circle is square, so it is limited by the shorter side of the drawing area.
    const double side = std::min(area.width(), area.height());
    g.center = area.center();
    g.radius = std::max(10.0, side / 2.0 - margin);
    return g;
}

QPointF smithPixel(const SmithGeometry &g, const Complex &gamma)
{
    return QPointF(g.center.x() + gamma.real() * g.radius, g.center.y() - gamma.imag() * g.radius);
}

void smithPaintGrid(QPainter &p, const SmithGeometry &g, bool polar, bool admittance,
                    const SmithConstantOptions &constants)
{
    const double r = g.radius;

    // Everything inside the unit circle is clipped to it, so the arcs stop at the boundary.
    QPainterPath clip;
    clip.addEllipse(g.center, r, r);
    p.save();
    p.setClipPath(clip, Qt::IntersectClip);
    p.setBrush(Qt::NoBrush);
    if (polar) {
        p.setPen(QPen(themeColors().grid, 1));
        for (double k : {0.2, 0.4, 0.6, 0.8})
            p.drawEllipse(g.center, k * r, k * r);
        for (int a = 0; a < 180; a += 30) {
            const double t = a * M_PI / 180.0;
            p.drawLine(QPointF(g.center.x() - std::cos(t) * r, g.center.y() + std::sin(t) * r),
                       QPointF(g.center.x() + std::cos(t) * r, g.center.y() - std::sin(t) * r));
        }
    } else {
        // `sign` mirrors the grid for the admittance (Y) grid, like WebVNA's drawGrid(sg, color):
        // the Y grid is drawn first in a darker tone, then the Z grid on top.
        auto drawGrid = [&](double sign, const QColor &color) {
            p.setPen(QPen(color, 1));
            // Resistance circles: centre (r/(r+1), 0), radius 1/(r+1).
            for (double rn : {0.2, 0.5, 1.0, 2.0, 5.0, 10.0}) {
                const double rr = r / (rn + 1.0);
                const double cx = g.center.x() + sign * rn / (rn + 1.0) * r;
                p.drawEllipse(QPointF(cx, g.center.y()), rr, rr);
            }
            // Reactance arcs: centre (1, 1/x), radius 1/|x|.
            for (double xn : {0.2, 0.5, 1.0, 2.0, 5.0, 10.0}) {
                const double rr = r / xn;
                p.drawEllipse(QPointF(g.center.x() + sign * r, g.center.y() - rr), rr, rr);  // +x
                p.drawEllipse(QPointF(g.center.x() + sign * r, g.center.y() + rr), rr, rr);  // -x
            }
        };
        if (admittance)
            drawGrid(-1.0, admittanceGridColor());
        drawGrid(1.0, themeColors().grid);
        p.setPen(QPen(themeColors().grid, 1));
        p.drawLine(QPointF(g.center.x() - r, g.center.y()), QPointF(g.center.x() + r, g.center.y()));
    }
    smithPaintConstants(p, g, constants);
    p.restore();

    // Outer boundary.
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(themeColors().gridStrong, 1.5));
    p.drawEllipse(g.center, r, r);
}

void smithPaintConstants(QPainter &p, const SmithGeometry &g, const SmithConstantOptions &constants)
{
    if (!constants.enabled || g.radius <= 0)
        return;
    const double r = g.radius;
    QPainterPath clip;
    clip.addEllipse(g.center, r, r);
    p.save();
    p.setClipPath(clip, Qt::IntersectClip);
    p.setBrush(Qt::NoBrush);
    QColor color = themeColors().warn;
    color.setAlpha(210);
    QPen pen(color, 1.1, Qt::DashLine);
    p.setPen(pen);
    if (constants.vswr) {
        for (double swr : {1.2, 1.5, 2.0, 3.0, 5.0}) {
            const double radius = (swr - 1.0) / (swr + 1.0) * r;
            p.drawEllipse(g.center, radius, radius);
        }
    }
    if (constants.resistance) {
        for (double normalized : {0.25, 0.5, 1.0, 2.0, 5.0}) {
            const double radius = r / (normalized + 1.0);
            p.drawEllipse(QPointF(g.center.x() + normalized / (normalized + 1.0) * r, g.center.y()),
                          radius, radius);
        }
    }
    if (constants.reactance) {
        for (double x : {0.25, 0.5, 1.0, 2.0, 5.0}) {
            const double radius = r / x;
            p.drawEllipse(QPointF(g.center.x() + r, g.center.y() - radius), radius, radius);
            p.drawEllipse(QPointF(g.center.x() + r, g.center.y() + radius), radius, radius);
        }
    }
    if (constants.q) {
        p.setPen(QPen(color, 1.0, Qt::DotLine));
        for (double q : {0.5, 1.0, 2.0, 5.0}) {
            for (double sign : {1.0, -1.0}) {
                QPolygonF curve;
                for (int i = 0; i <= 120; ++i) {
                    const double t = double(i) / 120.0;
                    const double normalizedR = std::pow(10.0, -2.0 + 5.0 * t);
                    const Complex z(normalizedR, sign * q * normalizedR);
                    const Complex gamma = (z - 1.0) / (z + 1.0);
                    curve << smithPixel(g, gamma);
                }
                p.drawPolyline(curve);
            }
        }
    }
    p.restore();
}

void smithPaintTrace(QPainter &p, const SmithGeometry &g, const QVector<Complex> &gamma,
                     const QColor &color, bool dashed)
{
    if (gamma.size() < 2)
        return;
    QPolygonF poly;
    poly.reserve(gamma.size());
    for (const Complex &c : gamma)
        poly << smithPixel(g, c);
    QPen pen(color, dashed ? 1.0 : 1.6);
    if (dashed)
        pen.setDashPattern({4.0, 3.0});
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(pen);
    p.drawPolyline(poly);
    p.restore();
}

void smithPaintMarker(QPainter &p, const SmithGeometry &g, const Complex &gamma, int number,
                      const QColor &color, bool active, const QColor &bg, bool delta)
{
    const QPointF pt = smithPixel(g, gamma);
    const QPixmap &pix = markerTrianglePixmap(number, color, bg, active, delta);
    // The apex touches the point; the triangle body hangs above it, like on the rect charts.
    p.drawPixmap(markerTriangleTopLeft(pt.x(), pt.y()), pix);
}

void smithPaintReadout(QPainter &p, const QRectF &area, const QVector<SmithReadoutLine> &lines)
{
    if (lines.isEmpty())
        return;
    p.save();
    QFont f = p.font();
    f.setPixelSize(11);
    p.setFont(f);
    const int lineH = 15;
    double y = area.top() + 8.0;
    for (const SmithReadoutLine &l : lines) {
        p.setPen(l.color);
        p.drawText(QPointF(area.left() + 8.0, y + lineH * 0.75), l.text);
        y += lineH;
    }
    p.restore();
}

SmithChart::SmithChart(QWidget *parent) : QWidget(parent)
{
    // No minimum size: a two-row chart layout may leave the pane small, and the chart must shrink
    // with it instead of being clipped by the pane (the circle is simply drawn smaller).
    setMinimumSize(80, 60);
    // Markers are picked and dragged with the mouse, like on the rectangular charts.
    setMouseTracking(true);
}

void SmithChart::setTraces(const QVector<SmithTrace> &traces)
{
    m_traces = traces;
    update();
}

void SmithChart::setPolar(bool on)
{
    if (m_polar == on)
        return;
    m_polar = on;
    update();
}

void SmithChart::setAdmittance(bool on)
{
    if (m_admittance == on)
        return;
    m_admittance = on;
    update();
}

void SmithChart::setConstants(const SmithConstantOptions &options)
{
    if (m_constants == options)
        return;
    m_constants = options;
    update();
}

void SmithChart::setReadoutLines(const QVector<SmithReadoutLine> &lines)
{
    m_readout = lines;
    update();
}

void SmithChart::setMarkers(const QVector<SmithMarker> &marks, int activeNumber)
{
    m_markers = marks;
    m_activeNumber = activeNumber;
    update();
}

void SmithChart::ensureGrid(const SmithGeometry &g)
{
    const QColor bg = themeColors().chartBgAlt;
    if (!m_grid.isNull() && m_gridSize == size() && m_gridPolar == m_polar
        && m_gridAdmittance == m_admittance && m_gridConstants == m_constants && m_gridBg == bg)
        return;
    const qreal dpr = devicePixelRatioF();
    m_grid = QPixmap(size() * dpr);
    m_grid.setDevicePixelRatio(dpr);
    m_grid.fill(bg);
    QPainter gp(&m_grid);
    gp.setRenderHint(QPainter::Antialiasing);
    smithPaintGrid(gp, g, m_polar, m_admittance, m_constants);
    m_gridSize = size();
    m_gridPolar = m_polar;
    m_gridAdmittance = m_admittance;
    m_gridConstants = m_constants;
    m_gridBg = bg;
}

void SmithChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const SmithGeometry g = smithGeometry(QRectF(rect()), std::clamp(std::min(width(), height()) * 0.06, 6.0, 24.0));
    ensureGrid(g);
    p.drawPixmap(0, 0, m_grid);
    p.setRenderHint(QPainter::Antialiasing);
    for (const SmithTrace &t : m_traces)
        smithPaintTrace(p, g, t.gamma, t.color, t.dashed);

    // Marker triangles: one per trace on that trace's point, in the trace colour. Memory overlays
    // (dashed) are not marked, exactly like WebVNA SmithChart.tsx.
    for (const SmithTrace &t : m_traces) {
        if (t.dashed || t.gamma.isEmpty())
            continue;
        for (const SmithMarker &m : m_markers) {
            if (m.index < 0 || m.index >= t.gamma.size())
                continue;
            smithPaintMarker(p, g, t.gamma[m.index], m.number, t.color,
                             m.number == m_activeNumber, themeColors().chartBgAlt);
        }
    }

    smithPaintReadout(p, QRectF(rect()), m_readout);
}

// The same circle paintEvent() draws into (see the margin formula there).
SmithGeometry SmithChart::geometry() const
{
    return smithGeometry(QRectF(rect()), std::clamp(std::min(width(), height()) * 0.06, 6.0, 24.0));
}

QVector<QVector<Complex>> SmithChart::solidTraces() const
{
    QVector<QVector<Complex>> out;
    for (const SmithTrace &t : m_traces) {
        if (!t.dashed && !t.gamma.isEmpty())
            out << t.gamma;
    }
    return out;
}

// Every visible marker triangle: one per (solid trace, marker) pair, like paintEvent() draws them.
QVector<QPointF> SmithChart::markerTips() const
{
    const SmithGeometry g = geometry();
    QVector<QPointF> tips;
    for (const SmithTrace &t : m_traces) {
        if (t.dashed || t.gamma.isEmpty())
            continue;
        for (const SmithMarker &m : m_markers) {
            if (m.index < 0 || m.index >= t.gamma.size() || m.number <= 0)
                continue;
            tips << smithPixel(g, t.gamma[m.index]);
        }
    }
    return tips;
}

QVector<int> SmithChart::markerNumbers() const
{
    QVector<int> numbers;
    for (const SmithTrace &t : m_traces) {
        if (t.dashed || t.gamma.isEmpty())
            continue;
        for (const SmithMarker &m : m_markers) {
            if (m.index < 0 || m.index >= t.gamma.size() || m.number <= 0)
                continue;
            numbers << m.number;
        }
    }
    return numbers;
}

int SmithChart::markerAt(const QPointF &pos) const
{
    return smithMarkerAt(markerTips(), markerNumbers(), pos);
}

int SmithChart::nearestIndex(const QPointF &pos) const
{
    const SmithGeometry g = geometry();
    return smithNearestIndex(g.center, g.radius, solidTraces(), pos);
}

void SmithChart::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const int number = markerAt(event->position());
        if (number > 0) {
            // Selecting first makes the pressed marker the active one, so the drag below moves it
            // (the read-outs follow the active marker as well).
            emit markerPointSelected(number);
            m_dragNumber = number;
            setCursor(Qt::ClosedHandCursor);
        } else {
            m_dragNumber = 0;
        }
    } else if (event->button() == Qt::RightButton) {
        emit markerContextRequested(event->globalPosition().toPoint(), nearestIndex(event->position()),
                                    markerAt(event->position()));
    }
    QWidget::mousePressEvent(event);
}

void SmithChart::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragNumber > 0 && (event->buttons() & Qt::LeftButton)) {
        const int index = nearestIndex(event->position());
        if (index >= 0)
            emit markerDragged(index);
        return;
    }
    // Resting over a marker turns the cursor into a "pick me" hand (the rect charts do the same).
    setCursor(markerAt(event->position()) > 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QWidget::mouseMoveEvent(event);
}

void SmithChart::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragNumber > 0 && event->button() == Qt::LeftButton) {
        m_dragNumber = 0;
        setCursor(markerAt(event->position()) > 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    QWidget::mouseReleaseEvent(event);
}

void SmithChart::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        const int index = nearestIndex(event->position());
        if (index >= 0)
            emit markerRequested(index);
    }
    QWidget::mouseDoubleClickEvent(event);
}
