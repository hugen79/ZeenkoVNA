#pragma once
// Smith / polar chart drawing, shared by the standalone Smith pane (SmithChart widget) and the
// overlay layer that inscribes the same grid in a rectangular chart, so both use one piece of
// geometry and painting code (WebVNA SmithChart.tsx / OverlayChart.tsx).
#include <QColor>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>
#include "core/sweep.h"

class QPainter;

struct SmithMarker {
    int index = -1;   // sample index into the trace
    int number = 0;   // 1-based marker number
};

// One circular-format trace in chart coordinates: Γ (reflection coefficient) per sweep point.
struct SmithTrace {
    QVector<Complex> gamma;
    QColor color;
    bool dashed = false;   // memory / reference overlay
};

// One line of the marker readout drawn in the chart's top-left corner (WebVNA SmithChart.tsx).
struct SmithReadoutLine {
    QString text;
    QColor color;
};

struct SmithConstantOptions {
    bool enabled = false;
    bool vswr = true;
    bool resistance = true;
    bool reactance = true;
    bool q = true;
    bool operator==(const SmithConstantOptions &o) const {
        return enabled == o.enabled && vswr == o.vswr && resistance == o.resistance
            && reactance == o.reactance && q == o.q;
    }
};

// Where the unit circle sits inside a drawing area: centre and radius in device pixels.
struct SmithGeometry {
    QPointF center;
    double radius = 10.0;
};

// Inscribe the unit circle in `area` (WebVNA geom()): square, centred, with a small margin so the
// outer circle never touches the chart border.
SmithGeometry smithGeometry(const QRectF &area, double margin = 8.0);
QPointF smithPixel(const SmithGeometry &g, const Complex &gamma);

// Painting helpers. The caller owns the painter clip; the grid additionally clips itself to the
// unit circle, exactly like the browser canvas version. `admittance` adds the mirrored Y grid
// (WebVNA's "Y grid" button), `polar` draws the polar grid instead of the impedance one.
void smithPaintGrid(QPainter &p, const SmithGeometry &g, bool polar, bool admittance = false,
                    const SmithConstantOptions &constants = SmithConstantOptions{});
void smithPaintConstants(QPainter &p, const SmithGeometry &g, const SmithConstantOptions &constants);
void smithPaintTrace(QPainter &p, const SmithGeometry &g, const QVector<Complex> &gamma,
                     const QColor &color, bool dashed = false);
void smithPaintMarker(QPainter &p, const SmithGeometry &g, const Complex &gamma, int number,
                      const QColor &color, bool active, const QColor &bg, bool delta = false);
// Marker readout text block in the top-left corner of `area`.
void smithPaintReadout(QPainter &p, const QRectF &area, const QVector<SmithReadoutLine> &lines);

// Standalone Smith / polar pane: the whole widget is the chart, so the circle is inscribed in it.
class SmithChart : public QWidget {
    Q_OBJECT
public:
    explicit SmithChart(QWidget *parent = nullptr);
    void setTraces(const QVector<SmithTrace> &traces);
    void setPolar(bool on);
    void setAdmittance(bool on);
    void setConstants(const SmithConstantOptions &options);
    void setReadoutLines(const QVector<SmithReadoutLine> &lines);
    void setMarkers(const QVector<SmithMarker> &marks, int activeNumber);
    // The circle the traces and markers are drawn in (same geometry as paintEvent()).
    SmithGeometry geometry() const;

signals:
    // Clicking a marker triangle selects it (the read-out and the drag then follow it); dragging
    // moves the active marker to the sweep point closest to the cursor; double-click places it;
    // right-click opens the same marker menu the rect charts use.
    void markerPointSelected(int number);
    void markerDragged(int index);
    void markerRequested(int index);
    void markerContextRequested(const QPoint &globalPos, int index, int markerNumber);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    // The grid is the expensive part of a Smith repaint (dozens of antialiased arcs) and it only
    // depends on the widget size and the two grid switches, so it is rendered once into a pixmap
    // and blitted from then on. Sweeps only repaint the traces on top of it.
    void ensureGrid(const SmithGeometry &g);
    QVector<QPointF> markerTips() const;   // apex position of every visible marker triangle
    QVector<int> markerNumbers() const;
    QVector<QVector<Complex>> solidTraces() const;   // Γ lists the drag may snap to
    int markerAt(const QPointF &pos) const;
    int nearestIndex(const QPointF &pos) const;

    QVector<SmithTrace> m_traces;
    QVector<SmithMarker> m_markers;
    QVector<SmithReadoutLine> m_readout;
    int m_activeNumber = 0;
    int m_dragNumber = 0;   // marker being dragged, 0 = none
    bool m_polar = false;
    bool m_admittance = false;
    SmithConstantOptions m_constants;
    QPixmap m_grid;
    QSize m_gridSize;
    bool m_gridPolar = false, m_gridAdmittance = false;
    SmithConstantOptions m_gridConstants;
    QColor m_gridBg;
};
