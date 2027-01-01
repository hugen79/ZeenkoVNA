#include "chartpane.h"
#include "i18n.h"
#include "core/tdr.h"
#include "core/units.h"
#include "markerpixmap.h"
#include "qcustomplot.h"
#include "smithchart.h"
#include "smithoverlay.h"
#include "theme.h"
#include "traceprocessing.h"
#include <QComboBox>
#include <QDateTime>
#include <QElapsedTimer>
#include <cstdio>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QResizeEvent>
#include <QStringList>
#include <QToolButton>
#include <QVBoxLayout>
#include <QSignalBlocker>
#include <QStyle>
#include <QVariant>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
// Hit tolerances are given in 96-dpi logical pixels; the plot may run at a higher device pixel
// ratio, so scale them or a marker becomes hard to grab on a HiDPI screen.
double hitRadius(QWidget *w, double logicalPx)
{
    return logicalPx * (w ? w->devicePixelRatioF() : 1.0);
}
} // namespace

static double finiteOrNaN(double v)
{
    return std::isfinite(v) ? v : std::numeric_limits<double>::quiet_NaN();
}

// Small chip over the chart ("C1" … "C8") and the limit-test PASS/FAIL badge: both are painted
// with the current theme's colours, so a theme switch only has to re-apply them.
static QString chipStyleSheet()
{
    const QColor bg = themeColors().chipBg;
    return QStringLiteral("background:rgba(%1,%2,%3,%4); border:none; border-radius:3px;"
                          " padding:0px; margin:0px; color:%5; font-size:11px; font-weight:700;")
        .arg(bg.red()).arg(bg.green()).arg(bg.blue()).arg(bg.alpha())
        .arg(themeColors().textDim.name());
}

static QString limitBadgeStyleSheet(bool pass)
{
    const QColor bg = themeColors().legendBg;
    return QStringLiteral("background:rgba(%1,%2,%3,235); border-radius:6px; padding:2px 10px;"
                          " font-size:26px; font-weight:800; letter-spacing:1px; color:%4;")
        .arg(bg.red()).arg(bg.green()).arg(bg.blue())
        .arg((pass ? themeColors().pass : themeColors().fail).name());
}

static const QColor kS11Color(0xff, 0x50, 0x50);
static const QColor kS21Color(0x50, 0x90, 0xff);

// Channel name of a trace: S11 / S21 / S12 / S22. The legend, the graph name and the hover read-out
// all used `channel ? "S21" : "S11"`, which labelled an S12 or S22 trace as S21.
static QString channelName(int channel)
{
    static const char *names[] = {"S11", "S21", "S12", "S22"};
    return QString::fromLatin1(names[qBound(0, channel, 3)]);
}

// The Smith grid of one chart holds the traces assigned to it whose format is circular (Smith /
// polar); a rectangular chart shows the others. WebVNA display.ts rectSeries() / SmithChart.tsx.
static QVector<SmithTrace> buildSmithTraces(const QVector<TraceSpec> &traces,
                                            const QVector<SweepPoint> &data,
                                            const QVector<QVector<SweepPoint>> &memories)
{
    QVector<SmithTrace> out;
    for (const TraceSpec &t : traces) {
        if (!formatDef(t.fmt).circular)
            continue;
        SmithTrace st;
        st.color = t.color;
        const QVector<SweepPoint> live = smoothSweep(data, t.smoothing);
        st.gamma.reserve(live.size());
        for (const SweepPoint &p : live)
            st.gamma << channelValue(p, t.channel);
        out << st;
        // Memory overlay of this trace, drawn dashed (WebVNA draws it in the same colour).
        if (t.math == 0 && t.memory >= 0 && t.memory < memories.size() && !memories[t.memory].isEmpty()) {
            SmithTrace mem;
            mem.color = t.color;
            mem.dashed = true;
            const QVector<SweepPoint> memory = smoothSweep(memories[t.memory], t.smoothing);
            for (const SweepPoint &p : memory)
                mem.gamma << channelValue(p, t.channel);
            out << mem;
        }
    }
    return out;
}

// A chart is polar when every circular trace on it uses POLAR rather than SMITH (WebVNA: polar
// grid for polar traces, impedance grid otherwise).
static bool tracesArePolar(const QVector<TraceSpec> &traces)
{
    bool any = false;
    for (const TraceSpec &t : traces) {
        if (!formatDef(t.fmt).circular)
            continue;
        if (t.fmt != Format::Polar)
            return false;
        any = true;
    }
    return any;
}

ChartPane::ChartPane(Kind kind, const QString &title, QWidget *parent) : QWidget(parent), m_kind(kind)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);

    // Header strip: chart title, then the scale tools (rectangular only) and the
    // per-chart tool buttons (PNG / maximize / fullscreen) at the right.
    auto *head = new QHBoxLayout();
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(4);
    m_titleLabel = new QLabel(title, this);
    m_titleLabel->setObjectName(QStringLiteral("chartTitle"));
    m_titleLabel->setMinimumHeight(18);
    m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    head->addWidget(m_titleLabel, 1);
    layout->addLayout(head);

    if (m_kind == Kind::Smith) {
        m_smith = new SmithChart(this);
        layout->addWidget(m_smith, 1);
        // Markers on the Smith chart are picked and dragged like on the rectangular charts, so the
        // pane just forwards the Smith widget's gestures to its own signals.
        connect(m_smith, &SmithChart::markerPointSelected, this, &ChartPane::markerPointSelected);
        connect(m_smith, &SmithChart::markerDragged, this, &ChartPane::markerDragged);
        connect(m_smith, &SmithChart::markerRequested, this, &ChartPane::markerRequested);
        connect(m_smith, &SmithChart::markerContextRequested, this, &ChartPane::markerContextRequested);
        // Marker readout format + admittance grid, like the WebVNA Smith chart's own buttons.
        head->addWidget(buildSmithTools(), 0);
    } else {
        m_plot = new QCustomPlot(this);
        // The plot fills its whole area (background brush + grid + graphs), so let Qt skip the
        // background erase: without this every wheel-driven replot flashes the erased colour first.
        m_plot->setAttribute(Qt::WA_OpaquePaintEvent, true);
        m_plot->setAttribute(Qt::WA_NoSystemBackground, false);
        for (int g = 0; g < 24; ++g) {
            m_plot->addGraph();
            m_plot->graph(g)->setName(QStringLiteral("TR%1").arg(g + 1));
        }
        m_plot->xAxis->setLabel(m_zeroSpan ? trx(QStringLiteral("Sweep point"))
                                           : trx(QStringLiteral("Frequency (MHz)")));
        for (int i = 0; i < 8; ++i) {
            auto *it = new QCPItemText(m_plot);
            it->setPositionAlignment(Qt::AlignLeft | Qt::AlignTop);
            it->position->setType(QCPItemPosition::ptAxisRectRatio);
            it->position->setCoords(0.01, 0.02 + i * 0.055);
            it->setText(QString());
            m_legend << it;
        }
        // Reference arrows in the tick strips: a small right-pointing triangle at the reference
        // level of the trace each axis labels.
        for (QCPItemText **ref : {&m_refLeft, &m_refRight}) {
            auto *it = new QCPItemText(m_plot);
            // Both arrows point at the axis line: right on the left side, left on the right side.
            it->setText(ref == &m_refLeft ? QStringLiteral("\u25b6") : QStringLiteral("\u25c0"));
            it->setClipToAxisRect(false);
            it->setPositionAlignment(Qt::AlignVCenter | Qt::AlignHCenter);
            it->position->setType(QCPItemPosition::ptAbsolute);
            it->setVisible(false);
            *ref = it;
        }
        m_plot->legend->setVisible(false);
        // Trace lines sit in the top-left at a fixed pixel step. Their position is recomputed after
        // every layout so a larger window gets more plot, not a taller stack of legend rows.
        connect(m_plot, &QCustomPlot::afterLayout, this, [this] { layoutLegend(); });
        // Custom segmented sweeps get one full-height separator per internal band boundary.
        for (int i = 0; i < kMaxSweepSegments - 1; ++i) {
            auto *line = new QCPItemLine(m_plot);
            line->start->setTypeX(QCPItemPosition::ptPlotCoords);
            line->start->setTypeY(QCPItemPosition::ptAxisRectRatio);
            line->end->setTypeX(QCPItemPosition::ptPlotCoords);
            line->end->setTypeY(QCPItemPosition::ptAxisRectRatio);
            line->start->setAxisRect(m_plot->axisRect());
            line->end->setAxisRect(m_plot->axisRect());
            line->start->setAxes(m_plot->xAxis, m_plot->yAxis);
            line->end->setAxes(m_plot->xAxis, m_plot->yAxis);
            line->setClipToAxisRect(true);
            line->setVisible(false);
            m_segmentLines << line;
        }
        m_plot->setInteractions(QCP::iRangeZoom);

        for (int k = 0; k < 64; ++k) {  // 8 markers × 8 traces (one triangle per trace)
            auto *pix = new QCPItemPixmap(m_plot);
            pix->setVisible(false);
            pix->setScaled(false);
            pix->topLeft->setType(QCPItemPosition::ptAbsolute);
            pix->bottomRight->setType(QCPItemPosition::ptAbsolute);
            m_markerPixmaps << pix;
        }

        stylePlot();
        layout->addWidget(m_plot, 1);

        // One hidden right-hand value axis per trace slot: every trace keeps its own
        // scale/div, ref and refPos (WebVNA rectSeries), while the visible left and right
        // axes only label the active and the second trace.
        for (int i = 0; i < 8; ++i) {
            QCPAxis *ax = m_plot->axisRect()->addAxis(QCPAxis::atRight);
            ax->setVisible(false);
            ax->setTicks(false);
            ax->setTickLabels(false);
            ax->setSubTicks(false);
            m_traceAxes << ax;
        }
        m_plot->yAxis2->setVisible(false);
        m_plot->yAxis2->setLabel(QString());
        m_plot->yAxis2->setTickLabelFont(m_plot->yAxis->tickLabelFont());

        // Two extra graphs draw the limit-test lines (index 24 = upper, 25 = lower).
        for (int g = 24; g < 26; ++g) {
            m_plot->addGraph();
            m_plot->graph(g)->setVisible(false);
            m_plot->graph(g)->setPen(QPen(themeColors().pass, 1.4, Qt::DashLine));
        }
        m_limitUpperGraph = 24;
        m_limitLowerGraph = 25;

        // The hover read-out lives on its own buffered layer: repainting it then costs one small
        // buffer instead of a full replot of every curve. A full replot per mouse move made the
        // whole window stutter while a sweep was running.
        if (!m_plot->layer(QStringLiteral("hover")))
            m_plot->addLayer(QStringLiteral("hover"), m_plot->layer(QStringLiteral("overlay")),
                             QCustomPlot::limAbove);
        if (QCPLayer *hoverLayer = m_plot->layer(QStringLiteral("hover")))
            hoverLayer->setMode(QCPLayer::lmBuffered);
        // QCustomPlot buffers the background and grid layers by default. On a maximized window each
        // buffered layer costs a full-size clear plus a full-size blit per repaint, and the probe
        // showed the repaint time does not depend on the grid at all - so draw those two directly
        // and keep only the hover layer buffered.
        for (const QString &name : {QStringLiteral("background"), QStringLiteral("grid")}) {
            if (QCPLayer *layer = m_plot->layer(name))
                layer->setMode(QCPLayer::lmLogical);
        }
        m_hoverLine = new QCPItemStraightLine(m_plot);
        m_hoverLine->point1->setType(QCPItemPosition::ptPlotCoords);
        m_hoverLine->point2->setType(QCPItemPosition::ptPlotCoords);
        m_hoverLine->setPen(QPen(themeColors().textDim, 1.0, Qt::DashLine));
        m_hoverLine->setVisible(false);
        m_hoverBg = new QCPItemRect(m_plot);
        m_hoverBg->topLeft->setType(QCPItemPosition::ptAbsolute);
        m_hoverBg->bottomRight->setType(QCPItemPosition::ptAbsolute);
        m_hoverBg->setBrush(QBrush(themeColors().hoverBoxBg));
        m_hoverBg->setPen(QPen(themeColors().border));
        m_hoverBg->setVisible(false);
        for (int i = 0; i < 9; ++i) {
            auto *it = new QCPItemText(m_plot);
            it->setPositionAlignment(Qt::AlignLeft | Qt::AlignTop);
            it->position->setType(QCPItemPosition::ptAbsolute);
            it->setText(QString());
            it->setVisible(false);
            m_hoverLines << it;
        }
        for (QCPLayerable *item : QVector<QCPLayerable *>{m_hoverLine, m_hoverBg})
            item->setLayer(QStringLiteral("hover"));
        for (QCPItemText *it : m_hoverLines)
            it->setLayer(QStringLiteral("hover"));
        m_plot->installEventFilter(this);

        connect(m_plot, &QCustomPlot::mouseDoubleClick, this, [this](QMouseEvent *e) {
            emit markerRequested(indexAtPixel(e->position()));
        });
        connect(m_plot, &QCustomPlot::mousePress, this, [this](QMouseEvent *e) {
            if (e->button() == Qt::LeftButton) {
                // An overlay chart paints the Smith circle on top of the rect traces; a marker there
                // is picked with the circle's own hit test, not the rect x axis.
                if (m_smithLayer && m_smithLayer->visible()) {
                    if (const int number = m_smithLayer->markerAt(e->position()); number > 0) {
                        emit markerPointSelected(number);
                        m_dragNumber = number;
                        m_dragOnSmith = true;
                        return;
                    }
                }
                // Clicking a curve makes it the active trace (the scale tools and the marker
                // follow it); close to a marker symbol the curve is picked first, then the marker.
                if (const int tr = traceAtPixel(e->position()); tr > 0) {
                    emit activeTraceSelected(tr);
                    if (const int number = markerNumberAt(e->position()); number > 0)
                        emit markerPointSelected(number);
                }
                // Start dragging only when the press lands on the active marker (on any trace
                // of this chart, since every trace carries its own triangle).
                for (const MarkerMark &mm : m_marks) {
                    if (mm.number != m_activeNumber || mm.number <= 0)
                        continue;
                    if (mm.index < 0 || mm.index >= m_data.size())
                        break;
                    const double px = m_plot->xAxis->coordToPixel(xAt(m_data, mm.index));
                    bool on = false;
                    for (int i = 0; i < m_traces.size() && i < m_traceValues.size(); ++i) {
                        if (!m_plot->graph(i)->visible())
                            continue;
                        const double y = m_traceValues[i].value(mm.index, qQNaN());
                        if (!std::isfinite(y))
                            continue;
                        QCPAxis *ax = traceAxis(i);
                        if (!ax)
                            continue;
                        const double py = ax->coordToPixel(y);
                        if (std::hypot(e->position().x() - px, e->position().y() - py) <= hitRadius(this, 14.0)) {
                            on = true;
                            break;
                        }
                    }
                    if (on) {
                        m_dragNumber = mm.number;
                        // chart dragging disabled; only markers drag
                    }
                    break;
                }
            } else if (e->button() == Qt::RightButton) {
                emit markerContextRequested(e->globalPosition().toPoint(), indexAtPixel(e->position()), markerNumberAt(e->position()));
            }
        });
        connect(m_plot, &QCustomPlot::mouseMove, this, [this](QMouseEvent *e) {
            if (m_scaleDrag)
                return;  // the Y-gutter drag owns the mouse
            if (m_dragNumber > 0) {
                if (e->buttons() & Qt::LeftButton) {
                    if (m_dragOnSmith && m_smithLayer)
                        emit markerDragged(m_smithLayer->nearestIndex(e->position()));
                    else
                        emit markerDragged(indexAtPixel(e->position()));
                }
                return;
            }
            updateHover(e->position());
        });
        connect(m_plot, &QCustomPlot::mouseRelease, this, [this](QMouseEvent *e) {
            if (m_dragNumber > 0 && e->button() == Qt::LeftButton) {
                m_dragNumber = 0;
                m_dragOnSmith = false;
                // chart dragging stays disabled
            }
        });
        head->addWidget(buildScaleTools(), 0);
    }

    head->addWidget(buildToolStrip(), 0);

    m_chartNo = new QLabel(QStringLiteral("C"), this);
    m_chartNo->setObjectName(QStringLiteral("chartNo"));
    // Minimal chip: no extra padding, background only as large as the text, quite transparent.
    m_chartNo->setStyleSheet(chipStyleSheet());
    m_chartNo->setAlignment(Qt::AlignCenter);
    m_chartNo->setContentsMargins(0, 0, 0, 0);
    m_chartNo->setMargin(0);
    m_chartNo->setFixedSize(m_chartNo->fontMetrics().horizontalAdvance(QStringLiteral("C8")),
                            m_chartNo->fontMetrics().height());
    m_chartNo->raise();

    // PASS / FAIL badge of the limit test, centred on the plot (WebVNA .limit-badge).
    m_limitBadge = new QLabel(this);
    m_limitBadge->setObjectName(QStringLiteral("limitBadge"));
    m_limitBadge->setAlignment(Qt::AlignCenter);
    m_limitBadge->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_limitBadge->setStyleSheet(limitBadgeStyleSheet(true));
    m_limitBadge->hide();
}

