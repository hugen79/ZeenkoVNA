#pragma once
// One graph pane: either a Smith chart (single reflection trace) or a Cartesian
// QCustomPlot (S11 and/or S21 traces in a chosen format). Cartesian panes draw
// markers as triangle symbols with number labels on the S11 trace and support
// double-click-to-place, drag-to-move and a right-click context menu.
//
// Every pane carries a compact tool strip in its header: per-chart PNG /
// maximize / fullscreen buttons (WebVNA ChartTools) and, for Cartesian panes,
// the trace scale tools (WebVNA ScaleTools + scale.ts): trace picker, −/+/▲/▼,
// Auto, plus wheel-over-the-Y-labels and drag-in-the-Y-gutter scale gestures.
#include <QSharedPointer>
#include <QWidget>
#include "core/analysis.h"
#include "core/formats.h"
#include "core/sweep.h"
#include "core/tdr.h"
#include "smithchart.h"   // SmithTrace / SmithReadoutLine shared with the Smith painters
#include "traceprocessing.h"

class QCustomPlot;
class QCPAxis;
class QCPAxisTicker;
class SmithOverlayLayer;
class QLabel;
class QMouseEvent;
class QCPItemPixmap;
class QCPItemLine;
class QComboBox;
class QToolButton;

class QCPItemText;
class QCPItemStraightLine;
class QCPItemRect;
class QResizeEvent;

struct MarkerMark {
    int number = 0;   // 1-based marker number for the label; 0 = none
    int index = -1;   // data sample index
    bool delta = false;  // this marker is the Δ reference (label shows Δ)
    double tdrSeconds = -1.0;
};

struct TraceSpec {
    int channel = 0;   // 0 = S11, 1 = S21, 2 = S12, 3 = S22
    Format fmt = Format::LogMag;
    QColor color;
    int smoothing = 1; // boxcar width in sweep points; 1 = off
    int chart = -1;    // -1 = off, 0..3 = chart slot (used by MainWindow)
    int memory = -1;   // -1 = none, 0..3 = memory slot
    int math = 0;      // 0 data, 1 divide, 2 add, 3 subtract, 4 normalize, 5 normalize peak
    QVector<TraceMathOperation> mathPipeline;  // ordered per-trace scalar operations
    int trNumber = 0;  // 1-based trace number (TRn) for labels; 0 = use list position
    bool autoScale = true;
    double perDiv = 10.0;
    double ref = 0.0;
    double refPos = 11.0;  // reference position in divisions (0 = bottom, 12 = top)
};

class ChartPane : public QWidget {
    Q_OBJECT
    friend struct MainWindowReviewTest;
public:
    enum class Kind { Cartesian, Smith };
    // Scale actions of the on-chart scale tools (WebVNA src/scale.ts adjustScale()).
    enum ScaleAction { ScaleZoomIn, ScaleZoomOut, ScaleMoveUp, ScaleMoveDown, ScaleAuto };

    ChartPane(Kind kind, const QString &title, QWidget *parent = nullptr);

    Kind kind() const { return m_kind; }
    Format format() const { return m_format; }

    void setData(const QVector<SweepPoint> &data);
    // Drop line antialiasing while a continuous sweep is running: on a dense trace the aliased
    // paint is several times cheaper and the difference is only visible when the curve stops.
    void setFastPaint(bool on);
    void setFormat(Format f);    // legacy single-format mode
    void setLogX(bool log);
    void setShowS21(bool on);    // legacy single-format mode
    void setTraces(const QVector<TraceSpec> &traces);  // multi-trace mode
    void setMemories(const QVector<QVector<SweepPoint>> &memories);
    void setRefFiles(const QVector<QVector<SweepPoint>> &refs, const QVector<QColor> &colors, const QVector<int> &masks);
    void setTdr(const TdrOptions &opts);
    void setChartNumber(int n);
    void setSlot(int s) { m_slot = s; }
    int slot() const { return m_slot; }
    void setSmithOverlay(bool on);
    // Zero span (CW) display: x is the sweep point number instead of the frequency.
    void setZeroSpan(bool on);
    // Smith chart options (WebVNA SmithChart.tsx): marker readout format and the admittance grid.
    void setSmithReadout(SmithReadout mode);
    void setSmithAdmittance(bool on);
    void setSmithConstants(const SmithConstantOptions &options);
    SmithReadout smithReadout() const { return m_readout; }
    bool smithAdmittance() const { return m_admittance; }
    void applyTheme();   // re-colour plot, chip and badge for the current light/dark theme
    void updateHover(const QPointF &pos);
    // Re-read the values under a resting cursor after a new sweep (no repaint of its own).
    void refreshHover();    void setMarkers(const QVector<MarkerMark> &marks, int activeNumber);  // Cartesian only
    // Limit test overlay: dashed piecewise-linear upper/lower lines for one trace plus a
    // PASS / FAIL / INVALID / NOT TESTED badge.
    void setLimitTest(bool enabled, int traceNumber, const QVector<LimitPoint> &upper,
                      const QVector<LimitPoint> &lower, const LimitOutcome &outcome);

