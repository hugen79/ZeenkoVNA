#pragma once
// Smith / polar grid drawn *inside* a rectangular chart (WebVNA OverlayChart.tsx): the circle is
// inscribed in the plot's current axis rect and painted in the plot's own paint pass, so it stays
// centred and fully visible when the chart is resized or the axis labels change width.
#include <QString>
#include "core/sweep.h"
#include "qcustomplot.h"
#include "smithchart.h"

class SmithOverlayLayer : public QCPLayerable {
public:
    SmithOverlayLayer(QCustomPlot *plot, const QString &layerName);

    void setTraces(const QVector<SmithTrace> &traces) { m_traces = traces; }
    void setMarkers(const QVector<SmithMarker> &marks, int activeNumber);
    void setPolar(bool on) { m_polar = on; }
    void setAdmittance(bool on) { m_admittance = on; }
    void setConstants(const SmithConstantOptions &options) { m_constants = options; }
    void setReadoutLines(const QVector<SmithReadoutLine> &lines) { m_readout = lines; }

    // The circle this layer paints into (the plot's axis rect), and the same marker hit test the
    // standalone Smith pane uses - so markers on an overlay chart can be picked and dragged too.
    SmithGeometry geometry() const;
    int markerAt(const QPointF &pos) const;
    int nearestIndex(const QPointF &pos) const;

protected:
    QRect clipRect() const override;   // the plot area, so a trace cannot spill onto the axes
    void draw(QCPPainter *painter) override;
    void applyDefaultAntialiasingHint(QCPPainter *painter) const override;

private:
    QVector<SmithTrace> m_traces;
    QVector<SmithMarker> m_markers;
    QVector<SmithReadoutLine> m_readout;
    int m_activeNumber = 0;
    bool m_polar = false;
    bool m_admittance = false;
    SmithConstantOptions m_constants;
};