QWidget *ChartPane::buildToolStrip()
{
    auto *w = new QWidget(this);
    auto *h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(2);
    auto mk = [&](const QString &text, const QString &tip, bool checkable) {
        auto *b = new QToolButton(w);
        b->setObjectName(QStringLiteral("chartTool"));
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCheckable(checkable);
        h->addWidget(b);
        return b;
    };
    QToolButton *png = mk(QStringLiteral("PNG"), QStringLiteral("Save chart as PNG"), false);
    m_maxBtn = mk(QStringLiteral("▣"), QStringLiteral("Fill chart area"), true);
    m_fullBtn = mk(QStringLiteral("⛶"), QStringLiteral("Fullscreen"), false);
    connect(png, &QToolButton::clicked, this, &ChartPane::saveChartPng);
    connect(m_maxBtn, &QToolButton::clicked, this, &ChartPane::maximizeToggled);
    connect(m_fullBtn, &QToolButton::clicked, this, &ChartPane::fullscreenToggled);
    return w;
}

QWidget *ChartPane::buildSmithTools()
{
    auto *w = new QWidget(this);
    auto *h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(2);

    // Marker readout format (WebVNA SmithChart "Smith marker readout").
    m_smithReadoutCombo = new QComboBox(w);
    m_smithReadoutCombo->setObjectName(QStringLiteral("chartScale"));
    m_smithReadoutCombo->setToolTip(QStringLiteral("Smith marker readout"));
    m_smithReadoutCombo->setFocusPolicy(Qt::NoFocus);
    m_smithReadoutCombo->setMinimumContentsLength(7);
    m_smithReadoutCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const SmithReadoutDef &d : smithReadouts())
        m_smithReadoutCombo->addItem(d.label, int(d.id));
    m_smithReadoutCombo->setCurrentIndex(m_smithReadoutCombo->findData(int(m_readout)));
    h->addWidget(m_smithReadoutCombo);
    connect(m_smithReadoutCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        m_readout = SmithReadout(m_smithReadoutCombo->currentData().toInt());
        pushSmith();
        emit smithReadoutChanged(int(m_readout));
    });

    // Admittance grid (WebVNA "Y grid").
    m_smithYBtn = new QToolButton(w);
    m_smithYBtn->setObjectName(QStringLiteral("chartTool"));
    m_smithYBtn->setText(QStringLiteral("Y"));
    m_smithYBtn->setToolTip(QStringLiteral("Show admittance grid"));
    m_smithYBtn->setCheckable(true);
    m_smithYBtn->setChecked(m_admittance);
    m_smithYBtn->setFocusPolicy(Qt::NoFocus);
    h->addWidget(m_smithYBtn);
    connect(m_smithYBtn, &QToolButton::toggled, this, [this](bool on) {
        m_admittance = on;
        if (m_smith)
            m_smith->setAdmittance(on);
        if (m_smithLayer)
            m_smithLayer->setAdmittance(on);
        emit smithAdmittanceChanged(on);
    });
    m_smithConstantsBtn = new QToolButton(w);
    m_smithConstantsBtn->setObjectName(QStringLiteral("chartTool"));
    m_smithConstantsBtn->setText(QStringLiteral("C"));
    m_smithConstantsBtn->setToolTip(QStringLiteral("Show Smith constant VSWR, R, X and Q curves"));
    m_smithConstantsBtn->setCheckable(true);
    m_smithConstantsBtn->setChecked(m_smithConstants.enabled);
    m_smithConstantsBtn->setFocusPolicy(Qt::NoFocus);
    h->addWidget(m_smithConstantsBtn);
    connect(m_smithConstantsBtn, &QToolButton::toggled, this, [this](bool on) {
        m_smithConstants.enabled = on;
        setSmithConstants(m_smithConstants);
        emit smithConstantsChanged(on);
    });
    return w;
}

QWidget *ChartPane::buildScaleTools()
{
    m_scaleTools = new QWidget(this);
    auto *h = new QHBoxLayout(m_scaleTools);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(2);
    m_scaleTrace = new QComboBox(m_scaleTools);
    m_scaleTrace->setObjectName(QStringLiteral("chartScale"));
    m_scaleTrace->setToolTip(QStringLiteral("Trace the scale tools act on"));
    m_scaleTrace->setFocusPolicy(Qt::NoFocus);
    m_scaleTrace->setMinimumContentsLength(7);
    m_scaleTrace->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_scaleTrace->setMinimumWidth(76);
    m_scaleTrace->setMaximumWidth(130);
    h->addWidget(m_scaleTrace);

    auto addBtn = [&](const QString &text, const QString &tip, int action, bool checkable) {
        auto *b = new QToolButton(m_scaleTools);
        b->setObjectName(QStringLiteral("chartTool"));
        b->setText(text);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        b->setCheckable(checkable);
        h->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, action] { applyScaleAction(action); });
        return b;
    };
    addBtn(QStringLiteral("−"), QStringLiteral("Zoom out (scale/div up) · wheel down over the Y-axis labels"), ScaleZoomOut, false);
    addBtn(QStringLiteral("+"), QStringLiteral("Zoom in (scale/div down) · wheel up over the Y-axis labels"), ScaleZoomIn, false);
    addBtn(QStringLiteral("▲"), QStringLiteral("Move trace up · Shift+wheel or drag in the Y-axis gutter"), ScaleMoveUp, false);
    addBtn(QStringLiteral("▼"), QStringLiteral("Move trace down · Shift+wheel or drag in the Y-axis gutter"), ScaleMoveDown, false);
    m_autoBtn = addBtn(QStringLiteral("Auto"), QStringLiteral("Auto scale"), ScaleAuto, true);
    m_autoBtn->setChecked(true);

    connect(m_scaleTrace, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        const int n = m_scaleTrace->currentData().toInt();
        if (n > 0) {
            m_activeTraceNumber = n;
            emit activeTraceSelected(n);
            syncToolState();
        }
    });
    m_scaleTools->hide();
    return m_scaleTools;
}

void ChartPane::rebuildScaleCombo()
{
    if (!m_scaleTrace)
        return;
    const int keep = m_scaleTrace->currentData().toInt();
    const QSignalBlocker b(m_scaleTrace);
    m_scaleTrace->clear();
    for (const TraceSpec &t : m_traces) {
        if (t.trNumber <= 0)
            continue;
        // Circular formats have no /div scale: the scale tools only step rectangular traces.
        if (formatDef(t.fmt).circular)
            continue;
        m_scaleTrace->addItem(QStringLiteral("TR%1 %2").arg(t.trNumber).arg(formatDef(t.fmt).label), t.trNumber);
    }
    int idx = keep > 0 ? m_scaleTrace->findData(keep) : -1;
    if (idx < 0 && m_activeTraceNumber > 0)
        idx = m_scaleTrace->findData(m_activeTraceNumber);
    if (idx < 0 && m_scaleTrace->count() > 0)
        idx = 0;
    if (idx >= 0)
        m_scaleTrace->setCurrentIndex(idx);
}

int ChartPane::traceIndexFor(int traceNumber) const
{
    for (int i = 0; i < m_traces.size(); ++i)
        if (m_traces[i].trNumber == traceNumber)
            return i;
    return -1;
}

QCPAxis *ChartPane::traceAxis(int traceIndex) const
{
    if (!m_plot)
        return nullptr;
    if (traceIndex >= 0 && traceIndex < m_traceAxes.size())
        return m_traceAxes[traceIndex];
    return m_plot->yAxis;
}