    // Header tool strip (WebVNA ChartTools / ScaleTools).
    void setMaximized(bool on);
    void setFullscreen(bool on);
    void setActiveTrace(int traceNumber);  // trace the scale tools act on
    int activeTraceNumber() const { return m_activeTraceNumber; }
    int scaledTraceNumber() const;         // trace the scale tools currently target
    bool yRange(double *lo, double *hi) const;  // current Y axis range (Cartesian only)
    void applyScaleAction(int action);     // emits scaleChanged() with the new scale

    QCustomPlot *plot() const { return m_plot; }

    // Pin the x axis to the configured start/stop span (stable between sweeps).
    void setXSpan(double lo, double hi);
    // Custom segmented sweep: gaps between bands are removed from the display x axis and the
    // bands are separated by vertical lines. The configured plan is shown in full while scanning.
    void setXSegments(const QVector<SweepSegment> &segments);

signals:
    void markerRequested(int index);                                        // double-click: place active marker
    void markerDragged(int index);                                          // active marker dragged
    void markerContextRequested(const QPoint &globalPos, int index, int markerNumber);  // right-click
    void maximizeToggled();                                                 // ▣ / ❐ button
    void fullscreenToggled();                                               // ⛶ button
    void activeTraceSelected(int traceNumber);                              // trace combo or a click on a curve
    void markerPointSelected(int markerNumber);                             // click on a marker symbol
    void displayPanelRequested();                                           // double-click an axis strip
    void scaleChanged(int traceNumber, bool autoOn, double perDiv, double ref);  // scale tools
    void smithReadoutChanged(int mode);      // Smith marker readout format (SmithReadout)
    void smithAdmittanceChanged(bool on);    // "Y" button
    void smithConstantsChanged(bool on);     // "C" constant-circle button

private:
    void stylePlot();
    void replot();
    void layoutLegend();
    void updateSegmentLines();
    QVector<char> segmentBreakFlags(const QVector<SweepPoint> &data) const;
    QVector<char> segmentBreakFlagsForFrequencies(const QVector<double> &freqs) const;
    bool frequencyInGap(double hz) const;
    int indexAtPixel(const QPointF &pos) const;
    int markerNumberAt(const QPointF &pos) const;
    int traceAtPixel(const QPointF &pos) const;   // 1-based TR number of the nearest curve

    QWidget *buildToolStrip();   // chart tools (all panes)
    QWidget *buildScaleTools();  // scale tools (Cartesian panes only)
    QWidget *buildSmithTools();  // Smith readout combo + "Y" grid button (Smith panes only)
    // Feed the Smith grid (standalone pane or the overlay layer of a rectangular pane) with the
    // circular-format traces of this chart.
    void pushSmith();
    // X coordinate of a sample: MHz, or the sweep point number for a zero span (CW) sweep.
    double xAt(const QVector<SweepPoint> &data, int index) const;
    double displayXForFreq(double hz) const;
    double freqForDisplayX(double xMHz) const;
    QVector<SmithReadoutLine> smithReadoutLines() const;   // active-marker readout text
    void rebuildScaleCombo();
    void syncToolState();
    void saveChartPng();
    bool shownScale(double *perDiv, double *ref) const;
    int traceIndexFor(int traceNumber) const;
    QCPAxis *traceAxis(int traceIndex) const;  // per-trace value axis (left/right labels follow it)
    void updateLimitOverlay();                 // dashed limit lines + PASS/FAIL badge

protected:
    void resizeEvent(QResizeEvent *e) override;
    void updateXTicker(double x0, double x1);
    double m_xSpanLo = 0.0;
    double m_xSpanHi = 0.0;
    bool m_xSpanValid = false;
    QSharedPointer<QCPAxisTicker> m_defaultXTicker;
    bool m_lastTickerNarrow = false;   // last ticker state, so a sweep does not rebuild it
    double m_lastTickerLo = 0.0;
    double m_lastTickerHi = 0.0;
    bool m_tickerSegmented = false;
    int m_lastTickerSegmentSerial = -1;
    bool eventFilter(QObject *o, QEvent *e) override;

private:

    Kind m_kind;
    QLabel *m_titleLabel = nullptr;
    QCustomPlot *m_plot = nullptr;
    SmithChart *m_smith = nullptr;
    SmithOverlayLayer *m_smithLayer = nullptr;   // Smith grid inside an overlay chart
    QVector<QCPItemPixmap *> m_markerPixmaps;

    QWidget *m_scaleTools = nullptr;   // container so TDR mode can hide it as a unit
    QComboBox *m_scaleTrace = nullptr;
    QComboBox *m_smithReadoutCombo = nullptr;   // Smith marker readout format
    QToolButton *m_smithYBtn = nullptr;         // admittance ("Y") grid toggle
    QToolButton *m_smithConstantsBtn = nullptr; // constant VSWR/R/X/Q circles
    SmithReadout m_readout = SmithReadout::Rlc;
    bool m_admittance = false;
    SmithConstantOptions m_smithConstants;
    QVector<SmithReadoutLine> m_smithLines;
    QToolButton *m_autoBtn = nullptr;
    QToolButton *m_maxBtn = nullptr;
    QToolButton *m_fullBtn = nullptr;
    int m_activeTraceNumber = 0;

    bool m_scaleDrag = false;   // dragging in the Y-axis gutter
    int m_dragStartY = 0;
    double m_dragStartRef = 0.0, m_dragPerDiv = 1.0, m_dragRefPos = 11.0;

    QVector<SweepPoint> m_data;
    // Values of every trace in that trace's own format (one vector per entry of m_traces): the
    // marker triangles sit on the trace they mark, each in its own colour.
    QVector<QVector<double>> m_traceValues;
    QVector<TraceSpec> m_traces;
    QVector<QVector<SweepPoint>> m_memories;
    QVector<QVector<SweepPoint>> m_refs;
    bool m_fastPaint = false;      // continuous sweep: line antialiasing off
    bool m_refsDirty = true;       // reference curves only rebuild when they change
    QVector<QColor> m_refColors;
    QVector<int> m_refMasks;
    TdrOptions m_tdr;
    QVector<double> m_tdrX;   // current time/distance axis values, filled by the TDR replot
    QVector<double> m_tdrY;   // current transformed values, for marker/hover read-out
    int m_slot = -1;
    bool m_smithOverlay = false;
    bool m_zeroSpan = false;         // the sweep is a zero span (CW): x = sweep point
    bool m_zeroSpanWanted = false;   // told by MainWindow from the sweep mode
    QVector<QCPItemText *> m_legend;
    QCPItemText *m_refLeft = nullptr;    // ▶ in the left tick strip: the trace's ref
    QCPItemText *m_refRight = nullptr;   // ▶ in the right tick strip
    QLabel *m_chartNo = nullptr;
    QVector<SweepSegment> m_xSegments;
    QVector<QCPItemLine *> m_segmentLines;
    bool m_xCompress = false;
    int m_xSegmentSerial = 0;
    QCPItemStraightLine *m_hoverLine = nullptr;
    QCPItemRect *m_hoverBg = nullptr;
    QVector<QCPItemText *> m_hoverLines;
    QPointF m_hoverPos;              // last cursor position over the plot
    bool m_hoverActive = false;      // the read-out is showing at m_hoverPos
    void repaintHover();             // buffered hover layer only
    bool placeHover(const QPointF &pos);
    // The marker the read-outs follow (the active one), or nullptr when none is on this chart.
    const MarkerMark *activeMarker() const
    {
        for (const MarkerMark &m : m_marks) {
            if (m.number == m_activeNumber && m.index >= 0)
                return &m;
        }
        return nullptr;
    }
    // Limit test (one trace): two extra graphs hold the dashed upper/lower lines.
    bool m_limitEnabled = false;
    int m_limitTrace = 0;
    QVector<LimitPoint> m_limitUpper, m_limitLower;
    bool m_limitPass = true;
    int m_limitFailed = 0;
    int m_limitInvalid = 0, m_limitTested = 0;
    int m_limitUpperGraph = -1, m_limitLowerGraph = -1;
    QLabel *m_limitBadge = nullptr;
    // One hidden right-hand value axis per trace slot, so every trace is drawn with its own
    // scale/div, ref and refPos (WebVNA rectSeries); the left axis labels the active trace and
    // the right axis (yAxis2) the second trace.
    QVector<QCPAxis *> m_traceAxes;
    double m_shownPerDiv = 1.0, m_shownBottom = 0.0;  // scale of the trace the left axis follows
    Format m_format = Format::LogMag;
    bool m_logX = false;
    bool m_showS21 = true;
    QVector<MarkerMark> m_marks;
    int m_activeNumber = 0;
    int m_dragNumber = 0;        // marker number being dragged, 0 = none
    bool m_dragOnSmith = false;  // that drag started on an overlay chart's Smith circle
};