int ChartPane::scaledTraceNumber() const
{
    if (m_scaleTrace && m_scaleTrace->count() > 0) {
        const int n = m_scaleTrace->currentData().toInt();
        if (n > 0)
            return n;
    }
    if (m_activeTraceNumber > 0)
        return m_activeTraceNumber;
    return m_traces.isEmpty() ? 0 : m_traces.first().trNumber;
}

void ChartPane::setActiveTrace(int traceNumber)
{
    const int before = scaledTraceNumber();
    m_activeTraceNumber = traceNumber;
    if (m_scaleTrace) {
        const int i = m_scaleTrace->findData(traceNumber);
        if (i >= 0) {
            const QSignalBlocker b(m_scaleTrace);
            m_scaleTrace->setCurrentIndex(i);
        }
    }
    syncToolState();
    // The visible left/right axes label the active and the second trace, so a change of the
    // active trace has to repaint even when the sweep data did not change.
    if (m_plot && scaledTraceNumber() != before)
        replot();
}

void ChartPane::setMaximized(bool on)
{
    if (!m_maxBtn)
        return;
    const QSignalBlocker b(m_maxBtn);
    m_maxBtn->setChecked(on);
    m_maxBtn->setText(on ? QStringLiteral("❐") : QStringLiteral("▣"));
    m_maxBtn->setToolTip(on ? QStringLiteral("Restore layout") : QStringLiteral("Fill chart area"));
}

void ChartPane::setFullscreen(bool on)
{
    if (!m_fullBtn)
        return;
    m_fullBtn->setToolTip(on ? QStringLiteral("Leave fullscreen (Esc)") : QStringLiteral("Fullscreen"));
}

void ChartPane::syncToolState()
{
    if (m_scaleTools)
        m_scaleTools->setVisible(!m_tdr.enabled && !m_traces.isEmpty());
    if (m_autoBtn) {
        const int idx = traceIndexFor(scaledTraceNumber());
        const bool autoOn = (idx >= 0) ? m_traces[idx].autoScale : true;
        const QSignalBlocker b(m_autoBtn);
        m_autoBtn->setChecked(autoOn);
        m_autoBtn->setToolTip(autoOn ? QStringLiteral("Auto scale is on — click to keep the current range")
                                     : QStringLiteral("Auto scale — fit the trace to the chart"));
    }
}

bool ChartPane::yRange(double *lo, double *hi) const
{
    if (!m_plot)
        return false;
    if (lo)
        *lo = m_plot->yAxis->range().lower;
    if (hi)
        *hi = m_plot->yAxis->range().upper;
    return true;
}

bool ChartPane::shownScale(double *perDiv, double *ref) const
{
    const int idx = traceIndexFor(scaledTraceNumber());
    if (idx < 0)
        return false;
    QCPAxis *ax = traceAxis(idx);
    if (!ax)
        return false;
    const QCPRange r = ax->range();
    if (!(r.size() > 0))
        return false;
    const double d = r.size() / 12.0;
    if (perDiv)
        *perDiv = d;
    if (ref)
        *ref = r.lower + m_traces[idx].refPos * d;
    return true;
}

void ChartPane::applyScaleAction(int action)
{
    const int tr = scaledTraceNumber();
    const int idx = traceIndexFor(tr);
    if (idx < 0)
        return;
    const TraceSpec &t = m_traces[idx];
    double perDiv = t.perDiv, ref = t.ref;
    // With auto scale on, the range on screen is the one the buttons should step from.
    if (t.autoScale && action != ScaleAuto && !shownScale(&perDiv, &ref))
        return;
    if (action == ScaleAuto) {
        emit scaleChanged(tr, !t.autoScale, perDiv, ref);
        return;
    }
    if (action == ScaleZoomIn)
        perDiv = stepScale(perDiv, -1);
    else if (action == ScaleZoomOut)
        perDiv = stepScale(perDiv, 1);
    else if (action == ScaleMoveUp)
        ref -= perDiv;   // "up" moves the trace up on screen
    else if (action == ScaleMoveDown)
        ref += perDiv;
    emit scaleChanged(tr, false, perDiv, ref);
}

void ChartPane::saveChartPng()
{
    QWidget *src = m_plot ? static_cast<QWidget *>(m_plot) : static_cast<QWidget *>(m_smith);
    if (!src)
        return;
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HH-mm-ss"));
    const QString name = QStringLiteral("vna-C%1-%2.png").arg(m_slot >= 0 ? m_slot + 1 : 0).arg(stamp);
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save chart as PNG"), name, QStringLiteral("PNG (*.png)"));
    if (path.isEmpty())
        return;
    const QPixmap pm = src->grab();
    if (!pm.save(path, "PNG"))
        QMessageBox::warning(this, QStringLiteral("Save chart as PNG"), QStringLiteral("Could not write %1.").arg(path));
}

// X coordinate of one sample: the frequency in MHz, or the sweep point number when the sweep is a
// zero span (CW): every sample sits on the same frequency, so a frequency axis would collapse the
// trace into a single vertical line.
double ChartPane::xAt(const QVector<SweepPoint> &data, int index) const
{
    if (m_tdr.enabled && !m_tdrX.isEmpty()) {
        if (index >= 0 && index < data.size()) {
            const int ti = tdrPointForDataIndex(m_tdr, index, data.size(), int(m_tdrX.size()));
            if (ti >= 0 && ti < m_tdrX.size())
                return m_tdrX[ti];
        }
    }
    if (m_zeroSpan)
        return index + 1;
    return (index >= 0 && index < data.size()) ? displayXForFreq(data[index].freqHz) : 0.0;
}

int ChartPane::indexAtPixel(const QPointF &pos) const
{
    if (!m_plot || m_data.isEmpty())
        return 0;
    // pixelToCoord() already works in the plot widget's pixel coordinates
    // (it subtracts the axis-rect margin internally), so pass pos.x() as-is.
    const double xv = m_plot->xAxis->pixelToCoord(pos.x());
    if (m_tdr.enabled && !m_tdrX.isEmpty()) {
        const int start = tdrZeroIndex(m_tdr, int(m_tdrX.size()));
        int lo = start, hi = int(m_tdrX.size()) - 1;
        if (hi < lo)
            return 0;
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            if (m_tdrX[mid] <= xv)
                lo = mid;
            else
                hi = mid;
        }
        const int best = std::abs(m_tdrX[lo] - xv) <= std::abs(m_tdrX[hi] - xv) ? lo : hi;
        return tdrDataIndexForPoint(m_tdr, best, int(m_data.size()), int(m_tdrX.size()));
    }
    if (m_zeroSpan)
        return std::clamp(int(std::lround(xv)) - 1, 0, int(m_data.size()) - 1);
    return nearestIndex(m_data, freqForDisplayX(xv));
}

int ChartPane::markerNumberAt(const QPointF &pos) const
{
    int bestNumber = -1;
    double bestD = hitRadius(const_cast<ChartPane *>(this), 14.0);
    for (const MarkerMark &mm : m_marks) {
        if (mm.index < 0 || mm.index >= m_data.size())
            continue;
        if (m_tdr.enabled && !m_tdrY.isEmpty()) {
            const int ti = mm.tdrSeconds < 0 ? tdrPointForDataIndex(m_tdr, mm.index, int(m_data.size()), int(m_tdrY.size()))
                : tdrIndexAtDelay(m_tdr, mm.tdrSeconds, (m_data.last().freqHz - m_data.first().freqHz) / (m_data.size() - 1), int(m_tdrY.size()));
            if (ti < 0 || ti >= m_tdrY.size())
                continue;
            const double px = m_plot->xAxis->coordToPixel(m_tdrX[ti]);
            const double py = m_plot->yAxis->coordToPixel(m_tdrY[ti]);
            const double d = std::hypot(pos.x() - px, pos.y() - py);
            if (d < bestD) { bestD = d; bestNumber = mm.number; }
            continue;
        }
        const double px = m_plot->xAxis->coordToPixel(xAt(m_data, mm.index));
        for (int i = 0; i < m_traces.size() && i < m_traceValues.size(); ++i) {
            if (!m_plot->graph(i)->visible())
                continue;
            const double y = m_traceValues[i].value(mm.index, qQNaN());
            if (!std::isfinite(y))
                continue;
            QCPAxis *ax = traceAxis(i);
            if (!ax)
                continue;
            const double py = ax->coordToPixel(y);
            const double d = std::hypot(pos.x() - px, pos.y() - py);
            if (d < bestD) { bestD = d; bestNumber = mm.number; }
        }
    }
    return bestNumber;
}

// Nearest curve to a click, as a 1-based trace number (-1 when the click is not on a curve).
// Iterating the plotted graph data instead of m_traceValues keeps this working for rectangular,
// Smith and polar panes alike (a Smith graph is not a single Y per sweep point).
int ChartPane::traceAtPixel(const QPointF &pos) const
{
    if (!m_plot)
        return -1;
    int bestNumber = -1;
    double bestD = hitRadius(const_cast<ChartPane *>(this), 12.0);   // px tolerance, DPI-scaled
    for (int i = 0; i < m_traces.size(); ++i) {
        QCPGraph *g = m_plot->graph(i);
        if (!g || !g->visible() || g->dataCount() < 1)
            continue;
        QCPAxis *kx = g->keyAxis();
        QCPAxis *vy = g->valueAxis();
        if (!kx || !vy)
            continue;
        const auto data = g->data();
        for (auto it = data->constBegin(); it != data->constEnd(); ++it) {
            if (!std::isfinite(it->value))
                continue;
            const double px = kx->coordToPixel(it->key);
            const double py = vy->coordToPixel(it->value);
            const double d = std::hypot(pos.x() - px, pos.y() - py);
            if (d < bestD) {
                bestD = d;
                bestNumber = m_traces[i].trNumber > 0 ? m_traces[i].trNumber : i + 1;
            }
        }
    }
    return bestNumber;
}

void ChartPane::stylePlot()
{
    if (!m_plot)
        return;
    m_plot->setBackground(themeColors().chartBg);
    m_plot->graph(0)->setPen(QPen(kS11Color, 1.4));
    m_plot->graph(1)->setPen(QPen(kS21Color, 1.4));
    m_plot->xAxis->setBasePen(QPen(themeColors().axis));
    m_plot->yAxis->setBasePen(QPen(themeColors().axis));
    m_plot->xAxis->setTickPen(QPen(themeColors().axisTick));
    m_plot->yAxis->setTickPen(QPen(themeColors().axisTick));
    m_plot->xAxis->setSubTickPen(QPen(themeColors().grid));
    m_plot->yAxis->setSubTickPen(QPen(themeColors().grid));
    m_plot->xAxis->setTickLabelColor(themeColors().chartText);
    m_plot->yAxis->setTickLabelColor(themeColors().chartText);
    m_plot->xAxis->setLabelColor(themeColors().chartLabel);
    m_plot->yAxis->setLabelColor(themeColors().chartLabel);
    m_plot->legend->setBrush(themeColors().legendBg);
    m_plot->legend->setBorderPen(QPen(themeColors().border));
    m_plot->legend->setTextColor(themeColors().text);
    for (QCPItemLine *line : m_segmentLines)
        line->setPen(QPen(themeColors().gridStrong, 1.0, Qt::DashLine));
}

// Keep the rectangular trace legend compact and independent of the plot size. QCPItemText rows
// used to be placed with axis-rect ratios, so their line pitch grew whenever the window was
// enlarged. Use a fixed pixel top-left margin and a single font-height step instead.
void ChartPane::layoutLegend()
{
    if (!m_plot || m_legend.isEmpty())
        return;
    const QRect ar = m_plot->axisRect()->rect();
    if (ar.width() <= 0 || ar.height() <= 0)
        return;
    static constexpr int kLeftPx = 6;
    static constexpr int kTopPx = 4;
    int lineHeight = 0;
    for (QCPItemText *it : m_legend)
        if (it->visible())
            lineHeight = std::max(lineHeight, QFontMetrics(it->font()).height());
    if (lineHeight <= 0)
        lineHeight = QFontMetrics(m_legend.first()->font()).height();
    const int step = std::max(1, lineHeight + 1);
    int row = 0;
    for (QCPItemText *it : m_legend) {
        if (!it->visible())
            continue;
        it->position->setCoords(double(kLeftPx) / double(ar.width()),
                                double(kTopPx + row * step) / double(ar.height()));
        ++row;
    }
}

// Custom segmented sweeps hide the unswept between-band gaps. Each band keeps its own MHz width;
// the display coordinate subtracts the gaps before it. A 100-200 + 300-400 MHz plan therefore
// spans 100-300 on the chart, with a separator at 200. The full plan is shown from the start (the
// user chose this), so not-yet-scanned segments occupy their configured place.
void ChartPane::setXSegments(const QVector<SweepSegment> &segments)
{
    bool same = segments.size() == m_xSegments.size();
    for (int i = 0; same && i < segments.size(); ++i)
        same = segments[i].startHz == m_xSegments[i].startHz
               && segments[i].stopHz == m_xSegments[i].stopHz
               && segments[i].points == m_xSegments[i].points;
    if (same)
        return;
    m_xSegments = segments;
    m_xCompress = false;
    for (int i = 1; i < m_xSegments.size(); ++i)
        if (m_xSegments[i].startHz > m_xSegments[i - 1].stopHz + 1.0)
            m_xCompress = true;
    ++m_xSegmentSerial;
    m_xSpanValid = false;       // the display span changes when the segment layout changes
    m_lastTickerLo = qQNaN();   // force a ticker rebuild
    m_refsDirty = true;         // reference curves follow the same mapping
    updateSegmentLines();
    if (m_plot)
        replot();
}

void ChartPane::updateSegmentLines()
{
    if (!m_plot)
        return;
    const bool show = !m_tdr.enabled && !m_zeroSpan && m_xSegments.size() > 1;
    for (int i = 0; i < m_segmentLines.size(); ++i) {
        QCPItemLine *line = m_segmentLines[i];
        const bool on = show && i < m_xSegments.size() - 1;
        line->setVisible(on);
        if (!on)
            continue;
        const double x = displayXForFreq(m_xSegments[i].stopHz);
        line->start->setCoords(x, 0.0);
        line->end->setCoords(x, 1.0);
    }
}

double ChartPane::displayXForFreq(double hz) const
{
    if (!m_xCompress || m_xSegments.isEmpty())
        return hz / 1e6;
    double removed = 0.0;
    for (int i = 0; i < m_xSegments.size(); ++i) {
        const SweepSegment &seg = m_xSegments.at(i);
        if (i > 0)
            removed += std::max(0.0, seg.startHz - m_xSegments.at(i - 1).stopHz);
        if (hz <= seg.stopHz) {
            if (hz < seg.startHz)
                return (seg.startHz - removed) / 1e6;
            return (hz - removed) / 1e6;
        }
    }
    return (m_xSegments.last().stopHz - removed) / 1e6;
}

double ChartPane::freqForDisplayX(double xMHz) const
{
    if (!m_xCompress || m_xSegments.isEmpty())
        return xMHz * 1e6;
    double removed = 0.0;
    for (int i = 0; i < m_xSegments.size(); ++i) {
        const SweepSegment &seg = m_xSegments.at(i);
        if (i > 0)
            removed += std::max(0.0, seg.startHz - m_xSegments.at(i - 1).stopHz);
        const double lo = (seg.startHz - removed) / 1e6;
        const double hi = (seg.stopHz - removed) / 1e6;
        if (xMHz <= hi + 1e-12) {
            if (xMHz < lo)
                return seg.startHz;
            return xMHz * 1e6 + removed;
        }
    }
    return m_xSegments.last().stopHz;
}

QVector<char> ChartPane::segmentBreakFlags(const QVector<SweepPoint> &data) const
{
    QVector<double> freqs;
    freqs.reserve(data.size());
    for (const SweepPoint &p : data)
        freqs.append(p.freqHz);
    return segmentBreakFlagsForFrequencies(freqs);
}

QVector<char> ChartPane::segmentBreakFlagsForFrequencies(const QVector<double> &freqs) const
{
    QVector<char> flags(freqs.size(), 0);
    if (!m_xCompress || freqs.isEmpty())
        return flags;
    for (int i = 1; i < m_xSegments.size(); ++i) {
        const SweepSegment &prev = m_xSegments.at(i - 1);
        const SweepSegment &cur = m_xSegments.at(i);
        if (cur.startHz <= prev.stopHz + 1.0)
            continue;
        const auto it = std::lower_bound(freqs.cbegin(), freqs.cend(), cur.startHz - 1.0);
        if (it == freqs.cbegin() || it == freqs.cend())
            continue;
        flags[int(it - freqs.cbegin())] = 1;
    }
    return flags;
}

// True for a sample that lies in an unswept gap between custom segments (or outside the whole
// configured plan). Live sweep samples are always covered; imported reference curves, memories and
// limit tables may not be. Mapping such a sample with displayXForFreq() would clamp it onto the
// nearest segment edge and produce a vertical smear, so those curves filter them out.
bool ChartPane::frequencyInGap(double hz) const
{
    if (!m_xCompress || m_xSegments.isEmpty())
        return false;
    for (const SweepSegment &seg : m_xSegments)
        if (hz >= seg.startHz - 1.0 && hz <= seg.stopHz + 1.0)
            return false;
    return true;
}

// Re-colour the chart for a new theme: QCustomPlot keeps pens in its own objects, and the Smith
// pane paints from themeColors() so it only needs a repaint.
// The sweep mode says whether this chart shows a zero span (CW): MainWindow knows it, the data
// alone does not (a CW sweep still steps 1 Hz per point to keep the device happy).
void ChartPane::setZeroSpan(bool on)
{
    if (m_zeroSpanWanted == on)
        return;
    m_zeroSpanWanted = on;
    if (m_plot)
        replot();
}

void ChartPane::applyTheme()
{
    if (m_chartNo)
        m_chartNo->setStyleSheet(chipStyleSheet());
    if (m_limitBadge)
        m_limitBadge->setStyleSheet(limitBadgeStyleSheet(m_limitPass));
    if (m_hoverBg)
        m_hoverBg->setBrush(QBrush(themeColors().hoverBoxBg));
    if (m_hoverBg)
        m_hoverBg->setPen(QPen(themeColors().border));
    if (m_hoverLine)
        m_hoverLine->setPen(QPen(themeColors().textDim, 1.0, Qt::DashLine));
    if (m_smith)
        m_smith->update();
    if (m_plot) {
        stylePlot();
        replot();
    }
    update();
}

void ChartPane::setFastPaint(bool on)
{
    if (m_fastPaint == on)
        return;
    m_fastPaint = on;
    // A Smith/polar pane draws through the Smith widget, not a QCustomPlot: nothing to speed up.
    if (!m_plot)
        return;
    if (qEnvironmentVariableIsSet("ZEENKOVNA_LOG_TIMING"))
        std::fprintf(stderr, "TIMING setFastPaint begin on=%d graphs=%d\n", on ? 1 : 0,
                     m_plot->graphCount());
    for (int g = 0; g < m_plot->graphCount(); ++g)
        m_plot->graph(g)->setAntialiased(!on);
    // While the trace keeps moving, drop antialiasing everywhere (curves, grid, axes, labels):
    // on a maximized window the grid and axis painting alone was a large share of the frame.
    // It comes back the moment the sweep stops.
    m_plot->setNotAntialiasedElements(on ? QCP::aeAll : QCP::aeNone);
    replot();
}

void ChartPane::setData(const QVector<SweepPoint> &data)
{
    m_data = data;
    pushSmith();
    replot();
    refreshHover();   // a resting cursor must show the new sweep, not the previous one
}

// Marker readout of this chart's circular traces: "M1 435 MHz" plus one line per SMITH/POLAR trace
// in its own colour (WebVNA SmithChart.tsx draws this in the top-left corner).
QVector<SmithReadoutLine> ChartPane::smithReadoutLines() const
{
    QVector<SmithReadoutLine> out;
    if (m_data.isEmpty())
        return out;
    // A chart that mixes circular and rectangular traces already has its legend in the top-left
    // corner: the Smith read-out would be drawn on top of it, so it is left out there. A pure
    // Smith chart keeps it.
    for (const TraceSpec &t : m_traces) {
        if (!formatDef(t.fmt).circular)
            return out;
    }
    const MarkerMark *active = nullptr;
    for (const MarkerMark &m : m_marks) {
        if (m.number == m_activeNumber && m.index >= 0 && m.index < m_data.size()) {
            active = &m;
            break;
        }
    }
    if (!active)
        return out;
    const SweepPoint &p = m_data[active->index];
    out << SmithReadoutLine{QStringLiteral("M%1 %2").arg(active->number).arg(fmtHz(p.freqHz)),
                            themeColors().textBright};
    for (const TraceSpec &t : m_traces) {
        if (!formatDef(t.fmt).circular)
            continue;
        // POLAR traces read out |Γ|∠φ, SMITH traces use the selected Z/Y format.
        const SmithReadout mode = (t.fmt == Format::Smith) ? m_readout : SmithReadout::Lin;
        out << SmithReadoutLine{markerZText(p, t.channel, mode), onSurface(t.color)};
    }
    return out;
}

// Hand the circular-format traces of this chart to the Smith grid: the standalone Smith pane (a
// widget) or the overlay layer that draws inside the rectangular plot.
void ChartPane::pushSmith()
{
    if (!m_smith && !m_smithLayer)
        return;
    const QVector<SmithTrace> traces = buildSmithTraces(m_traces, m_data, m_memories);
    const bool polar = tracesArePolar(m_traces);
    m_smithLines = smithReadoutLines();
    QVector<SmithMarker> marks;
    marks.reserve(m_marks.size());
    for (const MarkerMark &m : m_marks)
        marks << SmithMarker{m.index, m.number};
    if (m_smith) {
        m_smith->setTraces(traces);
        m_smith->setPolar(polar);
        m_smith->setAdmittance(m_admittance);
        m_smith->setConstants(m_smithConstants);
        m_smith->setReadoutLines(m_smithLines);
        m_smith->setMarkers(marks, m_activeNumber);
    }
    if (m_smithLayer) {
        m_smithLayer->setTraces(traces);
        m_smithLayer->setPolar(polar);
        m_smithLayer->setAdmittance(m_admittance);
        m_smithLayer->setConstants(m_smithConstants);
        m_smithLayer->setReadoutLines(m_smithLines);
        m_smithLayer->setMarkers(marks, m_activeNumber);
        if (m_plot)
            m_plot->replot(QCustomPlot::rpQueuedReplot);
    }
}

void ChartPane::setSmithReadout(SmithReadout mode)
{
    m_readout = mode;
    if (m_smithReadoutCombo) {
        const QSignalBlocker b(m_smithReadoutCombo);
        m_smithReadoutCombo->setCurrentIndex(m_smithReadoutCombo->findData(int(mode)));
    }
    pushSmith();
}

void ChartPane::setSmithAdmittance(bool on)
{
    m_admittance = on;
    if (m_smithYBtn) {
        const QSignalBlocker b(m_smithYBtn);
        m_smithYBtn->setChecked(on);
    }
    if (m_smith)
        m_smith->setAdmittance(on);
    if (m_smithLayer) {
        m_smithLayer->setAdmittance(on);
        if (m_plot)
            m_plot->replot(QCustomPlot::rpQueuedReplot);
    }
}

void ChartPane::setSmithConstants(const SmithConstantOptions &options)
{
    m_smithConstants = options;
    if (m_smithConstantsBtn) {
        const QSignalBlocker b(m_smithConstantsBtn);
        m_smithConstantsBtn->setChecked(options.enabled);
    }
    if (m_smith)
        m_smith->setConstants(options);
    if (m_smithLayer)
        m_smithLayer->setConstants(options);
    if (m_smith)
        m_smith->update();
    if (m_smithLayer && m_plot)
        m_plot->replot(QCustomPlot::rpQueuedReplot);
}

void ChartPane::setTraces(const QVector<TraceSpec> &traces){
    m_traces = traces;
    if (m_scaleTrace)
        rebuildScaleCombo();
    syncToolState();
    pushSmith();
    if (m_plot)
        replot();
}

void ChartPane::setMemories(const QVector<QVector<SweepPoint>> &memories)
{
    m_memories = memories;
    pushSmith();
    if (m_plot)
        replot();
}

void ChartPane::setRefFiles(const QVector<QVector<SweepPoint>> &refs, const QVector<QColor> &colors, const QVector<int> &masks)
{
    m_refs = refs;
    m_refColors = colors;
    m_refMasks = masks;
    m_refsDirty = true;   // the next replot rebuilds the reference curves once
    if (m_plot)
        replot();
}

void ChartPane::setTdr(const TdrOptions &opts)
{
    m_tdr = opts;
    if (m_plot)
        replot();
}

void ChartPane::setSmithOverlay(bool on)
{
    m_smithOverlay = on;
    if (on && !m_smithLayer && m_plot) {
        // A layer of its own, just under QCustomPlot's "overlay" layer: painted in the same pass as
        // the rectangular grid, so it is always aligned with the axis rect and clipped by it.
        const QString name = QStringLiteral("smithOverlay");
        if (!m_plot->layer(name))
            m_plot->addLayer(name, m_plot->layer(QStringLiteral("legend")), QCustomPlot::limAbove);
        m_smithLayer = new SmithOverlayLayer(m_plot, name);
    }
    if (m_smithLayer) {
        m_smithLayer->setVisible(on);
        if (on)
            pushSmith();
    }
    if (m_plot)
        m_plot->replot();
}

void ChartPane::setChartNumber(int n)
{
    if (m_chartNo)
        m_chartNo->setText(QStringLiteral("C%1").arg(n));
}

void ChartPane::setLimitTest(bool enabled, int traceNumber, const QVector<LimitPoint> &upper,
                             const QVector<LimitPoint> &lower, const LimitOutcome &outcome)
{
    // Same data every sweep means the same overlay: only rebuild when something actually changed.
    if (m_limitEnabled == enabled && m_limitTrace == traceNumber && m_limitPass == outcome.pass
        && m_limitFailed == outcome.failed && m_limitInvalid == outcome.invalid
        && m_limitTested == outcome.tested && m_limitUpper.size() == upper.size()
        && m_limitLower.size() == lower.size()) {
        bool same = true;
        for (int i = 0; same && i < upper.size(); ++i)
            same = qFuzzyCompare(m_limitUpper[i].f, upper[i].f)
                   && qFuzzyCompare(m_limitUpper[i].value, upper[i].value);
        for (int i = 0; same && i < lower.size(); ++i)
            same = qFuzzyCompare(m_limitLower[i].f, lower[i].f)
                   && qFuzzyCompare(m_limitLower[i].value, lower[i].value);
        if (same)
            return;
    }
    m_limitEnabled = enabled;
    m_limitTrace = traceNumber;
    m_limitUpper = upper;
    m_limitLower = lower;
    m_limitPass = outcome.pass;
    m_limitFailed = outcome.failed;
    m_limitInvalid = outcome.invalid;
    m_limitTested = outcome.tested;
    if (m_plot)
        replot();
}

void ChartPane::updateLimitOverlay()
{
    if (!m_plot)
        return;
    const int idx = traceIndexFor(m_limitTrace);
    const bool show = m_limitEnabled && idx >= 0 && !m_tdr.enabled && !m_zeroSpan
                      && (!m_limitUpper.isEmpty() || !m_limitLower.isEmpty());
    if (!show) {
        if (m_limitUpperGraph >= 0 && m_limitUpperGraph < m_plot->graphCount())
            m_plot->graph(m_limitUpperGraph)->setVisible(false);
        if (m_limitLowerGraph >= 0 && m_limitLowerGraph < m_plot->graphCount())
            m_plot->graph(m_limitLowerGraph)->setVisible(false);
        if (m_limitBadge)
            m_limitBadge->hide();
        return;
    }
    QCPAxis *ax = traceAxis(idx);
    const QColor color = m_limitPass ? themeColors().pass : themeColors().fail;
    auto draw = [&](int g, const QVector<LimitPoint> &pts) {
        if (g < 0 || g >= m_plot->graphCount())
            return;
        QCPGraph *gr = m_plot->graph(g);
        if (pts.isEmpty()) {
            gr->setVisible(false);
            return;
        }
        QVector<double> freqs;
        freqs.reserve(pts.size());
        for (const LimitPoint &p : pts)
            freqs.append(p.f);
        const QVector<char> breaks = segmentBreakFlagsForFrequencies(freqs);
        QVector<double> xs, ys;
        xs.reserve(pts.size());
        ys.reserve(pts.size());
        for (int k = 0; k < pts.size(); ++k) {
            if (frequencyInGap(pts.at(k).f))
                continue;
            if (breaks.at(k) && !xs.isEmpty()) {
                xs << displayXForFreq(pts.at(k).f);
                ys << qQNaN();
            }
            xs << displayXForFreq(pts.at(k).f);
            ys << pts.at(k).value;
        }
        if (xs.isEmpty()) {
            gr->setVisible(false);
            return;
        }
        gr->setPen(QPen(color, 1.4, Qt::DashLine));
        gr->setValueAxis(ax);
        gr->setData(xs, ys);
        gr->setVisible(true);
    };
    draw(m_limitUpperGraph, m_limitUpper);
    draw(m_limitLowerGraph, m_limitLower);

    if (m_limitBadge) {
        QString text;
        if (m_limitFailed > 0)
            text = trx(QStringLiteral("FAIL")) + QStringLiteral(" · %1").arg(m_limitFailed);
        else if (m_limitInvalid > 0)
            text = trx(QStringLiteral("INVALID")) + QStringLiteral(" · %1").arg(m_limitInvalid);
        else if (m_limitTested == 0)
            text = trx(QStringLiteral("NOT TESTED"));
        else
            text = trx(QStringLiteral("PASS"));
        m_limitBadge->setText(text);
        m_limitBadge->setStyleSheet(limitBadgeStyleSheet(m_limitPass));
        const QRect ar = m_plot->axisRect()->rect();
        const QPoint topLeft = m_plot->mapTo(this, ar.center());
        m_limitBadge->adjustSize();
        m_limitBadge->move(topLeft.x() - m_limitBadge->width() / 2, topLeft.y() - m_limitBadge->height() / 2);
        m_limitBadge->show();
        m_limitBadge->raise();
    }
}

// The x axis is pinned to the configured start/stop span (stable, no jitter between sweeps).
void ChartPane::setXSpan(double lo, double hi)
{
    if (hi <= lo)
        return;
    const double xlo = displayXForFreq(lo * 1e6);
    const double xhi = displayXForFreq(hi * 1e6);
    if (xhi <= xlo)
        return;
    const bool same = m_xSpanValid && qFuzzyCompare(xlo, m_xSpanLo) && qFuzzyCompare(xhi, m_xSpanHi);
    m_xSpanLo = xlo;
    m_xSpanHi = xhi;
    m_xSpanValid = true;
    if (same)
        return;  // unchanged during a continuous sweep: don't touch the range or rebuild the ticker
    if (m_plot && m_plot->xAxis) {
        m_plot->xAxis->setRange(xlo, xhi);
        updateXTicker(xlo, xhi);
    }
}

// Narrow panes would overlap their tick labels, so they only get the start and end frequency.
// Rebuilding the ticker allocates and triggers a replot, so only do it when something changed.
void ChartPane::updateXTicker(double x0, double x1)
{
    if (!m_plot || !m_plot->xAxis)
        return;
    if (m_defaultXTicker.isNull())
        m_defaultXTicker = m_plot->xAxis->ticker();
    const int w = m_plot->axisRect() ? m_plot->axisRect()->width() : width();
    const bool narrow = (w < 460 && x1 > x0);
    if (m_xCompress && !m_xSegments.isEmpty()) {
        if (m_tickerSegmented && m_lastTickerNarrow == narrow && m_lastTickerSegmentSerial == m_xSegmentSerial
            && qFuzzyCompare(x0, m_lastTickerLo) && qFuzzyCompare(x1, m_lastTickerHi))
            return;
        m_lastTickerNarrow = narrow;
        m_lastTickerLo = x0;
        m_lastTickerHi = x1;
        m_lastTickerSegmentSerial = m_xSegmentSerial;
        m_tickerSegmented = true;
        auto *t = new QCPAxisTickerText;
        const auto fmt = [](double hz) { return QString::number(hz / 1e6, 'g', 6); };
        struct Tick { double x; QString label; };
        QVector<Tick> ticks;
        ticks.reserve(m_xSegments.size() + 1);
        double removed = 0.0;
        double prevStop = 0.0;
        for (int i = 0; i < m_xSegments.size(); ++i) {
            const SweepSegment &seg = m_xSegments.at(i);
            if (i > 0)
                removed += std::max(0.0, seg.startHz - prevStop);
            QString label = fmt(seg.startHz);
            if (i > 0 && seg.startHz > prevStop + 1.0)
                label = fmt(prevStop) + QStringLiteral(" | ") + fmt(seg.startHz);
            ticks.append({(seg.startHz - removed) / 1e6, label});
            if (i == m_xSegments.size() - 1)
                ticks.append({(seg.stopHz - removed) / 1e6, fmt(seg.stopHz)});
            prevStop = seg.stopHz;
        }
        const bool hideInterior = narrow && ticks.size() > 4;
        for (int i = 0; i < ticks.size(); ++i) {
            if (ticks[i].x < x0 - 1e-9 || ticks[i].x > x1 + 1e-9)
                continue;
            const bool hideLabel = hideInterior && i > 0 && i + 1 < ticks.size();
            t->addTick(ticks[i].x, hideLabel ? QString() : ticks[i].label);
        }
        m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(t));
        return;
    }
    if (m_tickerSegmented) {
        m_tickerSegmented = false;
        m_lastTickerSegmentSerial = -1;
        if (!m_defaultXTicker.isNull())
            m_plot->xAxis->setTicker(m_defaultXTicker);
        m_lastTickerLo = qQNaN();
    }
    if (narrow == m_lastTickerNarrow && qFuzzyCompare(x0, m_lastTickerLo) && qFuzzyCompare(x1, m_lastTickerHi))
        return;  // nothing changed since the last call
    m_lastTickerNarrow = narrow;
    m_lastTickerLo = x0;
    m_lastTickerHi = x1;
    if (narrow) {
        // Keep the 10 vertical grid divisions, but only label the first and last tick.
        auto *t = new QCPAxisTickerText;
        for (int i = 0; i <= 10; ++i) {
            const double v = x0 + (x1 - x0) * i / 10.0;
            t->addTick(v, (i == 0 || i == 10) ? QString::number(v, 'g', 6) : QString());
        }
        m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(t));
    } else if (!m_defaultXTicker.isNull()) {
        m_plot->xAxis->setTicker(m_defaultXTicker);
    }
}

void ChartPane::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    if (m_chartNo)
        m_chartNo->move(width() - m_chartNo->width() - 8, height() - m_chartNo->height() - 6);
    if (m_limitBadge && m_limitBadge->isVisible() && m_plot) {
        const QRect ar = m_plot->axisRect()->rect();
        const QPoint topLeft = m_plot->mapTo(this, ar.center());
        m_limitBadge->move(topLeft.x() - m_limitBadge->width() / 2, topLeft.y() - m_limitBadge->height() / 2);
    }
    // The custom segmented ticker hides interior labels in narrow panes. Re-evaluate that after a
    // resize so maximizing/restoring the pane does not keep the label density of the old width.
    if (m_plot && m_xCompress && m_xSpanValid)
        updateXTicker(m_xSpanLo, m_xSpanHi);
}

// Repaint just the hover layer. On a buffered layer this redraws one small buffer instead of
// rebuilding and stroking every curve, which is what made mouse movement stutter during a sweep.
void ChartPane::repaintHover()
{
    if (!m_plot)
        return;
    if (QCPLayer *layer = m_plot->layer(QStringLiteral("hover")))
        layer->replot();
    else
        m_plot->replot(QCustomPlot::rpQueuedReplot);
}

// Position and fill the hover read-out. Returns false when the cursor is outside the plot, in
// which case the read-out is hidden.
bool ChartPane::placeHover(const QPointF &pos)
{
    if (!m_plot || !m_hoverLine || !m_hoverBg || m_hoverLines.isEmpty())
        return false;
    const QRect ar = m_plot->axisRect()->rect();
    if (!ar.contains(pos.toPoint()) || m_data.size() < 2) {
        m_hoverLine->setVisible(false);
        m_hoverBg->setVisible(false);
        for (QCPItemText *it : m_hoverLines)
            it->setVisible(false);
        return false;
    }
    const int best = indexAtPixel(pos);
    const double f = m_data[best].freqHz;
    const double xBest = xAt(m_data, best);
    m_hoverLine->point1->setCoords(xBest, m_plot->yAxis->range().lower);
    m_hoverLine->point2->setCoords(xBest, m_plot->yAxis->range().upper);
    m_hoverLine->setVisible(true);

    QStringList lines;
    QVector<QColor> cols;
    const bool tdrHover = m_tdr.enabled && !m_tdrX.isEmpty();
    if (tdrHover) {
        const int ti = tdrPointForDataIndex(m_tdr, best, int(m_data.size()), int(m_tdrX.size()));
        if (ti >= 0 && ti < m_tdrX.size()) {
            lines << (m_tdr.xAxis == 0 ? si(m_tdrX[ti], QStringLiteral("s"))
                                       : si(m_tdrX[ti], QStringLiteral("m")));
            cols << themeColors().textBright;
            if (ti < m_tdrY.size()) {
                const double yv = m_tdrY[ti];
                QString num;
                if (m_tdr.yAxis == 1)
                    num = QStringLiteral("%1 dB").arg(yv, 0, 'f', 2);
                else if (m_tdr.yAxis == 2)
                    num = QStringLiteral("%1 Ω").arg(yv, 0, 'f', 1);
                else
                    num = QStringLiteral("%1").arg(yv, 0, 'g', 4);
                lines << QStringLiteral("TDR %1").arg(num);
                cols << QColor(0x66, 0xd0, 0xff);
            }
        }
    } else {
        lines << (m_zeroSpan ? trArgs(QStringLiteral("Point {0}"), {QString::number(best + 1)})
                             : QStringLiteral("%1 MHz").arg(f / 1e6, 0, 'g', 6));
        cols << themeColors().textBright;
    }
    for (int i = 0; i < m_traces.size(); ++i) {
        if (tdrHover)
            break;
        const TraceSpec &t = m_traces[i];
        if (i >= m_traceValues.size())
            continue;
        const QVector<double> &v = m_traceValues[i];
        if (best >= v.size())
            continue;
        const FormatDef &def = formatDef(t.fmt);
        const double val = v[best];
        QString num;
        if (!std::isfinite(val))
            num = QStringLiteral("—");
        else if (def.unit == QStringLiteral("dB") || def.unit == QStringLiteral("°"))
            num = QStringLiteral("%1%2").arg(val, 0, 'f', 2).arg(def.unit);
        else
            num = QStringLiteral("%1%2").arg(val, 0, 'g', 4).arg(def.unit);
        lines << QStringLiteral("%1 %2: %3")
                     .arg(channelName(t.channel))
                     .arg(def.label)
                     .arg(num);
        cols << onSurface(t.color);
    }

    const int lineH = 15, pad = 6;
    int maxChars = 1;
    for (const QString &l : lines)
        if (l.size() > maxChars)
            maxChars = int(l.size());
    const int boxW = maxChars * 7 + 2 * pad;
    const int boxH = int(lines.size()) * lineH + 2 * pad;

    int bx = int(pos.x()) + 12;
    int by = int(pos.y()) + 12;
    if (bx + boxW > ar.right())
        bx = int(pos.x()) - boxW - 12;
    if (by + boxH > ar.bottom())
        by = int(pos.y()) - boxH - 12;
    if (bx < ar.left())
        bx = ar.left();
    if (by < ar.top())
        by = ar.top();

    m_hoverBg->topLeft->setCoords(bx, by);
    m_hoverBg->bottomRight->setCoords(bx + boxW, by + boxH);
    m_hoverBg->setVisible(true);

    for (int i = 0; i < m_hoverLines.size(); ++i) {
        QCPItemText *it = m_hoverLines[i];
        if (i < lines.size()) {
            it->setText(lines[i]);
            it->setColor(cols[i]);
            it->position->setCoords(bx + pad, by + pad + i * lineH);
            it->setVisible(true);
        } else {
            it->setVisible(false);
        }
    }
    return true;
}

void ChartPane::updateHover(const QPointF &pos)
{
    m_hoverPos = pos;
    m_hoverActive = placeHover(pos);
    repaintHover();
}

// A new sweep arrived while the cursor rests on the chart: the read-out has to follow the new
// values, otherwise it keeps showing the previous sweep until the mouse moves again.
void ChartPane::refreshHover()
{
    if (!m_hoverActive)
        return;
    placeHover(m_hoverPos);   // the queued replot of the data picks the new text up
}

bool ChartPane::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_plot) {
        const QRect ar = m_plot->axisRect()->rect();
        const bool scaleLive = !m_tdr.enabled && !m_traces.isEmpty() && m_scaleTools && m_scaleTools->isVisibleTo(this);
        switch (e->type()) {
        case QEvent::Leave:
            m_hoverActive = false;
            if (m_hoverLine)
                m_hoverLine->setVisible(false);
            if (m_hoverBg)
                m_hoverBg->setVisible(false);
            for (QCPItemText *it : m_hoverLines)
                it->setVisible(false);
            repaintHover();
            break;
        case QEvent::Wheel: {
            // The wheel only does something over the Y-axis labels (scale/div, Shift = move the
            // trace). Everywhere else it is swallowed: QCustomPlot's own zoom would change the
            // axis range for one frame and the next replot would force the configured range back,
            // which is what made the rectangular charts flash while scrolling.
            auto *we = static_cast<QWheelEvent *>(e);
            const QPointF p = we->position();
            const bool inGutter = p.x() < ar.left() && p.y() >= ar.top() && p.y() <= ar.bottom();
            if (scaleLive && inGutter && we->angleDelta().y() != 0) {
                const bool up = we->angleDelta().y() > 0;
                if (we->modifiers() & Qt::ShiftModifier)
                    applyScaleAction(up ? ScaleMoveUp : ScaleMoveDown);
                else
                    applyScaleAction(up ? ScaleZoomIn : ScaleZoomOut);
            }
            return true;   // never let the plot zoom itself: the range belongs to the settings
        }
        case QEvent::MouseButtonDblClick: {
            // Double-clicking either tick strip opens the Display panel (where the scales live).
            const auto *me = static_cast<QMouseEvent *>(e);
            const QPointF p = me->position();
            const bool inTickStrip = (p.x() < ar.left() || p.x() > ar.right()) && p.y() >= ar.top() - 6
                                     && p.y() <= ar.bottom() + 6;
            if (inTickStrip && me->button() == Qt::LeftButton) {
                emit displayPanelRequested();
                return true;
            }
            break;
        }
        case QEvent::MouseButtonPress: {
            // Drag in the Y-axis gutter moves the trace (ref up/down).
            auto *me = static_cast<QMouseEvent *>(e);
            if (scaleLive && me->button() == Qt::LeftButton && me->position().x() < ar.left() && me->position().y() >= ar.top() - 4
                && me->position().y() <= ar.bottom()) {
                double perDiv = 1.0, ref = 0.0;
                if (shownScale(&perDiv, &ref)) {
                    m_scaleDrag = true;
                    m_dragStartY = int(me->position().y());
                    m_dragStartRef = ref;
                    m_dragPerDiv = perDiv;
                    setCursor(Qt::SizeVerCursor);
                    return true;  // consume: do not start a marker drag
                }
            }
            break;
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(e);
            if (m_scaleDrag) {
                if (me->buttons() & Qt::LeftButton) {
                    const double divH = ar.height() / 12.0;
                    const int tr = scaledTraceNumber();
                    if (divH > 0 && tr > 0)
                        emit scaleChanged(tr, false, m_dragPerDiv, m_dragStartRef + (me->position().y() - m_dragStartY) / divH * m_dragPerDiv);
                }
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease:
            if (m_scaleDrag) {
                m_scaleDrag = false;
                unsetCursor();
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(o, e);
}

void ChartPane::setFormat(Format f)
{
    if (m_format == f)
        return;
    m_format = f;
    if (m_plot)
        replot();
}

void ChartPane::setLogX(bool log)
{
    if (m_logX == log)
        return;
    m_logX = log;
    if (m_plot)
        replot();
}

void ChartPane::setShowS21(bool on)
{
    if (m_showS21 == on)
        return;
    m_showS21 = on;
    if (m_plot)
        replot();
}

void ChartPane::setMarkers(const QVector<MarkerMark> &marks, int activeNumber)
{
    // Called after every sweep: nothing to rebuild when neither the markers nor the selection
    // changed, and rebuilding the Smith traces plus a replot three times per frame was pure cost.
    if (m_marks.size() == marks.size() && m_activeNumber == activeNumber) {
        bool same = true;
        for (int i = 0; same && i < marks.size(); ++i)
            same = m_marks[i].number == marks[i].number && m_marks[i].index == marks[i].index
                   && m_marks[i].delta == marks[i].delta && m_marks[i].tdrSeconds == marks[i].tdrSeconds;
        if (same)
            return;
    }
    m_marks = marks;
    m_activeNumber = activeNumber;
    pushSmith();
    if (m_plot)
        replot();
}

void ChartPane::replot()
{
    static const bool measurePaint = qEnvironmentVariableIsSet("ZEENKOVNA_LOG_TIMING");
    QElapsedTimer prepTimer;
    if (measurePaint)
        prepTimer.start();
    // A zero span (CW) sweep puts every sample on one frequency: plot the sweep point number
    // instead, otherwise the whole trace collapses into a vertical line at the right edge.
    m_zeroSpan = m_zeroSpanWanted
                 || (m_data.size() >= 2 && std::abs(m_data.first().freqHz - m_data.last().freqHz) < 1.0);
    syncToolState();
    if (!m_plot || m_data.isEmpty()) {
        m_tdrX.clear();
        m_tdrY.clear();
        if (m_plot) {
            // Do not leave the previous DUT or its green verdict on screen
            // when the requested transform has failed or the source changed.
            for (int i = 0; i < m_plot->graphCount(); ++i)
                m_plot->graph(i)->setVisible(false);
            for (auto *marker : m_markerPixmaps)
                marker->setVisible(false);
            m_refsDirty = true;
            if (m_limitBadge)
                m_limitBadge->hide();
            m_plot->replot(QCustomPlot::rpQueuedReplot);
        }
        return;
    }
    if (!(m_tdr.enabled && m_kind == Kind::Cartesian)) {
        m_tdrX.clear();
        m_tdrY.clear();
    }

    if (m_tdr.enabled && m_kind == Kind::Cartesian) {
        m_plot->xAxis->setScaleType(QCPAxis::stLinear);
        m_plot->xAxis->setLabel(trx(m_tdr.xAxis == 0 ? QStringLiteral("Time (s)") : QStringLiteral("Distance (m)")));
        for (int g = 0; g < m_plot->graphCount(); ++g)
            m_plot->graph(g)->setVisible(false);
        const QVector<TdrPoint> td = computeTdr(m_data, m_tdr);
        QVector<double> xd, vd;
        xd.reserve(td.size());
        vd.reserve(td.size());
        for (const TdrPoint &p : td) {
            xd << (m_tdr.xAxis == 0 ? p.t : p.dist);
            vd << tdrDisplayValue(p, m_tdr);
        }
        // The time-domain transform is drawn on the plain left axis (one trace only).
        m_plot->graph(0)->setValueAxis(m_plot->yAxis);
        m_plot->graph(0)->setPen(QPen(QColor(0x66, 0xd0, 0xff), 1.4));
        m_plot->graph(0)->setData(xd, vd);
        m_plot->graph(0)->setVisible(true);
        m_plot->yAxis2->setVisible(false);
        m_plot->yAxis->setLabel(trx(m_tdr.yAxis == 1 ? QStringLiteral("TDR (dB)")
                                                    : (m_tdr.yAxis == 2 ? QStringLiteral("Impedance (Ω)")
                                                                        : QStringLiteral("TDR"))));
        for (QCPItemText *it : m_legend)
            it->setVisible(false);
        if (m_refLeft)
            m_refLeft->setVisible(false);
        if (m_refRight)
            m_refRight->setVisible(false);
        updateSegmentLines();  // hides the F303 segmented separators in TDR mode
        if (m_tickerSegmented) {
            if (!m_defaultXTicker.isNull())
                m_plot->xAxis->setTicker(m_defaultXTicker);
            m_tickerSegmented = false;
            m_lastTickerSegmentSerial = -1;
            m_lastTickerLo = qQNaN();
        }
        m_tdrX = xd;
        m_tdrY = vd;
        // Rescale only the transformed trace: the hidden frequency-domain graphs still carry
        // old data and would otherwise stretch the distance/time axis back to Hz (0..6300 m).
        m_plot->rescaleAxes(true);
        if (m_tdr.xAxis == 1 && m_tdr.maxDist > 0)
            m_plot->xAxis->setRange(0.0, m_tdr.maxDist);
        // The frequency-domain fixed ticker carries an origin/step in MHz or points and produces no
        // labels at all after the axis switches to metres or seconds. Install metric tickers for
        // the transformed range (the normal replot rebuilds its own ticker when TDR is switched off).
        {
            const QCPRange xr = m_plot->xAxis->range();
            auto *tx = new QCPAxisTickerFixed;
            tx->setTickStep(qMax(1e-12, xr.size() / 10.0));
            tx->setTickOrigin(xr.lower);
            tx->setScaleStrategy(QCPAxisTickerFixed::ssNone);
            m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(tx));
            m_plot->xAxis->setNumberFormat(QStringLiteral("g"));
            m_plot->xAxis->setNumberPrecision(4);
            const QCPRange yr = m_plot->yAxis->range();
            auto *ty = new QCPAxisTickerFixed;
            ty->setTickStep(qMax(1e-12, yr.size() / 12.0));
            ty->setTickOrigin(yr.lower);
            ty->setScaleStrategy(QCPAxisTickerFixed::ssNone);
            m_plot->yAxis->setTicker(QSharedPointer<QCPAxisTicker>(ty));
            m_plot->yAxis->setNumberFormat(QStringLiteral("g"));
            m_plot->yAxis->setNumberPrecision(4);
        }
        // Markers are frequency-indexed, but in the time domain they belong on the transformed
        // curve. The positive time half of a low-pass impulse/step maps to the same frequency
        // indices; band-pass already has one time sample per frequency point.
        for (int k = 0; k < 8; ++k)
            for (int i = 0; i < 8; ++i)
                m_markerPixmaps[k * 8 + i]->setVisible(false);
        const QColor tdrColor(0x66, 0xd0, 0xff);
        for (int k = 0; k < m_marks.size() && k < 8; ++k) {
            const int idx = m_marks[k].index;
            if (idx < 0 || idx >= m_data.size())
                continue;
            const int ti = m_marks[k].tdrSeconds < 0 ? tdrPointForDataIndex(m_tdr, idx, int(m_data.size()), int(xd.size()))
                : tdrIndexAtDelay(m_tdr, m_marks[k].tdrSeconds, (m_data.last().freqHz - m_data.first().freqHz) / (m_data.size() - 1), int(xd.size()));
            if (ti < 0 || ti >= xd.size())
                continue;
            QCPItemPixmap *pix = m_markerPixmaps[k * 8];
            pix->setPixmap(markerTrianglePixmap(m_marks[k].number, tdrColor, themeColors().chartBg,
                                                m_marks[k].number == m_activeNumber, m_marks[k].delta));
            const double px = m_plot->xAxis->coordToPixel(xd[ti]);
            const double py = m_plot->yAxis->coordToPixel(vd[ti]);
            const QPointF topLeft = markerTriangleTopLeft(px, py);
            pix->topLeft->setCoords(topLeft);
            pix->bottomRight->setCoords(topLeft.x() + kMarkerPixmapWidth,
                                        topLeft.y() + kMarkerPixmapHeight);
            pix->setVisible(true);
        }
        m_shownPerDiv = m_plot->yAxis->range().size() / 12.0;
        m_shownBottom = m_plot->yAxis->range().lower;
        updateLimitOverlay();  // hides the limit lines in TDR mode
        m_plot->replot(QCustomPlot::rpQueuedReplot);
        return;
    }
    m_plot->xAxis->setLabel(m_zeroSpan ? trx(QStringLiteral("Sweep point"))
                                       : trx(QStringLiteral("Frequency (MHz)")));

    const Format fmt = m_format;
    // Unscanned gaps between custom segments are inserted as NaN breaks so the trace does not
    // connect the last sample of one band to the first sample of the next one.
    const QVector<char> dataBreaks = segmentBreakFlags(m_data);
    int breakCount = 0;
    for (char b : dataBreaks)
        breakCount += b ? 1 : 0;
    QVector<double> x;
    x.reserve(m_data.size() + breakCount);
    for (int i = 0; i < m_data.size(); ++i) {
        if (dataBreaks[i])
            x << xAt(m_data, i);
        x << xAt(m_data, i);
    }
    const auto expandY = [](const QVector<double> &v, const QVector<char> &breaks) {
        bool any = false;
        for (char b : breaks)
            if (b) { any = true; break; }
        if (!any)
            return v;
        QVector<double> out;
        out.reserve(v.size() + breaks.size());
        for (int i = 0; i < v.size(); ++i) {
            if (i < breaks.size() && breaks[i])
                out << qQNaN();
            out << v.at(i);
        }
        return out;
    };
    // Memory and reference curves can carry frequencies that are not part of the current custom
    // segment plan. Drop those points instead of clamping them onto a segment edge; keep a NaN
    // break at the first covered sample after each unseen gap.
    const auto buildFilteredSeries = [this](const QVector<SweepPoint> &src,
                                            const QVector<double> &values,
                                            const QVector<char> &breaks,
                                            QVector<double> *xs, QVector<double> *ys) {
        xs->clear();
        ys->clear();
        xs->reserve(src.size());
        ys->reserve(src.size());
        for (int k = 0; k < src.size(); ++k) {
            if (frequencyInGap(src.at(k).freqHz))
                continue;
            if (k < breaks.size() && breaks.at(k) && !xs->isEmpty()) {
                xs->append(displayXForFreq(src.at(k).freqHz));
                ys->append(qQNaN());
            }
            xs->append(displayXForFreq(src.at(k).freqHz));
            ys->append(values.value(k, qQNaN()));
        }
    };

    updateSegmentLines();
    m_plot->xAxis->setScaleType((m_logX && !m_xCompress) ? QCPAxis::stLogarithmic : QCPAxis::stLinear);
    for (int g = 0; g < m_plot->graphCount(); ++g)
        m_plot->graph(g)->setVisible(false);

    Format yFmt = fmt;
    // Scale actually drawn for each trace (WebVNA: every trace carries its own perDiv/ref).
    QVector<double> tracePerDiv(m_traces.size(), 1.0), traceBottom(m_traces.size(), 0.0);
    if (!m_traces.isEmpty()) {
        m_traceValues.clear();
        m_traceValues.resize(m_traces.size());
        for (int g = 8; g < m_plot->graphCount(); ++g)
            m_plot->graph(g)->setVisible(false);
        for (int i = 0; i < m_traces.size() && i < 8; ++i) {
            const TraceSpec &t = m_traces[i];
            // Circular formats are drawn on the Smith layer, not as a rectangular curve
            // (WebVNA display.ts rectSeries() skips them the same way).
            if (formatDef(t.fmt).circular)
                continue;
            const bool hasMem = (t.memory >= 0 && t.memory < m_memories.size() && !m_memories[t.memory].isEmpty());
            const QVector<SweepPoint> *memory = hasMem ? &m_memories[t.memory] : nullptr;
            QVector<double> v = processedTraceValues(m_data, t.channel, t.fmt, t.smoothing, t.math, memory,
                                                     &t.mathPipeline);
            QVector<double> mv;
            if (hasMem)
                mv = traceValues(smoothSweep(m_memories[t.memory], t.smoothing), t.channel, t.fmt);
            for (double &vv : v) vv = finiteOrNaN(vv);
            m_traceValues[i] = v;
            // QCustomPlot only decimates to the pixel grid when adaptive sampling is on, and its
            // default is off: a 4501-point trace then built and stroked every single vertex.
            m_plot->graph(i)->setAdaptiveSampling(true);
            m_plot->graph(i)->setPen(QPen(t.color, 1.4));
            m_plot->graph(i)->setName(QStringLiteral("TR%1 %2").arg(t.trNumber ? t.trNumber : i + 1).arg(channelName(t.channel)));
            m_plot->graph(i)->setValueAxis(traceAxis(i));
            m_plot->graph(i)->setData(x, expandY(v, dataBreaks));
            m_plot->graph(i)->setVisible(true);
            if (i == 0) yFmt = t.fmt;
            // WebVNA display.ts: auto scale is per trace; manual uses perDiv/ref/refPos.
            if (t.autoScale) {
                const AutoScale a = autoScaleValues(v, 12, t.fmt == Format::Swr ? 1.0 : 0.0, t.fmt == Format::Swr ? 30.0 : 0.0);
                tracePerDiv[i] = a.perDiv;
                traceBottom[i] = a.ref;
            } else {
                tracePerDiv[i] = t.perDiv;
                traceBottom[i] = t.ref - t.refPos * t.perDiv;
            }
            traceAxis(i)->setRange(traceBottom[i], traceBottom[i] + 12.0 * tracePerDiv[i]);
            if (hasMem && t.math != 1 && 8 + i < m_plot->graphCount()) {
                const QVector<SweepPoint> &mem = m_memories[t.memory];
                const QVector<char> memBreaks = segmentBreakFlags(mem);
                for (double &vv : mv) vv = finiteOrNaN(vv);
                QVector<double> xm, ym;
                buildFilteredSeries(mem, mv, memBreaks, &xm, &ym);
                if (!xm.isEmpty()) {
                    QCPGraph *g = m_plot->graph(8 + i);
                    g->setAdaptiveSampling(true);
                    g->setPen(QPen(t.color.lighter(115), 1.0, Qt::DashLine));
                    g->setValueAxis(traceAxis(i));
                    g->setData(xm, ym);
                    g->setVisible(true);
                }
            }
        }
        // Reference curves are imported data: rebuilding their graphs on every sweep frame was pure
        // waste, so they are only rebuilt when the set actually changed. The graphs are hidden
        // above on every replot, so an unchanged set only needs its visibility restored.
        if (m_refsDirty)
        for (int r = 0; r < m_refs.size() && r < 4; ++r) {
            const int mask = (r < m_refMasks.size()) ? m_refMasks[r] : 3;
            if (mask == 0)
                continue;
            const QVector<SweepPoint> &ref = m_refs[r];
            if (ref.size() < 2)
                continue;
            const QVector<char> refBreaks = segmentBreakFlags(ref);
            const QColor c = (r < m_refColors.size()) ? m_refColors[r] : QColor(0x80, 0x80, 0x80);
            if (mask & 1) {
                const QVector<double> v11 = traceValues(ref, true, yFmt);
                if (16 + 2 * r < m_plot->graphCount()) {
                    QVector<double> vv;
                    vv.reserve(v11.size());
                    for (double v : v11) vv << finiteOrNaN(v);
                    QVector<double> xr, yr;
                    buildFilteredSeries(ref, vv, refBreaks, &xr, &yr);
                    QCPGraph *g = m_plot->graph(16 + 2 * r);
                    g->setAdaptiveSampling(true);
                    g->setPen(QPen(c, 1.0, Qt::DotLine));
                    g->setValueAxis(traceAxis(0));
                    g->setData(xr, yr);
                    g->setVisible(!xr.isEmpty());
                }
            }
            if (mask & 2) {
                const QVector<double> v21 = traceValues(ref, false, yFmt);
                if (17 + 2 * r < m_plot->graphCount()) {
                    QVector<double> vv;
                    vv.reserve(v21.size());
                    for (double v : v21) vv << finiteOrNaN(v);
                    QVector<double> xr, yr;
                    buildFilteredSeries(ref, vv, refBreaks, &xr, &yr);
                    QCPGraph *g = m_plot->graph(17 + 2 * r);
                    g->setAdaptiveSampling(true);
                    g->setPen(QPen(c, 1.0, Qt::DashDotLine));
                    g->setValueAxis(traceAxis(0));
                    g->setData(xr, yr);
                    g->setVisible(!xr.isEmpty());
                }
            }
        }
        if (m_refsDirty) {
            m_refsDirty = false;
        } else {
            for (int r = 0; r < m_refs.size() && r < 4; ++r) {
                const int mask = (r < m_refMasks.size()) ? m_refMasks[r] : 3;
                if (mask & 1 && 16 + 2 * r < m_plot->graphCount())
                    m_plot->graph(16 + 2 * r)->setVisible(true);
                if (mask & 2 && 17 + 2 * r < m_plot->graphCount())
                    m_plot->graph(17 + 2 * r)->setVisible(true);
            }
        }
    } else {
        m_traceValues.clear();
    }
    // The x range is the sweep itself (WebVNA keeps start/stop); each graph has its own value
    // axis, so no rescaleAxes() here: it would overwrite the per-trace scales set above.
    if (m_zeroSpan && x.size() >= 2) {
        // The stimulus span is meaningless here: spread the samples over the full width instead.
        // The ticker is set by the grid block below (integer point labels).
        m_plot->xAxis->setRange(1.0, double(x.size()));
        m_lastTickerLo = qQNaN();   // force updateXTicker() to re-apply when leaving zero span
    } else if (x.size() >= 2) {
        const double lo = m_xSpanValid ? m_xSpanLo : x.first();
        const double hi = m_xSpanValid ? m_xSpanHi : x.last();
        if (hi > lo) {
            m_plot->xAxis->setRange(lo, hi);
            updateXTicker(lo, hi);
        }
    }

    // Left axis labels follow the active trace (or the first trace of this pane); the right
    // axis (yAxis2) labels the second trace, like WebVNA's two-sided rectangular chart. Only
    // rectangular traces have a /div scale, so circular ones are skipped here.
    int activeIdx = traceIndexFor(scaledTraceNumber());
    if (activeIdx >= 0 && formatDef(m_traces[activeIdx].fmt).circular)
        activeIdx = -1;
    int leftIdx = activeIdx;
    if (leftIdx < 0) {
        for (int i = 0; i < m_traces.size(); ++i) {
            if (formatDef(m_traces[i].fmt).circular)
                continue;
            leftIdx = i;
            break;
        }
    }
    int rightIdx = -1;
    for (int i = 0; i < m_traces.size(); ++i) {
        if (i == leftIdx || formatDef(m_traces[i].fmt).circular || !m_plot->graph(i)->visible())
            continue;
        rightIdx = i;
        break;
    }
    if (leftIdx >= 0) {
        const TraceSpec &t = m_traces[leftIdx];
        m_plot->yAxis->setLabel(QString());  // no unit text: the trace legend already says what it is
        m_plot->yAxis->setRange(traceAxis(leftIdx)->range());
        m_shownPerDiv = tracePerDiv[leftIdx];
        m_shownBottom = traceBottom[leftIdx];
        // The left axis labels the active trace, so its values are drawn in that trace's colour
        // (the right axis has always done this for the second trace).
        m_plot->yAxis->setTickLabelColor(t.color);
        m_plot->yAxis->setTickLabelFont(m_plot->yAxis2->tickLabelFont());
    } else {
        m_plot->yAxis->setLabel(QString());
        m_shownPerDiv = m_plot->yAxis->range().size() / 12.0;
        m_shownBottom = m_plot->yAxis->range().lower;
    }
    if (rightIdx >= 0) {
        const TraceSpec &rt = m_traces[rightIdx];
        m_plot->yAxis2->setRange(traceAxis(rightIdx)->range());
        m_plot->yAxis2->setVisible(true);
        m_plot->yAxis2->setTickLabels(true);
        m_plot->yAxis2->setLabel(QString());  // no unit text on the right axis either
        m_plot->yAxis2->setTicks(true);
        m_plot->yAxis2->setSubTicks(true);
        m_plot->yAxis2->setBasePen(QPen(themeColors().axis));
        m_plot->yAxis2->setTickPen(QPen(themeColors().axisTick));
        m_plot->yAxis2->setTickLabelColor(rt.color);
        m_plot->yAxis2->setLabelColor(rt.color);
        m_plot->yAxis2->setLabel(QString());  // no unit text: the legend already names the trace
    } else {
        m_plot->yAxis2->setVisible(false);
    }
    {
        // WebVNA style grid: 10 horizontal and 12 vertical divisions. Narrow panes would overlap
        // their tick labels, so they only get the start and end frequency instead.
        const bool narrow = m_plot->axisRect() && m_plot->axisRect()->width() < 460;
        if (m_zeroSpan) {
            // Sweep point axis: 10 divisions, integer labels (no "1.5 points").
            auto *tx = new QCPAxisTickerFixed;
            tx->setTickStep(std::max(1.0, std::round(m_plot->xAxis->range().size() / 10.0)));
            tx->setScaleStrategy(QCPAxisTickerFixed::ssNone);
            m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(tx));
            m_plot->xAxis->setNumberFormat("f");
            m_plot->xAxis->setNumberPrecision(0);
        } else if (m_xCompress) {
            // Keep the boundary-labelled ticker installed by updateXTicker().
        } else if (narrow) {
            // Same 10 grid divisions as the wide pane, but only the end ticks carry a label.
            const QCPRange r = m_plot->xAxis->range();
            auto *tt = new QCPAxisTickerText;
            for (int i = 0; i <= 10; ++i) {
                const double v = r.lower + (r.upper - r.lower) * i / 10.0;
                tt->addTick(v, (i == 0 || i == 10) ? QString::number(v, 'g', 6) : QString());
            }
            m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(tt));
        } else {
            auto *tx = new QCPAxisTickerFixed;
            tx->setTickStep(qMax(1e-9, m_plot->xAxis->range().size() / 10.0));
            // Start the 10 divisions at the real span start instead of at 0. With an origin of 0
            // QCP places the ticks on multiples of the step (e.g. 110, 120 ... 200 for a
            // 100.5-200.5 MHz span), so the first/last labels are not the configured start/stop
            // frequencies once the chart is wide enough to label more than just the endpoints.
            tx->setTickOrigin(m_plot->xAxis->range().lower);
            tx->setScaleStrategy(QCPAxisTickerFixed::ssNone);
            m_plot->xAxis->setTicker(QSharedPointer<QCPAxisTicker>(tx));
        }
        auto *ty = new QCPAxisTickerFixed;
        ty->setTickStep(qMax(1e-9, m_plot->yAxis->range().size() / 12.0));
        ty->setScaleStrategy(QCPAxisTickerFixed::ssNone);
        m_plot->yAxis->setTicker(QSharedPointer<QCPAxisTicker>(ty));
        if (rightIdx >= 0) {
            auto *ty2 = new QCPAxisTickerFixed;
            ty2->setTickStep(qMax(1e-9, m_plot->yAxis2->range().size() / 12.0));
            ty2->setScaleStrategy(QCPAxisTickerFixed::ssNone);
            m_plot->yAxis2->setTicker(QSharedPointer<QCPAxisTicker>(ty2));
        }
    }
    for (int i = 0; i < m_legend.size(); ++i) {
        QCPItemText *it = m_legend[i];
        if (i < m_traces.size() && !formatDef(m_traces[i].fmt).circular) {
            const TraceSpec &t = m_traces[i];
            const FormatDef &def = formatDef(t.fmt);
            const QString unit = def.unit;
            // Every trace has its own axis, so the legend can show its real scale. The ref value
            // is the one at refPos, matching what the scale tools step from (shownScale()).
            const double perDiv = tracePerDiv[i];
            const double ref = t.autoScale ? (traceBottom[i] + t.refPos * perDiv) : t.ref;
            // "TR1 S11 LOGMAG 10dB/参考0dB <value at the active marker>": the format says what the
            // numbers mean and the marker value is what the user is usually looking for.
            QString text = QStringLiteral("TR%1 %2 %3 %4%5/%6%7%5")
                               .arg(t.trNumber ? t.trNumber : i + 1)
                               .arg(channelName(t.channel))
                               .arg(def.label)
                               .arg(perDiv, 0, 'g', 4)
                               .arg(unit)
                               .arg(trx(QStringLiteral("ref")))
                               .arg(ref, 0, 'g', 4);
            if (const MarkerMark *active = activeMarker()) {
                if (active->index >= 0 && active->index < m_traceValues[i].size()
                    && m_traceValues[i][active->index] == m_traceValues[i][active->index]) {
                    text += QStringLiteral("  M%1 %2")
                                .arg(active->number)
                                .arg(markerValueText(t.fmt, m_traceValues[i][active->index]));
                }
            }
            it->setText(text);
            it->setColor(onSurface(t.color));
            // The selected trace is emphasised, so it is obvious which curve the scale tools,
            // the marker and the left axis belong to.
            QFont legendFont = it->font();
            legendFont.setBold(t.trNumber == m_activeTraceNumber);
            it->setFont(legendFont);
            it->setVisible(true);
        } else {
            it->setVisible(false);
        }
    }

    // Reference arrows in the two tick strips (left axis = left trace, right axis = right trace).
    {
        const QRect ar = m_plot->axisRect()->rect();
        const auto placeRef = [&](QCPItemText *item, int idx, QCPAxis *axis, bool leftSide) {
            if (!item)
                return;
            if (idx < 0 || idx >= m_traces.size() || !axis || !axis->visible()
                || formatDef(m_traces[idx].fmt).circular) {
                item->setVisible(false);
                return;
            }
            const TraceSpec &t = m_traces[idx];
            const double perDiv = tracePerDiv[idx];
            const double ref = t.autoScale ? (traceBottom[idx] + t.refPos * perDiv) : t.ref;
            const double y = axis->coordToPixel(ref);
            if (!std::isfinite(y) || y < ar.top() - 2 || y > ar.bottom() + 2) {
                item->setVisible(false);
                return;
            }
            // Sit in the empty part of the tick strip: right next to the axis line the arrow would
            // cover the tick labels, so it goes to the outer edge of the strip instead.
            const double x = leftSide ? 10.0 : m_plot->width() - 10.0;
            item->position->setCoords(x, y);
            item->setColor(onSurface(t.color));
            QFont f = item->font();
            f.setPointSizeF(qMax(6.0, f.pointSizeF() * 0.9));
            f.setBold(true);
            item->setFont(f);
            item->setVisible(true);
        };
        placeRef(m_refLeft, leftIdx, m_plot->yAxis, true);
        placeRef(m_refRight, rightIdx, m_plot->yAxis2, false);
    }

    // One marker triangle per visible trace: same colour as the curve it sits on, and placed on
    // that trace's own value axis (WebVNA RectChart.tsx draws one per series).
    for (int k = 0; k < 8; ++k) {
        const bool hasMark = (k < m_marks.size() && m_marks[k].index >= 0 && m_marks[k].index < m_data.size());
        for (int i = 0; i < m_traces.size() && i < 8; ++i) {
            QCPItemPixmap *pix = m_markerPixmaps[k * 8 + i];
            if (!hasMark || !m_plot->graph(i)->visible() || i >= m_traceValues.size()) {
                pix->setVisible(false);
                continue;
            }
            const int idx = m_marks[k].index;
            const double y = m_traceValues[i].value(idx, qQNaN());
            if (!std::isfinite(y)) {
                pix->setVisible(false);
                continue;
            }
            const bool active = (m_marks[k].number == m_activeNumber);
            // Trace-coloured triangle; only the active marker is filled with it (WebVNA).
            pix->setPixmap(markerTrianglePixmap(m_marks[k].number, m_traces[i].color,
                                                themeColors().chartBg, active, m_marks[k].delta));

            // Fixed-size pixmap whose apex - not its centre - sits on the data point, so the
            // triangle hangs above the curve and only its tip touches it (absolute pixel coords).
            QCPAxis *ax = traceAxis(i);
            if (!ax) {
                pix->setVisible(false);
                continue;
            }
            const double px = m_plot->xAxis->coordToPixel(xAt(m_data, idx));
            const double py = ax->coordToPixel(y);
            const QPointF topLeft = markerTriangleTopLeft(px, py);
            pix->topLeft->setCoords(topLeft);
            pix->bottomRight->setCoords(topLeft.x() + kMarkerPixmapWidth,
                                        topLeft.y() + kMarkerPixmapHeight);
            pix->setVisible(true);
        }
    }
    updateLimitOverlay();
    // ZEENKOVNA_LOG_TIMING=1 paints synchronously so the cost of one complete replot can be measured
    // (the queued replot hides it inside the event loop). It replaces the queued call instead of
    // adding a second one, so the measurement does not inflate the work it reports.
    if (measurePaint) {
        const qint64 prepMs = prepTimer.elapsed();
        QElapsedTimer t;
        t.start();
        m_plot->replot();
        std::fprintf(stderr, "TIMING paint: %d pts, %d traces, prep %lld ms, draw %lld ms\n",
                     int(m_data.size()), int(m_traces.size()), static_cast<long long>(prepMs),
                     static_cast<long long>(t.elapsed()));
        return;
    }
    // Queued instead of synchronous: a continuous sweep asks for a replot many times per second and
    // coalescing them into one paint per event-loop pass is what keeps the UI responsive.
    m_plot->replot(QCustomPlot::rpQueuedReplot);
}
