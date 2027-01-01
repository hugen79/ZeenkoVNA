#include "mainwindow.h"
#include "buildinfo.h"
#include "core/deviceservice.h"
#include "core/librevna/device.h"
#include "collapsiblesection.h"
#include "core/analysis.h"
#include "core/calslot.h"
#include "core/export.h"
#include "core/ecalcapture.h"
#include "core/librecal.h"
#include "core/panelcaps.h"
#include "core/settings.h"
#include "core/simulator.h"
#include "core/log.h"
#include "core/peaks.h"
#include "core/units.h"
#include "core/vna.h"
#include "ecaldialog.h"
#include "firmwaredialog.h"
#include "serialflashdialog.h"
#include "dfu/dfuusb.h"
#include "i18n.h"
#include "panelhost.h"

#include <QAction>
#include <QActionGroup>
#include <QAbstractItemView>
#include <QApplication>
#include <QHeaderView>
#include <QHash>
#include <QPalette>
#include <QTableWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTabWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QColorDialog>
#include <QDateTime>
#include <QCloseEvent>
#include <QDir>
#include <QAbstractSpinBox>
#include <QDialog>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QScrollArea>
#include <QFile>
#include <QFont>
#include <QFileInfo>
#include <QImage>
#include <QIcon>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QSignalBlocker>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QInputDialog>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QGuiApplication>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QDateTime>
#include <QShowEvent>
#include <QSizeGrip>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSerialPortInfo>
#include <QShortcut>
#include <QSignalBlocker>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QStringList>
#include <QTimer>
#include <QTextStream>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#ifndef APP_VERSION
#define APP_VERSION "1.4.0"
#endif

namespace {

// ZEENKOVNA_LOG_TIMING=1 turns on the timing diagnostics (event-loop stalls, repaint cost, sweep
// pacing). Read once: the checks sit in per-frame code paths.
bool timingEnabled()
{
    static const bool on = qEnvironmentVariableIsSet("ZEENKOVNA_LOG_TIMING");
    return on;
}

void applyFormatScaleDefaults(TraceSpec &t)
{
    const FormatScaleDefaults s = scaleDefaultsForFormat(t.fmt);
    t.autoScale = s.autoOn;
    t.perDiv = s.perDiv;
    t.ref = s.ref;
    t.refPos = s.refPos;
}

QString channelLabel(int channel)
{
    static const char *names[] = {"S11", "S21", "S12", "S22"};
    return QString::fromLatin1(names[qBound(0, channel, 3)]);
}

// Analyses read legacy s11/s21 fields. Reverse direction is the same measurement seen from
// port 2: reflection analyses then use S22 and transmission analyses use S12.
QVector<SweepPoint> reverseMeasurement(const QVector<SweepPoint> &data)
{
    QVector<SweepPoint> out = data;
    for (SweepPoint &p : out) {
        std::swap(p.s11, p.s22);
        std::swap(p.s21, p.s12);
    }
    return out;
}

double sweepDifference(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b)
{
    if (a.size() != b.size() || a.isEmpty())
        return std::numeric_limits<double>::infinity();
    QVector<double> diffs;
    diffs.reserve(a.size());
    for (int i = 0; i < a.size(); ++i) {
        const double d11 = std::abs(a[i].s11 - b[i].s11);
        const double d21 = std::abs(a[i].s21 - b[i].s21);
        diffs << std::max({d11, d21, std::abs(a[i].s12 - b[i].s12), std::abs(a[i].s22 - b[i].s22)});
    }
    std::sort(diffs.begin(), diffs.end());
    return diffs[diffs.size() / 2];
}

bool sweepsDiffer(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b, double threshold)
{
    return sweepDifference(a, b) > threshold;
}

// Time-domain values prepared once for marker tracking, search and the marker table.
struct TdrMarkerFrame {
    TdrOptions options;
    double df = 0.0;
    QVector<TdrPoint> points;
    QVector<double> values;   // positive time half in display units (dB/impedance applied)
    int offset = 0;           // index of t = 0 in points (positive half start for low-pass)
    int dataCount = 0;
    bool valid = false;

    int pointForData(int dataIndex, double seconds = -1) const
    {
        if (seconds >= 0)
            return tdrIndexAtDelay(options, seconds, df, int(points.size()));
        return tdrPointForDataIndex(options, dataIndex, dataCount, int(points.size()));
    }
    int valueIndexForData(int dataIndex) const
    {
        return std::clamp(pointForData(dataIndex) - offset, 0, std::max(0, int(values.size()) - 1));
    }
    int dataIndexForValue(int valueIndex) const
    {
        return tdrDataIndexForPoint(options, offset + valueIndex, dataCount, int(points.size()));
    }
};

bool classicSearchMode(SearchMode mode)
{
    switch (mode) {
    case SearchMode::BandwidthLower:
    case SearchMode::BandwidthUpper:
    case SearchMode::Resonance:
    case SearchMode::PeakNext:
    case SearchMode::TargetLeft:
    case SearchMode::TargetRight:
        return false;
    default:
        return true;
    }
}

TdrMarkerFrame makeTdrMarkerFrame(const QVector<SweepPoint> &data, const TdrOptions &opts)
{
    TdrMarkerFrame frame;
    frame.options = opts;
    auto result = computeTdrResult(data, opts);
    frame.df = result.df;
    frame.points = std::move(result.points);
    if (frame.points.isEmpty())
        return frame;
    // A low-pass impulse/step has 2N samples from -T to +T; the positive half maps point-for-point
    // onto the sweep. Band-pass already has one time sample per frequency point.
    frame.offset = tdrZeroIndex(opts, int(frame.points.size()));
    frame.dataCount = int(data.size());
    frame.values.reserve(frame.points.size() - frame.offset);
    for (int i = frame.offset; i < frame.points.size(); ++i)
        frame.values << tdrDisplayValue(frame.points.at(i), opts);
    frame.valid = !frame.values.isEmpty() && frame.dataCount > 0;
    return frame;
}

// Chart arrangements, in the WebVNA DisplayPanel LayoutIcon() order and geometry (22×16 box):
// 0 left/right, 1 top/bottom, 2 two-on-top, 3 one-on-top, 4 two-on-left, 5 one-on-left.
struct LayoutShape {
    int count;
    double rects[4][4];
};
const LayoutShape kLayoutShapes[8] = {
    {1, {{0.5, 0.5, 21, 15}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
    {2, {{0.5, 0.5, 9, 15}, {12.5, 0.5, 9, 15}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
    {2, {{0.5, 0.5, 21, 6.5}, {0.5, 9, 21, 6.5}, {0, 0, 0, 0}, {0, 0, 0, 0}}},
    {3, {{0.5, 0.5, 9, 6.5}, {12.5, 0.5, 9, 6.5}, {0.5, 9, 21, 6.5}, {0, 0, 0, 0}}},
    {3, {{0.5, 0.5, 21, 6.5}, {0.5, 9, 9, 6.5}, {12.5, 9, 9, 6.5}, {0, 0, 0, 0}}},
    {3, {{0.5, 0.5, 9, 6.5}, {0.5, 9, 9, 6.5}, {12.5, 0.5, 9, 15}, {0, 0, 0, 0}}},
    {3, {{0.5, 0.5, 9, 15}, {12.5, 0.5, 9, 6.5}, {12.5, 9, 9, 6.5}, {0, 0, 0, 0}}},
    {4, {{0.5, 0.5, 9, 6.5}, {12.5, 0.5, 9, 6.5}, {0.5, 9, 9, 6.5}, {12.5, 9, 9, 6.5}}},
};

// Tiny box diagram for a chart arrangement (the icon of the Display tab layout picker).
QIcon layoutIcon(int shape)
{
    QPixmap pm(26, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setPen(QPen(QColor(0xc8, 0xc8, 0xce), 1.0));
    p.setBrush(QColor(0x2c, 0x2c, 0x33));
    const double sx = 26.0 / 22.0, sy = 20.0 / 16.0;
    const LayoutShape &s = kLayoutShapes[shape < 0 || shape > 5 ? 0 : shape];
    for (int i = 0; i < s.count; ++i)
        p.drawRect(QRectF(s.rects[i][0] * sx, s.rects[i][1] * sy, s.rects[i][2] * sx, s.rects[i][3] * sy));
    p.end();
    return QIcon(pm);
}

// Marker table header that paints a section label in the colour of the trace it belongs to.
// QHeaderView draws its section text from the style/palette and ignores Qt::ForegroundRole (the
// app-wide stylesheet forces one colour), so the labelled sections are painted by hand: the
// background comes from the style, the text in the trace colour.
class TraceHeader : public QHeaderView {
public:
    explicit TraceHeader(QWidget *parent = nullptr) : QHeaderView(Qt::Horizontal, parent) {}

    void setSectionColors(const QHash<int, QColor> &colors)
    {
        m_colors = colors;
        viewport()->update();
    }

protected:
    void paintSection(QPainter *painter, const QRect &rect, int logicalIndex) const override
    {
        const auto it = m_colors.constFind(logicalIndex);
        if (it == m_colors.constEnd() || !it.value().isValid() || rect.isEmpty()) {
            QHeaderView::paintSection(painter, rect, logicalIndex);
            return;
        }
        QStyleOptionHeader opt;
        initStyleOption(&opt);
        opt.rect = rect;
        opt.section = logicalIndex;
        opt.state |= QStyle::State_Enabled;
        opt.text.clear();   // the label is drawn below, in the trace colour
        style()->drawControl(QStyle::CE_HeaderSection, &opt, painter, this);

        const QRect label = style()->subElementRect(QStyle::SE_HeaderLabel, &opt, this);
        const QString text = model() ? model()->headerData(logicalIndex, orientation(), Qt::DisplayRole).toString()
                                     : QString();
        painter->save();
        painter->setPen(it.value());
        painter->setFont(font());
        painter->drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
                          QFontMetrics(font()).elidedText(text, Qt::ElideRight, label.width()));
        painter->restore();
    }

private:
    QHash<int, QColor> m_colors;
};

// Narrowest the right-hand tab column may get; the section buttons ("Calibrate") still fit.
constexpr int kSidePanelMinWidth = 110;
// Tab row heights: 54 px is the normal look, 38 px is the floor the column may shrink to before the
// window itself refuses to get shorter (the layout's minimum size follows from this).
constexpr int kTabButtonHeight = 54;
constexpr int kTabButtonMinHeight = 38;

// A one pixel light edge line drawn inside the window. The window is frameless (the native frame
// is invisible), so without this it has no visible border at all, unlike every other desktop
// window; it is drawn as a transparent-for-mouse overlay so the native resize hit-test still works.
// Keeps the outline overlay of a panel dialog in step with its size.
class PanelResizeWatch : public QObject {
public:
    explicit PanelResizeWatch(QObject *parent) : QObject(parent) {}
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Resize || e->type() == QEvent::Show) {
            if (auto *w = qobject_cast<QWidget *>(o)) {
                if (auto *frame = w->findChild<QWidget *>(QStringLiteral("windowFrame"))) {
                    frame->setGeometry(w->rect());
                    frame->raise();
                }
            }
        }
        return QObject::eventFilter(o, e);
    }
};

class WindowFrameOverlay : public QWidget {
public:
    explicit WindowFrameOverlay(QWidget *parent, int width = 1) : QWidget(parent), m_width(width)
    {
        setObjectName(QStringLiteral("windowFrame"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        // The application style sheet paints a background on every QWidget; this overlay must stay
        // transparent except for its edge line, or it would hide the whole window.
        setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        // Corners stay square: a rounded window would need a translucent top level window.
        p.setPen(QPen(themeColors().windowBorder, 1));
        const int w = width(), h = height();
        if (w < 2 || h < 2)
            return;
        // Four explicit lines so every edge lands on the outermost pixel.
        const int w1 = w - 1, h1 = h - 1;
        for (int i = 0; i < m_width; ++i) {
            p.drawLine(i, i, w1 - i, i);
            p.drawLine(i, h1 - i, w1 - i, h1 - i);
            p.drawLine(i, i, i, h1 - i);
            p.drawLine(w1 - i, i, w1 - i, h1 - i);
        }
    }

private:
    int m_width = 1;
};

// Set a text that the application changes at runtime *and* that is a dictionary key
// (Connect/Disconnect, Run/Stop, the sweep counter …). Remembering the English source together with
// what we applied keeps retranslateWidgets() from mistaking our own translation for a new source.
void setKeyText(QObject *o, const QString &en)
{
    if (!o)
        return;
    const QString shown = trx(en);
    o->setProperty("enText", en);
    o->setProperty("appliedText", shown);
    if (auto *b = qobject_cast<QAbstractButton *>(o))
        b->setText(shown);
    else if (auto *l = qobject_cast<QLabel *>(o))
        l->setText(shown);
}

// Same as setKeyText() for tooltips that are dictionary keys.
void setKeyTip(QWidget *w, const QString &en)
{
    if (!w)
        return;
    const QString shown = trx(en);
    w->setProperty("enTip", en);
    w->setProperty("appliedTip", shown);
    w->setToolTip(shown);
}

struct PaneSpec {
    ChartPane::Kind kind;
    QString title;
    Format fmt;
    bool showS21 = false;
};

const QVector<QVector<PaneSpec>> &layoutPresets()
{
    static const QVector<QVector<PaneSpec>> presets = {
        // 0: Smith + LOGMAG (default)
        {
            {ChartPane::Kind::Smith,     QStringLiteral("S11 · SMITH"),          Format::Smith,  false},
            {ChartPane::Kind::Cartesian, QStringLiteral("S11 / S21 · LOGMAG"),   Format::LogMag, true},
        },
        // 1: Smith only
        {
            {ChartPane::Kind::Smith,     QStringLiteral("S11 · SMITH"),          Format::Smith,  false},
        },
        // 2: LOGMAG only
        {
            {ChartPane::Kind::Cartesian, QStringLiteral("S11 / S21 · LOGMAG"),   Format::LogMag, true},
        },
        // 3: 2x2 —Smith, LOGMAG, SWR, PHASE
        {
            {ChartPane::Kind::Smith,     QStringLiteral("S11 · SMITH"),          Format::Smith,  false},
            {ChartPane::Kind::Cartesian, QStringLiteral("S11 / S21 · LOGMAG"),   Format::LogMag, true},
            {ChartPane::Kind::Cartesian, QStringLiteral("S11 · SWR"),            Format::Swr,    false},
            {ChartPane::Kind::Cartesian, QStringLiteral("S11 · PHASE"),          Format::Phase,  false},
        },
    };
    return presets;
}

} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("ZeenkoVNA"));
    resize(1280, 820);
    m_kit = idealKit();
    setReferenceImpedance(50.0);

    // Device I/O lives in its own thread: a blocking sweep then cannot stall the UI.
    m_dev = new DeviceService;
    connect(m_dev, &DeviceService::sweepPartial, this, [this](quint64 id, const QVector<SweepPoint> &pts) {
        if (m_linkUp && m_activeSweepId == id) {
            if (m_sweepWatchdog && m_sweepWatchdog->isActive())
                m_sweepWatchdog->start();
            publishPartial(pts);
        }
    });
    connect(m_dev, &DeviceService::sweepFinished, this,
            [this](quint64 id, const QVector<SweepPoint> &pts, const QString &err) {
                if (m_activeSweepId != id)
                    return; // stale queued completion must not satisfy a newer capture
                m_activeSweepId = 0;
                if (m_sweepWatchdog)
                    m_sweepWatchdog->stop();
                m_pendingCaptureId = id;
                onSweepFinished(pts, err);
            });
    connect(m_dev, &DeviceService::deviceLost, this, &MainWindow::onDeviceLost);
    connect(m_dev, &DeviceService::deviceRestarting, this, [this](const QString &port) {
        if (!m_linkUp || m_dev->isOpen())
            return;
        waitForDeviceReconnect(port, false);
        m_deviceLabel->setText(trx(QStringLiteral("Firmware flashed. The device is restarting...")));
        logLine(LogLevel::Info, QStringLiteral("Waiting for LibreVNA to restart (%1)").arg(port));
    });
    connect(m_dev, &DeviceService::opened, this, &MainWindow::onDeviceOpened);
    // The upload blocks sweeping: refresh the Sweep/Run buttons when it ends (or fails).
    connect(m_dev, &DeviceService::flashFinished, this, [this](bool ok, const QString &) {
        if (!ok)
            return;
        updateDeviceInfo();
    });

    m_traces.resize(8);
    // Same factory defaults as "Reset all settings" (defaultAppSettings()): TR1 S11 LOGMAG on C1,
    // TR2 S11 SWR, TR3 S11 SMITH on C2, TR4 S21 LOGMAG on C1; TR5..TR8 start hidden.
    const AppSettings defaults = defaultAppSettings();
    for (int i = 0; i < 8; ++i) {
        m_traces[i].channel = defaults.traces[i].channel;
        m_traces[i].fmt = Format(defaults.traces[i].fmt);
        m_traces[i].chart = defaults.traces[i].chart;
        m_traces[i].color = QColor(defaults.traces[i].color);
        m_traces[i].smoothing = defaults.traces[i].smoothing;
        applyFormatScaleDefaults(m_traces[i]);
    }
    m_memories.resize(4);
    m_memNames << QStringLiteral("A") << QStringLiteral("B") << QStringLiteral("C") << QStringLiteral("D");

    buildMenus();
    // WebVNA keeps no menu bar: the menus live behind the ☰button in the header.
    m_hamburger = new QMenu(this);
    for (QAction *a : menuBar()->actions())
        if (a->menu())
            m_hamburger->addMenu(a->menu());
    menuBar()->hide();
    buildToolbar();
    // Frameless: the header bar acts as the window title bar (see eventFilter/resizeEvent).
    setWindowFlag(Qt::FramelessWindowHint, true);
    restoreWindowGeometry();

    auto *central = new QWidget(this);
    auto *hbox = new QHBoxLayout(central);
    hbox->setContentsMargins(0, 0, 0, 0);
    hbox->setSpacing(0);

    // The chart column holds the charts and, below them, the marker table and the log dock,
    // so those panels never extend under the right-hand tab column.
    m_chartColumn = new QWidget(central);
    m_chartColumnLayout = new QVBoxLayout(m_chartColumn);
    m_chartColumnLayout->setContentsMargins(0, 0, 0, 0);
    m_chartColumnLayout->setSpacing(0);
    m_processingWarning = new QLabel(m_chartColumn);
    m_processingWarning->setTextFormat(Qt::PlainText);
    m_processingWarning->setWordWrap(true);
    m_processingWarning->setStyleSheet(QStringLiteral("background:#78232b;color:white;padding:5px;"));
    m_processingWarning->hide();
    m_chartColumnLayout->addWidget(m_processingWarning);
    m_chartArea = new QWidget(m_chartColumn);
    m_chartGrid = new QGridLayout(m_chartArea);
    m_chartGrid->setContentsMargins(8, 8, 8, 8);
    m_chartGrid->setSpacing(8);

    QWidget *side = buildSidePanel();
    m_sidePanel = side;
    for (QAbstractSpinBox *sb : findChildren<QAbstractSpinBox *>())
        sb->setButtonSymbols(QAbstractSpinBox::NoButtons);
    hbox->addWidget(m_chartColumn, 1);
    hbox->addWidget(side, 0);
    setCentralWidget(central);
    // Width once the header has laid out (the window buttons are not sized before the first show).
    QMetaObject::invokeMethod(this, [this] { alignSidePanel(); }, Qt::QueuedConnection);

    // Start-up: the marker table header picks up the theme colours (the language is applied at the
    // end of the constructor, once every widget exists).
    syncUiCombos();
    applyMarkerHeaderStyle();

    // ZEENKOVNA_LOG_TIMING=1 also reports event-loop stalls: a 20 ms tick that arrives late means the
    // UI thread was blocked (chart rebuild, paint or a synchronous device call).
    if (timingEnabled()) {
        auto *stall = new QTimer(this);
        auto *last = new qint64(QDateTime::currentMSecsSinceEpoch());
        connect(stall, &QTimer::timeout, this, [last] {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 gap = now - *last;
            *last = now;
            if (gap > 120)
                std::fprintf(stderr, "TIMING stall: %lld ms\n", static_cast<long long>(gap));
        });
        stall->start(20);
    }

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &MainWindow::runSweep);
    m_sweepWatchdog = new QTimer(this);
    m_sweepWatchdog->setSingleShot(true);
    connect(m_sweepWatchdog, &QTimer::timeout, this, [this] {
        if (!m_continuous || !m_sweepPending || !m_linkUp || m_pendingCapture)
            return;
        logLine(LogLevel::Warn, QStringLiteral("Continuous sweep stalled; retrying after the device worker becomes available"));
        m_sweepPending = false;
        runSweep();
    });

    // Esc leaves a fullscreen chart (the per-chart ⛶button enters it).
    m_fsShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    m_fsShortcut->setContext(Qt::ApplicationShortcut);
    m_fsShortcut->setEnabled(false);
    connect(m_fsShortcut, &QShortcut::activated, this, &MainWindow::exitFullscreenChart);

    // Panels below the charts: the marker table (drag its title bar to float it) and the
    // log dock, which lives in the chart column so it never covers the tab buttons.
    if (m_markerDeltaLabel)
        m_markerDeltaLabel->hide();  // the panel title carries the Δ hint now
    m_markerPanel = new PanelHost(trx(QStringLiteral("Markers")), m_markerTable, m_chartColumn);
    m_markerPanel->setMinimumHeight(120);
    m_markerPanel->setReferenceWidget(m_chartArea);
    m_markerPanel->setExpandable(true);

    // Measurement readout (the reference implementation's "Analysis" box): the measurement results live under the
    // charts next to the marker table, not inside the Measure tab.
    m_measureView = new QPlainTextEdit(m_chartColumn);
    m_measureView->setReadOnly(true);
    m_measureView->setFrameShape(QFrame::NoFrame);
    m_measureView->setObjectName(QStringLiteral("measureView"));
    // Same colours as the marker table it sits next to (the theme's window surface + normal text),
    // instead of the dim label look it had inside the Measure tab.
    {
        QPalette pal = m_measureView->palette();
        pal.setColor(QPalette::Base, themeColors().windowBg);
        pal.setColor(QPalette::Text, themeColors().text);
        m_measureView->setPalette(pal);
    }
    m_measureView->setPlainText(trx(QStringLiteral("No sweep data yet.")));
    m_measurePanel = new PanelHost(trx(QStringLiteral("Analysis")), m_measureView, m_chartColumn);
    // The readout uses the chart surface, so it reads as part of the plot area above it.
    m_measurePanel->setTextSurface(themeColors().chartBg, themeColors().chartText);
    m_measurePanel->setMinimumHeight(120);
    m_measurePanel->setReferenceWidget(m_chartArea);
    m_measurePanel->setExpandable(true);

    // Markers 60 % / analysis 40 %, the WebVNA bottom grid kept for its readout row.
    m_readoutSplit = new QSplitter(Qt::Horizontal, m_chartColumn);
    m_readoutSplit->setObjectName(QStringLiteral("readoutSplit"));
    m_readoutSplit->addWidget(m_markerPanel);
    m_readoutSplit->addWidget(m_measurePanel);
    m_readoutSplit->setStretchFactor(0, 3);
    m_readoutSplit->setStretchFactor(1, 2);
    m_readoutSplit->setSizes({600, 400});
    m_readoutSplit->setChildrenCollapsible(false);

    m_logView = new QPlainTextEdit(m_chartColumn);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(5000);
    m_logView->setMinimumHeight(80);
    m_logView->setObjectName(QStringLiteral("logView"));   // colours come from the theme style sheet
    m_logPanel = new PanelHost(trx(QStringLiteral("Log")), m_logView, m_chartColumn);
    m_logPanel->setClosable(true);
    m_logPanel->setMinimumHeight(100);
    m_logPanel->setReferenceWidget(m_chartArea);
    m_logPanel->hide();

    // Charts on top, then the marker table and the log; the splitter keeps them inside the
    // chart column so the right-hand tab column is never covered.
    auto *split = new QSplitter(Qt::Vertical, m_chartColumn);
    m_chartSplit = split;
    split->setObjectName(QStringLiteral("chartSplit"));
    split->addWidget(m_chartArea);
    split->addWidget(m_readoutSplit);
    split->addWidget(m_logPanel);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setStretchFactor(2, 0);
    split->setSizes({560, 170, 180});
    split->setChildrenCollapsible(false);
    m_chartColumnLayout->addWidget(split, 1);
    connect(m_logPanel, &PanelHost::closed, this, [this] {
        if (m_showLogCheck) {
            const QSignalBlocker b(m_showLogCheck);
            m_showLogCheck->setChecked(false);
        }
        if (m_actShowLog) {
            const QSignalBlocker b(m_actShowLog);
            m_actShowLog->setChecked(false);
        }
    });
    if (m_markerPanel)
        connect(m_markerPanel, &PanelHost::floatingChanged, this, [this] { scheduleSessionSave(); });
    if (m_logPanel)
        connect(m_logPanel, &PanelHost::floatingChanged, this, [this] { scheduleSessionSave(); });
    if (m_measurePanel)
        connect(m_measurePanel, &PanelHost::floatingChanged, this, [this] { scheduleSessionSave(); });
    if (m_markerPanel)
        connect(m_markerPanel, &PanelHost::expandRequested, this, [this] { setReadoutFocus(ReadoutFocus::Markers); });
    if (m_measurePanel)
        connect(m_measurePanel, &PanelHost::expandRequested, this, [this] { setReadoutFocus(ReadoutFocus::Analysis); });
    setLogSink([this](LogLevel level, const QString &text) {
        QMetaObject::invokeMethod(this, [this, level, text] { appendLog(int(level), text); }, Qt::QueuedConnection);
    });

    // device
    connect(m_connectButton, &QPushButton::clicked, this, &MainWindow::toggleConnect);
    connect(m_startContinuousCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_startContinuous = on;
        scheduleSessionSave();
    });
    connect(m_simButton, &QPushButton::clicked, this, &MainWindow::connectSimulator);
    connect(m_dutCombo, &QComboBox::currentIndexChanged, this, &MainWindow::setSimDut);
    // sweep
    connect(m_sweepButton, &QPushButton::clicked, this, &MainWindow::sweepOnce);
    connect(m_continuousButton, &QPushButton::toggled, this, &MainWindow::toggleContinuous);
    // display
    connect(m_logCheck, &QCheckBox::toggled, this, &MainWindow::applyLogX);
    // calibration buttons are connected in buildSidePanel
    // export
    connect(m_saveS1P, &QPushButton::clicked, this, &MainWindow::saveS1P);
    connect(m_saveS2P, &QPushButton::clicked, this, &MainWindow::saveS2P);
    connect(m_saveCsv, &QPushButton::clicked, this, &MainWindow::saveCsv);

    m_markers.resize(8);
    m_markers[0].enabled = true;

    rebuildCharts();
    refreshPorts();
    syncMarkerControls();
    rebuildLimitEditors();
    // Language + theme from the previous run: the selects follow the state, the marker table
    // header picks up the theme colours and the English source texts are captured for switching.
    m_langChoice = QSettings().value(QStringLiteral("ui/lang"), QStringLiteral("auto")).toString();
    syncUiCombos();
    applyMarkerHeaderStyle();
    retranslateWidgets(this);
    for (PanelHost *p : {m_markerPanel, m_measurePanel, m_logPanel})
        if (p)
            retranslateWidgets(p);
    for (QWidget *w : {static_cast<QWidget *>(m_fwDialog), static_cast<QWidget *>(m_serialFlash)})
        if (w)
            retranslateWidgets(w);

    // Window edge line (created last so it stays above the central widget and its children).
    m_windowFrame = new WindowFrameOverlay(this);
    m_savedToastTimer = new QTimer(this);
    m_savedToastTimer->setSingleShot(true);
    connect(m_savedToastTimer, &QTimer::timeout, this, [this] { if (m_savedToast) m_savedToast->hide(); });
    updateWindowFrame();

    updateCalLabel();       // paint the calibration badge for the initial (uncalibrated) state
    syncDeviceControls();   // Sweep / Run stay hidden until a link is up

    // Hot plug: while disconnected the port list re-enumerates itself every 2 s.
    m_portTimer = new QTimer(this);
    m_portTimer->setInterval(2000);
    connect(m_portTimer, &QTimer::timeout, this, &MainWindow::pollPorts);
    m_portTimer->start();

    // Bring back what the user had last time (or the factory defaults on the first run).
    restoreSession();

    // Autosave: a getter-only comparison against the last snapshot, so an idle app writes nothing.
    m_sessionTimer = new QTimer(this);
    m_sessionTimer->setInterval(30000);
    // Change-driven: the snapshot covers settings + geometry + layout, so a real edit is written
    // within 30 s and an idle app writes nothing.
    connect(m_sessionTimer, &QTimer::timeout, this, [this] {
        if (sessionSnapshot() != m_lastSnapshot)
            saveSession();
    });
    m_sessionTimer->start();
    m_sessionSaveTimer = new QTimer(this);
    m_sessionSaveTimer->setSingleShot(true);
    m_sessionSaveTimer->setInterval(1500);
    connect(m_sessionSaveTimer, &QTimer::timeout, this, &MainWindow::saveSession);
    m_sessionReady = true;   // from here on a move/resize may be persisted
    // The "Quit" menu action ends the event loop without a closeEvent(), so persist there too.
    connect(qApp, &QCoreApplication::aboutToQuit, this, &MainWindow::saveSession);

    // Resolve the theme once more now that every widget exists and force a full repaint: an earlier
    // apply during start-up could leave the window painted with the previous palette while the side
    // panels already use the new one (light panel next to a dark window).
    applyThemeStyleSheet();
    for (QWidget *w : findChildren<QWidget *>())
        w->update();
}

MainWindow::~MainWindow()
{
    dockFloatingPanels();
    if (m_dev) {
        m_dev->shutdown();  // closes the device in the worker thread and stops it
        delete m_dev;
        m_dev = nullptr;
    }
    setLogSink({});
}

// Bring torn-out panels back into the window, so they are destroyed with it (a floating panel is
// a parentless top-level widget and would otherwise survive after the main window closes).
void MainWindow::dockFloatingPanels()
{
    if (m_markerPanel && m_markerPanel->isFloating())
        m_markerPanel->setFloating(false);
    if (m_measurePanel && m_measurePanel->isFloating())
        m_measurePanel->setFloating(false);
    if (m_logPanel && m_logPanel->isFloating())
        m_logPanel->setFloating(false);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if ((m_dev && m_dev->isFlashing()) || (m_fwDialog && m_fwDialog->isBusy())) {
        if (m_deviceLabel)
            m_deviceLabel->setText(trx(QStringLiteral("Firmware operation is running; wait for it to finish before closing.")));
        e->ignore();
        return;
    }
    saveSession();          // records the float state, so it has to run before docking
    dockFloatingPanels();   // a floating panel is a parentless window: destroy it with the app
    QMainWindow::closeEvent(e);
}

// Everything the user changed (sweep, traces, markers, limit test, measure mode, layout) is kept in
// one JSON blob under session/. Written on close and by the autosave timer, so a crash loses at most
// the last few seconds of tweaking.
// The session log lives next to the settings (AppDataLocation) so a "it did not remember" report can
// be checked without a debugger: it records every restore and every save.
void MainWindow::sessionLog(const QString &line)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    QFile f(dir + QStringLiteral("/session.log"));
    if (!f.open(QIODevice::Append | QIODevice::Text))
        return;
    QTextStream(&f) << QDateTime::currentDateTime().toString(Qt::ISODate) << ' ' << line << '\n';
    if (f.size() > 200000) {
        f.close();
        f.remove();
    }
}

// Everything saveSession() writes, as one comparable blob: the settings JSON alone would miss a
// moved/resized window, which made the periodic save rewrite the file for no reason.
QByteArray MainWindow::sessionSnapshot() const
{
    const AppSettings s = const_cast<MainWindow *>(this)->captureSettings();
    const QRect r = windowNormalRect();
    QStringList parts{QJsonDocument(settingsToJson(s)).toJson(QJsonDocument::Compact)};
    parts << QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height())
          << QString::number(isMaximized())
          << QString::number(m_displayLayout) << QString::number(m_maximizedSlot);
    if (m_chartSplit) {
        for (int v : m_chartSplit->sizes())
            parts << QString::number(v);
    }
    for (const PanelHost *p : {m_markerPanel, m_measurePanel, m_logPanel}) {
        if (!p)
            continue;
        parts << QString::number(p->isFloating()) << QString::number(p->floatPosition().x())
              << QString::number(p->floatPosition().y()) << QString::number(p->floatWidth())
              << QString::number(p->transparency());
    }
    return parts.join(QLatin1Char('|')).toUtf8();
}

void MainWindow::saveSession()
{
    saveCurrentProfile();
    const QByteArray json = QJsonDocument(settingsToJson(captureSettings())).toJson(QJsonDocument::Compact);
    QSettings st;

    st.setValue(QStringLiteral("session/layout2"), m_layout2);
    st.setValue(QStringLiteral("session/layout3"), m_layout3);
    st.setValue(QStringLiteral("session/maximizedSlot"), m_maximizedSlot);
    st.setValue(QStringLiteral("session/displayLayout"), m_displayLayout);
    // Window size and position travel with the session: the "Quit" action does not run closeEvent(),
    // which used to be the only place writing the geometry. While the window is maximised the
    // rectangle to keep is the restored one: storing the full-screen rectangle made "restore" a
    // no-op on the next start (the reported "cannot go back to a small window" bug).
    const QRect normal = windowNormalRect();
    st.setValue(QStringLiteral("window/geometry"), saveGeometry());
    sessionLog(QStringLiteral("save: %1 bytes, %2 pts, %3-%4 MHz, geometry %5,%6 %7x%8%9")
                   .arg(json.size())
                   .arg(captureSettings().points)
                   .arg(captureSettings().startMHz)
                   .arg(captureSettings().stopMHz)
                   .arg(normal.x())
                   .arg(normal.y())
                   .arg(normal.width())
                   .arg(normal.height())
                   .arg(isMaximized() ? QStringLiteral(" (maximised)") : QString()));
    // The frameless window came back ~19 px higher through restoreGeometry(); store the plain
    // client rectangle as well and prefer it on the next start.
    st.setValue(QStringLiteral("window/rect"), QStringLiteral("%1,%2,%3,%4")
                                                  .arg(normal.x()).arg(normal.y())
                                                  .arg(normal.width()).arg(normal.height()));
    st.setValue(QStringLiteral("window/maximized"), isMaximized());
    // Torn-out panels: which ones float, where, how wide, and the background transparency.
    const auto savePanel = [&st](const QString &name, const PanelHost *p) {
        if (!p)
            return;
        const QString base = QStringLiteral("session/float/") + name;
        st.setValue(base + QStringLiteral("/on"), p->isFloating());
        st.setValue(base + QStringLiteral("/x"), p->floatPosition().x());
        st.setValue(base + QStringLiteral("/y"), p->floatPosition().y());
        st.setValue(base + QStringLiteral("/w"), p->floatWidth());
        st.setValue(base + QStringLiteral("/transparency"), p->transparency());
    };
    savePanel(QStringLiteral("markers"), m_markerPanel);
    savePanel(QStringLiteral("analysis"), m_measurePanel);
    savePanel(QStringLiteral("log"), m_logPanel);
    st.setValue(QStringLiteral("session/log/visible"), m_logPanel && m_logPanel->isVisible());
    if (m_chartSplit) {
        const QList<int> sizes = m_chartSplit->sizes();
        QStringList parts;
        for (int v : sizes)
            parts << QString::number(v);
        st.setValue(QStringLiteral("session/chartSplit"), parts.join(QLatin1Char(',')));
    }
    m_lastSessionJson = json;
    m_lastSnapshot = sessionSnapshot();
}

void MainWindow::restoreSession()
{
    QSettings st;
    migrateLegacyProfiles();
    const DeviceSettingsProfiles store = DeviceSettingsProfiles::load(
        st.value(QStringLiteral("profiles/store")).toByteArray(), defaultAppSettings());
    const int family = qBound(0, st.value(QStringLiteral("profile/active"), store.active).toInt(), 2);
    m_layout2 = st.value(QStringLiteral("session/layout2"), 0).toInt();
    m_layout3 = st.value(QStringLiteral("session/layout3"), 0).toInt();
    loadCalibrationSlots();
    loadProfile(family);
    sessionLog(QStringLiteral("restore: VNA profile %1, display layout %2").arg(family).arg(m_displayLayout));
    m_maximizedSlot = st.value(QStringLiteral("session/maximizedSlot"), -1).toInt();
    rebuildCharts();
    if (m_chartSplit) {
        const QStringList parts = st.value(QStringLiteral("session/chartSplit")).toString()
                                      .split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (parts.size() == 3) {
            QList<int> sizes;
            for (const QString &p : parts)
                sizes << p.toInt();
            if (sizes[0] > 80)   // ignore nonsense from an older build
                m_chartSplit->setSizes(sizes);
        }
    }

    // Put the torn-out panels back where they were (and make the log visible again if it was).
    const auto restorePanel = [&st](const QString &name, PanelHost *p, bool *visible) {
        if (!p)
            return;
        const QString base = QStringLiteral("session/float/") + name;
        const int x = st.value(base + QStringLiteral("/x"), -1).toInt();
        const int y = st.value(base + QStringLiteral("/y"), -1).toInt();
        const int w = st.value(base + QStringLiteral("/w"), 0).toInt();
        if (w > 0 && x > -1 && y > -1)
            p->restoreFloatGeometry(QPoint(x, y), w);
        p->setTransparency(st.value(base + QStringLiteral("/transparency"), 80).toInt());
        if (st.value(base + QStringLiteral("/on"), false).toBool()) {
            if (visible)
                *visible = true;
            p->show();
            p->setFloating(true);
        }
    };
    bool logVisible = st.value(QStringLiteral("session/log/visible"), false).toBool();
    restorePanel(QStringLiteral("markers"), m_markerPanel, nullptr);
    restorePanel(QStringLiteral("analysis"), m_measurePanel, nullptr);
    restorePanel(QStringLiteral("log"), m_logPanel, &logVisible);
    if (m_showLogCheck) {
        const QSignalBlocker b(m_showLogCheck);
        m_showLogCheck->setChecked(logVisible);
    }
    if (m_logPanel)
        m_logPanel->setVisible(logVisible || m_logPanel->isFloating());

    // Float/dock changes do not alter the settings JSON, so force the next autosave to notice.
    connect(m_markerPanel, &PanelHost::floatingChanged, this, [this] { m_lastSessionJson.clear(); });
    connect(m_measurePanel, &PanelHost::floatingChanged, this, [this] { m_lastSessionJson.clear(); });
    connect(m_logPanel, &PanelHost::floatingChanged, this, [this] { m_lastSessionJson.clear(); });
    m_lastSessionJson = QJsonDocument(settingsToJson(captureSettings())).toJson(QJsonDocument::Compact);
}

// The rectangle that "restore" (▢ and the header double-click) has to bring back. While the window
// is maximised Windows reports the full-screen rectangle in geometry(), so that must never be
// remembered as the restored size: the next start would then open a full-screen window that cannot
// be shrunk again.
QRect MainWindow::windowNormalRect() const
{
    if (isMaximized() || isFullScreen())
        return m_normalRect;
    return geometry();
}

void MainWindow::rememberNormalGeometry()
{
    if (!isVisible() || m_startMaximized || m_normalCapturePending)
        return;
    // Deferred: a native maximise (header double-click, Win+Up, snap) resizes the window before Qt
    // reports isMaximized(), so an immediate capture would mistake the full-screen rectangle for
    // the restored one. By the time this runs the state has settled.
    m_normalCapturePending = true;
    QTimer::singleShot(0, this, [this] {
        m_normalCapturePending = false;
        if (!isVisible() || m_startMaximized || isMaximized() || isFullScreen())
            return;
        const QRect r = geometry();
        if (r.width() > 200 && r.height() > 150)
            m_normalRect = r;
    });
}

// ▢ button and header double-click share this path, so both always leave the same small window.
void MainWindow::toggleWindowMaximized()
{
#ifdef Q_OS_WIN
    // Native maximise/restore, the same path Windows uses for the header double-click and Win+Up:
    // dragging a maximised window then un-maximises it instead of moving a full-screen window.
    auto *hwnd = reinterpret_cast<HWND>(winId());
    if (isMaximized())
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_MAXIMIZE);
#else
    if (isMaximized())
        showNormal();
    else
        showMaximized();
#endif
}

// Restore the window geometry of the previous run; on the first run take 2/3 of the screen.
void MainWindow::restoreWindowGeometry()
{
    QSettings st;
    const QRect avail = screen() ? screen()->availableGeometry()
                                 : QGuiApplication::primaryScreen()->availableGeometry();
    const bool wasMaximized = st.value(QStringLiteral("window/maximized"), false).toBool();
    bool restored = false;
    bool fallBackToDefault = false;
    const QString rect = st.value(QStringLiteral("window/rect")).toString();
    if (!rect.isEmpty()) {
        const QStringList p = rect.split(QLatin1Char(','));
        if (p.size() == 4) {
            const QRect r(p[0].toInt(), p[1].toInt(), p[2].toInt(), p[3].toInt());
            // Builds before this fix stored the maximised rectangle here (e.g. 0,0,1536,816, or
            // -7,-7,1550,830 for the old frame overshoot). Ignore such a record: the window comes
            // back at the default size, which can be maximised and restored normally again.
            const bool fullScreenRecord = wasMaximized
                && r.width() >= avail.width() - 16 && r.height() >= avail.height() - 16
                && r.adjusted(-16, -16, 16, 16).contains(avail);
            if (r.width() > 200 && r.height() > 150 && !fullScreenRecord) {
                setGeometry(r);
                restored = true;
            } else {
                fallBackToDefault = true;
                if (fullScreenRecord)
                    sessionLog(QStringLiteral("restore: ignoring full-screen window/rect %1 from an "
                                              "older build, using the default window size")
                                   .arg(rect));
            }
        }
    }
    // Older builds without window/rect: Qt's own blob still knows the restored geometry.
    if (!restored && !fallBackToDefault && st.contains(QStringLiteral("window/geometry"))) {
        restoreGeometry(st.value(QStringLiteral("window/geometry")).toByteArray());
        if (isMaximized() || isFullScreen())
            showNormal();   // the saved state is applied after show, see showEvent()
        restored = true;
    }
    if (!restored) {
        const int w = qMax(900, avail.width() * 2 / 3);
        const int h = qMax(600, avail.height() * 2 / 3);
        resize(w, h);
        move(avail.center() - QPoint(w / 2, h / 2));
    }
    m_normalRect = geometry();
    // The maximised state itself is applied in showEvent(), once the window exists and its native
    // frame is in place; restoring the plain rectangle first also leaves Qt a clean "normal geometry".
    m_startMaximized = wasMaximized;
}

void MainWindow::buildMenus()
{
    QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
    connect(file->addAction(QStringLiteral("Save S1P...")), &QAction::triggered, this, &MainWindow::saveS1P);
    connect(file->addAction(QStringLiteral("Save S2P...")), &QAction::triggered, this, &MainWindow::saveS2P);
    connect(file->addAction(QStringLiteral("Save CSV...")), &QAction::triggered, this, &MainWindow::saveCsv);
    file->addSeparator();
    connect(file->addAction(QStringLiteral("&Quit")), &QAction::triggered, this, &QWidget::close);

    QMenu *device = menuBar()->addMenu(QStringLiteral("&Device"));
    connect(device->addAction(QStringLiteral("Connect / Disconnect")), &QAction::triggered, this, &MainWindow::toggleConnect);
    m_dfuMenuAction = device->addAction(QStringLiteral("Firmware update (DFU)..."));
    connect(m_dfuMenuAction, &QAction::triggered, this, &MainWindow::openFirmwareDialog);

    QMenu *view = menuBar()->addMenu(QStringLiteral("&View"));
    m_actLogX = view->addAction(QStringLiteral("Logarithmic frequency axis"));
    m_actLogX->setCheckable(true);
    connect(m_actLogX, &QAction::toggled, this, &MainWindow::applyLogX);
    view->addSeparator();
    m_actShowLog = view->addAction(QStringLiteral("Show log"));
    m_actShowLog->setCheckable(true);
    m_actShowLog->setShortcut(QKeySequence(QStringLiteral("Ctrl+L")));
    view->addSeparator();
    connect(view->addAction(QStringLiteral("Float markers panel")), &QAction::triggered, this, [this] {
        if (m_markerPanel) {
            if (m_markerPanel->isHidden())
                m_markerPanel->show();
            m_markerPanel->setFloating(!m_markerPanel->isFloating());
        }
    });
    connect(view->addAction(QStringLiteral("Float log panel")), &QAction::triggered, this, [this] {
        if (m_logPanel) {
            if (m_logPanel->isHidden())
                m_logPanel->show();
            m_logPanel->setFloating(!m_logPanel->isFloating());
        }
    });
    connect(m_actShowLog, &QAction::toggled, this, [this](bool on) {
        if (m_logPanel) {
            m_logPanel->setVisible(on);
            if (on)
                m_logPanel->raise();
        }
    });

    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    connect(help->addAction(QStringLiteral("About ZeenkoVNA")), &QAction::triggered, this, &MainWindow::showAbout);
}

// Header bar = title bar: drag to move the frameless window, double-click to maximise.
bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
    // Markers panel: double-clicking M1..M8 switches that marker on or off.
    if (e->type() == QEvent::MouseButtonDblClick) {
        if (auto *btn = qobject_cast<QToolButton *>(o)) {
            const int idx = m_markerButtons.indexOf(btn);
            if (idx >= 0) {
                // The first press of this double-click already selected (and possibly enabled) it,
                // so toggle relative to the state it had before that press.
                setMarkerEnabled(idx, !m_markerToggleBase);
                return true;
            }
        }
    }
    const bool onHeader = qobject_cast<QToolBar *>(o) != nullptr || o == m_headerState;
    if (onHeader) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::LeftButton) {
                m_headerDragging = !isMaximized();
                m_dragOffset = me->globalPosition().toPoint() - frameGeometry().topLeft();
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            if (!m_headerDragging)
                break;
            auto *me = static_cast<QMouseEvent *>(e);
            move(me->globalPosition().toPoint() - m_dragOffset);
            return true;
        }
        case QEvent::MouseButtonRelease:
            m_headerDragging = false;
            return true;
        case QEvent::MouseButtonDblClick:
            toggleWindowMaximized();
            return true;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::scheduleSessionSave()
{
    if (m_sessionReady && m_sessionSaveTimer)
        m_sessionSaveTimer->start();   // restarts the countdown; one write after the user stops
}

void MainWindow::moveEvent(QMoveEvent *e)
{
    QMainWindow::moveEvent(e);
    scheduleSessionSave();
    rememberNormalGeometry();
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    scheduleSessionSave();
    rememberNormalGeometry();
    scheduleHeaderFit();
    updateWindowMinimumSize();
    if (m_sizeGrip) {
        m_sizeGrip->move(width() - m_sizeGrip->width() - 2, height() - m_sizeGrip->height() - 2);
        m_sizeGrip->raise();
    }
    updateWindowFrame();
    alignSidePanel();
}

// The window edge line is only meaningful for a floating window: maximised (and fullscreen) windows
// sit flush against the screen edge, where a line would just draw inside the monitor bezel.
void MainWindow::updateWindowFrame()
{
    if (!m_windowFrame)
        return;
    const bool show = !isMaximized() && !isFullScreen();
    m_windowFrame->setGeometry(rect());
    m_windowFrame->setVisible(show);
    if (show)
        m_windowFrame->raise();
}

// The right-hand tab column ends where the header's minimise button begins, so its buttons never
// run under the window controls (— ▢ ✕) in the top-right corner.
void MainWindow::alignSidePanel()
{
    if (!m_sidePanel || !m_winMin)
        return;
    // Before the first show the header has no geometry yet (every button sits at 0,0).
    if (!isVisible() || !m_headerBar || m_headerBar->width() <= 0)
        return;
    const QPoint minPos = m_winMin->mapTo(this, QPoint(0, 0));
    if (minPos.x() < width() / 2)
        return;
    // The panel's buttons (not its transparent padding) line up with the header button: the column
    // is as wide as the — ▢ ✕ block plus the layout's left margin.
    int leftMargin = 6;
    if (auto *v = qobject_cast<QVBoxLayout *>(m_sidePanel->layout()))
        leftMargin = v->contentsMargins().left();
    const int w = qMax(kSidePanelMinWidth, width() - minPos.x() + leftMargin);
    if (m_sidePanel->width() != w || m_sidePanel->maximumWidth() != w)
        m_sidePanel->setFixedWidth(w);
}

// A QToolBar drops its rightmost items into an overflow menu when it no longer fits - which used to
// take the window controls with it. Instead of letting that happen, give up the informative and
// decorative header items (m_headerHideOrder) as soon as the toolbar's preferred width exceeds the
// window, so — ▢ ✕ stay on screen at any width.
void MainWindow::scheduleHeaderFit()
{
    if (m_headerFitPending)
        return;
    m_headerFitPending = true;
    QTimer::singleShot(0, this, [this] {
        m_headerFitPending = false;
        fitHeaderItems();
    });
}

void MainWindow::fitHeaderItems()
{
    if (!m_headerBar || m_headerBar->width() <= 0 || m_headerFitting)
        return;
    m_headerFitting = true;

    const bool open = m_dev && m_dev->isOpen();
    const bool canSweep = open && m_dev && !m_dev->isBootloader() && !m_dev->isFlashing();
    const auto setVisible = [](QAction *a, bool on) {
        if (a && a->isVisible() != on)
            a->setVisible(on);
    };
    // What the current device state wants; the width check below then hides a prefix of the same list.
    setVisible(m_logoAction, true);
    setVisible(m_headerStateAction, true);
    setVisible(m_headerConnectAction, true);
    setVisible(m_headerSimAction, !open);
    setVisible(m_headerSweepAction, canSweep);
    setVisible(m_headerRunAction, canSweep);
    setVisible(m_headerInfoAction, m_headerInfo && !m_headerInfo->text().isEmpty());
    setVisible(m_headerCalAction, true);
    setVisible(m_statusThemeAction, true);
    setVisible(m_statusLangAction, true);
    setVisible(m_headerMenuAction, true);

    m_headerBar->layout()->invalidate();
    for (const auto &item : m_headerHideOrder) {
        if (m_headerBar->sizeHint().width() <= m_headerBar->width())
            break;
        if (item.second && item.second->isVisible()) {
            item.second->setVisible(false);
            m_headerBar->layout()->invalidate();
        }
    }
    m_headerFitting = false;
    alignSidePanel();
}

// The frameless window is resized through paths that don't consult Qt's layout (the size grip and the
// native edge drag), so the content's minimum has to become the window's minimum explicitly.
// Otherwise the right-hand tab column - or the charts - can be dragged into a clipped state.
void MainWindow::updateWindowMinimumSize()
{
    if (m_minSizeUpdating || !centralWidget())
        return;
    const int headerH = m_headerBar ? qMax(m_headerBar->height(), m_headerBar->sizeHint().height()) : 0;
    QSize need = centralWidget()->minimumSizeHint();
    need.setHeight(need.height() + headerH);
    // The tab column must always fit at its lowest row height, even if the chart column would allow
    // a shorter window.
    if (m_sidePanel && m_sidePanel->layout())
        need.setHeight(qMax(need.height(), m_sidePanel->layout()->minimumSize().height() + headerH));
    if (need != minimumSize()) {
        m_minSizeUpdating = true;
        setMinimumSize(need);
        m_minSizeUpdating = false;
    }
}

// Give the frameless window a native resize border and shadow, but no non-client area, so the
// header bar we draw ourselves is the actual title bar.
// Maximise / restore changes whether the edge line is drawn.
void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange)
        updateWindowFrame();
}

void MainWindow::showEvent(QShowEvent *e)
{
    QMainWindow::showEvent(e);
    updateWindowFrame();
    scheduleHeaderFit();
    updateWindowMinimumSize();
#ifdef Q_OS_WIN
    if (!m_framePrepared) {
        m_framePrepared = true;
        HWND hwnd = reinterpret_cast<HWND>(winId());
        const LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
        SetWindowLongPtr(hwnd, GWL_STYLE,
                         style | WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
    // The maximised state saved last time is applied only now: the native frame above has to be in
    // place first, and the WM_NCCALCSIZE clip keeps the client on the work area even though Windows
    // sizes a maximised window past the screen edges.
    if (m_startMaximized) {
        m_startMaximized = false;
        showMaximized();
    }
}

// Native hit testing: edges/corners resize, the header drags/maximises/snaps like a real title bar.
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        switch (msg->message) {
        case WM_NCCALCSIZE:
            if (msg->wParam == TRUE) {
                // A native maximise (header double-click, Win+Up, snap) sizes the window to the
                // work area *plus* the invisible resize frame. Returning 0 there would stretch the
                // client 7 px past every screen edge, hiding the top of the header; clip the client
                // to the monitor's work area in that one case. Normal windows stay fully frameless.
                if (IsZoomed(msg->hwnd)) {
                    auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
                    MONITORINFO mi;
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfo(MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                        params->rgrc[0] = mi.rcWork;
                        *result = WVR_REDRAW;
                        return true;
                    }
                }
                *result = 0;  // client area covers the whole window: no drawn frame/title bar
                return true;
            }
            break;
        case WM_NCHITTEST: {
            // GET_X_LPARAM gives physical pixels; Qt works in logical ones.
            const qreal dpr = devicePixelRatioF();
            const QPoint screenPh(GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam));
            const QPoint screenLg(qRound(screenPh.x() / dpr), qRound(screenPh.y() / dpr));
            const QRect r = geometry();  // logical, screen coordinates
            if (!isMaximized()) {
                const int border = 6;
                const bool left = screenLg.x() < r.left() + border;
                const bool right = screenLg.x() > r.right() - border;
                const bool top = screenLg.y() < r.top() + border;
                const bool bottom = screenLg.y() > r.bottom() - border;
                if (top && left) { *result = HTTOPLEFT; return true; }
                if (top && right) { *result = HTTOPRIGHT; return true; }
                if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
                if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
                if (left) { *result = HTLEFT; return true; }
                if (right) { *result = HTRIGHT; return true; }
                if (top) { *result = HTTOP; return true; }
                if (bottom) { *result = HTBOTTOM; return true; }
            }
            // The header band acts as the caption: native drag, double-click maximise, Aero snap.
            const QPoint local = mapFromGlobal(screenLg);
            if (m_headerBar && local.y() >= 0 && local.y() < m_headerBar->height()) {
                QWidget *w = childAt(local);
                if (!qobject_cast<QAbstractButton *>(w) && !qobject_cast<QComboBox *>(w)) {
                    *result = HTCAPTION;
                    return true;
                }
            }
            break;
        }
        case WM_GETMINMAXINFO: {
            // Without a non-client frame Windows would size a maximised window to the whole screen.
            auto *mmi = reinterpret_cast<MINMAXINFO *>(msg->lParam);
            // A frameless window has no native minimum size: enforce ours so neither resize path
            // (size grip, native edge drag) can push the tab column out of view.
            const qreal dpr = devicePixelRatioF();
            if (minimumWidth() > 0)
                mmi->ptMinTrackSize.x = qMax<LONG>(mmi->ptMinTrackSize.x,
                                                   qRound(minimumWidth() * dpr));
            if (minimumHeight() > 0)
                mmi->ptMinTrackSize.y = qMax<LONG>(mmi->ptMinTrackSize.y,
                                                   qRound(minimumHeight() * dpr));
            MONITORINFO mi;
            mi.cbSize = sizeof(mi);
            const HMONITOR mon = MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
            if (GetMonitorInfo(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                return true;
            }
            break;
        }
        default:
            break;
        }
    }
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::showAbout()
{
    // The build stamp is what tells a copied exe apart from the one that was just built - "I do not
    // see the change" is usually an older copy in another folder. It is generated before every
    // build (tools/write_build_stamp.cmake), not the compile time of this file.
    QString text = QStringLiteral("<b>ZeenkoVNA %1</b><br>").arg(QString::fromLatin1(APP_VERSION));
    text += trx(QStringLiteral("Vector network analyser for the nanoVNA, LiteVNA and LibreVNA families."));
    text += QStringLiteral("<br><br><b>%1</b><ul>").arg(trx(QStringLiteral("Supported devices")));
    for (const char *device : {"nanoVNA-H / nanoVNA-H4 (USB serial, 101 / 401 points)",
                               "LiteVNA (USB, binary protocol, up to 6.3 GHz)",
                               "LibreVNA (USB, two-port S11/S21/S12/S22, 12-term calibration)",
                               "LibreCAL (electronic-calibration module)"})
        text += QStringLiteral("<li>%1</li>").arg(trx(QString::fromLatin1(device)));
    text += QStringLiteral("</ul>");
    text += QStringLiteral("<b>%1</b><br>%2<br><br>")
                .arg(trx(QStringLiteral("Calibration")),
                     trx(QStringLiteral("SOL / SOLT, 12-term two-port SOLT, electronic calibration with a "
                                        "LibreCAL module, port extension, one slot set per device family.")));
    text += QStringLiteral("<b>%1</b><br>%2<br><br>")
                .arg(trx(QStringLiteral("Firmware update")),
                     trx(QStringLiteral("STM32 DFU (nanoVNA), serial bootloader (LiteVNA), .vnafw (LibreVNA); "
                                        "the device restarts into the new firmware when the update is done.")));
    text += trx(QStringLiteral("Device protocols and algorithms ported from DiSlord/NanoVNA-App and WebVNA."));
    text += QStringLiteral("<br>GPL-3.0-or-later · Qt 6 (LGPL-3) · QCustomPlot 2.1.1 (GPL)<br>");
    text += trx(QStringLiteral("Zeenko reserves all rights to the trademarks and patents mentioned in this software."));
    text += QStringLiteral("<br>");
    text += trx(QStringLiteral("Zeenko, LiteVNA, LibreVNA and LibreCAL are trademarks of Zeenko."));
    text += QStringLiteral("<br>");
    text += trx(QStringLiteral("nanoVNA-H and nanoVNA-H4 are vector network analysers developed by Zeenko."));
    text += QStringLiteral("<br><br>");
    text += trArgs(QStringLiteral("Build {0}"), {QString::fromLatin1(vnaBuildStamp())});
    text += QStringLiteral("<br>zeenko.tech");
    QMessageBox::about(this, trx(QStringLiteral("About ZeenkoVNA")), text);
}

// WebVNA-style header bar (replaces the menu bar): logo, device state, cal badge, sweep controls
// and a ☰button that holds the old menus.
void MainWindow::buildToolbar()
{
    QToolBar *tb = addToolBar(QStringLiteral("Header"));
    tb->setObjectName(QStringLiteral("headerBar"));
    m_headerBar = tb;
    tb->setMovable(false);
    tb->setFloatable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextOnly);

    // Zeenko.tech logo; drop res/zeenko-logo.png in to use the real artwork.
    m_logoBtn = new QToolButton(tb);
    m_logoBtn->setObjectName(QStringLiteral("logoBtn"));
    m_logoBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    if (QFile::exists(QStringLiteral("res/zeenko-logo.png"))) {
        m_logoBtn->setIcon(QIcon(QStringLiteral("res/zeenko-logo.png")));
        m_logoBtn->setIconSize(QSize(84, 22));
        m_logoBtn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    } else {
        m_logoBtn->setText(QStringLiteral("ZeenkoVNA"));
    }
    m_logoBtn->setToolTip(QStringLiteral("About ZeenkoVNA"));
    m_logoBtn->setCursor(Qt::PointingHandCursor);

    connect(m_logoBtn, &QToolButton::clicked, this, &MainWindow::showAbout);
    m_logoAction = tb->addWidget(m_logoBtn);

    m_headerState = new QLabel(QStringLiteral("Not connected"), tb);
    m_headerState->setObjectName(QStringLiteral("headerState"));
    m_headerStateAction = tb->addWidget(m_headerState);

    // Connect / Simulator, like WebVNA's toolbar: Connect turns into Disconnect once a link is up.
    m_headerConnect = new QPushButton(QStringLiteral("Connect"), tb);
    m_headerConnect->setObjectName(QStringLiteral("primaryBtn"));
    m_headerConnect->setToolTip(QStringLiteral("Open the selected port"));
    connect(m_headerConnect, &QPushButton::clicked, this, &MainWindow::toggleConnect);
    m_headerConnectAction = tb->addWidget(m_headerConnect);

    m_headerSim = new QPushButton(QStringLiteral("Simulator"), tb);
    m_headerSim->setToolTip(QStringLiteral("Connect the built-in simulator (no hardware)"));
    connect(m_headerSim, &QPushButton::clicked, this, &MainWindow::connectSimulator);
    m_headerSimAction = tb->addWidget(m_headerSim);

    // Sweep / Run sit right next to Connect and only exist while a link is up (WebVNA's toolbar).
    m_headerSweep = new QPushButton(QStringLiteral("Sweep"), tb);
    m_headerSweep->setObjectName(QStringLiteral("primaryBtn"));
    m_headerSweep->setToolTip(QStringLiteral("Start one sweep (Space)"));
    connect(m_headerSweep, &QPushButton::clicked, this, &MainWindow::sweepOnce);
    m_headerSweepAction = tb->addWidget(m_headerSweep);

    m_headerRun = new QPushButton(QStringLiteral("Run"), tb);
    m_headerRun->setCheckable(true);
    m_headerRun->setToolTip(QStringLiteral("Continuous sweep (R)"));
    connect(m_headerRun, &QPushButton::clicked, this, &MainWindow::toggleContinuous);
    connect(m_headerRun, &QPushButton::toggled, this, [this](bool on) {
        setKeyText(m_headerRun, on ? QStringLiteral("Stop") : QStringLiteral("Run"));
    });
    m_headerRunAction = tb->addWidget(m_headerRun);

    // Nothing is connected yet: the two sweep controls only appear once a link is up.
    m_headerSweep->setVisible(false);
    m_headerSweepAction->setVisible(false);
    m_headerRun->setVisible(false);
    m_headerRunAction->setVisible(false);

    m_headerInfo = new QLabel(tb);
    m_headerInfo->setObjectName(QStringLiteral("headerInfo"));
    m_headerInfoAction = tb->addWidget(m_headerInfo);

    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);

    m_headerCal = new QPushButton(QStringLiteral("RAW"), tb);
    m_headerCal->setObjectName(QStringLiteral("headerBadge"));
    m_headerCal->setCursor(Qt::PointingHandCursor);
    m_headerCal->setToolTip(QStringLiteral("Calibration state — click to open the Calibrate panel"));
    m_headerCal->setStyleSheet(QStringLiteral("QPushButton { background:transparent; border:none;"
                                              " color:#ffcc66; font-weight:700; padding:0px 6px; }"
                                              "QPushButton:hover { text-decoration:underline; }"));
    connect(m_headerCal, &QPushButton::clicked, this, [this] {
        if (!m_tabCalibrate)
            return;
        if (m_tabCalibrate->isChecked()) {
            m_tabCalibrate->click();  // close it, like the tab itself
        } else {
            m_tabCalibrate->click();
        }
    });
    m_headerCalAction = tb->addWidget(m_headerCal);

    // UI selects, like WebVNA's toolbar (Theme / Language): right of Run, before the menu button.
    m_statusTheme = new QComboBox(tb);
    m_statusTheme->setObjectName(QStringLiteral("headerCombo"));
    m_statusTheme->setToolTip(QStringLiteral("Theme"));
    m_statusTheme->setFocusPolicy(Qt::NoFocus);
    m_statusTheme->setMinimumContentsLength(6);
    m_statusTheme->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_statusTheme->setMaximumWidth(132);
    for (Theme t : {Theme::Auto, Theme::Light, Theme::Dark})
        m_statusTheme->addItem(themeName(t), themeSettingName(t));
    m_statusThemeAction = tb->addWidget(m_statusTheme);

    m_statusLang = new QComboBox(tb);
    m_statusLang->setObjectName(QStringLiteral("headerCombo"));
    m_statusLang->setToolTip(QStringLiteral("Language"));
    m_statusLang->setFocusPolicy(Qt::NoFocus);
    m_statusLang->setMinimumContentsLength(6);
    m_statusLang->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_statusLang->setMaximumWidth(132);
    populateLanguageCombo(m_statusLang);
    m_statusLangAction = tb->addWidget(m_statusLang);

    connect(m_statusLang, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_statusLang)
            setUiLanguage(m_statusLang->itemData(idx).toString());
    });
    connect(m_statusTheme, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_statusTheme)
            setUiThemeChoice(themeFromName(m_statusTheme->itemData(idx).toString()));
    });

    m_headerMenu = new QToolButton(tb);
    m_headerMenu->setObjectName(QStringLiteral("headerMenuBtn"));
    m_headerMenu->setText(QStringLiteral("☰"));
    m_headerMenu->setPopupMode(QToolButton::InstantPopup);
    m_headerMenu->setToolTip(QStringLiteral("Menu"));
    if (m_hamburger)
        m_headerMenu->setMenu(m_hamburger);
    m_headerMenuAction = tb->addWidget(m_headerMenu);

    // Frameless window: the header doubles as the title bar, so it also carries the window buttons.
    auto winBtn = [tb](const QString &text, const QString &tip) {
        auto *b = new QToolButton(tb);
        b->setText(text);
        b->setToolTip(tip);
        b->setCursor(Qt::ArrowCursor);
        b->setObjectName(QStringLiteral("winBtn"));   // themed by the style sheet
        return b;
    };
    m_winMin = winBtn(QStringLiteral("—"), QStringLiteral("Minimise"));
    m_winMax = winBtn(QStringLiteral("▢"), QStringLiteral("Maximise / restore"));
    m_winClose = winBtn(QStringLiteral("✕"), QStringLiteral("Close"));
    m_winClose->setObjectName(QStringLiteral("winClose"));
    connect(m_winMin, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(m_winMax, &QToolButton::clicked, this, &MainWindow::toggleWindowMaximized);
    connect(m_winClose, &QToolButton::clicked, this, &QWidget::close);
    tb->addWidget(m_winMin);
    tb->addWidget(m_winMax);
    tb->addWidget(m_winClose);

    // Everything above may be hidden when the window gets narrow - in this order, so the informative
    // and decorative items go first while the window controls above never do.
    m_headerHideOrder = {
        {m_headerInfo, m_headerInfoAction},
        {m_headerState, m_headerStateAction},
        {m_logoBtn, m_logoAction},
        {m_statusTheme, m_statusThemeAction},
        {m_statusLang, m_statusLangAction},
        {m_headerCal, m_headerCalAction},
        {m_headerSweep, m_headerSweepAction},
        {m_headerRun, m_headerRunAction},
        {m_headerConnect, m_headerConnectAction},
        {m_headerMenu, m_headerMenuAction},
    };

    // Drag the header to move the frameless window; double-click toggles maximise.
    tb->installEventFilter(this);
    if (m_headerState)
        m_headerState->installEventFilter(this);
    if (m_logoBtn)
        m_logoBtn->installEventFilter(this);
    // Bottom-right resize corner (a frameless window has no system borders).
    m_sizeGrip = new QSizeGrip(this);
    m_sizeGrip->resize(16, 16);
    m_sizeGrip->raise();
}

namespace {
// The right-hand tab column: every tab prefers the established 54 px row but may shrink down to
// kTabButtonMinHeight when the window is too short. The window's minimum height follows from that
// floor, so the column is never cut off and the window cannot be dragged smaller than it needs.
class TabButton : public QPushButton {
public:
    explicit TabButton(const QString &text, QWidget *parent) : QPushButton(text, parent) {}
    QSize sizeHint() const override
    {
        QSize s = QPushButton::sizeHint();
        s.setHeight(qMax(s.height(), kTabButtonHeight));
        return s;
    }
};

// Frameless tool windows need their own title bar; this one moves the window when dragged.
class PanelTitleBar : public QWidget {
public:
    explicit PanelTitleBar(QWidget *parent) : QWidget(parent) {}
protected:
    void mousePressEvent(QMouseEvent *e) override
    {
        m_off = e->globalPosition().toPoint() - window()->frameGeometry().topLeft();
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (e->buttons() & Qt::LeftButton)
            window()->move(e->globalPosition().toPoint() - m_off);
    }
private:
    QPoint m_off;
};

QWidget *makePanelTitleBar(QDialog *dlg, const QString &title)
{
    auto *bar = new PanelTitleBar(dlg);
    bar->setObjectName(QStringLiteral("panelTitleBar"));
    bar->setFixedHeight(26);

    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 0, 4, 0);
    h->setSpacing(4);
    auto *label = new QLabel(title, bar);
    label->setObjectName(QStringLiteral("panelTitleBar"));
    h->addWidget(label, 1);
    auto *close = new QToolButton(bar);
    close->setText(QStringLiteral("✕"));
    close->setToolTip(QStringLiteral("Close"));
    close->setObjectName(QStringLiteral("panelTitleClose"));
    h->addWidget(close);
    QObject::connect(close, &QToolButton::clicked, dlg, &QDialog::close);
    return bar;
}
} // namespace

QWidget *MainWindow::buildSidePanel()
{
    auto *panel = new QWidget(this);
    auto *v = new QVBoxLayout(panel);
    QVBoxLayout *deembeddingLayout = nullptr;
    QWidget *deembeddingContent = nullptr;
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(8);

    auto addSection = [&](const QString &title, QWidget **titleBarOut = nullptr, int initialWidth = 400) -> QVBoxLayout * {
        auto *dlg = new QDialog(this);
        dlg->setWindowTitle(title);
        dlg->setModal(false);
        dlg->setWindowFlag(Qt::Tool, true);
        dlg->setWindowFlag(Qt::FramelessWindowHint, true);  // our own title bar, like the header
        dlg->setAttribute(Qt::WA_DeleteOnClose, false);
        dlg->resize(initialWidth, 560);
        auto *dlgLayout = new QVBoxLayout(dlg);
        dlgLayout->setContentsMargins(0, 0, 0, 0);
        dlgLayout->setSpacing(0);
        auto *titleBar = makePanelTitleBar(dlg, title);
        dlgLayout->addWidget(titleBar);
        if (titleBarOut)
            *titleBarOut = titleBar;
        dlg->setProperty("vnaChrome", true);   // same style sheet as the main window
        dlg->setStyleSheet(qApp->styleSheet());
        auto *scroll = new QScrollArea(dlg);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget(scroll);
        auto *g = new QVBoxLayout(content);
        g->setContentsMargins(4, 4, 4, 4);
        g->setSpacing(4);
        scroll->setWidget(content);
        dlgLayout->addWidget(scroll);
        // Chrome last, so it sits on top of the scroll area: a 1 px outline around the whole panel
        // (title bar included), the same one the main window draws.
        auto *panelFrame = new WindowFrameOverlay(dlg, 2);
        panelFrame->setGeometry(dlg->rect());
        panelFrame->raise();
        dlg->installEventFilter(new PanelResizeWatch(dlg));
        auto *btn = new TabButton(title, panel);
        btn->setObjectName(QStringLiteral("bigButton"));
        // Shrinkable row: preferred 54 px, never below kTabButtonMinHeight (that floor is what the
        // window's minimum height is derived from).
        btn->setMinimumHeight(kTabButtonMinHeight);
        btn->setMaximumHeight(kTabButtonHeight);
        btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
        btn->setCheckable(true);
        m_panelPanels << qMakePair(btn, dlg);
        // The header's calibration badge opens this panel.
        if (title == QLatin1String("Calibrate"))
            m_tabCalibrate = btn;
        connect(btn, &QPushButton::clicked, dlg, [this, dlg, btn, panel] {
            const bool show = !dlg->isVisible();
            // WebVNA's tabs are exclusive: opening one panel closes the others.
            for (const auto &pp : m_panelPanels) {
                const bool self = (pp.second == dlg);
                if (show && !self)
                    pp.second->hide();
                pp.first->setChecked(show && self);
            }
            if (show) {
                // Enter in a spin box must only commit the edit. These panels are QDialogs, so
                // Enter would also click their default button — the first QPushButton added, which
                // in the Stimulus panel is "Span ×2": typing a span and pressing Enter doubled it.
                for (QAbstractButton *b : dlg->findChildren<QAbstractButton *>())
                    if (auto *pb = qobject_cast<QPushButton *>(b))
                        pb->setAutoDefault(false);
                // Pop up beside the right-hand sidebar, aligned with the button.
                const QPoint btnPos = btn->mapToGlobal(QPoint(0, 0));
                const int sidebarLeft = panel->mapToGlobal(QPoint(0, 0)).x();
                const QRect avail = btn->screen() ? btn->screen()->availableGeometry() : QRect(0, 0, 1920, 1080);
                int x = sidebarLeft - dlg->width() - 6;
                if (x < avail.left())
                    x = avail.left();
                int y = btnPos.y();
                if (y + dlg->height() > avail.bottom())
                    y = avail.bottom() - dlg->height();
                if (y < avail.top())
                    y = avail.top();
                dlg->move(x, y);
            }
            dlg->setVisible(show);
        });
        v->addWidget(btn);
        return g;
    };

    // --- Device ---
    {
        auto *g = addSection(QStringLiteral("Device"));
        m_portCombo = new QComboBox(panel);
        m_portCombo->setMinimumWidth(140);
        auto *portRow = new QHBoxLayout();
        portRow->addWidget(new QLabel(QStringLiteral("Port"), panel));
        portRow->addWidget(m_portCombo, 1);
        auto *refreshBtn = new QPushButton(QStringLiteral("Refresh"), panel);
        portRow->addWidget(refreshBtn);
        g->addLayout(portRow);
        connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshPorts);

        m_connectButton = new QPushButton(QStringLiteral("Connect"), panel);
        m_connectButton->setCheckable(true);
        g->addWidget(m_connectButton);

        // A per-profile Device option: when the link comes up, start the continuous sweep (LibreVNA
        // defaults on, nanoVNA/LiteVNA off). It is stored with the rest of the profile settings.
        m_startContinuousCheck = new QCheckBox(QStringLiteral("Run continuously after connecting"), panel);
        m_startContinuousCheck->setToolTip(QStringLiteral("Start the continuous sweep automatically when the device connects"));
        g->addWidget(m_startContinuousCheck);

        // The simulator and everything that only makes sense for it (the simulated DUT, the two-port
        // demo, replaying a Touchstone file) lives in one row that disappears as soon as a real
        // instrument is connected - see syncDeviceControls().
        m_simRow = new QWidget(panel);
        auto *simRow = new QHBoxLayout(m_simRow);
        simRow->setContentsMargins(0, 0, 0, 0);
        m_simButton = new QPushButton(QStringLiteral("Simulator"), m_simRow);
        m_dutCombo = new QComboBox(m_simRow);
        for (const DutDef &d : dutDefs())
            m_dutCombo->addItem(d.label, QVariant::fromValue(int(d.id)));
        simRow->addWidget(m_simButton);
        simRow->addWidget(m_dutCombo, 1);
        g->addWidget(m_simRow);
        m_twoPortDemoBtn = new QPushButton(QStringLiteral("LibreVNA demo"), panel);
        g->addWidget(m_twoPortDemoBtn);
        connect(m_twoPortDemoBtn, &QPushButton::clicked, this, [this] { connectDemo(true); });

        m_simFileBtn = new QPushButton(QStringLiteral("Import .s1p/.s2p (simulator)"), panel);
        m_simFileBtn->setToolTip(QStringLiteral("Replay a measured Touchstone file as the simulated DUT"));
        g->addWidget(m_simFileBtn);
        m_simFileLabel = new QLabel(panel);
        m_simFileLabel->setObjectName(QStringLiteral("dimLabel"));
        m_simFileLabel->setWordWrap(true);
        m_simFileLabel->setVisible(false);   // only after a file was imported
        g->addWidget(m_simFileLabel);
        connect(m_simFileBtn, &QPushButton::clicked, this, [this] {
            if (!m_dev || !m_dev->isSimulator()) {
                QMessageBox::information(this, trx(QStringLiteral("Import DUT file")),
                                         trx(QStringLiteral("Connect the simulator first (Device panel), then "
                                                            "import the file here.")));
                return;
            }
            const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Import DUT file")),
                                                              QString(),
                                                              QStringLiteral("Touchstone (*.s1p *.s2p)"));
            if (!path.isEmpty())
                importSimulatorFile(path);
        });

        // Firmware update: the bootloader has no serial port, so the entry sits next to the port
        // list. It is only shown while nothing is connected (or with a nanoVNA); the panel itself
        // reports the connected device, so there is no separate DFU counter line.
        m_dfuButton = new QPushButton(QStringLiteral("Firmware update (DFU)..."), panel);
        m_dfuButton->setToolTip(QStringLiteral("Flash the bootloader of a VNA that is in DFU mode"));
        g->addWidget(m_dfuButton);
        connect(m_dfuButton, &QPushButton::clicked, this, &MainWindow::openFirmwareDialog);
        m_libreFlashButton = new QPushButton(QStringLiteral("LibreVNA firmware update…"), panel);
        m_libreFlashButton->setVisible(m_dev && m_dev->isLibreVna());
        g->addWidget(m_libreFlashButton);
        connect(m_libreFlashButton, &QPushButton::clicked, this, [this] {
            if (!m_dev || !m_dev->isLibreVna())
                return;
            if (m_continuous)
                toggleContinuous(false);
            openSerialFlashDialog();
        });

        m_deviceLabel = new QLabel(QStringLiteral("Not connected"), panel);
        m_deviceLabel->setWordWrap(true);
        g->addWidget(m_deviceLabel);

        m_infoLabel = new QLabel(panel);
        m_infoLabel->setWordWrap(true);
        m_infoLabel->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(m_infoLabel);

        m_statsLabel = new QLabel(panel);
        m_statsLabel->setWordWrap(true);
        m_statsLabel->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(m_statsLabel);

        auto *batRow = new QHBoxLayout();
        m_batteryBtn = new QPushButton(QStringLiteral("Read battery"), panel);
        m_batteryLabel = new QLabel(QStringLiteral("—"), panel);
        batRow->addWidget(m_batteryBtn);
        batRow->addWidget(m_batteryLabel, 1);
        g->addLayout(batRow);

        auto *shotBtn = new QPushButton(QStringLiteral("Screenshot"), panel);
        m_screenshotBtn = shotBtn;
        g->addWidget(shotBtn);
        // The capture runs on the device worker and comes back through screenshotReady(); a device
        // that answers a `capture` with a whole picture file spends seconds in serial timeouts, and
        // waiting for that on the UI thread froze the window (looked like a crash).
        connect(shotBtn, &QPushButton::clicked, this, [this, shotBtn] {
            if (!m_dev || !m_dev->isOpen())
                return;
            shotBtn->setEnabled(false);
            m_deviceLabel->setText(trx(QStringLiteral("Capturing the device screen...")));
            m_dev->requestScreenshot();
        });
        connect(m_dev, &DeviceService::screenshotReady, this,
                [this, shotBtn](const Screenshot &s, const QString &error) {
                    shotBtn->setEnabled(true);
                    if (s.width <= 0) {
                        m_deviceLabel->setText(error.isEmpty() ? trx(QStringLiteral("Screenshot not supported"))
                                                               : trx(error));
                        return;
                    }
                    m_deviceLabel->clear();
                    QImage img(reinterpret_cast<const uchar *>(s.rgb.constData()), s.width, s.height, s.width * 3, QImage::Format_RGB888);
                    QDialog dlg(this);
                    dlg.setWindowTitle(QStringLiteral("Device screenshot"));
                    auto *v = new QVBoxLayout(&dlg);
                    auto *lbl = new QLabel(&dlg);
                    lbl->setPixmap(QPixmap::fromImage(img));
                    v->addWidget(lbl);
                    auto *save = new QPushButton(QStringLiteral("Save PNG..."), &dlg);
                    v->addWidget(save);
                    connect(save, &QPushButton::clicked, &dlg, [&img, this] {
                        const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Save screenshot")),
                                                                          QStringLiteral("screenshot.png"),
                                                                          QStringLiteral("PNG (*.png)"));
                        if (!path.isEmpty())
                            img.save(path, "PNG");
                    });
                    dlg.exec();
                });

        auto *clockBtn = new QPushButton(QStringLiteral("Set clock"), panel);
        m_clockBtn = clockBtn;
        g->addWidget(clockBtn);
        connect(clockBtn, &QPushButton::clicked, this, [this] {
            if (!m_dev || !m_dev->isOpen())
                return;
            QString err;
            if (!m_dev->setClock(QDateTime::currentSecsSinceEpoch(), &err))
                m_deviceLabel->setText(err.isEmpty() ? trx(QStringLiteral("Set clock not supported")) : trx(err));
            else
                m_deviceLabel->setText(trx(QStringLiteral("Clock set")));
        });

        // Device-specific instrument controls (the reference implementation device panel): a nanoVNA has one IF bandwidth
        // and a single power level, a LiteVNA has IF averaging plus separate low/high band power and
        // the channel mode. Each row is a widget so the whole line can disappear, not just the combo.
        auto makeRow = [&](const QString &text, QComboBox **combo) -> QWidget * {
            auto *row = new QWidget(panel);
            auto *lay = new QHBoxLayout(row);
            lay->setContentsMargins(0, 0, 0, 0);
            auto *label = new QLabel(text, row);
            lay->addWidget(label);
            *combo = new QComboBox(row);
            lay->addWidget(*combo, 1);
            g->addWidget(row);
            return row;
        };

        m_ifAvgRow = makeRow(QStringLiteral("IF averaging"), &m_ifAvgCombo);
        for (int n : {1, 2, 4, 8, 16, 32, 64, 80})
            m_ifAvgCombo->addItem(QStringLiteral("%1×").arg(n), n);

        m_ifBwRow = makeRow(QStringLiteral("IF bandwidth"), &m_ifBwCombo);
        m_ifBwCombo->setToolTip(QStringLiteral("nanoVNA IF bandwidth (firmware menu entries)"));

        m_nanoPowerRow = makeRow(QStringLiteral("Power"), &m_nanoPowerCombo);
        m_nanoPowerCombo->addItem(QStringLiteral("Auto"), 255);   // firmware decides (Si5351A AGC)
        for (int p = 0; p < 4; ++p)
            m_nanoPowerCombo->addItem(p == 3 ? QStringLiteral("3 (max)") : QString::number(p), p);

        m_powerLfRow = makeRow(QStringLiteral("Power <100 MHz"), &m_powerLfCombo);
        for (int p = 0; p < 4; ++p)
            m_powerLfCombo->addItem(QString::number(p), p);
        m_powerLfCombo->setCurrentIndex(1);

        m_powerHfRow = makeRow(QStringLiteral("Power >100 MHz"), &m_powerHfCombo);
        for (int p = 0; p < 4; ++p)
            m_powerHfCombo->addItem(QString::number(p), p);
        m_powerHfCombo->setCurrentIndex(3);

        m_channelsRow = makeRow(QStringLiteral("Channels"), &m_channelsCombo);
        m_channelsCombo->addItem(QStringLiteral("S11 + S21"), 0);
        m_channelsCombo->addItem(QStringLiteral("S11 only"), 1);
        m_channelsCombo->addItem(QStringLiteral("S21 only"), 2);

        m_librePowerRow = [&]() {
            auto *row = new QWidget(panel);
            auto *lay = new QHBoxLayout(row);
            lay->setContentsMargins(0, 0, 0, 0);
            lay->addWidget(new QLabel(QStringLiteral("Power (dBm)"), row));
            m_librePowerSpin = new QDoubleSpinBox(row);
            lay->addWidget(m_librePowerSpin, 1);
            g->addWidget(row);
            return row;
        }();
        m_librePowerSpin->setRange(-327.68, 327.67);
        m_librePowerSpin->setDecimals(2);
        m_librePowerSpin->setSingleStep(0.25);
        m_librePowerSpin->setValue(-10.0);
        m_libreIfBwRow = makeRow(QStringLiteral("IF bandwidth (Hz)"), &m_libreIfBwCombo);
        m_libreIfBwCombo->addItem(fmtHz(1000), 1000);
        connect(m_librePowerSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double dbm) { if (m_dev && m_dev->isLibreVna()) m_dev->setLibrePowerDbm(dbm); });
        connect(m_libreIfBwCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int idx) { if (m_dev && m_dev->isLibreVna() && idx >= 0) m_dev->setIfBandwidth(m_libreIfBwCombo->currentData().toInt()); });

        connect(m_powerLfCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            m_dev->setPower(m_powerLfCombo->currentData().toInt(), m_powerHfCombo->currentData().toInt());
        });
        connect(m_powerHfCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            m_dev->setPower(m_powerLfCombo->currentData().toInt(), m_powerHfCombo->currentData().toInt());
        });
        connect(m_channelsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            m_dev->setChannels(m_channelsCombo->currentData().toInt());
        });
        connect(m_nanoPowerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_dev && m_dev->isOpen())
                m_dev->setPowerLevel(m_nanoPowerCombo->currentData().toInt());
        });

        connect(m_batteryBtn, &QPushButton::clicked, this, [this] {
            if (m_dev && m_dev->isOpen())
                m_batteryLabel->setText(QStringLiteral("%1 V").arg(m_dev->readVbat(), 0, 'f', 3));
        });
        connect(m_ifAvgCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_dev && m_dev->isOpen())
                m_dev->setAverage(m_ifAvgCombo->currentData().toInt());
        });
        connect(m_ifBwCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_dev && m_dev->isOpen() && m_ifBwCombo->currentData().toInt() > 0)
                m_dev->setIfBandwidth(m_ifBwCombo->currentData().toInt());
        });

        // Diagnostics (WebVNA DevicePanel): log dock + hex comms monitor.
        auto *diagHdr = new QLabel(QStringLiteral("Diagnostics"), panel);
        diagHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(diagHdr);
        m_showLogCheck = new QCheckBox(QStringLiteral("Show log"), panel);
        g->addWidget(m_showLogCheck);
        m_commsCheck = new QCheckBox(QStringLiteral("Comms monitor (hex log of every transfer)"), panel);
        m_commsCheck->setToolTip(QStringLiteral("Log every serial transfer as hex bytes in the log dock"));
        g->addWidget(m_commsCheck);
        connect(m_showLogCheck, &QCheckBox::toggled, this, [this](bool on) {
            if (m_logPanel) {
                m_logPanel->setVisible(on);
                if (on)
                    m_logPanel->raise();
            }
        });
        connect(m_commsCheck, &QCheckBox::toggled, this, [this](bool on) {
            setCommsMonitor(on);
            logLine(LogLevel::Info, on ? QStringLiteral("Comms monitor on") : QStringLiteral("Comms monitor off"));
        });
        syncDeviceControls();
        g->addStretch(1);   // controls stay at the top; the section scrolls
}

    // --- Stimulus ---
    {
        QWidget *stimulusTitleBar = nullptr;
        auto *g = addSection(QStringLiteral("Stimulus"), &stimulusTitleBar);

        // The segmented-sweep switch lives in the panel's title bar, at its top-right corner.
        m_segmentedCheck = new QCheckBox(QStringLiteral("Segmented sweep"), stimulusTitleBar);
        m_segmentedCheck->setToolTip(QStringLiteral("Define up to 9 sweep segments, each with its own start/stop and points"));
        if (auto *barLayout = qobject_cast<QHBoxLayout *>(stimulusTitleBar->layout()))
            barLayout->insertWidget(barLayout->count() - 1, m_segmentedCheck);
        connect(m_segmentedCheck, &QCheckBox::toggled, this, [this](bool on) {
            m_segmentedSweep = on;
            if (on && m_segments.isEmpty())
                m_segments.append(defaultSegment());
            if (on)
                rebuildSegmentRows();
            syncStimulusModeUI();
            enforceSegmentedDeviceCal();
            stimulusPlanChanged(!on);
            if (m_continuous && m_timer)
                m_timer->start(0);
            scheduleSessionSave();
        });

        m_stimFreqBox = new QWidget(panel);
        auto *freqBoxLayout = new QVBoxLayout(m_stimFreqBox);
        freqBoxLayout->setContentsMargins(0, 0, 0, 0);
        freqBoxLayout->setSpacing(4);

        auto *freqHdr = new QLabel(QStringLiteral("Frequency"), m_stimFreqBox);
        freqHdr->setObjectName(QStringLiteral("subHeader"));
        freqBoxLayout->addWidget(freqHdr);
        auto *freqGrid = new QGridLayout();
        freqGrid->setHorizontalSpacing(6);
        freqGrid->setVerticalSpacing(2);
        auto addFreq = [&](const QString &label, int row, QDoubleSpinBox **out) {
            auto *lab = new QLabel(label, m_stimFreqBox);
            auto *sp = new QDoubleSpinBox(m_stimFreqBox);
            sp->setRange(stimMinHz() / 1e6, stimMaxHz() / 1e6);
            sp->setDecimals(6);
            sp->setMinimumWidth(90);
            // Commit on Enter / focus-out only: firing per keystroke made the other fields
            // re-derive and overwrite the text while it was still being typed (continuous sweep).
            sp->setKeyboardTracking(false);
            freqGrid->addWidget(lab, row, 0);
            freqGrid->addWidget(sp, row, 1);
            *out = sp;
        };
        addFreq(QStringLiteral("Start (MHz)"), 0, &m_startSpin);
        addFreq(QStringLiteral("Stop (MHz)"), 1, &m_stopSpin);
        addFreq(QStringLiteral("Center (MHz)"), 2, &m_centerSpin);
        addFreq(QStringLiteral("Span (MHz)"), 3, &m_spanSpin);
        m_spanSpin->setMinimum(0.0);   // span 0 = zero span (CW), so 0 must be allowed
        // WebVNA defaults: 10 MHz – 900 MHz, 201 points, linear, CW 435 MHz, no software averaging.
        const AppSettings d0 = defaultAppSettings();
        m_startSpin->setValue(d0.startMHz);
        m_stopSpin->setValue(d0.stopMHz);
        m_centerSpin->setValue(455.0);
        m_spanSpin->setValue(890.0);
        freqBoxLayout->addLayout(freqGrid);

        m_stimHint = new QLabel(m_stimFreqBox);
        m_stimHint->setObjectName(QStringLiteral("hint"));
        m_stimHint->setWordWrap(true);
        freqBoxLayout->addWidget(m_stimHint);
        m_spliceHint = new QLabel(m_stimFreqBox);
        m_spliceHint->setObjectName(QStringLiteral("warnLabel"));
        m_spliceHint->setWordWrap(true);
        m_spliceHint->setVisible(false);
        freqBoxLayout->addWidget(m_spliceHint);

        auto *zoomRow = new QHBoxLayout();
        auto *span2 = new QPushButton(QStringLiteral("Span \u00d72"), m_stimFreqBox);
        auto *spanHalf = new QPushButton(QStringLiteral("Span /2"), m_stimFreqBox);
        auto *shiftL = new QPushButton(QStringLiteral("\u25c0"), m_stimFreqBox);
        auto *shiftR = new QPushButton(QStringLiteral("\u25b6"), m_stimFreqBox);
        zoomRow->addWidget(span2);
        zoomRow->addWidget(spanHalf);
        zoomRow->addWidget(shiftL);
        zoomRow->addWidget(shiftR);
        freqBoxLayout->addLayout(zoomRow);
        g->addWidget(m_stimFreqBox);

        // Segmented-sweep editor, shown in place of the normal Frequency controls.
        m_segmentBox = new QWidget(panel);
        auto *segmentLayout = new QVBoxLayout(m_segmentBox);
        segmentLayout->setContentsMargins(0, 0, 0, 0);
        segmentLayout->setSpacing(4);
        m_segmentGrid = new QGridLayout();
        m_segmentGrid->setHorizontalSpacing(4);
        m_segmentGrid->setVerticalSpacing(3);
        auto *numHdr = new QLabel(QStringLiteral("#"), m_segmentBox);
        auto *startHdr = new QLabel(QStringLiteral("Start (MHz)"), m_segmentBox);
        auto *stopHdr = new QLabel(QStringLiteral("Stop (MHz)"), m_segmentBox);
        auto *pointsHdr = new QLabel(QStringLiteral("Points"), m_segmentBox);
        for (QLabel *h : {numHdr, startHdr, stopHdr, pointsHdr}) {
            h->setObjectName(QStringLiteral("dimLabel"));
            h->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        }
        m_segmentGrid->addWidget(numHdr, 0, 0);
        m_segmentGrid->addWidget(startHdr, 0, 1);
        m_segmentGrid->addWidget(stopHdr, 0, 2);
        m_segmentGrid->addWidget(pointsHdr, 0, 3);
        segmentLayout->addLayout(m_segmentGrid);
        m_addSegmentBtn = new QPushButton(QStringLiteral("Add segment"), m_segmentBox);
        segmentLayout->addWidget(m_addSegmentBtn);
        m_segmentInfo = new QLabel(QStringLiteral("Up to 9 segments; each new segment defaults to 101 points."),
                                   m_segmentBox);
        m_segmentInfo->setObjectName(QStringLiteral("dimLabel"));
        m_segmentInfo->setWordWrap(true);
        segmentLayout->addWidget(m_segmentInfo);
        m_segmentStatus = new QLabel(m_segmentBox);
        m_segmentStatus->setWordWrap(true);
        segmentLayout->addWidget(m_segmentStatus);
        m_segmentBox->setVisible(false);
        g->addWidget(m_segmentBox);
        connect(m_addSegmentBtn, &QPushButton::clicked, this, &MainWindow::addSegment);

        auto *sweepHdr = new QLabel(QStringLiteral("Sweep"), panel);
        sweepHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(sweepHdr);
        auto *sweepGrid = new QGridLayout();
        sweepGrid->setHorizontalSpacing(6);
        sweepGrid->setVerticalSpacing(2);
        int sr = 0;
        m_pointsPreset = new QComboBox(panel);
        m_pointsSpin = new QSpinBox(panel);
        m_pointsSpin->setRange(2, 65535);
        m_pointsSpin->setValue(defaultAppSettings().points);
        auto *pointsLabel = new QLabel(QStringLiteral("Points"), panel);
        sweepGrid->addWidget(pointsLabel, sr, 0);
        sweepGrid->addWidget(m_pointsPreset, sr, 1);
        m_normalStimulusOnly << pointsLabel << m_pointsPreset;
        ++sr;
        auto *customPointsLabel = new QLabel(QStringLiteral("Custom points"), panel);
        sweepGrid->addWidget(customPointsLabel, sr, 0);
        sweepGrid->addWidget(m_pointsSpin, sr, 1);
        m_normalStimulusOnly << customPointsLabel << m_pointsSpin;
        ++sr;
        m_modeCombo = new QComboBox(panel);
        m_modeCombo->addItem(QStringLiteral("Linear"), 0);
        m_modeCombo->addItem(QStringLiteral("Logarithmic"), 1);
        m_modeCombo->addItem(QStringLiteral("CW (zero span)"), 2);
        auto *modeLabel = new QLabel(QStringLiteral("Mode"), panel);
        sweepGrid->addWidget(modeLabel, sr, 0);
        sweepGrid->addWidget(m_modeCombo, sr, 1);
        m_normalStimulusOnly << modeLabel << m_modeCombo;
        ++sr;
        m_averageCombo = new QComboBox(panel);
        for (int a : {1, 2, 4, 8, 16, 32})
            m_averageCombo->addItem(a == 1 ? QStringLiteral("Off") : QString::number(a), a);  // numbers need no translation
        sweepGrid->addWidget(new QLabel(QStringLiteral("Sweep averaging"), panel), sr, 0);
        sweepGrid->addWidget(m_averageCombo, sr, 1);
        ++sr;
        m_averageDiscard = new QSpinBox(panel);
        m_averageDiscard->setRange(0, 31);
        m_averageDiscard->setValue(0);
        m_averageDiscard->setEnabled(false);
        m_averageDiscard->setToolTip(QStringLiteral("Discard this many samples farthest from the mean at each frequency (requires averaging > 1)"));
        sweepGrid->addWidget(new QLabel(QStringLiteral("Discard outliers"), panel), sr, 0);
        sweepGrid->addWidget(m_averageDiscard, sr, 1);
        ++sr;
        connect(m_averageCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (!m_averageDiscard)
                return;
            const int avg = m_averageCombo ? std::max(1, m_averageCombo->currentData().toInt()) : 1;
            m_averageDiscard->setEnabled(avg > 1);
            if (m_averageDiscard->value() >= avg)
                m_averageDiscard->setValue(avg - 1);
        });
        m_accumMode = new QComboBox(panel);
        m_accumMode->addItem(QStringLiteral("Off"), int(SweepAccumulator::Mode::Off));
        m_accumMode->addItem(QStringLiteral("Average"), int(SweepAccumulator::Mode::Average));
        m_accumMode->addItem(QStringLiteral("Exponential"), int(SweepAccumulator::Mode::Exponential));
        m_accumMode->addItem(QStringLiteral("Min hold"), int(SweepAccumulator::Mode::MinHold));
        m_accumMode->addItem(QStringLiteral("Max hold"), int(SweepAccumulator::Mode::MaxHold));
        sweepGrid->addWidget(new QLabel(QStringLiteral("Display accumulation"), panel), sr, 0);
        sweepGrid->addWidget(m_accumMode, sr, 1);
        ++sr;
        m_accumDepth = new QSpinBox(panel);
        m_accumDepth->setRange(2, 256);
        m_accumDepth->setValue(8);
        m_accumDepth->setToolTip(QStringLiteral("Number of sweeps used by average/exponential and the hold modes"));
        sweepGrid->addWidget(new QLabel(QStringLiteral("Accumulation depth"), panel), sr, 0);
        sweepGrid->addWidget(m_accumDepth, sr, 1);
        ++sr;
        m_cwSpin = new QDoubleSpinBox(panel);
        m_cwSpin->setRange(stimMinHz() / 1e6, stimMaxHz() / 1e6);
        m_cwSpin->setDecimals(6);
        m_cwSpin->setKeyboardTracking(false);
        m_cwSpin->setValue(435.0);  // WebVNA default
        m_cwLabel = new QLabel(QStringLiteral("CW frequency"), panel);
        sweepGrid->addWidget(m_cwLabel, sr, 0);
        sweepGrid->addWidget(m_cwSpin, sr, 1);
        ++sr;
        g->addLayout(sweepGrid);
        m_accumResetBtn = new QPushButton(QStringLiteral("Restart accumulation"), panel);
        m_accumResetBtn->setToolTip(QStringLiteral("Throw away the running average/hold and start from the current sweep"));
        g->addWidget(m_accumResetBtn);
        m_cwLabel->setVisible(false);  // WebVNA only shows it in CW mode
        m_cwSpin->setVisible(false);

        m_logHint = new QLabel(QStringLiteral("The device sweeps linearly; log sweeps are made from short "
                                              "linear segments and take longer."),
                               panel);
        m_logHint->setWordWrap(true);
        m_logHint->setVisible(false);
        g->addWidget(m_logHint);

        auto *row = new QHBoxLayout();
        m_sweepButton = new QPushButton(QStringLiteral("Sweep"), panel);
        m_continuousButton = new QPushButton(QStringLiteral("Continuous"), panel);
        m_continuousButton->setCheckable(true);
        row->addWidget(m_sweepButton);
        row->addWidget(m_continuousButton);
        g->addLayout(row);

        m_stimBandBox = new QWidget(panel);
        auto *bandLayout = new QVBoxLayout(m_stimBandBox);
        bandLayout->setContentsMargins(0, 0, 0, 0);
        bandLayout->setSpacing(4);
        auto *bandHdr = new QLabel(QStringLiteral("Band presets"), m_stimBandBox);
        bandHdr->setObjectName(QStringLiteral("subHeader"));
        bandLayout->addWidget(bandHdr);
        // WebVNA StimulusPanel BANDS: amateur, ISM, GNSS and Wi-Fi presets plus HF and Full range.
        static const struct { const char *name; double lo, hi; bool exact; } kBands[] = {
            {"160 m", 1.8e6, 2.0e6, false}, {"80 m", 3.5e6, 4.0e6, false}, {"60 m", 5.3e6, 5.4e6, false},
            {"40 m", 7.0e6, 7.3e6, false}, {"30 m", 10.1e6, 10.15e6, false}, {"20 m", 14.0e6, 14.35e6, false},
            {"17 m", 18.068e6, 18.168e6, false}, {"15 m", 21.0e6, 21.45e6, false}, {"12 m", 24.89e6, 24.99e6, false},
            {"10 m", 28.0e6, 29.7e6, false}, {"6 m", 50e6, 54e6, false}, {"4 m", 70e6, 70.5e6, false},
            {"2 m", 144e6, 148e6, false}, {"1.25 m", 222e6, 225e6, false}, {"70 cm", 420e6, 450e6, false},
            {"LoRa / ISM 433", 433.05e6, 434.79e6, false}, {"ISM 868", 863e6, 870e6, false},
            {"ISM 915", 902e6, 928e6, false}, {"23 cm", 1240e6, 1300e6, false}, {"GPS L1", 1565e6, 1585e6, false},
            {"13 cm / Wi-Fi 2.4", 2300e6, 2500e6, false}, {"9 cm", 3300e6, 3500e6, false},
            {"Wi-Fi 5", 5150e6, 5850e6, false}, {"HF 1\u201330 MHz", 1e6, 30e6, false},
            {"Full range", 50e3, 6.3e9, true}};
        auto *bandGrid = new QGridLayout();
        bandGrid->setHorizontalSpacing(4);
        bandGrid->setVerticalSpacing(3);
        int bi = 0;
        for (const auto &b : kBands) {
            const QString bandName = qstrcmp(b.name, "Full range") == 0
                                      ? trx(QStringLiteral("Full range"))
                                      : QString::fromUtf8(b.name);
            auto *btn = new QPushButton(bandName, m_stimBandBox);
            const double lo = b.lo, hi = b.hi;
            const bool exact = b.exact;
            // Bands get a 10% margin so the sweep shows a little context around them; "Full range"
            // is exact and stops at the rated sweep width instead of overshooting it.
            connect(btn, &QPushButton::clicked, this, [this, lo, hi, exact] {
                const double limit = exact ? stimSweepMaxHz() : stimMaxHz();
                const double m = exact ? 0.0 : (hi - lo) * 0.1;
                setStimulusRange(std::max(stimMinHz(), lo - m) / 1e6, std::min(hi + m, limit) / 1e6);
            });
            bandGrid->addWidget(btn, bi / 3, bi % 3);
            m_stimBands.append({btn, lo, hi, exact});
            ++bi;
        }
        bandLayout->addLayout(bandGrid);
        g->addWidget(m_stimBandBox);

        const auto accumRefresh = [this] {
            if (m_accumDepth)
                m_accumDepth->setEnabled(m_accumMode && m_accumMode->currentData().toInt() != int(SweepAccumulator::Mode::Off));
            if (m_accumResetBtn)
                m_accumResetBtn->setEnabled(m_accumMode && m_accumMode->currentData().toInt() != int(SweepAccumulator::Mode::Off));
            m_accumDataSerial = -1;
            processDisplayAccumulation();
            refreshGraphsNow();
        };
        connect(m_accumMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [accumRefresh](int) { accumRefresh(); });
        connect(m_accumDepth, QOverload<int>::of(&QSpinBox::valueChanged), this, [accumRefresh](int) { accumRefresh(); });
        connect(m_accumResetBtn, &QPushButton::clicked, this, [this] {
            m_accumulator.reset();
            m_accumDataSerial = -1;
            processDisplayAccumulation();
            refreshGraphsNow();
        });
        m_accumDepth->setEnabled(false);
        m_accumResetBtn->setEnabled(false);

        connect(m_startSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingStim) return;
            // Keep the typed Start and push Stop up if needed (WebVNA: setRange(v, max(v, stop)));
            // swapping the two fields instead made the entered value look "wrong".
            setStimulusRange(v, std::max(m_stopSpin->value(), v));
            syncZeroSpanMode(m_startSpin->value(), m_stopSpin->value());
            if (m_continuous) m_timer->start(0);
        });
        connect(m_stopSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingStim) return;
            setStimulusRange(std::min(m_startSpin->value(), v), v);
            syncZeroSpanMode(m_startSpin->value(), m_stopSpin->value());
            if (m_continuous) m_timer->start(0);
        });
        connect(m_centerSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingStim) return;
            // Keep the centre the user typed, even when the current span does not fit around it: the
            // span is what gets clipped at the band edges (WebVNA clamps the range and would move the
            // centre instead, which makes the entered frequency look wrong).
            const double loMHz = stimMinHz() / 1e6;
            const double hiMHz = std::max(loMHz + 1e-6, stimMaxHz() / 1e6);
            double half = m_spanSpin->value() / 2.0;
            if (v - half < loMHz)
                half = std::max(0.0, v - loMHz);
            if (v + half > hiMHz)
                half = std::max(0.0, hiMHz - v);
            setStimulusRange(v - half, v + half);
            syncZeroSpanMode(m_startSpin->value(), m_stopSpin->value());
            if (m_continuous) m_timer->start(0);
        });
        connect(m_spanSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingStim) return;
            // Keep the span the user typed: move the window inside the device limits instead of
            // shrinking the span (only a span wider than the whole tuning range gets clipped).
            const double loMHz = stimMinHz() / 1e6;
            const double hiMHz = std::max(loMHz + 1e-6, stimMaxHz() / 1e6);
            double span = std::min(std::max(v, 0.0), hiMHz - loMHz);
            double c = m_centerSpin->value();
            c = std::clamp(c, loMHz + span / 2.0, hiMHz - span / 2.0);
            setStimulusRange(c - span / 2.0, c + span / 2.0);
            syncZeroSpanMode(m_startSpin->value(), m_stopSpin->value());
            if (m_continuous) m_timer->start(0);
        });
        connect(span2, &QPushButton::clicked, this, [this] {
            const double c = (m_startSpin->value() + m_stopSpin->value()) / 2.0;
            const double span = (m_stopSpin->value() - m_startSpin->value()) * 2.0;
            setStimulusRange(c - span / 2.0, c + span / 2.0);
        });
        connect(spanHalf, &QPushButton::clicked, this, [this] {
            const double c = (m_startSpin->value() + m_stopSpin->value()) / 2.0;
            const double span = (m_stopSpin->value() - m_startSpin->value()) / 2.0;
            setStimulusRange(c - span / 2.0, c + span / 2.0);
        });
        connect(shiftL, &QPushButton::clicked, this, [this] {
            const double d = (m_stopSpin->value() - m_startSpin->value()) / 4.0;
            setStimulusRange(m_startSpin->value() - d, m_stopSpin->value() - d);
        });
        connect(shiftR, &QPushButton::clicked, this, [this] {
            const double d = (m_stopSpin->value() - m_startSpin->value()) / 4.0;
            setStimulusRange(m_startSpin->value() + d, m_stopSpin->value() + d);
        });
        connect(m_pointsPreset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
            const int v = m_pointsPreset->itemData(idx).toInt();
            if (v > 0)
                m_pointsSpin->setValue(v);  // "Custom…" (-1) keeps the current number
        });
        connect(m_pointsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
            syncPointsPreset();
            updateStimulusHints();
            if (m_continuous) m_timer->start(0);
        });
        connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            const int mode = m_modeCombo->currentData().toInt();
            if (mode == 2)
                setStimulusRange(m_cwSpin->value(), m_cwSpin->value());
            // The log sweep mode is the one that puts the frequency axis into log scale; leaving
            // it must undo that, otherwise switching back to Linear still looks logarithmic
            // (only the separate View->Logarithmic toggle was able to recover).
            applyLogX(mode == 1);
            if (mode == 0 && std::abs(m_stopSpin->value() - m_startSpin->value()) < 1e-9) {
                // Leaving zero span: re-open a span around the current frequency.
                const double c = m_startSpin->value();
                const double loMHz = stimMinHz() / 1e6;
                const double hiMHz = std::max(loMHz + 1e-6, stimMaxHz() / 1e6);
                const double half = std::min(std::max(1.0, m_lastSpanMHz) / 2.0,
                                             std::min(c - loMHz, hiMHz - c));
                setStimulusRange(c - half, c + half);
            }
            updateStimulusHints();
            if (m_continuous) m_timer->start(0);
        });
        connect(m_cwSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_modeCombo->currentData().toInt() == 2)
                setStimulusRange(v, v);
        });
        syncPointsPreset();
        refreshStimulusLimits();
        g->addStretch(1);   // controls stay at the top; the section scrolls
}

    // --- Display ---
    {
        auto *g = addSection(QStringLiteral("Display"), nullptr, 520);

        // Display layout picker first, like the reference implementation: the layout decides how many charts are on
        // screen and how they are arranged; the chart kinds follow from the traces.
        auto *layoutHdr = new QLabel(QStringLiteral("Layout"), panel);
        layoutHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(layoutHdr);
        m_layoutCombo = new QComboBox(panel);
        const char *layoutNames[] = {"Single chart", "Left-right", "Top-bottom", "Two on top, one below",
                                     "One on top, two below", "Two on the left, one on the right",
                                     "One on the left, two on the right", "Four charts (2x2)"};
        for (int i = 0; i < 8; ++i)
            m_layoutCombo->addItem(layoutIcon(i), QString::fromLatin1(layoutNames[i]), i);
        m_layoutCombo->setCurrentIndex(std::clamp(m_displayLayout, 0, 7));
        g->addWidget(m_layoutCombo);
        connect(m_layoutCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
            if (idx >= 0)
                setDisplayLayout(idx);
        });

        // Traces (WebVNA DisplayPanel "Traces"): TRn | channel | format | chart | colour.
        // The format list follows the channel (SWR / return / mismatch loss are S11-only, gain is
        // S21-only) and the chart list follows the format (Smith only for circular formats).
        auto *trHdr = new QLabel(QStringLiteral("Traces"), panel);
        trHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(trHdr);
        auto *traceGrid = new QGridLayout();
        traceGrid->setHorizontalSpacing(6);
        traceGrid->setVerticalSpacing(2);
        traceGrid->setColumnStretch(2, 1);
        const QStringList traceHeaders{
            QStringLiteral("Trace"), QStringLiteral("Param"), QStringLiteral("Format"),
            QStringLiteral("Chart"), QStringLiteral("Color"), QStringLiteral("Smooth")};
        for (int col = 0; col < traceHeaders.size(); ++col) {
            auto *label = new QLabel(trx(traceHeaders[col]), panel);
            label->setObjectName(QStringLiteral("traceColumnHeader"));
            label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            QPalette pal = label->palette();
            pal.setColor(QPalette::WindowText, themeColors().textDim);
            label->setPalette(pal);
            QFont headerFont = label->font();
            headerFont.setPointSizeF(std::max(7.0, headerFont.pointSizeF() - 1.0));
            label->setFont(headerFont);
            traceGrid->addWidget(label, 0, col);
        }
        g->addLayout(traceGrid);
        for (int i = 0; i < 8; ++i) {
            auto *trBtn = new QPushButton(QStringLiteral("TR%1").arg(i + 1), panel);
            trBtn->setCheckable(true);
            trBtn->setChecked(i == m_activeTrace);
            trBtn->setFixedWidth(46);
            auto *ch = new QComboBox(panel);
            ch->addItem(QStringLiteral("S11"), 0);
            ch->addItem(QStringLiteral("S21"), 1);
            ch->addItem(QStringLiteral("S12"), 2);
            ch->addItem(QStringLiteral("S22"), 3);
            ch->setCurrentIndex(m_traces[i].channel);
            auto *fm = new QComboBox(panel);
            auto *chSlot = new QComboBox(panel);
            auto *col = new QPushButton(panel);
            col->setFixedWidth(26);
            col->setToolTip(QStringLiteral("Trace colour"));
            col->setStyleSheet(QStringLiteral("background:%1;").arg(m_traces[i].color.name()));
            auto *sm = new QSpinBox(panel);
            sm->setRange(1, 51);
            sm->setSingleStep(2);
            sm->setValue(m_traces[i].smoothing);
            sm->setFixedWidth(42);
            sm->setToolTip(QStringLiteral("Smoothing width in sweep points (1 = off, odd values)"));
            traceGrid->addWidget(trBtn, i + 1, 0);
            traceGrid->addWidget(ch, i + 1, 1);
            traceGrid->addWidget(fm, i + 1, 2);
            traceGrid->addWidget(chSlot, i + 1, 3);
            traceGrid->addWidget(col, i + 1, 4);
            traceGrid->addWidget(sm, i + 1, 5);
            const int idx = i;
            connect(trBtn, &QPushButton::clicked, this, [this, idx] {
                m_activeTrace = idx;
                syncScaleWidgets();
            });
            connect(ch, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, idx](int v) {
                m_traces[idx].channel = v;
                QMetaObject::invokeMethod(this, [this, idx] { repopulateTraceCombos(idx); refreshTraceAssignments(); },
                                          Qt::QueuedConnection);
            });
            connect(fm, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, idx, fm](int) {
                m_traces[idx].fmt = Format(fm->currentData().toInt());
                if (formatDef(m_traces[idx].fmt).circular
                    && (m_traces[idx].math != 0 || !m_traces[idx].mathPipeline.isEmpty())) {
                    m_traces[idx].math = 0;
                    m_traces[idx].mathPipeline.clear();
                    m_deviceLabel->setText(trx(QStringLiteral("Trace math was reset: Smith and polar charts show the original S-parameter.")));
                }
                applyFormatScaleDefaults(m_traces[idx]);  // WebVNA scaleFor(format)
                QMetaObject::invokeMethod(this, [this, idx] {
                    repopulateTraceCombos(idx);
                    syncSlotKinds();   // a Smith/phase change switches the chart it lives in
                    refreshTraceAssignments();
                    syncScaleWidgets();
                }, Qt::QueuedConnection);
            });
            connect(chSlot, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, idx, chSlot](int) {
                m_traces[idx].chart = chSlot->currentData().toInt();
                QMetaObject::invokeMethod(this, [this] {
                    syncSlotKinds();          // the receiving chart may have to become a Smith chart
                    refreshTraceAssignments();
                }, Qt::QueuedConnection);
            });
            connect(col, &QPushButton::clicked, this, [this, idx, col] {
                const QColor c = QColorDialog::getColor(m_traces[idx].color, this);
                if (c.isValid()) {
                    m_traces[idx].color = c;
                    col->setStyleSheet(QStringLiteral("background:%1;").arg(c.name()));
                    QMetaObject::invokeMethod(this, [this] { refreshTraceAssignments(); }, Qt::QueuedConnection);
                }
            });
            connect(sm, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, idx, sm](int v) {
                const int odd = std::clamp((v & 1) ? v : std::max(1, v - 1), 1, 51);
                if (odd != v) {
                    const QSignalBlocker b(sm);
                    sm->setValue(odd);
                }
                m_traces[idx].smoothing = odd;
                refreshTraceAssignments();
                updateMarkers();
                updateLimitTest();
            });
            m_traceButtons << trBtn;
            m_traceChannelCombos << ch;
            m_traceFmtCombos << fm;
            m_traceChartCombos << chSlot;
            m_traceColorButtons << col;
            m_traceSmoothSpins << sm;
        }

        // Scale — TRn (WebVNA hides it for Smith/polar, which have no /div scale).
        m_scaleBox = new QWidget(panel);
        auto *sb = new QVBoxLayout(m_scaleBox);
        sb->setContentsMargins(0, 0, 0, 0);
        sb->setSpacing(3);
        m_scaleTitle = new QLabel(m_scaleBox);
        m_scaleTitle->setObjectName(QStringLiteral("subHeader"));
        sb->addWidget(m_scaleTitle);
        auto *scTop = new QHBoxLayout();
        m_scaleAuto = new QCheckBox(QStringLiteral("Auto scale"), m_scaleBox);
        auto *autoOnce = new QPushButton(QStringLiteral("Auto once"), m_scaleBox);
        auto *defBtn = new QPushButton(QStringLiteral("Default"), m_scaleBox);
        scTop->addWidget(m_scaleAuto);
        scTop->addWidget(autoOnce);
        scTop->addWidget(defBtn);
        sb->addLayout(scTop);
        auto *scGrid = new QGridLayout();
        scGrid->setHorizontalSpacing(6);
        scGrid->setVerticalSpacing(2);
        m_scalePerDivLabel = new QLabel(m_scaleBox);
        m_scaleRefLabel = new QLabel(m_scaleBox);
        m_scalePerDiv = new QDoubleSpinBox(m_scaleBox);
        m_scaleRef = new QDoubleSpinBox(m_scaleBox);
        m_scaleRefPos = new QDoubleSpinBox(m_scaleBox);
        m_scalePerDiv->setRange(1e-12, 1e12);
        m_scalePerDiv->setDecimals(6);
        m_scalePerDiv->setKeyboardTracking(false);
        m_scaleRef->setRange(-1e12, 1e12);
        m_scaleRef->setDecimals(6);
        m_scaleRef->setKeyboardTracking(false);
        m_scaleRefPos->setRange(0, 12);
        m_scaleRefPos->setDecimals(2);
        m_scaleRefPos->setKeyboardTracking(false);
        scGrid->addWidget(m_scalePerDivLabel, 0, 0);
        scGrid->addWidget(m_scalePerDiv, 0, 1);
        scGrid->addWidget(m_scaleRefLabel, 1, 0);
        scGrid->addWidget(m_scaleRef, 1, 1);
        scGrid->addWidget(new QLabel(QStringLiteral("Ref position (div)"), m_scaleBox), 2, 0);
        scGrid->addWidget(m_scaleRefPos, 2, 1);
        sb->addLayout(scGrid);
        g->addWidget(m_scaleBox);
        connect(autoOnce, &QPushButton::clicked, this, [this] {
            if (m_activeTrace >= 0 && m_activeTrace < m_traces.size()) {
                m_traces[m_activeTrace].autoScale = true;
                syncScaleWidgets();
                applyActiveScale();
            }
        });
        connect(defBtn, &QPushButton::clicked, this, [this] {
            if (m_activeTrace < 0 || m_activeTrace >= m_traces.size())
                return;
            applyFormatScaleDefaults(m_traces[m_activeTrace]);  // this format's WebVNA defaults
            syncScaleWidgets();
            applyActiveScale();
        });
        auto scaleUpd = [this] {
            if (m_activeTrace < 0 || m_activeTrace >= m_traces.size())
                return;
            TraceSpec &t = m_traces[m_activeTrace];
            t.autoScale = m_scaleAuto->isChecked();
            t.perDiv = m_scalePerDiv->value();
            t.ref = m_scaleRef->value();
            t.refPos = m_scaleRefPos->value();
            applyActiveScale();
        };
        connect(m_scaleAuto, &QCheckBox::toggled, this, [scaleUpd](bool) { scaleUpd(); });
        connect(m_scalePerDiv, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [scaleUpd](double) { scaleUpd(); });
        connect(m_scaleRef, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [scaleUpd](double) { scaleUpd(); });
        connect(m_scaleRefPos, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [scaleUpd](double) { scaleUpd(); });

        // Memory (stored traces): four slots A–D plus "TRn shows" overlay + math (WebVNA layout).
        auto *memHdr = new QLabel(QStringLiteral("Memory (stored traces)"), panel);
        memHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(memHdr);
        auto *memGrid = new QGridLayout();
        memGrid->setHorizontalSpacing(4);
        memGrid->setVerticalSpacing(3);
        for (int s = 0; s < 4; ++s) {
            auto *storeBtn = new QPushButton(trArgs(QStringLiteral("Store {0}"), {QString(QChar('A' + s))}), panel);
            auto *clearBtn = new QPushButton(trArgs(QStringLiteral("Clear {0}"), {QString(QChar('A' + s))}), panel);
            // Two slots per row (store/clear pairs) instead of four long translated buttons across.
            // "Mémoriser dans A" and similar translations made the whole Display panel wider than
            // the other side panels and forced a horizontal scroll bar.
            memGrid->addWidget(storeBtn, s / 2, (s % 2) * 2);
            memGrid->addWidget(clearBtn, s / 2, (s % 2) * 2 + 1);
            connect(storeBtn, &QPushButton::clicked, this, [this, s] { storeMemory(s); });
            connect(clearBtn, &QPushButton::clicked, this, [this, s] { clearMemory(s); });
        }
        g->addLayout(memGrid);
        auto *showRow = new QHBoxLayout();
        m_memShowLabel = new QLabel(QStringLiteral("TR1 shows"), panel);
        showRow->addWidget(m_memShowLabel);
        m_memShowCombo = new QComboBox(panel);
        m_memShowCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_memShowCombo->setMinimumContentsLength(8);
        m_memMathCombo = new QComboBox(panel);
        m_memMathCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_memMathCombo->setMinimumContentsLength(8);
        m_memMathCombo->addItem(QStringLiteral("Data"), 0);
        m_memMathCombo->addItem(QStringLiteral("Data / memory"), 1);
        m_memMathCombo->addItem(QStringLiteral("Data + memory"), 2);
        m_memMathCombo->addItem(QStringLiteral("Data \u2212 memory"), 3);
        m_memMathCombo->addItem(QStringLiteral("Normalize"), 4);
        m_memMathCombo->addItem(QStringLiteral("Normalize peak"), 5);
        showRow->addWidget(m_memShowCombo);
        showRow->addWidget(m_memMathCombo);
        g->addLayout(showRow);
        m_mathPipelineBtn = new QPushButton(QStringLiteral("Math pipeline..."), panel);
        m_mathPipelineBtn->setToolTip(QStringLiteral("Edit an ordered per-trace math processing chain"));
        g->addWidget(m_mathPipelineBtn);
        connect(m_mathPipelineBtn, &QPushButton::clicked, this, &MainWindow::editTraceMathPipeline);
        connect(m_memShowCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_activeTrace < 0 || m_activeTrace >= m_traces.size())
                return;
            m_traces[m_activeTrace].memory = m_memShowCombo->currentData().toInt();
            if (m_traces[m_activeTrace].memory < 0 && m_memMathCombo
                && m_traces[m_activeTrace].math >= 1 && m_traces[m_activeTrace].math <= 3)
                m_memMathCombo->setCurrentIndex(0);
            refreshTraceAssignments();
        });
        connect(m_memMathCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_activeTrace < 0 || m_activeTrace >= m_traces.size())
                return;
            if (formatDef(m_traces[m_activeTrace].fmt).circular && m_memMathCombo->currentData().toInt() != 0) {
                const QSignalBlocker b(m_memMathCombo);
                m_memMathCombo->setCurrentIndex(m_memMathCombo->findData(0));
                m_traces[m_activeTrace].math = 0;
                m_deviceLabel->setText(trx(QStringLiteral("Trace math is not available for Smith or polar charts.")));
                return;
            }
            m_traces[m_activeTrace].math = m_memMathCombo->currentData().toInt();
            refreshTraceAssignments();
        });

        // Reference files (imported .s1p/.s2p overlays).
        auto *refHdr = new QLabel(QStringLiteral("Reference files"), panel);
        refHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(refHdr);
        auto *refBtn = new QPushButton(QStringLiteral("Import .s1p/.s2p..."), panel);
        g->addWidget(refBtn);
        connect(refBtn, &QPushButton::clicked, this, [this] { importReference(); });
        m_refListHost = new QWidget(panel);
        m_refListLayout = new QVBoxLayout(m_refListHost);
        m_refListLayout->setContentsMargins(0, 0, 0, 0);
        m_refListLayout->setSpacing(2);
        g->addWidget(m_refListHost);

        // Time domain (TDR / DTF), WebVNA option set and defaults.
        auto *tdrHdr = new QLabel(QStringLiteral("Time domain (TDR/DTF)"), panel);
        tdrHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(tdrHdr);
        m_tdrEnable = new QCheckBox(QStringLiteral("Transform rectangular traces to time domain"), panel);
        g->addWidget(m_tdrEnable);
        auto *tdrGrid = new QGridLayout();
        tdrGrid->setHorizontalSpacing(6);
        tdrGrid->setVerticalSpacing(2);
        m_tdrMode = new QComboBox(panel);
        m_tdrMode->addItem(QStringLiteral("Low-pass impulse"), 0);
        m_tdrMode->addItem(QStringLiteral("Low-pass step"), 1);
        m_tdrMode->addItem(QStringLiteral("Band-pass"), 2);
        m_tdrWindow = new QComboBox(panel);
        m_tdrWindow->addItem(QStringLiteral("Minimum (rect)"), 0);
        m_tdrWindow->addItem(QStringLiteral("Normal (Kaiser 6)"), 1);
        m_tdrWindow->addItem(QStringLiteral("Maximum (Kaiser 13)"), 2);
        m_tdrWindow->addItem(QStringLiteral("Hann"), 3);
        m_tdrWindow->addItem(QStringLiteral("Hamming"), 4);
        m_tdrWindow->addItem(QStringLiteral("Blackman"), 5);
        m_tdrWindow->addItem(QStringLiteral("Blackman-Harris"), 6);
        m_tdrWindow->setCurrentIndex(1);
        m_tdrVf = new QDoubleSpinBox(panel);
        m_tdrVf->setRange(0.1, 1.0);
        m_tdrVf->setDecimals(2);
        m_tdrVf->setSingleStep(0.01);
        m_tdrVf->setValue(0.66);
        m_tdrCable = new QComboBox(panel);
        m_tdrCable->addItem(QStringLiteral("Custom"), -1);
        for (int i = 0; i < commonCables().size(); ++i)
            m_tdrCable->addItem(commonCables()[i].name, i);
        m_tdrXAxis = new QComboBox(panel);
        m_tdrXAxis->addItem(QStringLiteral("Time"), 0);
        m_tdrXAxis->addItem(QStringLiteral("Distance"), 1);
        m_tdrXAxis->setCurrentIndex(1);
        m_tdrYAxis = new QComboBox(panel);
        m_tdrYAxis->addItem(QStringLiteral("Linear \u03c1"), 0);
        m_tdrYAxis->addItem(QStringLiteral("dB"), 1);
        m_tdrYAxis->addItem(QStringLiteral("Impedance (step)"), 2);
        m_tdrMaxDist = new QDoubleSpinBox(panel);
        m_tdrMaxDist->setRange(0, 1e6);
        m_tdrMaxDist->setDecimals(1);
        m_tdrMaxDist->setToolTip(QStringLiteral("0 = all"));
        m_tdrPad = new QComboBox(panel);
        for (int pad : {1, 2, 4, 8, 16})
            m_tdrPad->addItem(QStringLiteral("×%1").arg(pad), pad);
        m_tdrPad->setCurrentIndex(m_tdrPad->findData(4));
        m_tdrDc = new QCheckBox(QStringLiteral("Extrapolate to DC"), panel);
        m_tdrDc->setChecked(true);
        m_tdrDc->setToolTip(QStringLiteral("Low-pass modes need a DC point; estimate it from the lowest measured samples when the sweep does not start at 0 Hz"));
        m_tdrChannelLabel = new QLabel(QStringLiteral("Channel"), panel);
        m_tdrChannel = new QComboBox(panel);
        m_tdrChannel->addItem(QStringLiteral("S11"), 0);
        m_tdrChannel->addItem(QStringLiteral("S22"), 3);
        m_tdrChannel->setToolTip(QStringLiteral("Reflection parameter used for the TDR transform"));
        tdrGrid->addWidget(new QLabel(QStringLiteral("Mode"), panel), 0, 0);
        tdrGrid->addWidget(m_tdrMode, 0, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Window"), panel), 1, 0);
        tdrGrid->addWidget(m_tdrWindow, 1, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Velocity factor"), panel), 2, 0);
        tdrGrid->addWidget(m_tdrVf, 2, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Cable"), panel), 3, 0);
        tdrGrid->addWidget(m_tdrCable, 3, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Max distance (m, 0 = all)"), panel), 4, 0);
        tdrGrid->addWidget(m_tdrMaxDist, 4, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("X axis"), panel), 5, 0);
        tdrGrid->addWidget(m_tdrXAxis, 5, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Y axis"), panel), 6, 0);
        tdrGrid->addWidget(m_tdrYAxis, 6, 1);
        tdrGrid->addWidget(new QLabel(QStringLiteral("Zero padding"), panel), 7, 0);
        tdrGrid->addWidget(m_tdrPad, 7, 1);
        tdrGrid->addWidget(m_tdrDc, 8, 0, 1, 2);
        tdrGrid->addWidget(m_tdrChannelLabel, 9, 0);
        tdrGrid->addWidget(m_tdrChannel, 9, 1);
        g->addLayout(tdrGrid);
        auto *tdrHint = new QLabel(QStringLiteral("Low-pass modes need a sweep that starts near 0 Hz with evenly "
                                                 "spaced points (e.g. 50 kHz \u2013 1 GHz); the data is resampled "
                                                 "onto a harmonic grid."),
                                   panel);
        tdrHint->setWordWrap(true);
        g->addWidget(tdrHint);
        m_tdrInfo = new QLabel(panel);
        m_tdrInfo->setWordWrap(true);
        m_tdrInfo->setObjectName(QStringLiteral("dimLabel"));
        m_tdrInfo->setVisible(false);
        g->addWidget(m_tdrInfo);
        connect(m_tdrEnable, &QCheckBox::toggled, this, [this](bool) { applyTdr(); });
        connect(m_tdrMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { applyTdr(); });
        connect(m_tdrWindow, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { applyTdr(); });
        connect(m_tdrXAxis, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { applyTdr(); });
        connect(m_tdrYAxis, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int v) {
            // "Impedance (step)" only makes sense on the step response (WebVNA labels it that way).
            if (v == 2 && m_tdrMode->currentData().toInt() != 1) {
                const QSignalBlocker b(m_tdrMode);
                m_tdrMode->setCurrentIndex(m_tdrMode->findData(1));
            }
            applyTdr();
        });
        connect(m_tdrMaxDist, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { applyTdr(); });
        connect(m_tdrVf, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { applyTdr(); });
        connect(m_tdrCable, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            const int ci = m_tdrCable->currentData().toInt();
            if (ci >= 0 && ci < commonCables().size() && m_tdrVf)
                m_tdrVf->setValue(commonCables()[ci].velocityFactor);
        });
        connect(m_tdrPad, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { applyTdr(); });
        connect(m_tdrDc, &QCheckBox::toggled, this, [this](bool) { applyTdr(); });
        connect(m_tdrChannel, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { applyTdr(); });

        // Time-domain gate: an FFT round trip on the selected S parameter. Unlike the TDR display
        // above, this changes the frequency-domain data seen by traces, markers and exports.
        auto *gateHdr = new QLabel(QStringLiteral("Time gate (frequency domain)"), panel);
        gateHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(gateHdr);
        m_timeGateCheck = new QCheckBox(QStringLiteral("Enable time gate"), panel);
        m_timeGateCheck->setToolTip(QStringLiteral("Gate the selected S parameter in time and transform it back to frequency"));
        g->addWidget(m_timeGateCheck);
        auto *gateGrid = new QGridLayout();
        gateGrid->setHorizontalSpacing(6);
        gateGrid->setVerticalSpacing(2);
        m_timeGateChannel = new QComboBox(panel);
        m_timeGateChannel->addItem(QStringLiteral("S11"), 0);
        m_timeGateChannel->addItem(QStringLiteral("S21"), 1);
        m_timeGateChannel->addItem(QStringLiteral("S12"), 2);
        m_timeGateChannel->addItem(QStringLiteral("S22"), 3);
        m_timeGateType = new QComboBox(panel);
        m_timeGateType->addItem(QStringLiteral("Band-pass"), 0);
        m_timeGateType->addItem(QStringLiteral("Band-stop"), 1);
        m_timeGateWindow = new QComboBox(panel);
        m_timeGateWindow->addItem(QStringLiteral("Rectangular"), 0);
        m_timeGateWindow->addItem(QStringLiteral("Hann"), 1);
        m_timeGateWindow->addItem(QStringLiteral("Hamming"), 2);
        m_timeGateStart = new QDoubleSpinBox(panel);
        m_timeGateStart->setRange(0.0, 1e9);
        m_timeGateStart->setDecimals(3);
        m_timeGateStart->setSingleStep(0.5);
        m_timeGateStart->setSuffix(QStringLiteral(" ns"));
        m_timeGateStart->setValue(0.0);
        m_timeGateStop = new QDoubleSpinBox(panel);
        m_timeGateStop->setRange(0.0, 1e9);
        m_timeGateStop->setDecimals(3);
        m_timeGateStop->setSingleStep(0.5);
        m_timeGateStop->setSuffix(QStringLiteral(" ns"));
        m_timeGateStop->setValue(100.0);
        gateGrid->addWidget(new QLabel(QStringLiteral("Channel"), panel), 0, 0);
        gateGrid->addWidget(m_timeGateChannel, 0, 1);
        gateGrid->addWidget(new QLabel(QStringLiteral("Gate type"), panel), 1, 0);
        gateGrid->addWidget(m_timeGateType, 1, 1);
        gateGrid->addWidget(new QLabel(QStringLiteral("Window"), panel), 2, 0);
        gateGrid->addWidget(m_timeGateWindow, 2, 1);
        gateGrid->addWidget(new QLabel(QStringLiteral("Start"), panel), 3, 0);
        gateGrid->addWidget(m_timeGateStart, 3, 1);
        gateGrid->addWidget(new QLabel(QStringLiteral("Stop"), panel), 4, 0);
        gateGrid->addWidget(m_timeGateStop, 4, 1);
        g->addLayout(gateGrid);
        auto *gateEdit = new QPushButton(QStringLiteral("Edit time gate..."), panel);
        g->addWidget(gateEdit);
        connect(gateEdit, &QPushButton::clicked, this, &MainWindow::editTimeGate);
        auto *gateHint = new QLabel(QStringLiteral("Time starts at the calibration/reference plane. "
                                                   "The gate uses an FFT round trip; a gate that excludes the "
                                                   "main response will also remove it from exports."), panel);
        gateHint->setWordWrap(true);
        gateHint->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(gateHint);
        const auto gateChanged = [this] {
            refreshGraphsNow();
            scheduleSessionSave();
        };
        connect(m_timeGateCheck, &QCheckBox::toggled, this, [gateChanged](bool) { gateChanged(); });
        for (QComboBox *c : {m_timeGateChannel, m_timeGateType, m_timeGateWindow})
            connect(c, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [gateChanged](int) { gateChanged(); });
        for (QDoubleSpinBox *s : {m_timeGateStart, m_timeGateStop})
            connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [gateChanged](double) { gateChanged(); });

        m_logCheck = new QCheckBox(QStringLiteral("Logarithmic frequency axis"), panel);
        g->addWidget(m_logCheck);
        m_smithAdmittanceCheck = new QCheckBox(QStringLiteral("Show admittance grid"), panel);
        m_smithAdmittanceCheck->setChecked(m_smithAdmittance);
        g->addWidget(m_smithAdmittanceCheck);
        m_smithConstantsCheck = new QCheckBox(QStringLiteral("Show Smith constant curves"), panel);
        m_smithConstantsCheck->setChecked(m_smithConstants);
        g->addWidget(m_smithConstantsCheck);
        connect(m_smithAdmittanceCheck, &QCheckBox::toggled, this, &MainWindow::onSmithAdmittanceChanged);
        connect(m_smithConstantsCheck, &QCheckBox::toggled, this, [this](bool on) {
            m_smithConstants = on;
            if (m_smithConstantsCheck) {
                const QSignalBlocker b(m_smithConstantsCheck);
                m_smithConstantsCheck->setChecked(on);
            }
            for (ChartPane *p : m_panes)
                p->setSmithConstants(SmithConstantOptions{on});
        });

        auto *chartHdr = new QLabel(QStringLiteral("Charts"), panel);
        chartHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(chartHdr);
        // Like the reference implementation the kind of a chart is derived from the traces placed in it: circular
        // formats need a Smith chart, magnitude curves a rectangular one, a mix an overlay. The
        // label only reports the result; pick a layout and traces, not chart types.
        m_chartKindLabel = new QLabel(panel);
        m_chartKindLabel->setWordWrap(true);
        m_chartKindLabel->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(m_chartKindLabel);
        for (int k = 0; k < m_traces.size(); ++k)
            repopulateTraceCombos(k);
        syncScaleWidgets();  // fill the scale boxes / hide the section for Smith, per WebVNA
    }

    // --- Marker ---
    {
        auto *g = addSection(QStringLiteral("Markers"), nullptr, 440);

        // M1..M8: one row of eight equal-width buttons, the checked one is the active marker
        // (WebVNA MarkersPanel: click selects + enables).
        auto *mkRow = new QHBoxLayout();
        mkRow->setSpacing(3);
        for (int i = 0; i < 8; ++i) {
            auto *btn = new QToolButton(panel);
            btn->setObjectName(QStringLiteral("panelTool"));
            btn->setCheckable(true);
            btn->setText(QStringLiteral("M%1").arg(i + 1));
            btn->setToolTip(trArgs(QStringLiteral("Marker {0}"), {QString::number(i + 1)}));
            btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            btn->setMinimumHeight(26);
            mkRow->addWidget(btn, 1);
            m_markerButtons << btn;
            // A single click selects the marker (and enables it); a double-click turns it on or off
            // with the 启用 checkbox staying in sync. `pressed` instead of `clicked`: the second
            // click of a double-click would otherwise re-enable what the toggle just disabled.
            connect(btn, &QToolButton::pressed, this, [this, i] {
                m_markerToggleBase = (i >= 0 && i < m_markers.size()) && m_markers[i].enabled;
                selectMarker(i);
            });
            btn->installEventFilter(this);
        }
        g->addLayout(mkRow);

        m_markerEnabled = new QCheckBox(QStringLiteral("Enabled"), panel);
        g->addWidget(m_markerEnabled);
        connect(m_markerEnabled, &QCheckBox::toggled, this, [this](bool on) {
            if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
                return;
            m_markers[m_activeMarker].enabled = on;
            updateMarkerTable();
            syncMarkerLines();
            syncMarkerControls();
        });

        // Frequency field with one-point stepping on the same row (saves a whole row).
        auto *freqRow = new QHBoxLayout();
        freqRow->setSpacing(4);
        freqRow->addWidget(new QLabel(QStringLiteral("Frequency"), panel));
        m_markerFreqEdit = new QLineEdit(panel);
        m_markerFreqEdit->setPlaceholderText(QStringLiteral("433M / 100MHz"));
        m_markerFreqEdit->setToolTip(QStringLiteral("Marker frequency: digits in MHz, or a kHz/MHz/GHz suffix"));
        freqRow->addWidget(m_markerFreqEdit, 1);
        for (int dir : {-1, 1}) {
            auto *step = new QToolButton(panel);
            step->setObjectName(QStringLiteral("panelTool"));
            step->setText(dir < 0 ? QStringLiteral("◀") : QStringLiteral("▶"));
            step->setToolTip(dir < 0 ? QStringLiteral("Move the marker one sweep point down")
                                     : QStringLiteral("Move the marker one sweep point up"));
            step->setFixedWidth(24);
            step->setMinimumHeight(24);
            freqRow->addWidget(step);
            connect(step, &QToolButton::clicked, this, [this, dir] { stepMarker(dir); });
        }
        g->addLayout(freqRow);
        connect(m_markerFreqEdit, &QLineEdit::editingFinished, this, &MainWindow::applyMarkerFrequency);

        // Search trace + tracking in one aligned form (labels share a fixed column).
        auto *form = new QGridLayout();
        form->setHorizontalSpacing(6);
        form->setVerticalSpacing(4);
        form->setColumnMinimumWidth(0, 76);
        auto addFormRow = [&](const QString &label, QWidget *w, int row) {
            form->addWidget(new QLabel(label, panel), row, 0);
            form->addWidget(w, row, 1);
            form->setColumnStretch(1, 1);
        };
        // Per-marker search trace (which TR the search/tracking runs on).
        m_markerTraceCombo = new QComboBox(panel);
        addFormRow(QStringLiteral("Search on"), m_markerTraceCombo, 0);
        m_trackingCombo = new QComboBox(panel);
        m_trackingCombo->addItem(QStringLiteral("No tracking"), -1);
        m_trackingCombo->addItem(QStringLiteral("Max"), int(SearchMode::Max));
        m_trackingCombo->addItem(QStringLiteral("Min"), int(SearchMode::Min));
        m_trackingCombo->addItem(QStringLiteral("Peak \u25c0"), int(SearchMode::PeakLeft));
        m_trackingCombo->addItem(QStringLiteral("Peak \u25b6"), int(SearchMode::PeakRight));
        m_trackingCombo->addItem(QStringLiteral("Valley \u25c0"), int(SearchMode::ValleyLeft));
        m_trackingCombo->addItem(QStringLiteral("Valley \u25b6"), int(SearchMode::ValleyRight));
        m_trackingCombo->addItem(QStringLiteral("\u2212N dB lower"), int(SearchMode::BandwidthLower));
        m_trackingCombo->addItem(QStringLiteral("\u2212N dB upper"), int(SearchMode::BandwidthUpper));
        m_trackingCombo->addItem(QStringLiteral("Resonance (X=0)"), int(SearchMode::Resonance));
        m_trackingCombo->addItem(QStringLiteral("Peak next"), int(SearchMode::PeakNext));
        m_trackingCombo->addItem(QStringLiteral("Target \u25c0"), int(SearchMode::TargetLeft));
        m_trackingCombo->addItem(QStringLiteral("Target \u25b6"), int(SearchMode::TargetRight));
        addFormRow(QStringLiteral("Tracking"), m_trackingCombo, 1);
        m_searchBwLevel = new QDoubleSpinBox(panel);
        m_searchBwLevel->setRange(0.1, 60.0);
        m_searchBwLevel->setDecimals(1);
        m_searchBwLevel->setSingleStep(0.5);
        m_searchBwLevel->setValue(3.0);
        m_searchBwLevel->setSuffix(QStringLiteral(" dB"));
        m_searchBwLevel->setToolTip(QStringLiteral("Attenuation below the peak used by the −N dB bandwidth search and tracking"));
        addFormRow(QStringLiteral("BW level"), m_searchBwLevel, 2);
        m_searchTarget = new QDoubleSpinBox(panel);
        m_searchTarget->setRange(-1e9, 1e9);
        m_searchTarget->setDecimals(4);
        m_searchTarget->setSingleStep(0.1);
        m_searchTarget->setValue(0.0);
        m_searchTarget->setToolTip(QStringLiteral("Target crossing level in the Search on trace's display units"));
        addFormRow(QStringLiteral("Target"), m_searchTarget, 3);
        m_markerGroupCombo = new QComboBox(panel);
        m_markerGroupCombo->addItem(QStringLiteral("None"), -1);
        m_markerGroupCombo->addItem(QStringLiteral("Group A"), 0);
        m_markerGroupCombo->addItem(QStringLiteral("Group B"), 1);
        m_markerGroupCombo->addItem(QStringLiteral("Group C"), 2);
        m_markerGroupCombo->addItem(QStringLiteral("Group D"), 3);
        m_markerGroupCombo->setToolTip(QStringLiteral("Linked markers in the same group move together in frequency"));
        addFormRow(QStringLiteral("Link"), m_markerGroupCombo, 4);
        g->addLayout(form);
        connect(m_trackingCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
                return;
            m_markers[m_activeMarker].tracking = m_trackingCombo->currentData().toInt();
            claimMarkerTracking(m_activeMarker);
            updateMarkers();
        });
        connect(m_markerTraceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
                return;
            m_markers[m_activeMarker].trace = m_markerTraceCombo->currentData().toInt();
            updateMarkerTable();
            updateMarkers();
        });
        connect(m_searchBwLevel, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { updateMarkers(); });
        connect(m_searchTarget, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { updateMarkers(); });
        connect(m_markerGroupCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
                return;
            m_markers[m_activeMarker].group = m_markerGroupCombo->currentData().toInt();
            claimMarkerTracking(m_activeMarker);
            propagateMarkerGroup(m_activeMarker);
            updateMarkerTable();
            syncMarkerLines();
            syncMarkerControls();
        });
        m_peakTableBtn = new QPushButton(QStringLiteral("Peak table..."), panel);
        m_peakTableBtn->setToolTip(QStringLiteral("List local maxima above a threshold on the Search on trace"));
        g->addWidget(m_peakTableBtn);
        connect(m_peakTableBtn, &QPushButton::clicked, this, &MainWindow::showPeakTable);

        // Search function + Search / delta / all-off, in one row.
        m_searchCombo = new QComboBox(panel);
        m_searchCombo->addItem(QStringLiteral("Max"), QVariant::fromValue(int(SearchMode::Max)));
        m_searchCombo->addItem(QStringLiteral("Min"), QVariant::fromValue(int(SearchMode::Min)));
        m_searchCombo->addItem(QStringLiteral("Peak left"), QVariant::fromValue(int(SearchMode::PeakLeft)));
        m_searchCombo->addItem(QStringLiteral("Peak right"), QVariant::fromValue(int(SearchMode::PeakRight)));
        m_searchCombo->addItem(QStringLiteral("Valley left"), QVariant::fromValue(int(SearchMode::ValleyLeft)));
        m_searchCombo->addItem(QStringLiteral("Valley right"), QVariant::fromValue(int(SearchMode::ValleyRight)));
        m_searchCombo->addItem(QStringLiteral("\u2212N dB lower"), QVariant::fromValue(int(SearchMode::BandwidthLower)));
        m_searchCombo->addItem(QStringLiteral("\u2212N dB upper"), QVariant::fromValue(int(SearchMode::BandwidthUpper)));
        m_searchCombo->addItem(QStringLiteral("Resonance (X=0)"), QVariant::fromValue(int(SearchMode::Resonance)));
        m_searchCombo->addItem(QStringLiteral("Peak next"), QVariant::fromValue(int(SearchMode::PeakNext)));
        m_searchCombo->addItem(QStringLiteral("Target \u25c0"), QVariant::fromValue(int(SearchMode::TargetLeft)));
        m_searchCombo->addItem(QStringLiteral("Target \u25b6"), QVariant::fromValue(int(SearchMode::TargetRight)));

        auto *searchRow = new QHBoxLayout();
        searchRow->setSpacing(4);
        auto *searchBtn = new QPushButton(QStringLiteral("Search"), panel);
        m_deltaButton = new QPushButton(QStringLiteral("\u0394 ref"), panel);
        m_deltaButton->setCheckable(true);
        m_deltaButton->setToolTip(QStringLiteral("Show every marker relative to the \u0394 reference"));
        auto *clearBtn = new QPushButton(QStringLiteral("All off"), panel);
        searchRow->addWidget(m_searchCombo, 1);
        searchRow->addWidget(searchBtn);
        searchRow->addWidget(m_deltaButton);
        searchRow->addWidget(clearBtn);
        g->addLayout(searchRow);

        // Compact readout of the active marker (frequency + one value per trace), filled by
        // updateMarkerTable() so it always matches the table below the charts.
        m_markerSummary = new QLabel(panel);
        m_markerSummary->setObjectName(QStringLiteral("markerSummary"));
        m_markerSummary->setWordWrap(true);
        m_markerSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_markerSummary->setMinimumHeight(46);
        g->addWidget(m_markerSummary);

        // Full readout of the active marker: one channel at a time, optional Delta column.
        auto *detailHeader = new QHBoxLayout();
        detailHeader->setSpacing(4);
        m_markerDetailToggle = new QToolButton(panel);
        m_markerDetailToggle->setObjectName(QStringLiteral("panelTool"));
        m_markerDetailToggle->setCheckable(true);
        m_markerDetailToggle->setChecked(true);
        m_markerDetailToggle->setText(trx(QStringLiteral("Marker details")));
        m_markerDetailToggle->setToolTip(trx(QStringLiteral("Show or hide the complete readout of the active marker")));
        m_markerDetailToggle->setMinimumHeight(24);
        detailHeader->addWidget(m_markerDetailToggle);
        m_markerDetailTitle = new QLabel(panel);
        m_markerDetailTitle->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_markerDetailTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        detailHeader->addWidget(m_markerDetailTitle, 1);
        m_markerDetailChannel = new QComboBox(panel);
        for (int i = 0; i < 4; ++i)
            m_markerDetailChannel->addItem(channelLabel(i), i);
        m_markerDetailChannel->setMinimumWidth(64);
        m_markerDetailChannel->setToolTip(trx(QStringLiteral("Channel shown in the details card; it defaults to the marker's Search on trace")));
        detailHeader->addWidget(m_markerDetailChannel);
        m_markerDetailDelta = new QLabel(panel);
        m_markerDetailDelta->setTextInteractionFlags(Qt::TextSelectableByMouse);
        detailHeader->addWidget(m_markerDetailDelta);
        g->addLayout(detailHeader);

        m_markerDetailTable = new QTableWidget(0, 3, panel);
        m_markerDetailTable->verticalHeader()->setVisible(false);
        m_markerDetailTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_markerDetailTable->setSelectionMode(QAbstractItemView::NoSelection);
        m_markerDetailTable->setFocusPolicy(Qt::NoFocus);
        m_markerDetailTable->setShowGrid(false);
        m_markerDetailTable->setWordWrap(false);
        m_markerDetailTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        m_markerDetailTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        m_markerDetailTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        m_markerDetailTable->verticalHeader()->setDefaultSectionSize(20);
        m_markerDetailTable->verticalHeader()->setMinimumSectionSize(18);
        m_markerDetailTable->setMinimumHeight(80);
        m_markerDetailTable->setVisible(false);
        g->addWidget(m_markerDetailTable);
        connect(m_markerDetailToggle, &QToolButton::toggled, this, [this](bool on) {
            m_markerDetailExpanded = on;
            updateMarkerDetail(displayData());
        });
        connect(m_markerDetailChannel, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            m_markerDetailManualChannel = true;
            updateMarkerDetail(displayData());
        });

        // Marker -> stimulus operations (WebVNA MarkersPanel "Operations"), 2 columns x 3 rows.
        auto *opsHdr = new QLabel(QStringLiteral("Operations"), panel);
        opsHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(opsHdr);
        auto *ops = new QGridLayout();
        ops->setSpacing(3);
        const char *opLabels[6] = {"To start", "To stop", "To centre", "To span", "To delay", "Zoom markers"};
        const char *opTips[6] = {"Set the sweep start to this marker",
                                 "Set the sweep stop to this marker",
                                 "Centre the sweep on this marker",
                                 "Span between this marker and the delta reference (or the centre)",
                                 "Add the group delay at the marker to the electrical delay",
                                 "Zoom the sweep to the range between the enabled markers"};
        for (int i = 0; i < 6; ++i) {
            auto *btn = new QToolButton(panel);
            btn->setObjectName(QStringLiteral("panelTool"));
            btn->setText(QString::fromLatin1(opLabels[i]));
            btn->setToolTip(QString::fromLatin1(opTips[i]));
            btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            btn->setMinimumHeight(26);
            ops->addWidget(btn, i / 2, i % 2);
            connect(btn, &QToolButton::clicked, this, [this, i] { markerOperation(i); });
        }
        ops->setColumnStretch(0, 1);
        ops->setColumnStretch(1, 1);
        g->addLayout(ops);

        m_markerTable = new QTableWidget(0, 4, panel);
        m_markerTable->setHorizontalHeader(new TraceHeader(m_markerTable));
        m_markerTable->verticalHeader()->setVisible(false);
        m_markerTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_markerTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_markerTable->setSelectionMode(QAbstractItemView::SingleSelection);
        // Small minimum so the table can shrink with its panel and show its own scroll bars; a
        // 150 px floor made the content overflow the panel instead of scrolling.
        m_markerTable->setMinimumHeight(60);
        // Compact rows: without this a single marker row is stretched to the panel height and the
        // readout looks like a banner instead of a table.
        // Rows size to their content: a Fixed 22 px default is ignored for rows that already exist,
        // so a single marker row kept the stretched height it got from the panel.
        m_markerTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        m_markerTable->verticalHeader()->setMinimumSectionSize(20);
        m_markerTable->setAlternatingRowColors(false);
        // Every trace column is labelled in its trace colour: the section headings therefore must
        // not force a colour of their own (the app-wide QSS does, so it is repeated here minus the
        // colour property, which lets the item foreground through).
        applyMarkerHeaderStyle();
        // The readout table is created here but actually lives **below the charts** - the PanelHost
        // at the end of the constructor takes it over - so it must not be added to this panel; the
        // compact readout label above replaces it here.

        connect(searchBtn, &QPushButton::clicked, this, &MainWindow::searchMarker);
        connect(m_deltaButton, &QPushButton::toggled, this, &MainWindow::toggleDelta);
        connect(clearBtn, &QPushButton::clicked, this, &MainWindow::clearMarkers);
        connect(m_markerTable, &QTableWidget::cellClicked, this, &MainWindow::onMarkerRow);
        m_markerTable->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_markerTable, &QTableWidget::customContextMenuRequested, this,
                &MainWindow::onMarkerTableContextMenu);

        g->addStretch(1);  // keep the controls at the top: the section scrolls instead of spreading
    }

    // --- Measure ---
    {
        auto *g = addSection(QStringLiteral("Measure"));

        // Label column + fields, like the Markers panel: the labels line up instead of jumping
        // around with their control's width.
        auto *form = new QGridLayout();
        form->setHorizontalSpacing(6);
        form->setVerticalSpacing(4);
        form->setColumnMinimumWidth(0, 84);
        form->setColumnStretch(1, 1);
        int formRow = 0;
        const auto formLabel = [&](const QString &text) {
            auto *lab = new QLabel(text, panel);
            form->addWidget(lab, formRow, 0);
            return lab;
        };
        formLabel(QStringLiteral("Analysis"));
        m_measureMode = new QComboBox(panel);
        m_measureMode->addItem(QStringLiteral("Off"), 0);
        m_measureMode->addItem(QStringLiteral("SWR band"), 1);
        m_measureMode->addItem(QStringLiteral("Resonances"), 2);
        m_measureMode->addItem(QStringLiteral("L/C match"), 3);
        m_measureMode->addItem(QStringLiteral("Filter (S21/S12)"), 4);
        m_measureMode->addItem(QStringLiteral("Crystal (S21/S12)"), 5);
        m_measureMode->addItem(QStringLiteral("Cable (S11/S22)"), 6);
        m_measureMode->addItem(QStringLiteral("Series LC (S21/S12)"), 7);
        m_measureMode->addItem(QStringLiteral("Shunt LC (S21/S12)"), 8);
        form->addWidget(m_measureMode, formRow++, 1);

        m_measureDirectionLabel = formLabel(QStringLiteral("Direction"));
        m_measureDirection = new QComboBox(panel);
        m_measureDirection->addItem(QStringLiteral("Forward (S11/S21)"), 0);
        m_measureDirection->addItem(QStringLiteral("Reverse (S22/S12)"), 1);
        m_measureDirection->setToolTip(QStringLiteral("Use S22 for reflection analyses and S12 for transmission analyses"));
        form->addWidget(m_measureDirection, formRow++, 1);
        connect(m_measureDirection, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updateMeasurePanel(); });

        formLabel(QStringLiteral("Velocity factor"));
        m_measureVf = new QDoubleSpinBox(panel);
        m_measureVf->setRange(0.1, 1.0);
        m_measureVf->setDecimals(3);
        m_measureVf->setSingleStep(0.01);
        m_measureVf->setValue(0.66);
        m_measureVf->setToolTip(QStringLiteral("Cable velocity factor (used by the cable analysis and TDR)"));
        form->addWidget(m_measureVf, formRow++, 1);

        formLabel(QStringLiteral("SWR limit"));
        m_measureSwr = new QDoubleSpinBox(panel);
        m_measureSwr->setRange(1.05, 20.0);
        m_measureSwr->setDecimals(2);
        m_measureSwr->setSingleStep(0.1);
        m_measureSwr->setValue(2.0);
        m_measureSwr->setToolTip(QStringLiteral("SWR threshold for the antenna bandwidth and summary"));
        form->addWidget(m_measureSwr, formRow++, 1);

        formLabel(QStringLiteral("Cable"));
        m_measureCable = new QComboBox(panel);
        m_measureCable->addItem(QStringLiteral("Custom"), -1);
        for (int i = 0; i < commonCables().size(); ++i)
            m_measureCable->addItem(commonCables()[i].name, i);
        m_measureCable->setToolTip(QStringLiteral("Common coaxial cables; selecting one fills the velocity factor"));
        form->addWidget(m_measureCable, formRow++, 1);

        formLabel(QStringLiteral("Known length (m)"));
        m_measureLength = new QDoubleSpinBox(panel);
        m_measureLength->setRange(0.0, 1e6);
        m_measureLength->setDecimals(3);
        m_measureLength->setValue(0.0);
        m_measureLength->setToolTip(QStringLiteral("Physical cable length for implied VF and catalogue-loss estimates; 0 = unknown"));
        form->addWidget(m_measureLength, formRow++, 1);

        m_measureUseVfBtn = new QPushButton(QStringLiteral("Use VF from length"), panel);
        m_measureUseVfBtn->setToolTip(QStringLiteral("Set the velocity factor from the measured delay and the known length"));
        form->addWidget(m_measureUseVfBtn, formRow++, 0, 1, 2);
        g->addLayout(form);

        m_filterOptions = new QWidget(panel);
        auto *filterForm = new QGridLayout(m_filterOptions);
        filterForm->setContentsMargins(0, 0, 0, 0);
        filterForm->setHorizontalSpacing(6);
        filterForm->setVerticalSpacing(4);
        filterForm->setColumnMinimumWidth(0, 84);
        filterForm->setColumnStretch(1, 1);
        filterForm->addWidget(new QLabel(QStringLiteral("Filter type"), m_filterOptions), 0, 0);
        m_filterType = new QComboBox(m_filterOptions);
        m_filterType->addItem(QStringLiteral("Automatic"), int(FilterType::Auto));
        m_filterType->addItem(QStringLiteral("Band-pass"), int(FilterType::Bandpass));
        m_filterType->addItem(QStringLiteral("Band-stop"), int(FilterType::Bandstop));
        m_filterType->addItem(QStringLiteral("Low-pass"), int(FilterType::Lowpass));
        m_filterType->addItem(QStringLiteral("High-pass"), int(FilterType::Highpass));
        m_filterType->setToolTip(QStringLiteral("Filter topology used by the S21 analysis"));
        filterForm->addWidget(m_filterType, 0, 1);
        m_filterAutoMarkers = new QCheckBox(QStringLiteral("Auto markers"), m_filterOptions);
        m_filterAutoMarkers->setToolTip(QStringLiteral("Move M1–M3 to the filter centre and cutoffs after every sweep"));
        filterForm->addWidget(m_filterAutoMarkers, 1, 0, 1, 2);
        m_filterPlaceMarkers = new QPushButton(QStringLiteral("Place markers"), m_filterOptions);
        m_filterPlaceMarkers->setToolTip(QStringLiteral("Place M1–M3 at the filter centre and cutoffs now"));
        filterForm->addWidget(m_filterPlaceMarkers, 2, 0, 1, 2);
        g->addWidget(m_filterOptions);

        auto *measureHint = new QLabel(
            trx(QStringLiteral("Results are shown under the charts and update with every sweep.")), panel);
        measureHint->setWordWrap(true);
        measureHint->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(measureHint);

        connect(m_measureMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateMeasurePanel(); });
        connect(m_filterType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateMeasurePanel(); });
        connect(m_filterAutoMarkers, &QCheckBox::toggled, this, [this](bool) { updateMeasurePanel(); });
        connect(m_filterPlaceMarkers, &QPushButton::clicked, this, &MainWindow::placeFilterMarkers);
        connect(m_measureVf, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { updateMeasurePanel(); });
        connect(m_measureSwr, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { updateMeasurePanel(); });
        connect(m_measureLength, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { updateMeasurePanel(); });
        connect(m_measureCable, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            const int ci = m_measureCable->currentData().toInt();
            if (ci >= 0 && ci < commonCables().size() && m_measureVf) {
                m_measureVf->setValue(commonCables()[ci].velocityFactor);
            }
            updateMeasurePanel();
        });
        connect(m_measureUseVfBtn, &QPushButton::clicked, this, [this] {
            QVector<SweepPoint> d = displayData();
            if (d.isEmpty() || !m_measureVf || !m_measureLength || m_measureLength->value() <= 0)
                return;
            if (m_channelsShowReverse && m_measureDirection && m_measureDirection->currentData().toInt() != 0)
                d = reverseMeasurement(d);
            const CableResult r = cableAnalysis(d, m_measureVf->value());
            if (!r.ok || !(r.delay > 0))
                return;
            const double vf = cableVelocityFactor(m_measureLength->value(), 2.0 * r.delay);
            if (std::isfinite(vf) && vf > 0) {
                m_measureVf->setValue(std::clamp(vf, 0.1, 1.0));
                updateMeasurePanel();
            }
        });

        // --- Limit test (WebVNA MeasurePanel "Limit test") ---
        auto *limHdr = new QLabel(QStringLiteral("Limit test"), panel);
        limHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(limHdr);
        m_limitEnable = new QCheckBox(QStringLiteral("Enable limit test"), panel);
        g->addWidget(m_limitEnable);
        auto *limForm = new QGridLayout();
        limForm->setHorizontalSpacing(6);
        limForm->setVerticalSpacing(4);
        limForm->setColumnMinimumWidth(0, 84);
        limForm->setColumnStretch(1, 1);
        limForm->addWidget(new QLabel(QStringLiteral("Test trace"), panel), 0, 0);
        m_limitTraceCombo = new QComboBox(panel);
        limForm->addWidget(m_limitTraceCombo, 0, 1);
        g->addLayout(limForm);

        auto makeLimitEditor = [&](const QString &title, QWidget **host, QVBoxLayout **layout, bool upper) {
            auto *head = new QHBoxLayout();
            auto *lab = new QLabel(title, panel);
            lab->setObjectName(QStringLiteral("labelStrong"));
            auto *add = new QToolButton(panel);
            add->setObjectName(QStringLiteral("panelTool"));
            add->setText(QStringLiteral("+ Add point"));
            head->addWidget(lab, 1);
            head->addWidget(add);
            g->addLayout(head);
            *host = new QWidget(panel);
            *layout = new QVBoxLayout(*host);
            (*layout)->setContentsMargins(0, 0, 0, 0);
            (*layout)->setSpacing(2);
            g->addWidget(*host);
            connect(add, &QToolButton::clicked, this, [this, upper] {
                QVector<LimitPoint> &pts = upper ? m_limitUpper : m_limitLower;
                const double f = (m_startSpin->value() + m_stopSpin->value()) * 0.5e6;
                pts << LimitPoint{f, pts.isEmpty() ? 0.0 : pts.last().value};
                rebuildLimitEditors();
                updateLimitTest();
            });
        };
        makeLimitEditor(QStringLiteral("Upper limit"), &m_limitUpperHost, &m_limitUpperLayout, true);
        makeLimitEditor(QStringLiteral("Lower limit"), &m_limitLowerHost, &m_limitLowerLayout, false);
        auto *limHint = new QLabel(QStringLiteral("Upper: the trace must stay at or below the line. Lower: at or above. "
                                                  "One point is a flat line; two or more give a sloped line. "
                                                  "Samples outside the configured range are not tested."),
                                   panel);
        limHint->setWordWrap(true);
        limHint->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(limHint);
        m_limitMarginLabel = new QLabel(panel);
        m_limitMarginLabel->setObjectName(QStringLiteral("dimLabel"));
        m_limitMarginLabel->setVisible(false);
        m_limitMarginLabel->setToolTip(QStringLiteral("Signed distance of the worst sample from its limit line; positive is margin, negative is a violation"));
        g->addWidget(m_limitMarginLabel);

        connect(m_limitEnable, &QCheckBox::toggled, this, [this](bool on) {
            m_limitEnabled = on;
            updateLimitTest();
        });
        connect(m_limitTraceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            m_limitTrace = m_limitTraceCombo->currentData().toInt();
            updateLimitTest();
        });
        g->addStretch(1);   // controls stay at the top; the section scrolls
}

    // --- Calibration ---
    {
        auto *g = addSection(QStringLiteral("Calibrate"));

        // Standards stacked per port exactly like the reference implementation: a "Port 1" heading with OPEN/SHORT/LOAD,
        // then (two-port only) a "Port 2" heading with the same three, then ISOLATION and THRU on
        // one two-column row.
        auto *port1Head = new QLabel(QStringLiteral("Port 1"), panel);
        port1Head->setObjectName(QStringLiteral("groupHead"));
        g->addWidget(port1Head);
        auto *stdRow1 = new QHBoxLayout();
        stdRow1->setSpacing(3);
        m_calOpenBtn = new QPushButton(QStringLiteral("Open"), panel);
        m_calShortBtn = new QPushButton(QStringLiteral("Short"), panel);
        m_calLoadBtn = new QPushButton(QStringLiteral("Load"), panel);
        m_calIsoBtn = new QPushButton(QStringLiteral("Isolation (optional)"), panel);
        m_calThruBtn = new QPushButton(QStringLiteral("Thru"), panel);
        for (QPushButton *b : {m_calOpenBtn, m_calShortBtn, m_calLoadBtn, m_calIsoBtn, m_calThruBtn})
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // Isolation is optional: it only improves S21 when the two ports leak into each other.
        m_calIsoBtn->setToolTip(QStringLiteral("Optional. Measure with both ports left open (no through "
                                              "connected); it only improves S21 on leaky setups."));
        m_calOpenBtn->setToolTip(QStringLiteral("Open standard on port 1"));
        m_calShortBtn->setToolTip(QStringLiteral("Short standard on port 1"));
        m_calLoadBtn->setToolTip(QStringLiteral("50 ohm load on port 1"));
        m_calThruBtn->setToolTip(QStringLiteral("Cable/adapter from port 1 to port 2"));
        stdRow1->addWidget(m_calOpenBtn, 1);
        stdRow1->addWidget(m_calShortBtn, 1);
        stdRow1->addWidget(m_calLoadBtn, 1);
        g->addLayout(stdRow1);

        m_calPort2Wrap = new QWidget(panel);
        auto *port2Box = new QVBoxLayout(m_calPort2Wrap);
        port2Box->setContentsMargins(0, 6, 0, 0);
        port2Box->setSpacing(3);
        auto *port2Head = new QLabel(QStringLiteral("Port 2"), m_calPort2Wrap);
        port2Head->setObjectName(QStringLiteral("groupHead"));
        port2Box->addWidget(port2Head);
        auto *port2Row = new QHBoxLayout();
        port2Row->setSpacing(3);
        const QStringList port2Labels{QStringLiteral("Open"), QStringLiteral("Short"), QStringLiteral("Load")};
        m_port2CalButtons.clear();
        for (int i = 0; i < port2Labels.size(); ++i) {
            auto *button = new QPushButton(port2Labels[i], m_calPort2Wrap);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            port2Row->addWidget(button, 1);
            m_port2CalButtons.append(button);
            connect(button, &QPushButton::clicked, this, [this, i] { measureStandard(5 + i); });
        }
        port2Box->addLayout(port2Row);
        g->addWidget(m_calPort2Wrap);

        auto *stdRow2 = new QHBoxLayout();
        stdRow2->setSpacing(3);
        stdRow2->addWidget(m_calIsoBtn, 1);
        stdRow2->addWidget(m_calThruBtn, 1);
        g->addLayout(stdRow2);

        m_calProgress = new QProgressBar(panel);
        m_calProgress->setRange(0, 0);   // indefinite: a software-averaged capture has no mid-sweep progress
        m_calProgress->setTextVisible(true);
        m_calProgress->setAlignment(Qt::AlignCenter);
        m_calProgress->setVisible(false);
        g->addWidget(m_calProgress);

        auto *calRow = new QHBoxLayout();
        m_calLabel = new QLabel(QStringLiteral("CAL: none"), panel);
        m_calClearBtn = new QPushButton(QStringLiteral("Reset"), panel);
        m_calClearBtn->setToolTip(QStringLiteral("Drop the staged measurements and the active calibration"));
        calRow->addWidget(m_calLabel, 1);
        calRow->addWidget(m_calClearBtn);
        g->addLayout(calRow);

        m_calResidualLabel = new QLabel(panel);
        m_calResidualLabel->setObjectName(QStringLiteral("dimLabel"));
        m_calResidualLabel->setWordWrap(true);
        m_calResidualLabel->setVisible(false);
        m_calResidualLabel->setToolTip(QStringLiteral("How well the measured LOAD standard corrects back to its ideal reflection; more negative is better (below −40 dB is good)"));
        g->addWidget(m_calResidualLabel);

        // Staged calibration: measuring a standard only stages it; "Done (apply)" computes the
        // error terms (WebVNA CalibrationPanel "Done (apply)" / "Discard").
        auto *calApplyRow = new QHBoxLayout();
        auto *doneBtn = new QPushButton(QStringLiteral("Done (apply)"), panel);
        auto *discardBtn = new QPushButton(QStringLiteral("Discard"), panel);
        discardBtn->setToolTip(QStringLiteral("Throw away the standards measured since the last apply"));
        calApplyRow->addWidget(doneBtn);
        calApplyRow->addWidget(discardBtn);
        g->addLayout(calApplyRow);
        m_calDoneBtn = doneBtn;
        m_calDiscardBtn = discardBtn;
        connect(doneBtn, &QPushButton::clicked, this, &MainWindow::applyCalStaged);
        connect(discardBtn, &QPushButton::clicked, this, &MainWindow::discardCalStaged);

        // Active-calibration switches (WebVNA CalibrationPanel "Active calibration").
        m_calApplyCheck = new QCheckBox(QStringLiteral("Apply calibration"), panel);
        m_calApplyCheck->setChecked(true);
        m_calApplyCheck->setToolTip(QStringLiteral("Show calibrated traces; turn off to see the raw measurement"));
        g->addWidget(m_calApplyCheck);
        m_deviceCalCheck = new QCheckBox(QStringLiteral("Use device's own calibration"), panel);
        m_deviceCalCheck->setToolTip(QStringLiteral("Read the data calibrated by the device's own firmware "
                                                   "(LiteVNA DATA_MODE 3, nanoVNA masked scan)"));
        g->addWidget(m_deviceCalCheck);
        auto *calRangeBtn = new QPushButton(QStringLiteral("Cal range → sweep"), panel);
        calRangeBtn->setToolTip(QStringLiteral("Set the sweep to the range the calibration covers"));
        g->addWidget(calRangeBtn);

        m_enhancedCheck = new QCheckBox(QStringLiteral("Enhanced response (S21)"), panel);
        g->addWidget(m_enhancedCheck);
        m_ecalBtn = new QPushButton(QStringLiteral("Electronic calibration..."), panel);
        g->addWidget(m_ecalBtn);

        connect(m_calApplyCheck, &QCheckBox::toggled, this, [this](bool on) {
            m_calApply = on;
            updatePaneData();
        });
        connect(m_deviceCalCheck, &QCheckBox::toggled, this, [this](bool on) {
            if (on && m_segmentedSweep) {
                // The firmware's own calibration is tied to its normal sweep grid. Across custom
                // segments its error terms would have to be interpolated, which is exactly what
                // this mode must avoid. Keep the box clickable so the user gets an explanation.
                m_deviceCal = false;
                {
                    QSignalBlocker b(m_deviceCalCheck);
                    m_deviceCalCheck->setChecked(false);
                }
                if (m_dev && m_dev->isOpen())
                    m_dev->setDeviceCal(false);
                syncCalApplyAvailability();
                updatePaneData();
                updateCalLabel();
                QMessageBox::information(
                    this, trx(QStringLiteral("Device cal")),
                    trx(QStringLiteral("Device calibration cannot be used in segmented sweep mode. "
                                       "The device's calibration would be interpolated across the segments. "
                                       "Turn off segmented sweep first.")));
                return;
            }
            if (on && !(m_dev && m_dev->isOpen() && m_dev->supportsDeviceCal())) {
                // Only a device whose firmware can return calibrated data may be switched on.
                m_deviceCal = false;
                QSignalBlocker b(m_deviceCalCheck);
                m_deviceCalCheck->setChecked(false);
                m_deviceLabel->setText(trx(QStringLiteral("This device cannot report its own calibration")));
                return;
            }
            m_deviceCal = on;
            changeDeviceCalSource();
            syncCalApplyAvailability();
            updatePaneData();
        });
        connect(calRangeBtn, &QPushButton::clicked, this, [this] {
            if (m_cal.freqs.size() < 2) {
                m_deviceLabel->setText(QStringLiteral("No calibration range yet"));
                return;
            }
            setStimulusRange(m_cal.freqs.first() / 1e6, m_cal.freqs.last() / 1e6);
            if (m_dev && m_dev->isOpen() && !m_continuous)
                runSweep();
        });

        // Calibration coefficients (kit).
        auto *kitHdr = new QLabel(QStringLiteral("Calibration coefficients"), panel);
        kitHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(kitHdr);
        auto *kitRow = new QHBoxLayout();
        auto *idealBtn = new QPushButton(QStringLiteral("Ideal"), panel);
        auto *importBtn = new QPushButton(QStringLiteral("Import"), panel);
        auto *exportBtn = new QPushButton(QStringLiteral("Export"), panel);
        kitRow->addWidget(idealBtn);
        kitRow->addWidget(importBtn);
        kitRow->addWidget(exportBtn);
        g->addLayout(kitRow);

        auto *kitGrid = new QGridLayout();
        kitGrid->setHorizontalSpacing(6);
        kitGrid->setVerticalSpacing(2);
        kitGrid->setColumnMinimumWidth(0, 96);
        kitGrid->setColumnMinimumWidth(2, 96);
        const char *kitLabels[19] = {
            // Every coefficient carries its unit, matching the WebVNA reference: the higher-order
            // open/short terms are stored in 1e-27 F/Hz, 1e-36 F/Hz² ... (see calibration.cpp).
            "Open C0 (fF)", "Open C1 (1e-27 F/Hz)", "Open C2 (1e-36 F/Hz²)", "Open C3 (1e-45 F/Hz³)",
            "Open delay (ps)", "Open loss (GΩ/s)",
            "Short L0 (pH)", "Short L1 (1e-24 H/Hz)", "Short L2 (1e-33 H/Hz²)", "Short L3 (1e-42 H/Hz³)",
            "Short delay (ps)", "Short loss (GΩ/s)",
            "Load R (Ω)", "Load L (pH)", "Load C− (pF)", "Load delay (ps)", "Load loss (GΩ/s)",
            "Thru delay (ps)", "Thru loss (GΩ/s)"};
        for (int i = 0; i < 19; ++i) {
            auto *lab = new QLabel(panel);
            // Every coefficient shows its unit on a second line in a smaller font: the name stays at
            // the normal size and the unit is uniform across all nineteen fields. Inside the unit the
            // spaces and the "/" are made non-breaking, so a narrow dock can never split "1e-36 F/" /
            // "Hz²" in the middle of the unit.
            const QString text = QString::fromUtf8(kitLabels[i]);
            const int paren = text.indexOf(QLatin1Char('('));
            if (paren > 0) {
                QString unit = text.mid(paren);
                unit.replace(QLatin1Char(' '), QChar(0x00A0));              // no-break space
                unit.replace(QLatin1Char('/'), QStringLiteral("/\u2060"));  // word joiner after the slash
                lab->setTextFormat(Qt::RichText);
                lab->setText(text.left(paren).trimmed() + QStringLiteral("<br><span style='font-size:9px'>")
                             + unit + QStringLiteral("</span>"));
            } else {
                lab->setText(text);
            }
            auto *sp = new QDoubleSpinBox(panel);
            sp->setRange((i == 12) ? 0.1 : -1e9, 1e9);
            sp->setDecimals(4);
            sp->setMinimumWidth(76);
            kitGrid->addWidget(lab, i / 2, (i % 2) * 2);
            kitGrid->addWidget(sp, i / 2, (i % 2) * 2 + 1);
            m_kitSpins << sp;
            connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { onKitChanged(); });
        }
        g->addLayout(kitGrid);
        m_kitCFirst = new QCheckBox(QStringLiteral("Load C first (C− before L)"), panel);
        g->addWidget(m_kitCFirst);
        connect(m_kitCFirst, &QCheckBox::toggled, this, [this](bool) { onKitChanged(); });
        m_kitNameLabel = new QLabel(QStringLiteral("Coefficients: Ideal"), panel);
        g->addWidget(m_kitNameLabel);

        // Port extension and advanced de-embedding share one Calibrate sub-window with
        // capability-specific tabs. There is no second De-embedding button in the main sidebar.
        m_portExtensionBtn = new QPushButton(QStringLiteral("De-embedding"), panel);
        m_portExtensionBtn->setToolTip(QStringLiteral("Open de-embedding and port extension settings"));
        g->addWidget(m_portExtensionBtn);
        m_portExtensionDialog = new QDialog(this);
        m_portExtensionDialog->setObjectName(QStringLiteral("portExtensionDialog"));
        m_portExtensionDialog->setWindowTitle(trx(QStringLiteral("De-embedding")));
        auto *peDialogLayout = new QVBoxLayout(m_portExtensionDialog);
        m_processingTabs = new QTabWidget(m_portExtensionDialog);
        peDialogLayout->addWidget(m_processingTabs);
        auto *pePage = new QWidget(m_processingTabs);
        auto *pePageLayout = new QVBoxLayout(pePage);
        pePageLayout->setContentsMargins(0, 0, 0, 0);
        auto *peHost = new QWidget(pePage);
        auto *peLayout = new QVBoxLayout(peHost);
        peLayout->setContentsMargins(0, 0, 0, 0);
        peLayout->setSpacing(4);
        auto *peTitle = new QLabel(QStringLiteral("Port extension / electrical delay"), peHost);
        peTitle->setObjectName(QStringLiteral("subHeader"));
        peLayout->addWidget(peTitle);
        auto *peScroll = new QScrollArea(pePage);
        peScroll->setWidgetResizable(true);
        peScroll->setFrameShape(QFrame::NoFrame);
        peScroll->setWidget(peHost);
        pePageLayout->addWidget(peScroll);
        m_processingTabs->addTab(pePage, trx(QStringLiteral("Port extension")));

        // The De-embedding tab is populated below, after all calibration controls are built.
        auto *dePage = new QWidget(m_processingTabs);
        auto *dePageLayout = new QVBoxLayout(dePage);
        dePageLayout->setContentsMargins(0, 0, 0, 0);
        auto *deScroll = new QScrollArea(dePage);
        deScroll->setWidgetResizable(true);
        deScroll->setFrameShape(QFrame::NoFrame);
        deembeddingContent = new QWidget(deScroll);
        deembeddingLayout = new QVBoxLayout(deembeddingContent);
        deembeddingLayout->setContentsMargins(4, 4, 4, 4);
        deembeddingLayout->setSpacing(4);
        deScroll->setWidget(deembeddingContent);
        dePageLayout->addWidget(deScroll);
        m_deembeddingPage = dePage;
        m_processingTabs->addTab(dePage, trx(QStringLiteral("De-embedding")));
        m_processingTabs->tabBar()->moveTab(m_processingTabs->indexOf(dePage), 0);
        m_processingTabs->setCurrentWidget(dePage);
        connect(m_portExtensionBtn, &QPushButton::clicked, this, [this] {
            if (!m_portExtensionDialog)
                return;
            m_portExtensionDialog->show();
            m_portExtensionDialog->raise();
            m_portExtensionDialog->activateWindow();
        });
        auto addPeGroup = [&](const QString &title) {
            auto *head = new QLabel(title, peHost);
            head->setObjectName(QStringLiteral("groupHead"));
            peLayout->addWidget(head);
            auto *grid = new QGridLayout();
            grid->setHorizontalSpacing(6);
            grid->setVerticalSpacing(2);
            peLayout->addLayout(grid);
            return grid;
        };
        auto addPe = [&](QGridLayout *grid, const QString &label, int row, double minV, double maxV,
                         int decimals = 6) -> QDoubleSpinBox * {
            auto *lab = new QLabel(label, peHost);
            auto *sp = new QDoubleSpinBox(peHost);
            sp->setRange(minV, maxV);
            sp->setDecimals(decimals);
            sp->setMinimumWidth(decimals >= 12 ? 150 : 84);
            if (decimals >= 12) {
                sp->setSingleStep(1e-12);   // 1 ps per arrow click
                sp->setDecimals(12);
            }
            grid->addWidget(lab, row, 0);
            grid->addWidget(sp, row, 1);
            return sp;
        };

        auto *pe1 = addPeGroup(QStringLiteral("Port 1"));
        m_peS11Delay = addPe(pe1, QStringLiteral("S11 delay (s)"), 0, -1e-3, 1e-3, 12);
        m_peS11Len = addPe(pe1, QStringLiteral("S11 port extension (m)"), 1, -1e3, 1e3);
        m_peS11DcLoss = addPe(pe1, QStringLiteral("S11 DC loss (dB)"), 2, -100, 100);
        m_peS11Loss = addPe(pe1, QStringLiteral("S11 loss (dB)"), 3, -100, 100);
        m_peS11LossFreq = addPe(pe1, QStringLiteral("S11 loss freq (Hz)"), 4, 0, 1e12);
        auto *pe1Row = new QHBoxLayout();
        auto *peOpenBtn = new QPushButton(QStringLiteral("Open"), peHost);
        auto *peShortBtn = new QPushButton(QStringLiteral("Short"), peHost);
        peOpenBtn->setToolTip(QStringLiteral("Measure an open at the far end of port 1's extension"));
        peShortBtn->setToolTip(QStringLiteral("Measure a short at the far end of port 1's extension"));
        pe1Row->addWidget(peOpenBtn);
        pe1Row->addWidget(peShortBtn);
        peLayout->addLayout(pe1Row);

        // Port 2 group: only a two-port VNA measures a real S22.
        m_pePort2Wrap = new QWidget(peHost);
        auto *pe2WrapLayout = new QVBoxLayout(m_pePort2Wrap);
        pe2WrapLayout->setContentsMargins(0, 6, 0, 0);
        pe2WrapLayout->setSpacing(2);
        auto *pe2Head = new QLabel(QStringLiteral("Port 2"), m_pePort2Wrap);
        pe2Head->setObjectName(QStringLiteral("groupHead"));
        pe2WrapLayout->addWidget(pe2Head);
        auto *pe2 = new QGridLayout();
        pe2->setHorizontalSpacing(6);
        pe2->setVerticalSpacing(2);
        pe2WrapLayout->addLayout(pe2);
        auto addPe2 = [&](const QString &label, int row, double minV, double maxV,
                          int decimals = 6) -> QDoubleSpinBox * {
            auto *lab = new QLabel(label, m_pePort2Wrap);
            auto *sp = new QDoubleSpinBox(m_pePort2Wrap);
            sp->setRange(minV, maxV);
            sp->setDecimals(decimals);
            sp->setMinimumWidth(decimals >= 12 ? 150 : 84);
            if (decimals >= 12)
                sp->setSingleStep(1e-12);
            pe2->addWidget(lab, row, 0);
            pe2->addWidget(sp, row, 1);
            return sp;
        };
        m_peS22Delay = addPe2(QStringLiteral("S22 delay (s)"), 0, -1e-3, 1e-3, 12);
        m_peS22Len = addPe2(QStringLiteral("S22 port extension (m)"), 1, -1e3, 1e3);
        m_peS22DcLoss = addPe2(QStringLiteral("S22 DC loss (dB)"), 2, -100, 100);
        m_peS22Loss = addPe2(QStringLiteral("S22 loss (dB)"), 3, -100, 100);
        m_peS22LossFreq = addPe2(QStringLiteral("S22 loss freq (Hz)"), 4, 0, 1e12);
        auto *pe2Row = new QHBoxLayout();
        auto *pe2OpenBtn = new QPushButton(QStringLiteral("Open"), m_pePort2Wrap);
        auto *pe2ShortBtn = new QPushButton(QStringLiteral("Short"), m_pePort2Wrap);
        pe2OpenBtn->setToolTip(QStringLiteral("Measure an open at the far end of port 2's extension"));
        pe2ShortBtn->setToolTip(QStringLiteral("Measure a short at the far end of port 2's extension"));
        pe2Row->addWidget(pe2OpenBtn);
        pe2Row->addWidget(pe2ShortBtn);
        pe2WrapLayout->addLayout(pe2Row);
        peLayout->addWidget(m_pePort2Wrap);

        // Reverse transmission group: S12 has its own delay/offset so the reverse path does not
        // inherit the forward S21 settings on a non-reciprocal fixture.
        m_peS12Wrap = new QWidget(peHost);
        auto *pe12WrapLayout = new QVBoxLayout(m_peS12Wrap);
        pe12WrapLayout->setContentsMargins(0, 6, 0, 0);
        pe12WrapLayout->setSpacing(2);
        auto *pe12Head = new QLabel(QStringLiteral("Reverse transmission (S12)"), m_peS12Wrap);
        pe12Head->setObjectName(QStringLiteral("groupHead"));
        pe12WrapLayout->addWidget(pe12Head);
        auto *pe12 = new QGridLayout();
        pe12->setHorizontalSpacing(6);
        pe12->setVerticalSpacing(2);
        pe12WrapLayout->addLayout(pe12);
        auto addPe12 = [&](const QString &label, int row, double minV, double maxV,
                           int decimals = 6) -> QDoubleSpinBox * {
            auto *lab = new QLabel(label, m_peS12Wrap);
            auto *sp = new QDoubleSpinBox(m_peS12Wrap);
            sp->setRange(minV, maxV);
            sp->setDecimals(decimals);
            sp->setMinimumWidth(decimals >= 12 ? 150 : 84);
            if (decimals >= 12)
                sp->setSingleStep(1e-12);
            pe12->addWidget(lab, row, 0);
            pe12->addWidget(sp, row, 1);
            return sp;
        };
        m_peS12Delay = addPe12(QStringLiteral("S12 delay (s)"), 0, -1e-3, 1e-3, 12);
        m_peS12Offset = addPe12(QStringLiteral("S12 offset (dB)"), 1, -100, 100);
        peLayout->addWidget(m_peS12Wrap);

        // Shared terms: the velocity factor converts metres to delay for both ports, and the S21
        // terms apply to the transmitted path.
        auto *peShared = addPeGroup(QStringLiteral("Both ports"));
        m_peVf = addPe(peShared, QStringLiteral("Velocity factor"), 0, 0.1, 1.0);
        m_peS21Wrap = new QWidget(peHost);
        auto *peS21Grid = new QGridLayout(m_peS21Wrap);
        peS21Grid->setContentsMargins(0, 0, 0, 0);
        peS21Grid->setHorizontalSpacing(6);
        peS21Grid->setVerticalSpacing(2);
        m_peS21Delay = addPe(peS21Grid, QStringLiteral("S21 delay (s)"), 0, -1e-3, 1e-3, 12);
        m_peS21Offset = addPe(peS21Grid, QStringLiteral("S21 offset (dB)"), 1, -100, 100);
        peLayout->addWidget(m_peS21Wrap);
        m_peVf->setValue(0.66);
        auto *peRow = new QHBoxLayout();
        auto *peAutoBtn = new QPushButton(QStringLiteral("Auto delay"), peHost);
        peAutoBtn->setToolTip(QStringLiteral("Set the active trace's port-extension delay from its phase slope (marker if enabled, else the whole sweep)"));
        auto *peResetBtn = new QPushButton(QStringLiteral("Reset extension"), peHost);
        peRow->addWidget(peAutoBtn, 1);
        peRow->addWidget(peResetBtn, 1);
        peLayout->addLayout(peRow);
        connect(peAutoBtn, &QPushButton::clicked, this, &MainWindow::autoElectricalDelay);
        auto *peHint = new QLabel(QStringLiteral("Assumes an ideal open/short."), peHost);
        peHint->setWordWrap(true);
        peLayout->addWidget(peHint);
        auto *peCloseBtn = new QPushButton(QStringLiteral("Close"), m_portExtensionDialog);
        peDialogLayout->addWidget(peCloseBtn);
        connect(peCloseBtn, &QPushButton::clicked, m_portExtensionDialog, &QDialog::close);
        m_portExtensionDialog->resize(640, 800);

        connect(m_calOpenBtn, &QPushButton::clicked, this, &MainWindow::measureOpen);
        connect(m_calShortBtn, &QPushButton::clicked, this, &MainWindow::measureShort);
        connect(m_calLoadBtn, &QPushButton::clicked, this, &MainWindow::measureLoad);
        connect(m_calIsoBtn, &QPushButton::clicked, this, &MainWindow::measureIsolation);
        connect(m_calThruBtn, &QPushButton::clicked, this, &MainWindow::measureThru);
        connect(m_calClearBtn, &QPushButton::clicked, this, &MainWindow::clearCal);
        connect(m_enhancedCheck, &QCheckBox::toggled, this, &MainWindow::toggleEnhanced);
        connect(m_ecalBtn, &QPushButton::clicked, this, &MainWindow::openEcal);
        connect(idealBtn, &QPushButton::clicked, this, &MainWindow::resetIdealKit);
        connect(importBtn, &QPushButton::clicked, this, &MainWindow::importKit);
        connect(exportBtn, &QPushButton::clicked, this, &MainWindow::exportKit);

        // Save / recall, like the reference implementation: a name field with Save, then one row per stored slot with
        // Recall and ×, and the file export/import below.
        auto *slotHdr = new QLabel(QStringLiteral("Save / recall"), panel);
        slotHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(slotHdr);
        auto *slotRow = new QHBoxLayout();
        m_calSlotName = new QLineEdit(panel);
        m_calSlotName->setPlaceholderText(trx(QStringLiteral("Name")));
        auto *slotSaveBtn = new QPushButton(QStringLiteral("Save"), panel);
        slotRow->addWidget(m_calSlotName, 1);
        slotRow->addWidget(slotSaveBtn);
        g->addLayout(slotRow);
        m_calSlotList = new QWidget(panel);
        m_calSlotListLayout = new QVBoxLayout(m_calSlotList);
        m_calSlotListLayout->setContentsMargins(0, 0, 0, 0);
        m_calSlotListLayout->setSpacing(2);
        g->addWidget(m_calSlotList);
        auto *slotFileRow = new QHBoxLayout();
        auto *saveSlotBtn = new QPushButton(QStringLiteral("Export file"), panel);
        auto *loadSlotBtn = new QPushButton(QStringLiteral("Import file"), panel);
        slotFileRow->addWidget(saveSlotBtn, 1);
        slotFileRow->addWidget(loadSlotBtn, 1);
        g->addLayout(slotFileRow);
        connect(slotSaveBtn, &QPushButton::clicked, this, [this] {
            saveNamedCalSlot(m_calSlotName->text().trimmed());
        });
        connect(m_calSlotName, &QLineEdit::returnPressed, this, [this] {
            saveNamedCalSlot(m_calSlotName->text().trimmed());
        });
        connect(saveSlotBtn, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Save calibration slot")),
                                                              QStringLiteral("cal-slot.json"),
                                                              QStringLiteral("JSON (*.json)"));
            if (path.isEmpty())
                return;
            QSaveFile f(path);
            if (!f.open(QIODevice::WriteOnly)) {
                QMessageBox::warning(this, trx(QStringLiteral("Export calibration slot")), f.errorString());
                return;
            }
            const CalData &active = m_calDirty && m_calSnapshotValid ? m_calSnapshot : m_cal;
            const QByteArray payload = QJsonDocument(calDataToJson(active, m_correction, m_fullCal)).toJson();
            if (f.write(payload) != payload.size() || !f.commit()) {
                QMessageBox::warning(this, trx(QStringLiteral("Export calibration slot")), f.errorString());
                return;
            }
            notifySaved(path);
        });
        connect(loadSlotBtn, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Load calibration slot")), QString(),
                                                              QStringLiteral("JSON (*.json)"));
            if (path.isEmpty())
                return;
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) {
                QMessageBox::warning(this, trx(QStringLiteral("Load calibration slot")), f.errorString());
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            CalData cal;
            Correction corr;
            QString err;
            std::optional<calibration12::TwelveTerm> full;
            if (!calDataFromJson(o, &cal, &corr, &err, &full)) {
                QMessageBox::warning(this, trx(QStringLiteral("Load calibration slot")), err);
                return;
            }
            if (full && m_activeDeviceProfile != 2) {
                QMessageBox::warning(this, trx(QStringLiteral("Load calibration slot")),
                                     trx(QStringLiteral("This two-port calibration requires the LibreVNA profile.")));
                return;
            }
            cancelPendingCapture();
            m_fullCal = std::move(full);
            m_fullStandards.clear();
            m_calDirty = false;
            m_calSnapshotValid = false;
            m_cal = cal;
            m_kit = cal.kit;
            m_correction = corr;
            m_terms = computeErrorTerms(m_cal);
            m_calActive = m_fullCal.has_value() || m_terms.valid;
            saveActiveCalibration(deviceProfileKey());
            writeKitToWidgets();
            syncPortExtensionWidgets();
            updateCalLabel();
            updatePaneData();
        });
        rebuildCalSlotList();
        connect(peOpenBtn, &QPushButton::clicked, this, [this] { measurePortExtension(1, 0); });
        connect(peShortBtn, &QPushButton::clicked, this, [this] { measurePortExtension(1, 1); });
        connect(pe2OpenBtn, &QPushButton::clicked, this, [this] { measurePortExtension(2, 0); });
        connect(pe2ShortBtn, &QPushButton::clicked, this, [this] { measurePortExtension(2, 1); });
        connect(peResetBtn, &QPushButton::clicked, this, &MainWindow::resetPortExtension);
        connect(m_peS12Delay, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { applyPortExtensionFromWidgets(); });
        connect(m_peS12Offset, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double) { applyPortExtensionFromWidgets(); });
        connect(m_peS11Delay, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingPe) return;
            m_updatingPe = true;
            m_peS11Len->setValue(v / 2.0 * SPEED_OF_LIGHT * std::max(0.1, m_peVf->value()));
            m_updatingPe = false;
            applyPortExtensionFromWidgets();
        });
        connect(m_peS11Len, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingPe) return;
            m_updatingPe = true;
            m_peS11Delay->setValue(2.0 * v / (SPEED_OF_LIGHT * std::max(0.1, m_peVf->value())));
            m_updatingPe = false;
            applyPortExtensionFromWidgets();
        });
        connect(m_peS22Delay, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingPe) return;
            m_updatingPe = true;
            m_peS22Len->setValue(v / 2.0 * SPEED_OF_LIGHT * std::max(0.1, m_peVf->value()));
            m_updatingPe = false;
            applyPortExtensionFromWidgets();
        });
        connect(m_peS22Len, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            if (m_updatingPe) return;
            m_updatingPe = true;
            m_peS22Delay->setValue(2.0 * v / (SPEED_OF_LIGHT * std::max(0.1, m_peVf->value())));
            m_updatingPe = false;
            applyPortExtensionFromWidgets();
        });
        connect(m_peVf, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) {
            if (m_updatingPe) return;
            m_updatingPe = true;
            const double vf = std::max(0.1, m_peVf->value());
            m_peS11Len->setValue(m_peS11Delay->value() / 2.0 * SPEED_OF_LIGHT * vf);
            m_peS22Len->setValue(m_peS22Delay->value() / 2.0 * SPEED_OF_LIGHT * vf);
            m_updatingPe = false;
            applyPortExtensionFromWidgets();
        });
        for (QDoubleSpinBox *sp : {m_peS11DcLoss, m_peS11Loss, m_peS11LossFreq, m_peS22DcLoss,
                                   m_peS22Loss, m_peS22LossFreq, m_peS21Delay, m_peS21Offset})
            connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { applyPortExtensionFromWidgets(); });

        writeKitToWidgets();
        g->addStretch(1);   // controls stay at the top; the section scrolls
}

    // --- De-embedding and reference impedance ---
    {
        auto *g = deembeddingLayout;
        // Advanced de-embedding and the display reference impedance. These stages run after
        // calibration and the port extension but before traces/markers/export.
        auto *deHdr = new QLabel(QStringLiteral("Reference impedance and de-embedding"), panel);
        deHdr->setObjectName(QStringLiteral("subHeader"));
        g->addWidget(deHdr);
        auto *z0Row = new QHBoxLayout();
        z0Row->addWidget(new QLabel(QStringLiteral("Reference impedance"), panel));
        m_displayZ0Spin = new QDoubleSpinBox(panel);
        m_displayZ0Spin->setRange(10.0, 1000.0);
        m_displayZ0Spin->setDecimals(3);
        m_displayZ0Spin->setSingleStep(5.0);
        m_displayZ0Spin->setSuffix(QStringLiteral(" Ω"));
        m_displayZ0Spin->setValue(50.0);
        m_displayZ0Spin->setToolTip(QStringLiteral("Display/analysis/export reference impedance. The VNA calibration basis remains 50 Ω."));
        z0Row->addWidget(m_displayZ0Spin, 1);
        g->addLayout(z0Row);
        connect(m_displayZ0Spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
            changeDisplayReference(v);
            refreshGraphsNow();
            scheduleSessionSave();
        });

        m_twoThruSection = new QWidget(deembeddingContent);
        auto *twoSectionLayout = new QVBoxLayout(m_twoThruSection);
        twoSectionLayout->setContentsMargins(0, 0, 0, 0);
        twoSectionLayout->setSpacing(4);
        g->addWidget(m_twoThruSection);
        m_twoThruCheck = new QCheckBox(QStringLiteral("Two-Thru fixture de-embedding"), m_twoThruSection);
        m_twoThruCheck->setToolTip(QStringLiteral("Remove identical fixtures on both ports using a 2xThru measurement"));
        twoSectionLayout->addWidget(m_twoThruCheck);
        auto *twoRow = new QHBoxLayout();
        m_twoThruCaptureBtn = new QPushButton(QStringLiteral("Use current sweep as 2xThru"), m_twoThruSection);
        m_twoThruCheck->setEnabled(false);
        m_twoThruClearBtn = new QPushButton(QStringLiteral("Clear"), m_twoThruSection);
        twoRow->addWidget(m_twoThruCaptureBtn);
        twoRow->addWidget(m_twoThruClearBtn);
        twoSectionLayout->addLayout(twoRow);
        m_twoThruLabel = new QLabel(QStringLiteral("No 2xThru fixture captured"), m_twoThruSection);
        m_twoThruLabel->setObjectName(QStringLiteral("dimLabel"));
        m_twoThruLabel->setWordWrap(true);
        twoSectionLayout->addWidget(m_twoThruLabel);
        connect(m_twoThruCheck, &QCheckBox::toggled, this, [this](bool) { updatePaneData(); scheduleSessionSave(); });
        connect(m_twoThruCaptureBtn, &QPushButton::clicked, this, &MainWindow::captureTwoThruFixture);
        connect(m_twoThruClearBtn, &QPushButton::clicked, this, &MainWindow::clearTwoThruFixture);

        m_throughSection = new QWidget(deembeddingContent);
        auto *throughSectionLayout = new QVBoxLayout(m_throughSection);
        throughSectionLayout->setContentsMargins(0, 0, 0, 0);
        throughSectionLayout->setSpacing(4);
        g->addWidget(m_throughSection);
        m_throughNormCheck = new QCheckBox(QStringLiteral("Through normalization"), m_throughSection);
        m_throughNormCheck->setToolTip(QStringLiteral("Normalize measured transmission using a through reference"));
        throughSectionLayout->addWidget(m_throughNormCheck);
        auto *direction = new QHBoxLayout();
        direction->addWidget(new QLabel(QStringLiteral("Through direction"), m_throughSection));
        m_throughDirection = new QComboBox(m_throughSection);
        m_throughDirection->addItem(QStringLiteral("Automatic"), false);
        m_throughDirection->addItem(QStringLiteral("S21 only"), true);
        direction->addWidget(m_throughDirection, 1);
        throughSectionLayout->addLayout(direction);
        auto *thruRow = new QHBoxLayout();
        m_throughNormCaptureBtn = new QPushButton(QStringLiteral("Use current sweep as through"), m_throughSection);
        m_throughNormCheck->setEnabled(false);
        m_throughNormClearBtn = new QPushButton(QStringLiteral("Clear"), m_throughSection);
        thruRow->addWidget(m_throughNormCaptureBtn);
        thruRow->addWidget(m_throughNormClearBtn);
        throughSectionLayout->addLayout(thruRow);
        m_throughNormLabel = new QLabel(QStringLiteral("No through standard captured"), m_throughSection);
        m_throughNormLabel->setObjectName(QStringLiteral("dimLabel"));
        m_throughNormLabel->setWordWrap(true);
        throughSectionLayout->addWidget(m_throughNormLabel);
        connect(m_throughNormCheck, &QCheckBox::toggled, this, [this](bool) { updatePaneData(); scheduleSessionSave(); });
        connect(m_throughNormCaptureBtn, &QPushButton::clicked, this, &MainWindow::captureThroughNormalization);
        connect(m_throughNormClearBtn, &QPushButton::clicked, this, &MainWindow::clearThroughNormalization);
        buildReferenceTools(g);

        m_matchingCheck = new QCheckBox(QStringLiteral("Matching network"), panel);
        m_matchingCheck->setToolTip(QStringLiteral("Embed or de-embed a cascade of series/shunt R, L and C networks"));
        g->addWidget(m_matchingCheck);
        auto *matchRow = new QHBoxLayout();
        m_matchingOperation = new QComboBox(panel);
        m_matchingOperation->addItem(QStringLiteral("Embed"), 0);
        m_matchingOperation->addItem(QStringLiteral("De-embed"), 1);
        m_matchingPort = new QComboBox(panel);
        m_matchingPort->addItem(QStringLiteral("Port 1"), 1);
        m_matchingPort->addItem(QStringLiteral("Port 2"), 2);
        matchRow->addWidget(m_matchingOperation);
        matchRow->addWidget(m_matchingPort);
        g->addLayout(matchRow);
        auto *compRow = new QHBoxLayout();
        m_matchingComponentType = new QComboBox(panel);
        m_matchingComponentType->addItem(QStringLiteral("Series R"), int(MatchingComponentType::SeriesR));
        m_matchingComponentType->addItem(QStringLiteral("Series L"), int(MatchingComponentType::SeriesL));
        m_matchingComponentType->addItem(QStringLiteral("Series C"), int(MatchingComponentType::SeriesC));
        m_matchingComponentType->addItem(QStringLiteral("Shunt R"), int(MatchingComponentType::ParallelR));
        m_matchingComponentType->addItem(QStringLiteral("Shunt L"), int(MatchingComponentType::ParallelL));
        m_matchingComponentType->addItem(QStringLiteral("Shunt C"), int(MatchingComponentType::ParallelC));
        m_matchingComponentValue = new QDoubleSpinBox(panel);
        m_matchingComponentValue->setRange(0.001, 1e9);
        m_matchingComponentValue->setDecimals(3);
        m_matchingComponentValue->setSuffix(QStringLiteral(" Ω"));
        m_matchingComponentValue->setValue(50.0);
        compRow->addWidget(m_matchingComponentType, 1);
        compRow->addWidget(m_matchingComponentValue, 1);
        g->addLayout(compRow);
        auto *compBtnRow = new QHBoxLayout();
        m_matchingAddBtn = new QPushButton(QStringLiteral("Add component"), panel);
        m_matchingClearBtn = new QPushButton(QStringLiteral("Clear network"), panel);
        compBtnRow->addWidget(m_matchingAddBtn);
        compBtnRow->addWidget(m_matchingClearBtn);
        g->addLayout(compBtnRow);
        m_matchingLabel = new QLabel(QStringLiteral("No matching components"), panel);
        m_matchingLabel->setObjectName(QStringLiteral("dimLabel"));
        m_matchingLabel->setWordWrap(true);
        g->addWidget(m_matchingLabel);
        const auto updateMatchValueUi = [this] {
            const auto type = MatchingComponentType(m_matchingComponentType->currentData().toInt());
            if (type == MatchingComponentType::SeriesR || type == MatchingComponentType::ParallelR) {
                m_matchingComponentValue->setSuffix(QStringLiteral(" Ω"));
                m_matchingComponentValue->setValue(50.0);
            } else if (type == MatchingComponentType::SeriesL || type == MatchingComponentType::ParallelL) {
                m_matchingComponentValue->setSuffix(QStringLiteral(" nH"));
                m_matchingComponentValue->setValue(100.0);
            } else {
                m_matchingComponentValue->setSuffix(QStringLiteral(" pF"));
                m_matchingComponentValue->setValue(10.0);
            }
        };
        connect(m_matchingComponentType, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [updateMatchValueUi](int) { updateMatchValueUi(); });
        connect(m_matchingCheck, &QCheckBox::toggled, this, [this](bool) { updatePaneData(); scheduleSessionSave(); });
        connect(m_matchingOperation, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updatePaneData(); scheduleSessionSave(); });
        connect(m_matchingPort, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { updatePaneData(); scheduleSessionSave(); });
        connect(m_matchingAddBtn, &QPushButton::clicked, this, &MainWindow::addMatchingComponent);
        connect(m_matchingClearBtn, &QPushButton::clicked, this, &MainWindow::clearMatchingNetwork);
    }

    // --- Export / firmware ---
    {
        auto *g = addSection(QStringLiteral("Files"));

        auto *tsRow = new QHBoxLayout();
        tsRow->addWidget(new QLabel(QStringLiteral("Touchstone format"), panel));
        m_tsFormat = new QComboBox(panel);
        m_tsFormat->addItem(QStringLiteral("Real/Imag"), int(TouchstoneFormat::RI));
        m_tsFormat->addItem(QStringLiteral("Mag/Angle"), int(TouchstoneFormat::MA));
        m_tsFormat->addItem(QStringLiteral("dB/Angle"), int(TouchstoneFormat::DB));
        tsRow->addWidget(m_tsFormat, 1);
        g->addLayout(tsRow);

        // Language (WebVNA Files → Settings → Language; the status bar has the same selector).
        auto *langRow = new QHBoxLayout();
        langRow->addWidget(new QLabel(QStringLiteral("Language"), panel));
        m_langCombo = new QComboBox(panel);
        populateLanguageCombo(m_langCombo);
        langRow->addWidget(m_langCombo, 1);
        g->addLayout(langRow);
        connect(m_langCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
            if (m_langCombo)
                setUiLanguage(m_langCombo->itemData(idx).toString());
        });

        auto *prefixRow = new QHBoxLayout();
        prefixRow->addWidget(new QLabel(QStringLiteral("File name prefix"), panel));
        m_filePrefix = new QLineEdit(QStringLiteral("ZeenkoVNA"), panel);
        prefixRow->addWidget(m_filePrefix, 1);
        g->addLayout(prefixRow);

        // Auto-save: write every sweep into a folder (WebVNA Files →Auto-save).
        m_autoSaveCheck = new QCheckBox(QStringLiteral("Save every sweep as Touchstone"), panel);
        g->addWidget(m_autoSaveCheck);
        auto *autoRow = new QHBoxLayout();
        auto *dirBtn = new QPushButton(QStringLiteral("Folder..."), panel);
        m_autoSaveLabel = new QLabel(QStringLiteral("not set"), panel);
        m_autoSaveLabel->setObjectName(QStringLiteral("dimLabel"));
        m_autoSaveLabel->setToolTip(QStringLiteral("Auto-save folder"));
        autoRow->addWidget(dirBtn);
        autoRow->addWidget(m_autoSaveLabel, 1);
        g->addLayout(autoRow);
        auto chooseDir = [this]() -> bool {
            const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Auto-save folder"), m_autoSaveDir);
            if (dir.isEmpty())
                return false;
            m_autoSaveDir = dir;
            if (m_autoSaveLabel) {
                m_autoSaveLabel->setText(QDir(dir).dirName());
                m_autoSaveLabel->setToolTip(dir);
            }
            logLine(LogLevel::Info, QStringLiteral("Auto-save folder: %1").arg(dir));
            return true;
        };
        connect(dirBtn, &QPushButton::clicked, this, [this, chooseDir] { chooseDir(); });
        connect(m_autoSaveCheck, &QCheckBox::toggled, this, [this, chooseDir](bool on) {
            if (on && (m_autoSaveDir.isEmpty() || !QDir(m_autoSaveDir).exists()) && !chooseDir()) {
                const QSignalBlocker b(m_autoSaveCheck);
                m_autoSaveCheck->setChecked(false);
                return;
            }
            m_autoSave = on;
            logLine(LogLevel::Info, on ? QStringLiteral("Auto-save on: every sweep is written as Touchstone")
                                       : QStringLiteral("Auto-save off"));
        });

        m_saveS1P = new QPushButton(QStringLiteral("Save S1P"), panel);
        m_saveS2P = new QPushButton(QStringLiteral("Save S2P"), panel);
        m_saveCsv = new QPushButton(QStringLiteral("Save CSV"), panel);
        auto *impRefBtn = new QPushButton(QStringLiteral("Import .s1p/.s2p as reference..."), panel);
        // No firmware button here any more: it lives in the Device panel, where it can also switch
        // a connected nanoVNA into DFU mode.
        auto *expSetBtn = new QPushButton(QStringLiteral("Export settings..."), panel);
        auto *impSetBtn = new QPushButton(QStringLiteral("Import settings..."), panel);
        auto *resetBtn = new QPushButton(QStringLiteral("Reset all settings"), panel);
        g->addWidget(m_saveS1P);
        g->addWidget(m_saveS2P);
        g->addWidget(m_saveCsv);
        g->addWidget(impRefBtn);
        g->addWidget(expSetBtn);
        g->addWidget(impSetBtn);
        g->addWidget(resetBtn);

        auto *hint = new QLabel(QStringLiteral("Exports use the calibrated data when a calibration is applied. "
                                               "An instrument that measures one direction writes .s2p with "
                                               "S12 = S21 and S22 = 0."),
                                panel);
        hint->setWordWrap(true);
        hint->setObjectName(QStringLiteral("dimLabel"));
        g->addWidget(hint);
        connect(impRefBtn, &QPushButton::clicked, this, &MainWindow::importReference);
        // A reference file only draws an overlay. To get its data as a *trace* the simulator has to
        // replay it, and that needs the hardware link closed first.
        auto *touchHint = new QLabel(QStringLiteral("To show a Touchstone file as a trace, disconnect the device "
                                                  "first, then connect the Simulator and import the file in the "
                                                  "Device panel - the sweep range then follows the file."), panel);
        touchHint->setObjectName(QStringLiteral("hint"));
        touchHint->setWordWrap(true);
        g->addWidget(touchHint);
        connect(resetBtn, &QPushButton::clicked, this, &MainWindow::resetAllSettings);
        connect(expSetBtn, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Export settings")),
                                                              QStringLiteral("ZeenkoVNA-settings.json"),
                                                              QStringLiteral("JSON (*.json)"));
            if (path.isEmpty())
                return;
            QSaveFile f(path);
            if (!f.open(QIODevice::WriteOnly)) {
                QMessageBox::warning(this, trx(QStringLiteral("Export settings")), f.errorString());
                return;
            }
            const QByteArray json = QJsonDocument(settingsToJson(captureSettings())).toJson();
            if (f.write(json) != json.size() || !f.commit())
                QMessageBox::warning(this, trx(QStringLiteral("Export settings")), f.errorString());
            else
                notifySaved(path);
        });
        connect(impSetBtn, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Import settings")), QString(),
                                                              QStringLiteral("JSON (*.json)"));
            if (path.isEmpty())
                return;
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly))
                return;
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            AppSettings s;
            QString err;
            if (!settingsFromJson(o, &s, &err)) {
                QMessageBox::warning(this, trx(QStringLiteral("Import settings")), err);
                return;
            }
            // An older export has no startContinuous key: give it the active family's default.
            if (!o.contains(QStringLiteral("startContinuous")))
                s.startContinuous = defaultAppSettingsForProfile(deviceProfileKey()).startContinuous;
            applySettings(s);
        });
    }

    // WebVNA tab order: Stimulus, Calibrate, Display, Markers, Measure, Device, Files.
    {
        static const char *kOrder[] = {"Stimulus", "Calibrate", "Display", "Markers", "Measure", "Device", "Files"};
        QVector<QWidget *> btns;
        for (int i = 0; i < v->count(); ++i)
            if (QWidget *w = v->itemAt(i)->widget())
                if (w->objectName() == QLatin1String("bigButton"))
                    btns << w;
        for (QWidget *w : btns)
            v->removeWidget(w);
        for (const char *name : kOrder) {
            for (QWidget *w : btns) {
                auto *btn = qobject_cast<QPushButton *>(w);
                if (btn && btn->text() == QString::fromLatin1(name)) {
                    v->addWidget(w);
                    break;
                }
            }
        }
    }
    v->addStretch(1);
    return panel;
}

void MainWindow::rebuildCharts()
{
    if (m_rebuilding)
        return;
    if (m_fullscreenPane)
        exitFullscreenChart();  // the pane it shows is about to be deleted
    m_rebuilding = true;
    const bool wasRunning = (m_continuous && m_timer && m_timer->isActive());
    if (m_timer)
        m_timer->stop();
    for (ChartPane *p : m_panes) {
        m_chartGrid->removeWidget(p);
        p->deleteLater();
    }
    m_panes.clear();

    // Reset stale stretches so shrinking the chart count re-flows correctly.
    for (int r = 0; r < 4; ++r)
        m_chartGrid->setRowStretch(r, 0);
    for (int c = 0; c < 4; ++c)
        m_chartGrid->setColumnStretch(c, 0);

    QVector<int> enabledSlots;
    for (int i = 0; i < 4; ++i)
        if (i < ((m_displayLayout == 0) ? 1 : (m_displayLayout == 7 ? 4
                : ((m_displayLayout >= 3) ? 3 : 2))) && m_slotKind[i] != 0)
            enabledSlots << i;
    if (enabledSlots.isEmpty()) {
        m_slotKind[0] = 1;
        enabledSlots << 0;
    }

    for (int idx = 0; idx < enabledSlots.size(); ++idx) {
        const int slot = enabledSlots[idx];
        const int kind = m_slotKind[slot];
        const QString base = (kind == 2) ? QStringLiteral("S11 SMITH") : QStringLiteral("S11 / S21");
        auto *pane = new ChartPane(kind == 2 ? ChartPane::Kind::Smith : ChartPane::Kind::Cartesian,
                                   QStringLiteral("%1 · C%2").arg(base).arg(slot + 1),
                                   m_chartGrid->parentWidget());
        QVector<TraceSpec> list;
        for (int ti = 0; ti < m_traces.size(); ++ti) {
            if (m_traces[ti].chart != slot)
                continue;
            TraceSpec t = m_traces[ti];
            t.trNumber = ti + 1;
            list << t;
        }
        pane->setTraces(list);
        if (kind != 2) {
            pane->setMemories(m_memories);
            pane->setShowS21(true);
            connect(pane, &ChartPane::scaleChanged, this, &MainWindow::onTraceScaleChanged);
        }
        // Markers are placed, dragged and right-clicked on every pane, the Smith chart included -
        // only the scale tools are a rectangular-chart feature.
        connect(pane, &ChartPane::markerRequested, this, &MainWindow::placeMarker);
        connect(pane, &ChartPane::markerDragged, this, &MainWindow::onMarkerDragged);
        connect(pane, &ChartPane::markerContextRequested, this, &MainWindow::onMarkerContextMenu);
        connect(pane, &ChartPane::maximizeToggled, this, [this, slot] { toggleMaximizeChart(slot); });
        connect(pane, &ChartPane::fullscreenToggled, this, [this, pane] {
            if (m_fullscreenPane)
                exitFullscreenChart();
            else
                enterFullscreenChart(pane);
        });
        connect(pane, &ChartPane::activeTraceSelected, this, [this](int trNumber) {
            if (trNumber <= 0 || trNumber > m_traces.size())
                return;
            m_activeTrace = trNumber - 1;
            syncScaleWidgets();
            for (ChartPane *q : m_panes)
                q->setActiveTrace(trNumber);
        });
        // A click on a marker symbol (after the curve under it became the active trace) makes that
        // marker the active one, the same as clicking its row in the table.
        // Double-clicking an axis tick strip opens the Display panel (the scales live there).
        connect(pane, &ChartPane::displayPanelRequested, this, [this] {
            for (const auto &pp : m_panelPanels)
                if (pp.first && pp.first->property("enText").toString() == QStringLiteral("Display")
                    && !pp.second->isVisible())
                    pp.first->click();
        });
        connect(pane, &ChartPane::markerPointSelected, this, [this](int number) {
            if (number > 0 && number <= m_markers.size())
                selectMarker(number - 1);
        });
        m_panes << pane;
        pane->setSlot(slot);
        if (kind == 3)
            pane->setSmithOverlay(true);
        // Smith options belong to the whole app (WebVNA keeps one smithReadout/smithAdmittance).
        pane->setSmithReadout(m_smithReadout);
        pane->setSmithAdmittance(m_smithAdmittance);
        pane->setSmithConstants(SmithConstantOptions{m_smithConstants});
        connect(pane, &ChartPane::smithReadoutChanged, this, &MainWindow::onSmithReadoutChanged);
        connect(pane, &ChartPane::smithAdmittanceChanged, this, &MainWindow::onSmithAdmittanceChanged);
        connect(pane, &ChartPane::smithConstantsChanged, this, [this](bool on) {
            m_smithConstants = on;
            if (m_smithConstantsCheck) {
                const QSignalBlocker b(m_smithConstantsCheck);
                m_smithConstantsCheck->setChecked(on);
            }
            for (ChartPane *p : m_panes)
                p->setSmithConstants(SmithConstantOptions{on});
        });
        pane->setChartNumber(slot + 1);
        pane->setActiveTrace(m_activeTrace + 1);
    }

    if (m_maximizedSlot >= 0 && (m_maximizedSlot >= 4 || m_slotKind[m_maximizedSlot] == 0))
        m_maximizedSlot = -1;
    relayoutCharts();

    applyFormat();
    applyActiveScale();
    applyTdr();
    applyLogX(m_logCheck->isChecked());
    updatePaneData();
    pushRefs();
    m_rebuilding = false;
    if (wasRunning && m_continuous)
        m_timer->start(50);
}

ChartPane *MainWindow::paneForSlot(int slot) const
{
    for (ChartPane *p : m_panes)
        if (p->slot() == slot)
            return p;
    return nullptr;
}

// Arrange the existing panes in the grid, honouring the maximized chart.
void MainWindow::relayoutCharts()
{
    if (!m_chartGrid)
        return;
    for (int r = 0; r < 4; ++r)
        m_chartGrid->setRowStretch(r, 0);
    for (int c = 0; c < 4; ++c)
        m_chartGrid->setColumnStretch(c, 0);
    for (ChartPane *p : m_panes)
        m_chartGrid->removeWidget(p);

    const int layoutCount = kLayoutShapes[m_displayLayout].count;
    if (m_maximizedSlot >= layoutCount || !paneForSlot(m_maximizedSlot))
        m_maximizedSlot = -1;
    const bool maxed = m_maximizedSlot >= 0;
    QVector<ChartPane *> shown;
    for (ChartPane *p : m_panes) {
        const bool layoutOn = p->slot() < layoutCount;
        const bool on = !maxed ? layoutOn : (layoutOn && p->slot() == m_maximizedSlot);
        p->setMaximized(maxed && on);
        if (on)
            shown << p;
        else
            p->hide();
    }
    const int n = shown.size();
    const int activeLayout = m_displayLayout;
    const int cols = (n >= 2) ? 2 : 1;
    if (maxed && !shown.isEmpty()) {
        shown.first()->show();
        m_chartGrid->addWidget(shown.first(), 0, 0, 1, 1);
    } else if (n == 2 && activeLayout == 2) {  // top / bottom
        for (int i = 0; i < n; ++i) {
            shown[i]->show();
            m_chartGrid->addWidget(shown[i], i, 0, 1, 2);
        }
    } else if (n == 3) {
        // The reference (WebVNA) ordering: 3 top2, 4 top1, 5 left2, 6 left1.
        struct Place { int row, col, rowSpan, colSpan; };
        static const Place top2[3] = {{0, 0, 1, 1}, {0, 1, 1, 1}, {1, 0, 1, 2}};
        static const Place top1[3] = {{0, 0, 1, 2}, {1, 0, 1, 1}, {1, 1, 1, 1}};
        static const Place left2[3] = {{0, 0, 1, 1}, {1, 0, 1, 1}, {0, 1, 2, 1}};
        static const Place left1[3] = {{0, 0, 2, 1}, {0, 1, 1, 1}, {1, 1, 1, 1}};
        const Place *pl = activeLayout == 4 ? top1 : activeLayout == 5 ? left2
                             : activeLayout == 6 ? left1 : top2;
        for (int i = 0; i < n; ++i) {
            shown[i]->show();
            m_chartGrid->addWidget(shown[i], pl[i].row, pl[i].col, pl[i].rowSpan, pl[i].colSpan);
        }
    } else {
        for (int i = 0; i < n; ++i) {
            ChartPane *p = shown[i];
            p->show();
            m_chartGrid->addWidget(p, i / cols, i % cols);
        }
    }
    int rows = 1;
    if (!maxed) {
        if (n >= 3)
            rows = 2;
        else if (n == 2 && activeLayout == 2)
            rows = 2;
    }
    for (int c = 0; c < cols; ++c)
        m_chartGrid->setColumnStretch(c, 1);
    for (int r = 0; r < rows; ++r)
        m_chartGrid->setRowStretch(r, 1);
    updateLayoutPicker();
    // A pane that was hidden during a maximize/fullscreen session has missed the data and axis
    // updates pushed to the visible panes. Refresh the newly shown panes.
    if (!m_rebuilding)
        refreshGraphsNow();
}

void MainWindow::setDisplayLayout(int kind)
{
    m_displayLayout = std::clamp(kind, 0, 7);
    const int chartCount = kLayoutShapes[m_displayLayout].count;
    for (int slot = 0; slot < chartCount; ++slot) {
        if (m_slotKind[slot] != 0)
            continue;
        m_slotKind[slot] = 1;
    }
    syncSlotKinds();
    if (m_layoutCombo) {
        const QSignalBlocker b(m_layoutCombo);
        m_layoutCombo->setCurrentIndex(m_displayLayout);
    }
    rebuildCharts();
    applyFastPaint();   // panes may have been recreated by the rebuild
    scheduleSessionSave();
}

void MainWindow::updateLayoutPicker()
{
    if (m_layoutCombo && m_layoutCombo->currentIndex() != m_displayLayout) {
        const QSignalBlocker b(m_layoutCombo);
        m_layoutCombo->setCurrentIndex(m_displayLayout);
    }
}

void MainWindow::toggleMaximizeChart(int slot)
{
    if (m_fullscreenPane)
        return;
    m_maximizedSlot = (m_maximizedSlot == slot) ? -1 : slot;
    relayoutCharts();
}

void MainWindow::enterFullscreenChart(ChartPane *pane)
{
    if (!pane || m_fullscreenPane)
        return;
    m_chartGrid->removeWidget(pane);
    m_fullscreenPane = pane;
    pane->setParent(nullptr);
    pane->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    pane->setWindowTitle(QStringLiteral("ZeenkoVNA chart"));
    pane->setFullscreen(true);
    pane->showFullScreen();
    pane->setFocus();
    refreshGraphsNow();
    if (m_fsShortcut)
        m_fsShortcut->setEnabled(true);
}

void MainWindow::exitFullscreenChart()
{
    if (!m_fullscreenPane)
        return;
    ChartPane *pane = m_fullscreenPane;
    m_fullscreenPane = nullptr;
    pane->hide();
    pane->setWindowFlags(Qt::Widget);
    pane->setParent(m_chartGrid->parentWidget());
    pane->setFullscreen(false);
    if (m_fsShortcut)
        m_fsShortcut->setEnabled(false);
    relayoutCharts();
    pane->setFocus();
}

void MainWindow::onTraceScaleChanged(int traceNumber, bool autoOn, double perDiv, double ref)
{
    const int ti = traceNumber - 1;
    if (ti < 0 || ti >= m_traces.size())
        return;
    m_activeTrace = ti;
    TraceSpec &t = m_traces[ti];
    t.autoScale = autoOn;
    t.perDiv = perDiv;
    t.ref = ref;
    syncScaleWidgets();
    refreshTraceAssignments();  // pushes the new scale + legend text to every pane
}

void MainWindow::updatePaneData()
{
    // The badge says how the current sweep relates to the calibration (point for point,
    // interpolated, out of range), so it has to follow the data, not just the cal actions.
    updateCalLabel();
    discardStaleReferences();
    const auto previousHash = m_accumTransformHash;
    const bool hadError = !m_processingError.isEmpty();
    const auto data = processDisplayAccumulation();
    const bool transformChanged = previousHash != m_accumTransformHash || hadError != (!m_processingError.isEmpty());
    bool zeroSpan = m_modeCombo && m_modeCombo->currentData().toInt() == 2;
    double lo = m_startSpin ? m_startSpin->value() : 0.0;
    double hi = m_stopSpin ? m_stopSpin->value() : 0.0;
    QVector<SweepSegment> xSegments;
    if (m_segmentedSweep) {
        // The hidden regular range is irrelevant here: pin the charts to the custom segments.
        zeroSpan = false;
        if (!m_data.isEmpty()) {
            // Always use the plan that produced the displayed data. Editing the segment list (or
            // toggling segmented mode on) must never remap an existing trace through a new plan;
            // it would clamp samples across gaps and smear the curve.
            if (!m_dataSegments.isEmpty()) {
                xSegments = m_dataSegments;
                lo = xSegments.first().startHz / 1e6;
                hi = xSegments.last().stopHz / 1e6;
            }
        } else {
            SweepSegmentPlan plan;
            QString planError;
            if (segmentedSweepPlan(&plan, &planError)) {
                lo = plan.startHz / 1e6;
                hi = plan.stopHz / 1e6;
                xSegments = plan.segments;
            }
        }
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Continuous mode paints once per finished sweep instead of on a timer: a maximized window
    // spends tens of milliseconds in one repaint, so every extra frame is felt as stutter and
    // shows up as CPU load. The 200 ms floor keeps a burst of updates from painting twice for the
    // same data.
    const bool newSweep = m_dataSerial != m_paintedSerial;
    const bool paintCharts = !m_continuous || transformChanged || (newSweep && now - m_lastChartUpdateMs >= 200);
    const bool updateReadouts = !m_continuous || transformChanged || (newSweep && now - m_lastPanelUpdateMs >= 400);
    if (!paintCharts && !updateReadouts && !m_limitEnabled && !data.isEmpty())
        return;
    if (paintCharts || m_limitEnabled || data.isEmpty()) {
        m_lastChartUpdateMs = now;
        m_paintedSerial = m_dataSerial;
        const bool logTiming = timingEnabled();
        QElapsedTimer paintTimer;
        if (logTiming)
            paintTimer.start();
        for (ChartPane *p : m_panes) {
            // Hidden panes (single-chart layouts) cost a data copy + replot build for nothing.
            if (!p->isVisible() && !data.isEmpty())
                continue;
            // The x axis follows the configured span, not the sample min/max, so it stays put.
            p->setZeroSpan(zeroSpan);
            p->setXSegments(xSegments);
            p->setXSpan(lo, hi);
            p->setData(data);
        }
        if (logTiming) {
            int visible = 0;
            for (ChartPane *p : m_panes)
                visible += p->isVisible() ? 1 : 0;
            std::fprintf(stderr, "TIMING sweep: %d pts, %d panes rebuilt in %lld ms\n", int(data.size()),
                         visible, static_cast<long long>(paintTimer.elapsed()));
        }
    }
    // The marker table, the measure text and the limit badge are widget updates; rebuilding them
    // on every continuous frame made the UI stutter, so they refresh at ~5 Hz.
    if (updateReadouts || data.isEmpty()) {
        m_lastPanelUpdateMs = now;
        updateMarkers(data);
        updateMeasurePanel(data);
        updateTdrInfo(data);
    }
    updateLimitTest(data);
}

// Measure tab: the selected analysis, recomputed after every sweep (WebVNA MeasurePanel).
void MainWindow::autoElectricalDelay()
{
    if (m_data.isEmpty() || m_activeTrace < 0 || m_activeTrace >= m_traces.size())
        return;
    const int channel = m_traces[m_activeTrace].channel;
    QDoubleSpinBox *target = nullptr;
    if (channel == 0)
        target = m_peS11Delay;
    else if (channel == 1)
        target = m_peS21Delay;
    else if (channel == 2)
        target = m_peS12Delay;
    else if (channel == 3)
        target = m_peS22Delay;
    if (!target)
        return;

    const QVector<SweepPoint> data = displayData(m_data, false);
    if (data.size() < 2)
        return;
    QVector<double> phase;
    phase.reserve(data.size());
    for (const SweepPoint &p : data)
        phase << std::arg(channelValue(p, channel));
    phase = unwrap(phase);

    const bool useMarker = m_activeMarker >= 0 && m_activeMarker < m_markers.size()
                           && m_markers[m_activeMarker].enabled;
    double slope = std::numeric_limits<double>::quiet_NaN();
    if (useMarker) {
        const int i = nearestIndex(data, m_markers[m_activeMarker].freqHz);
        const int a = std::max(0, i - 5);
        const int b = std::min(int(data.size()) - 1, i + 5);
        const double wA = 2.0 * 3.14159265358979323846 * data[a].freqHz;
        const double wB = 2.0 * 3.14159265358979323846 * data[b].freqHz;
        if (b > a && wB != wA)
            slope = (phase[b] - phase[a]) / (wB - wA);
    } else {
        double sw = 0.0, sph = 0.0, sww = 0.0, swph = 0.0;
        for (int i = 0; i < data.size(); ++i) {
            const double w = 2.0 * 3.14159265358979323846 * data[i].freqHz;
            sw += w; sph += phase[i]; sww += w * w; swph += w * phase[i];
        }
        const double n = double(data.size());
        const double denom = n * sww - sw * sw;
        if (std::abs(denom) > 1e-30)
            slope = (n * swph - sw * sph) / denom;
    }
    if (!std::isfinite(slope))
        return;
    const double delay = std::clamp(-slope, -1e-3, 1e-3);
    target->setValue(delay);
    applyPortExtensionFromWidgets();
}

void MainWindow::placeFilterMarkers()
{
    if (!m_filterType)
        return;
    QVector<SweepPoint> d = displayData();
    if (d.isEmpty())
        return;
    const bool reverse = m_channelsShowReverse && m_measureDirection
        && m_measureDirection->currentData().toInt() != 0;
    if (reverse)
        d = reverseMeasurement(d);
    if (reverse ? !m_dataHasReverse : !m_dataHasTransmission) {
        if (m_filterPlaceMarkers)
            m_filterPlaceMarkers->setEnabled(false);
        setMeasureText(trx(QStringLiteral("Transmission data is not available for this sweep.")));
        return;
    }
    const FilterResult r = filterAnalysis(d, FilterType(m_filterType->currentData().toInt()));
    if (!r.ok)
        return;
    double f1 = std::numeric_limits<double>::quiet_NaN();
    double f2 = f1, f3 = f1;
    switch (r.type) {
    case FilterType::Bandpass:
        f1 = r.centerHz; f2 = r.low3; f3 = r.high3; break;
    case FilterType::Bandstop:
        f1 = r.notchHz; f2 = r.low3; f3 = r.high3; break;
    case FilterType::Lowpass:
        f1 = r.peakHz; f2 = r.high3;
        if (r.cutoffs.size() > 1) f3 = r.cutoffs.at(1).highHz;
        break;
    case FilterType::Highpass:
        f1 = r.peakHz; f2 = r.low3;
        if (r.cutoffs.size() > 1) f3 = r.cutoffs.at(1).lowHz;
        break;
    default:
        break;
    }
    if (!std::isfinite(f1))
        f1 = r.peakHz;
    const auto setMarker = [&](int i, double f) {
        if (i < 0 || i >= m_markers.size() || !std::isfinite(f) || f <= 0)
            return;
        m_markers[i].enabled = true;
        m_markers[i].freqHz = f;
        m_markers[i].tdrSeconds = -1;
        m_markers[i].tracking = -1;
    };
    setMarker(0, f1);
    setMarker(1, f2);
    setMarker(2, f3);
    updateMarkers();
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::updateMeasurePanel()
{
    updateMeasurePanel(displayData());
}

void MainWindow::updateMeasurePanel(QVector<SweepPoint> d)
{
    if (!m_measureView || !m_measureMode)
        return;
    const int mode = m_measureMode->currentData().toInt();
    if (m_filterOptions)
        m_filterOptions->setVisible(mode == 4);
    if (m_measureDirection) {
        m_measureDirection->setVisible(m_channelsShowReverse);
        if (!m_channelsShowReverse && m_measureDirection->currentIndex() != 0) {
            const QSignalBlocker b(m_measureDirection);
            m_measureDirection->setCurrentIndex(0);
        }
    }
    if (m_measureDirectionLabel)
        m_measureDirectionLabel->setVisible(m_channelsShowReverse);
    if (m_filterPlaceMarkers)
        m_filterPlaceMarkers->setEnabled(mode == 4 && !d.isEmpty());
    if (m_measureVf)
        m_measureVf->setEnabled(mode == 3 || mode == 6);
    if (m_measureUseVfBtn)
        m_measureUseVfBtn->setEnabled(mode == 6 && m_measureLength && m_measureLength->value() > 0 && !d.isEmpty());
    const double swrLimit = m_measureSwr ? m_measureSwr->value() : 2.0;
    const auto fTxt = [](double hz) { return fmtHzShort(hz) + QStringLiteral("Hz"); };
    if (d.isEmpty()) {
        setMeasureText(trx(QStringLiteral("No sweep data yet.")));
        return;
    }
    const bool reverse = m_channelsShowReverse && m_measureDirection
        && m_measureDirection->currentData().toInt() != 0;
    if (reverse)
        d = reverseMeasurement(d);
    if ((mode == 4 || mode == 5 || mode == 7 || mode == 8)
        && (reverse ? !m_dataHasReverse : !m_dataHasTransmission)) {
        if (m_filterPlaceMarkers)
            m_filterPlaceMarkers->setEnabled(false);
        setMeasureText(trx(QStringLiteral("Transmission data is not available for this sweep.")));
        return;
    }
    // No analysis selected: show the same summary the reference implementation keeps in its analysis box, so the
    // window is useful without switching the measurement mode on (best match + the SWR < 2 band).
    if (mode == 0) {
        const SwrBand r = swrBand(d, swrLimit);
        const SweepPoint &p = d[r.best];
        const double rl = formatValue(Format::ReturnLoss, p.s11, p.freqHz, true);
        QString text = trArgs(QStringLiteral("Best match: {0} · VSWR {1} · {2} · RL {3} dB"),
                              {fTxt(p.freqHz),
                               QString::number(r.bestSwr, 'f', 3),
                               si(std::abs(impedance(p.s11, true)), QStringLiteral("Ω"), 3),
                               QString::number(rl, 'f', rl < 10.0 ? 1 : 0)});
        if (r.ok)
            text += QLatin1Char('\n')
                    + trArgs(QStringLiteral("VSWR < {0}: {1} – {2} ({3}, {4} %)"),
                             {QString::number(swrLimit, 'f', 2), fTxt(r.low),
                              fTxt(r.high), fTxt(r.bw),
                              QString::number(r.pct, 'f', 1)});
        else if (d.size() < 2)
            text += QLatin1Char('\n') + trx(QStringLiteral("Not enough points."));
        else
            text += QLatin1Char('\n') + trArgs(QStringLiteral("No points with VSWR < {0}."),
                                              {QString::number(swrLimit, 'f', 2)});
        setMeasureText(text);
        return;
    }
    QString text;
    switch (mode) {
    case 1: {  // SWR band, resonance, loaded Q and feedpoint impedance
        const AntennaResult a = antennaAnalysis(d, swrLimit);
        if (!a.ok) {
            text = QStringLiteral("Not enough points.");
            break;
        }
        text = QStringLiteral("Best match @ %1\nSWR %2  ·  RL %3 dB  ·  |Z| %4")
                   .arg(fTxt(a.minSwrHz))
                   .arg(a.minSwr, 0, 'f', 2)
                   .arg(a.returnLossAtMin, 0, 'f', a.returnLossAtMin < 10.0 ? 1 : 0)
                   .arg(si(std::abs(a.zAtMinSwr), QStringLiteral("Ω"), 3));
        if (a.bandwidth > 0)
            text += trArgs(QStringLiteral("\nSWR < {0}: {1} – {2}\nBW {3}  ({4} %)  ·  loaded Q {5}"),
                           {QString::number(swrLimit, 'f', 2), fTxt(a.bandLow), fTxt(a.bandHigh),
                            fTxt(a.bandwidth), QString::number(100.0 * a.bandwidth / std::max(1.0, (a.bandLow + a.bandHigh) / 2.0), 'f', 1),
                            QString::number(a.q, 'f', 2)});
        else
            text += QLatin1Char('\n') + trArgs(QStringLiteral("No points with SWR < {0}."),
                                              {QString::number(swrLimit, 'f', 2)});
        if (std::isfinite(a.resonanceHz)) {
            text += trArgs(QStringLiteral("\nResonance (X=0): {0}\nZ at resonance: {1} {2} j{3}"),
                           {fTxt(a.resonanceHz), si(a.zAtResonance.real(), QStringLiteral("Ω"), 3),
                            a.zAtResonance.imag() >= 0 ? QStringLiteral("+") : QStringLiteral("−"),
                            si(std::abs(a.zAtResonance.imag()), QStringLiteral("Ω"), 3)});
        } else {
            text += QLatin1Char('\n') + trx(QStringLiteral("Resonance (X=0): —"));
        }
        const double centre = (d.first().freqHz + d.last().freqHz) / 2.0;
        if (centre > 0 && a.resonanceHz > 0) {
            const double error = (a.resonanceHz - centre) / centre;
            if (std::abs(error) < 0.005)
                text += QLatin1Char('\n') + trx(QStringLiteral("Resonance is within 0.5% of the sweep centre."));
            else
                text += QLatin1Char('\n')
                        + trArgs(QStringLiteral("Resonance is {0}% {1} the sweep centre; {2} the element by roughly {0}% moves it towards the centre."),
                                 {QString::number(std::abs(error) * 100.0, 'f', 1),
                                  error > 0 ? trx(QStringLiteral("above")) : trx(QStringLiteral("below")),
                                  error > 0 ? trx(QStringLiteral("lengthening")) : trx(QStringLiteral("shortening"))});
        }
        break;
    }
    case 2: {  // S11 reactance zero crossings
        const QVector<Resonance> res = resonances(d, 16);
        const QString reflectionLabel = channelLabel(reverse ? 3 : 0);
        if (res.isEmpty()) {
            text = QStringLiteral("No %1 reactance zero crossings.").arg(reflectionLabel);
            break;
        }
        text = QStringLiteral("Resonances (%1 X = 0):").arg(reflectionLabel);
        for (const Resonance &r : res)
            text += QStringLiteral("\n%1  %2  R %3")
                        .arg(fTxt(r.f), r.series ? QStringLiteral("series") : QStringLiteral("parallel"))
                        .arg(si(r.r, QStringLiteral("Ω"), 3));
        break;
    }
    case 3: {  // L-network matches at the marker (or the best match point)
        double f = (m_activeMarker >= 0 && m_activeMarker < m_markers.size() && m_markers[m_activeMarker].enabled)
                       ? m_markers[m_activeMarker].freqHz
                       : d[swrBand(d, 2.0).best].freqHz;
        const int idx = nearestIndex(d, f);
        const Complex z = impedance(d[idx].s11, true);
        text = QStringLiteral("Z = %1 %2 j%3 @ %4")
                   .arg(si(z.real(), QStringLiteral("Ω"), 3), z.imag() >= 0 ? QStringLiteral("+") : QStringLiteral("−"))
                   .arg(si(std::abs(z.imag()), QStringLiteral("Ω"), 3), fTxt(f));
        const QVector<LcSolution> sol = lcMatchSolutions(z, f);
        if (sol.isEmpty()) {
            text += QStringLiteral("\nNo L-network solution (R ≤ 0).");
            break;
        }
        for (const LcSolution &s : sol)
            text += QStringLiteral("\n%1\n  shunt %2 · series %3\n  Q %4  ·  BW ≈ %5%")
                        .arg(s.topology, s.load, s.series)
                        .arg(s.loadedQ, 0, 'f', 2)
                        .arg(s.fractionalBandwidth * 100.0, 0, 'f', 1);
        const double qwave = quarterWaveImpedance(z);
        if (std::isfinite(qwave)) {
            const double vf = m_measureVf ? m_measureVf->value() : 0.66;
            text += QStringLiteral("\n¼-wave transformer: %1  ·  line %2")
                        .arg(si(qwave, QStringLiteral("Ω"), 3),
                             si(SPEED_OF_LIGHT * vf / (4.0 * std::max(1.0, f)), QStringLiteral("m"), 3));
        }
        break;
    }
    case 4: {  // filter on S21
        const FilterType requested = m_filterType
            ? FilterType(m_filterType->currentData().toInt()) : FilterType::Auto;
        const FilterResult r = filterAnalysis(d, requested);
        if (!r.ok) {
            text = QStringLiteral("Not enough points.");
            break;
        }
        const char *types[] = {"bandpass", "bandstop", "lowpass", "highpass"};
        text = QStringLiteral("%1  ·  IL %2 dB  ·  peak @ %3")
                   .arg(QString::fromLatin1(types[int(r.type)]))
                   .arg(r.insertionLoss, 0, 'f', 2)
                   .arg(fTxt(r.peakHz));
        if (r.type == FilterType::Bandstop && std::isfinite(r.notchHz))
            text += QStringLiteral("\nnotch @ %1 (%2 dB)")
                        .arg(fTxt(r.notchHz))
                        .arg(r.notchDb, 0, 'f', 1);
        if (r.centerHz > 0)
            text += QStringLiteral("\ncentre %1  ·  bw3 %2  ·  bw6 %3")
                        .arg(fTxt(r.centerHz))
                        .arg(fTxt(r.bw3))
                        .arg(fTxt(r.bw6));
        if (r.q > 0)
            text += QStringLiteral("\nQ %1").arg(r.q, 0, 'f', 2);
        if (r.shapeFactor > 0)
            text += QStringLiteral("  ·  60/6 dB shape %1").arg(r.shapeFactor, 0, 'f', 2);
        for (const FilterCutoff &c : r.cutoffs) {
            const QString db = QString::number(c.db, 'f', 0);
            if (std::isfinite(c.lowHz) && std::isfinite(c.highHz))
                text += QStringLiteral("\n-%1 dB: %2 – %3").arg(db, fTxt(c.lowHz), fTxt(c.highHz));
            else if (std::isfinite(c.lowHz))
                text += QStringLiteral("\n-%1 dB: %2").arg(db, fTxt(c.lowHz));
            else if (std::isfinite(c.highHz))
                text += QStringLiteral("\n-%1 dB: %2").arg(db, fTxt(c.highHz));
        }
        if (std::isfinite(r.rolloffLowOctave) && std::isfinite(r.rolloffLowDecade))
            text += QStringLiteral("\nroll-off low %1 dB/oct  ·  %2 dB/dec")
                        .arg(r.rolloffLowOctave, 0, 'f', 1)
                        .arg(r.rolloffLowDecade, 0, 'f', 1);
        if (std::isfinite(r.rolloffHighOctave) && std::isfinite(r.rolloffHighDecade))
            text += QStringLiteral("\nroll-off high %1 dB/oct  ·  %2 dB/dec")
                        .arg(r.rolloffHighOctave, 0, 'f', 1)
                        .arg(r.rolloffHighDecade, 0, 'f', 1);
        if (r.type != FilterType::Bandpass || r.bw3 > 0)
            text += QStringLiteral("\nripple %1 dB  ·  stopband %2 dB")
                        .arg(r.passbandRipple, 0, 'f', 2)
                        .arg(r.stopbandRejection, 0, 'f', 1);
        if (m_filterAutoMarkers && m_filterAutoMarkers->isChecked())
            placeFilterMarkers();
        break;
    }
    case 5: {  // crystal on S21
        const CrystalResult r = crystalAnalysis(d);
        if (!r.ok) {
            text = QStringLiteral("No crystal response (the -3 dB points must be inside the sweep).");
            break;
        }
        text = QStringLiteral("fs %1  ·  fp %2")
                   .arg(fTxt(r.fs), std::isfinite(r.fp) ? fTxt(r.fp) : QStringLiteral("…"));
        text += QStringLiteral("\nRm %1  ·  Lm %2  ·  Cm %3")
                    .arg(si(r.rm, QStringLiteral("Ω"), 3), si(r.lm, QStringLiteral("H"), 3), si(r.cm, QStringLiteral("F"), 3));
        if (std::isfinite(r.cp))
            text += QStringLiteral("\nCp %1  ·  Q %2").arg(si(r.cp, QStringLiteral("F"), 3)).arg(r.q, 0, 'f', 0);
        break;
    }
    case 6: {  // cable on S11
        const CableResult r = cableAnalysis(d, m_measureVf ? m_measureVf->value() : 0.66);
        if (!r.ok) {
            text = QStringLiteral("Not enough points.");
            break;
        }
        text = QStringLiteral("Delay %1  ·  length %2\nloss %3 dB  ·  %4 dB/100m")
                   .arg(si(r.delay, QStringLiteral("s"), 3), si(r.physicalLength, QStringLiteral("m"), 3))
                   .arg(r.lossDb, 0, 'f', 2)
                   .arg(r.lossPer100m, 0, 'f', 2);
        const double knownLength = m_measureLength ? m_measureLength->value() : 0.0;
        if (knownLength > 0) {
            const double implied = cableVelocityFactor(knownLength, 2.0 * r.delay);
            if (implied > 0)
                text += QStringLiteral("\nimplied VF %1").arg(implied, 0, 'f', 4);
        }
        const int ci = m_measureCable ? m_measureCable->currentData().toInt() : -1;
        if (ci >= 0 && ci < commonCables().size()) {
            const CableType &cable = commonCables()[ci];
            const double lossLength = knownLength > 0 ? knownLength : r.physicalLength;
            const double lossFreq = d[d.size() / 2].freqHz;
            text += QStringLiteral("\n%1  ·  %2  ·  catalogue loss %3 dB @ %4")
                        .arg(cable.name, si(cable.impedance, QStringLiteral("Ω"), 3))
                        .arg(cableLossEstimate(cable, lossLength, lossFreq), 0, 'f', 2)
                        .arg(fTxt(lossFreq));
        }
        break;
    }
    case 7:
    case 8: {  // series / shunt LC resonator on S21
        const LcResonatorResult r = lcResonator(d, mode == 8);
        if (!r.ok) {
            text = QStringLiteral("No LC resonance found (the -3 dB points must be inside the sweep).");
            break;
        }
        text = QStringLiteral("%1  ·  BW %2\nR %3  ·  L %4  ·  C %5  ·  Q %6")
                   .arg(fTxt(r.f0), fTxt(r.bw), si(r.r, QStringLiteral("Ω"), 3), si(r.l, QStringLiteral("H"), 3),
                        si(r.c, QStringLiteral("F"), 3))
                   .arg(r.q, 0, 'f', 1);
        break;
    }
    default:
        break;
    }
    setMeasureText(text);
}

// Replace the analysis text without losing the reader's place: `setPlainText` resets the scroll
// position, so a box scrolled down snapped back to the top on every sweep.
void MainWindow::setMeasureText(const QString &text)
{
    if (!m_measureView)
        return;
    if (m_measureView->toPlainText() == text)
        return;
    QScrollBar *bar = m_measureView->verticalScrollBar();
    const int scroll = bar ? bar->value() : 0;
    m_measureView->setPlainText(text);
    if (bar)
        bar->setValue(scroll);
}

// the reference implementation readout focus: one of the two boxes under the charts takes the whole readout area
// (its ↗ button), the other is hidden until the ↙ button restores the side-by-side split.
void MainWindow::setReadoutFocus(ReadoutFocus want)
{
    if (want == ReadoutFocus::Markers && m_readoutFocus == ReadoutFocus::Markers)
        want = ReadoutFocus::None;
    else if (want == ReadoutFocus::Analysis && m_readoutFocus == ReadoutFocus::Analysis)
        want = ReadoutFocus::None;
    m_readoutFocus = want;
    const bool markersOnly = want == ReadoutFocus::Markers;
    const bool analysisOnly = want == ReadoutFocus::Analysis;
    if (m_markerPanel) {
        m_markerPanel->setVisible(!analysisOnly || m_markerPanel->isFloating());
        m_markerPanel->setExpanded(markersOnly);
    }
    if (m_measurePanel) {
        m_measurePanel->setVisible(!markersOnly || m_measurePanel->isFloating());
        m_measurePanel->setExpanded(analysisOnly);
    }
    if (m_readoutSplit && !markersOnly && !analysisOnly)
        m_readoutSplit->setSizes({3 * m_readoutSplit->width() / 5, 2 * m_readoutSplit->width() / 5});
    scheduleSessionSave();
}

// Rebuild the (frequency, value) rows of both limit editors from m_limit*.
void MainWindow::rebuildLimitEditors()
{
    if (!m_limitUpperLayout || !m_limitLowerLayout)
        return;
    auto clear = [](QVBoxLayout *l) {
        while (QLayoutItem *item = l->takeAt(0)) {
            if (QWidget *w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
    };
    clear(m_limitUpperLayout);
    clear(m_limitLowerLayout);
    auto fill = [this](QVBoxLayout *l, QVector<LimitPoint> *pts) {
        QWidget *parent = l->parentWidget();
        for (int i = 0; i < pts->size(); ++i) {
            auto *row = new QWidget(parent);
            auto *h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(3);
            auto *freq = new QDoubleSpinBox(row);
            freq->setRange(0.00001, 7000.0);
            freq->setDecimals(5);
            freq->setValue((*pts)[i].f / 1e6);
            freq->setSuffix(QStringLiteral(" MHz"));
            freq->setMinimumWidth(92);
            freq->setButtonSymbols(QAbstractSpinBox::NoButtons);
            auto *val = new QDoubleSpinBox(row);
            val->setRange(-1e9, 1e9);
            val->setDecimals(4);
            val->setValue((*pts)[i].value);
            val->setButtonSymbols(QAbstractSpinBox::NoButtons);
            auto *del = new QToolButton(row);
            del->setObjectName(QStringLiteral("panelTool"));
            del->setText(QStringLiteral("✕"));
            del->setToolTip(QStringLiteral("Remove this point"));
            h->addWidget(freq, 1);
            h->addWidget(val, 1);
            h->addWidget(del);
            l->addWidget(row);
            connect(freq, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, pts, i](double v) {
                if (i < pts->size()) {
                    (*pts)[i].f = v * 1e6;
                    updateLimitTest();
                }
            });
            connect(val, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, pts, i](double v) {
                if (i < pts->size()) {
                    (*pts)[i].value = v;
                    updateLimitTest();
                }
            });
            connect(del, &QToolButton::clicked, this, [this, pts, i] {
                if (i < pts->size()) {
                    pts->removeAt(i);
                    rebuildLimitEditors();
                    updateLimitTest();
                }
            });
        }
        if (pts->isEmpty()) {
            auto *empty = new QLabel(QStringLiteral("No points: this limit is ignored."), parent);
            empty->setObjectName(QStringLiteral("dimLabel"));
            l->addWidget(empty);
        }
    };
    fill(m_limitUpperLayout, &m_limitUpper);
    fill(m_limitLowerLayout, &m_limitLower);
}

// Evaluate the limit test for the configured trace and push it to the chart panes.
void MainWindow::updateLimitTest()
{
    updateLimitTest(m_limitEnabled ? displayData() : QVector<SweepPoint>{});
}

void MainWindow::updateLimitTest(const QVector<SweepPoint> &data)
{
    // Picker list: rectangular traces that are shown on a chart.
    if (m_limitTraceCombo) {
        QStringList want;
        QVector<int> ids;
        for (int i = 0; i < m_traces.size(); ++i) {
            if (m_traces[i].chart < 0 || formatDef(m_traces[i].fmt).circular)
                continue;
            ids << i;
            want << QStringLiteral("TR%1 %2").arg(i + 1).arg(formatDef(m_traces[i].fmt).label);
        }
        bool same = (m_limitTraceCombo->count() == want.size());
        for (int i = 0; same && i < want.size(); ++i)
            same = (m_limitTraceCombo->itemText(i) == want[i]) && (m_limitTraceCombo->itemData(i).toInt() == ids[i]);
        if (!same) {
            const QSignalBlocker b(m_limitTraceCombo);
            m_limitTraceCombo->clear();
            for (int i = 0; i < want.size(); ++i)
                m_limitTraceCombo->addItem(want[i], ids[i]);
        }
        if (!ids.contains(m_limitTrace)) {
            if (!ids.isEmpty())
                m_limitTrace = ids.first();
        }
        const int ci = m_limitTraceCombo->findData(m_limitTrace);
        if (ci >= 0 && ci != m_limitTraceCombo->currentIndex()) {
            const QSignalBlocker b(m_limitTraceCombo);
            m_limitTraceCombo->setCurrentIndex(ci);
        }
    }

    LimitOutcome outcome;
    const bool haveLimits = !m_limitUpper.isEmpty() || !m_limitLower.isEmpty();
    const bool invalid = !m_data.isEmpty() && (data.isEmpty() || m_limitTrace < 0 || m_limitTrace >= m_traces.size()
        || m_traces[m_limitTrace].chart < 0 || formatDef(m_traces[m_limitTrace].fmt).circular
        || !MeasuredChannels{m_dataHasTransmission, m_dataHasReverse}.has(m_traces[m_limitTrace].channel));
    if (m_limitEnabled && haveLimits && invalid) {
        outcome.invalid = 1;
    } else if (m_limitEnabled && haveLimits && !data.isEmpty() && m_limitTrace >= 0 && m_limitTrace < m_traces.size()) {
        const TraceSpec &t = m_traces[m_limitTrace];
        Format fmt = t.fmt;
        if (formatDef(fmt).circular)
            fmt = Format::LogMag;
        const QVector<double> v = processedTraceValues(data, t.channel, fmt, t.smoothing, t.math,
            t.memory >= 0 && t.memory < m_memories.size() ? &m_memories[t.memory] : nullptr,
            &t.mathPipeline);
        QVector<double> freqs;
        freqs.reserve(data.size());
        for (const SweepPoint &p : data)
            freqs << p.freqHz;
        outcome = evalLimit(v, freqs, m_limitUpper, m_limitLower);
    }
    if (m_limitMarginLabel) {
        const bool active = m_limitEnabled && haveLimits;
        if (active) {
            QString text = invalid ? trx(QStringLiteral("INVALID")) : trx(QStringLiteral("Worst margin: —"));
            if (!data.isEmpty() && m_limitTrace >= 0 && m_limitTrace < m_traces.size()
                && std::isfinite(outcome.worstMargin)) {
                Format fmt = m_traces[m_limitTrace].fmt;
                if (formatDef(fmt).circular)
                    fmt = Format::LogMag;
                text = trArgs(QStringLiteral("Worst margin: {0}"), {markerValueText(fmt, outcome.worstMargin)});
            }
            m_limitMarginLabel->setText(text);
            m_limitMarginLabel->setVisible(true);
        } else {
            m_limitMarginLabel->setVisible(false);
        }
    }
    for (ChartPane *p : m_panes)
        p->setLimitTest(m_limitEnabled && haveLimits, m_limitTrace + 1, m_limitUpper, m_limitLower, outcome);
}

void MainWindow::syncScaleWidgets()
{
    if (!m_scaleAuto || m_activeTrace < 0 || m_activeTrace >= m_traces.size())
        return;
    const TraceSpec &t = m_traces[m_activeTrace];
    const FormatDef &fd = formatDef(t.fmt);
    const QSignalBlocker b1(m_scaleAuto), b2(m_scalePerDiv), b3(m_scaleRef), b4(m_scaleRefPos);
    m_scaleAuto->setChecked(t.autoScale);
    m_scalePerDiv->setValue(t.perDiv);
    m_scaleRef->setValue(t.ref);
    m_scaleRefPos->setValue(t.refPos);
    // WebVNA: the scale section is titled "Scale — TRn", carries the format's unit and is hidden
    // for Smith / polar formats (they have no per-division scale).
    if (m_scaleTitle)
        m_scaleTitle->setText(trArgs(QStringLiteral("Scale \u2014 TR{0}"), {QString::number(m_activeTrace + 1)}));
    if (m_scaleBox)
        m_scaleBox->setVisible(!fd.circular);
    const QString unit = fd.unit.isEmpty() ? QString() : QStringLiteral(" %1").arg(fd.unit);
    if (m_scalePerDivLabel)
        m_scalePerDivLabel->setText(trArgs(QStringLiteral("Scale/div{0}"), {unit}));
    if (m_scaleRefLabel)
        m_scaleRefLabel->setText(trArgs(QStringLiteral("Ref value{0}"), {unit}));
    for (int i = 0; i < m_traceButtons.size(); ++i)
        m_traceButtons[i]->setChecked(i == m_activeTrace);
    syncMemoryCombo();
    for (ChartPane *p : m_panes)
        p->setActiveTrace(m_activeTrace + 1);
}

// "TRn shows" combo: the stored memories plus the active trace's overlay/math selection.
void MainWindow::syncMemoryCombo()
{
    if (!m_memShowCombo)
        return;
    const QSignalBlocker b(m_memShowCombo);
    m_memShowCombo->clear();
    m_memShowCombo->addItem(QStringLiteral("No memory"), -1);
    for (int s = 0; s < m_memories.size(); ++s)
        if (!m_memories[s].isEmpty())
            m_memShowCombo->addItem(trArgs(QStringLiteral("Memory {0}"), {QString(QChar('A' + s))}), s);
    const bool valid = m_activeTrace >= 0 && m_activeTrace < m_traces.size();
    const int cur = valid ? m_traces[m_activeTrace].memory : -1;
    const int ci = m_memShowCombo->findData(cur);
    m_memShowCombo->setCurrentIndex(ci >= 0 ? ci : 0);
    if (m_memShowLabel)
        m_memShowLabel->setText(QStringLiteral("TR%1 shows").arg(m_activeTrace + 1));
    if (m_memMathCombo) {
        const QSignalBlocker b2(m_memMathCombo);
        const bool pipeline = valid && !m_traces[m_activeTrace].mathPipeline.isEmpty();
        const int math = valid && !pipeline ? m_traces[m_activeTrace].math : 0;
        m_memMathCombo->setCurrentIndex(std::max(0, m_memMathCombo->findData(math)));
        const bool circular = valid && formatDef(m_traces[m_activeTrace].fmt).circular;
        m_memMathCombo->setEnabled(valid && !circular && !pipeline);
        m_memMathCombo->setToolTip(pipeline
            ? trx(QStringLiteral("Math pipeline active. Clear it in Math pipeline... to use quick memory math."))
            : circular ? trx(QStringLiteral("Trace math is not available for Smith or polar charts.")) : QString());
        if (m_mathPipelineBtn)
            m_mathPipelineBtn->setEnabled(valid && !circular);
    }
}

void MainWindow::applyActiveScale()
{
    // Per-trace scales live in TraceSpec; pushing the trace list to the panes is what
    // rebuilds their per-trace value axes (WebVNA keeps the scale with the trace, not the chart).
    refreshTraceAssignments();
}

// Append one line to the log dock, colour-coded by level.
void MainWindow::appendLog(int level, const QString &text)
{
    if (!m_logView)
        return;
    const char *tag = "INF";
    QString color = QStringLiteral("#c8c8ce");
    switch (LogLevel(level)) {
    case LogLevel::Warn: tag = "WRN"; color = QStringLiteral("#ffcc66"); break;
    case LogLevel::Error: tag = "ERR"; color = QStringLiteral("#ff7070"); break;
    case LogLevel::Tx: tag = "TX"; color = QStringLiteral("#8ab4ff"); break;
    case LogLevel::Rx: tag = "RX"; color = QStringLiteral("#7fd4a8"); break;
    default: break;
    }
    const QString when = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    m_logView->appendHtml(QStringLiteral("<span style=\"color:#707078\">%1</span> <span style=\"color:%2\">%3 %4</span>")
                              .arg(when, color, QString::fromLatin1(tag), text.toHtmlEscaped()));
}

void MainWindow::applyDeviceProfileControls()
{
    if (!m_dev || !m_dev->isOpen() || m_dev->isBootloader())
        return;
    if (m_dev->isLibreVna()) {
        const DeviceInfo info = m_dev->info();
        const QSignalBlocker blocker(m_librePowerSpin);
        m_librePowerSpin->setRange(info.minPowerDbm, info.maxPowerDbm);
        m_dev->setLibrePowerDbm(m_librePowerSpin->value());
        m_dev->setIfBandwidth(m_libreIfBwCombo->currentData().toInt());
    } else if (m_dev->isLiteVna()) {
        m_dev->setPower(m_powerLfCombo->currentData().toInt(), m_powerHfCombo->currentData().toInt());
        m_dev->setChannels(m_channelsCombo->currentData().toInt());
        m_dev->setAverage(m_ifAvgCombo->currentData().toInt());
        m_dev->setDeviceCal(m_deviceCal);
    } else if (m_dev->kind() == VnaKind::NanoVNA) {
        m_dev->setPowerLevel(m_nanoPowerCombo->currentData().toInt());
        const int hz = m_ifBwCombo->currentData().toInt();
        if (hz > 0 && m_dev->ifBandwidthChoices().contains(hz))
            m_dev->setIfBandwidth(hz);
    }
    if (!m_dev->isLibreVna())
        m_dev->setDeviceCal(m_deviceCal);   // LiteVNA DATA_MODE 3 / nanoVNA masked scan
}

void MainWindow::updateDeviceInfo()
{
    if (!m_infoLabel)
        return;
    if (!m_dev || !m_dev->isOpen()) {
        m_infoLabel->setText(QString());
        // Keep the header honest: no device means "Not connected" and no counters.
        if (m_headerState)
            setKeyText(m_headerState, QStringLiteral("Not connected"));
        if (m_headerInfo)
            m_headerInfo->clear();
        syncDeviceControls();
        return;
    }
    const DeviceInfo i = m_dev->info();
    const DeviceStats st = m_dev->stats();
    if (m_dev->isLibreVna()) {
        m_infoLabel->setText(trArgs(QStringLiteral("LibreVNA · fw {0}.{1}\nhw {2} · proto {3} · max {4} pts\n{5} – {6}\nserial {7} · USB\npower {8} dBm · IFBW {9} Hz · {10} °C"),
                                    {QString::number(i.fwMajor), QString::number(i.fwMinor), QString::number(i.hardware),
                                     QString::number(i.protocol), QString::number(i.maxPoints), fmtHz(i.minHz), fmtHz(i.maxHz),
                                     m_serial.isEmpty() ? QStringLiteral("…") : m_serial,
                                     QString::number(m_dev->outputPowerDbm(), 'f', 2), QString::number(m_dev->ifBandwidth()),
                                     QString::number(m_dev->temperatureC(), 'f', 1)}));
    } else {
        m_infoLabel->setText(trArgs(QStringLiteral("{0} · fw {1}.{2}\nhw {3} · proto {4} · max {5} pts\n{6} – {7}\nserial {8} · {9}"),
                                    {i.model, QString::number(i.fwMajor), QString::number(i.fwMinor),
                                     QString::number(i.hardware), QString::number(i.protocol), QString::number(i.maxPoints),
                                     fmtHz(i.minHz), fmtHz(i.maxHz), m_serial.isEmpty() ? QStringLiteral("…") : m_serial,
                                     m_dev->isSimulator() ? trx(QStringLiteral("simulator"))
                                                          : (i.binary ? trx(QStringLiteral("USB (binary protocol)"))
                                                                      : trx(QStringLiteral("serial (text protocol)")))}));
    }
    if (m_statsLabel) {
        if (st.records > 0) {
            QString text = trArgs(QStringLiteral("records {0}"), {QString::number(st.records)});
            if (st.badChecksum > 0)
                text += trArgs(QStringLiteral("  ·  {0} bad checksum"), {QString::number(st.badChecksum)});
            if (st.lastSweepMs > 0)
                text += st.lastSweepMs < 1000.0
                    ? trArgs(QStringLiteral("\nlast sweep {0} ms"), {QString::number(st.lastSweepMs, 'f', 1)})
                    : trArgs(QStringLiteral("\nlast sweep {0} s"), {QString::number(st.lastSweepMs / 1000.0, 'f', 2)});
            m_statsLabel->setText(text);
        } else {
            m_statsLabel->setText(QString());
        }
    }
    if (m_headerState) {
        if (m_dev && m_dev->isOpen()) {
            if (m_dev->isSimulator()) {
                setKeyText(m_headerState, QStringLiteral("Simulator"));
            } else {
                // Device model names are proper nouns, no dictionary entry.
                m_headerState->setProperty("enText", QVariant());
                m_headerState->setProperty("appliedText", QVariant());
                m_headerState->setText(trArgs(QStringLiteral("{0} · fw {1}.{2}"),
                                              {trx(i.model), QString::number(i.fwMajor), QString::number(i.fwMinor)}));
            }
        } else {
            setKeyText(m_headerState, QStringLiteral("Not connected"));
        }
    }
    if (m_headerInfo)
        m_headerInfo->setText(m_dev && m_dev->isOpen()
                                  ? QStringLiteral("%1 %2 · %3 %4")
                                        .arg(m_data.size()).arg(trx(QStringLiteral("pts")))
                                        .arg(st.records).arg(trx(QStringLiteral("records")))
                                  : QString());
    if (m_headerConnect && m_headerSim) {
        const bool linked = m_dev && m_dev->isOpen();
        setKeyText(m_headerConnect, linked ? QStringLiteral("Disconnect") : QStringLiteral("Connect"));
        setKeyTip(m_headerConnect, linked ? QStringLiteral("Close the connection")
                                          : QStringLiteral("Open the selected port"));
        m_headerConnect->setToolTip(linked ? QStringLiteral("Close the connection")
                                           : QStringLiteral("Open the selected port"));
        m_headerSim->setVisible(!linked);
    }
    syncDeviceControls();
}

// Enable / populate the controls that depend on the connected device (WebVNA DevicePanel).
void MainWindow::syncDeviceControls()
{
    const bool open = m_dev && m_dev->isOpen();
    if (m_profileSwitchInProgress)
        return;
    // The worker can finish opening before the UI handles opened(); never bind a
    // calibration until onDeviceOpened has accepted that connection.
    if (!m_connecting || m_linkUp)
        switchDeviceProfile(deviceProfileKey());
    refreshStimulusLimits();  // frequency/points limits follow the connected device
    if (m_headerConnect && m_headerSim) {
        setKeyText(m_headerConnect, open ? QStringLiteral("Disconnect") : QStringLiteral("Connect"));
        m_headerSim->setVisible(!open);
        if (m_headerSimAction)
            m_headerSimAction->setVisible(!open);  // a toolbar widget is shown/hidden via its action
    }
    // Sweep / Run only exist while a link is up (WebVNA moves them next to Disconnect), and not at
    // all for a bootloader, which has no sweep engine - the firmware update window takes over.
    // The firmware button only appears when nothing is connected, or when a nanoVNA is connected
    // (clicking it switches that nanoVNA into DFU mode). A LiteVNA handles DFU at connect time, so
    // the button would be redundant while one is connected.
    if (m_dfuButton) {
        const bool nano = open && m_dev->kind() == VnaKind::NanoVNA;
        m_dfuButton->setVisible(!open || nano);
        if (m_dfuMenuAction)
            m_dfuMenuAction->setVisible(!open || nano);   // same rule for the menu entry
    }

    const bool canSweep = open && !(m_dev && (m_dev->isBootloader() || m_dev->isFlashing()));
    if (m_headerSweep) {
        m_headerSweep->setVisible(canSweep);
        if (m_headerSweepAction)
            m_headerSweepAction->setVisible(canSweep);
    }
    if (m_headerRun) {
        m_headerRun->setVisible(canSweep);
        if (m_headerRunAction)
            m_headerRunAction->setVisible(canSweep);
    }
    if (m_tbContinuous)
        m_tbContinuous->setVisible(canSweep);
    // Device-specific rows: a nanoVNA gets one IF bandwidth + one power level; a LiteVNA keeps IF
    // averaging, the two-band power and the channel mode. Disconnected keeps the previous layout
    // (the LiteVNA set, disabled), so the panel does not jump around while nothing is connected.
    const bool lite = open && m_dev->isLiteVna();
    const bool nano = open && m_dev->kind() == VnaKind::NanoVNA;
    const bool libre = open && m_dev->isLibreVna();
    const bool sim = open && m_dev->isSimulator();
    const bool twoPort = libre || (open && m_dev->isTwoPortDemo());
    const bool advancedTwoPort = open && m_dev && m_dev->supportsReverseParameters();
    const bool forwardCapability = open && !(m_dev && m_dev->isSimulator() && m_simReplay
                                              && !m_simFileHasTransmission);
    repopulateChannelCombos();   // S12/S22 only where the device measures them
    if (m_tdrChannel) {
        m_tdrChannel->setVisible(m_channelsShowReverse);
        if (!m_channelsShowReverse && m_tdrChannel->currentIndex() != 0) {
            const QSignalBlocker b(m_tdrChannel);
            m_tdrChannel->setCurrentIndex(0);
        }
    }
    if (m_tdrChannelLabel)
        m_tdrChannelLabel->setVisible(m_channelsShowReverse);
    for (QPushButton *button : m_port2CalButtons)
        button->setVisible(twoPort);
    updateMeasurePanel();
    // The Port 2 page only exists for an instrument that has two ports.
    if (m_calPort2Wrap)
        m_calPort2Wrap->setVisible(twoPort);
    if (m_pePort2Wrap)
        m_pePort2Wrap->setVisible(advancedTwoPort);
    if (m_peS12Wrap)
        m_peS12Wrap->setVisible(advancedTwoPort);
    if (m_peS21Wrap)
        m_peS21Wrap->setVisible(forwardCapability);
    if (m_twoThruSection)
        m_twoThruSection->setVisible(advancedTwoPort);
    if (m_fixtureTools)
        m_fixtureTools->setVisible(advancedTwoPort);
    if (m_throughSection)
        m_throughSection->setVisible(forwardCapability);
    if (m_displayZ0Spin) {
        const bool canChangeReference = advancedTwoPort || !forwardCapability;
        m_displayZ0Spin->setEnabled(canChangeReference);
        m_displayZ0Spin->setToolTip(canChangeReference
            ? trx(QStringLiteral("Display/analysis/export reference impedance. The VNA calibration basis remains 50 Ω."))
            : trx(QStringLiteral("Changing the reference requires S11 alone or all four measured S-parameters.")));
    }
    if (m_matchingPort) {
        const int port2 = m_matchingPort->findData(2);
        if (port2 >= 0) {
            m_matchingPort->setItemData(port2,
                advancedTwoPort ? QVariant(Qt::ItemIsSelectable | Qt::ItemIsEnabled) : QVariant(0),
                Qt::UserRole - 1);
            if (!advancedTwoPort && m_matchingPort->currentData().toInt() == 2) {
                const QSignalBlocker b(m_matchingPort);
                m_matchingPort->setCurrentIndex(m_matchingPort->findData(1));
            }
        }
    }
    if (m_libreFlashButton)
        m_libreFlashButton->setVisible(libre);
    // A bootloader (or a device in the middle of a flash) has no screen, no battery gauge and no
    // clock - those rows belong to running firmware. A LibreVNA has none of them at all.
    const DevicePanelCaps caps = devicePanelCaps(open, sim, libre, canSweep);
    if (m_batteryBtn)
        m_batteryBtn->setVisible(caps.battery);
    if (m_batteryLabel)
        m_batteryLabel->setVisible(caps.battery);
    // A LibreVNA has neither a screen to capture nor a clock to set.
    if (m_screenshotBtn)
        m_screenshotBtn->setVisible(caps.screenshot);
    if (m_clockBtn)
        m_clockBtn->setVisible(caps.clock);
    // IF averaging is a LiteVNA register; the simulator models it too (it really lowers the noise).
    if (m_ifAvgRow)
        m_ifAvgRow->setVisible(!open || lite || sim);
    if (m_ifAvgCombo) {
        m_ifAvgCombo->setEnabled(lite || sim);
        m_ifAvgCombo->setToolTip(lite ? QStringLiteral("LiteVNA IF averaging (register 0x30)")
                                      : QStringLiteral("A LiteVNA register; a nanoVNA uses IF bandwidth instead."));
    }
    if (m_nanoPowerRow)
        m_nanoPowerRow->setVisible(nano);
    if (m_nanoPowerCombo)
        m_nanoPowerCombo->setEnabled(nano);
    if (m_librePowerRow) m_librePowerRow->setVisible(libre && canSweep);
    if (m_libreIfBwRow) m_libreIfBwRow->setVisible(libre && canSweep);
    if (m_librePowerSpin) {
        const QSignalBlocker b(m_librePowerSpin);
        m_librePowerSpin->setEnabled(libre);
        if (libre) m_librePowerSpin->setValue(m_dev->outputPowerDbm());
    }
    if (m_libreIfBwCombo && libre && canSweep) {
        const QVector<int> choices = m_dev->ifBandwidthChoices();
        const QSignalBlocker b(m_libreIfBwCombo);
        m_libreIfBwCombo->clear();
        for (int hz : choices) m_libreIfBwCombo->addItem(fmtHz(hz), hz);
        const int idx = m_libreIfBwCombo->findData(libre ? m_dev->ifBandwidth() : 0);
        if (idx >= 0) m_libreIfBwCombo->setCurrentIndex(idx);
        m_libreIfBwCombo->setEnabled(!choices.isEmpty());   // an empty menu must not be clickable
    }
    // The two-band power and the channel mode are LiteVNA registers: shown while disconnected so the
    // panel does not jump around, but never editable without a LiteVNA.
    if (m_powerLfRow)
        m_powerLfRow->setVisible(!open || lite);
    if (m_powerHfRow)
        m_powerHfRow->setVisible(!open || lite);
    if (m_channelsRow)
        m_channelsRow->setVisible(!open || lite);
    for (QComboBox *combo : {m_powerLfCombo, m_powerHfCombo, m_channelsCombo}) {
        if (combo)
            combo->setEnabled(lite);
    }
    // The simulator DUT only means something while the simulator is the connected device.
    if (m_dutCombo)
        m_dutCombo->setEnabled(sim);
    // While a real instrument is connected the panel shows only what that instrument can do: the
    // simulator button, its DUT, the two-port demo and the Touchstone replay are not features of a
    // nanoVNA/LiteVNA/LibreVNA, so they disappear (and come back when the link drops).
    if (m_simRow)
        m_simRow->setVisible(caps.simulator);
    if (m_twoPortDemoBtn)
        m_twoPortDemoBtn->setVisible(caps.simulator);
    if (m_simFileBtn)
        m_simFileBtn->setVisible(caps.simFile);
    if (m_simFileLabel)
        m_simFileLabel->setVisible(caps.simFile && !m_simFileLabel->text().isEmpty());
    // "Use device's own calibration": a LiteVNA (DATA_MODE 3) and a nanoVNA with the masked scan
    // command can return data their own firmware calibrated.
    if (m_deviceCalCheck) {
        const bool supported = open && m_dev->supportsDeviceCal();
        m_deviceCalCheck->setVisible(supported);
        if (!supported && m_deviceCalCheck->isChecked()) {
            const QSignalBlocker b(m_deviceCalCheck);
            m_deviceCalCheck->setChecked(false);
            m_deviceCal = false;
        }
        syncCalApplyAvailability();
    }
    // The 12-term model corrects both transmissions, so the single-port enhanced response has no
    // effect on a full two-port instrument.
    if (m_enhancedCheck)
        m_enhancedCheck->setVisible(!twoPort);
    // Electronic calibration drives a LibreCAL module: the entry stays visible (that is how the
    // feature is discovered) but is only clickable with a VNA that can sweep and a module plugged in.
    if (m_ecalBtn) {
        const bool haveModule = !LibreCal::availablePorts().isEmpty();
        const EcalCaps ecal = ecalCaps(canSweep, haveModule);
        m_ecalBtn->setVisible(ecal.visible);
        m_ecalBtn->setEnabled(ecal.enabled);
        m_ecalBtn->setToolTip(ecal.enabled
                                  ? QString()
                                  : trx(QStringLiteral("Plug in a LibreCAL module to use electronic calibration.")));
    }
    if (m_ifBwCombo) {
        // The simulator offers the same IF bandwidth menu as a nanoVNA-H.
        const bool hasIfbw = nano || sim;
        const QVector<int> choices = hasIfbw ? m_dev->ifBandwidthChoices() : QVector<int>();
        if (hasIfbw) {
            const QSignalBlocker b(m_ifBwCombo);
            m_ifBwCombo->clear();
            for (int hz : choices)
                m_ifBwCombo->addItem(fmtHz(hz), hz);
            const int cur = open ? m_dev->ifBandwidth() : 0;
            int idx = m_ifBwCombo->findData(cur);
            if (idx < 0 && m_ifBwCombo->count() > 0)
                idx = 0;
            m_ifBwCombo->setCurrentIndex(idx);
        }
        const bool show = !choices.isEmpty();
        if (m_ifBwRow)
            m_ifBwRow->setVisible(show);
        else
            m_ifBwCombo->setVisible(show);
    }
    scheduleHeaderFit();   // the sweep/run buttons appear and disappear with the link
}

AppSettings MainWindow::captureSettings()
{
    AppSettings s;
    s.startMHz = m_startSpin->value();
    s.stopMHz = m_stopSpin->value();
    s.points = m_pointsSpin->value();
    s.mode = m_modeCombo->currentData().toInt();
    s.avg = m_averageCombo->currentData().toInt();
    s.avgDiscard = m_averageDiscard ? m_averageDiscard->value() : 0;
    s.accumMode = m_accumMode ? m_accumMode->currentData().toInt() : 0;
    s.accumDepth = m_accumDepth ? m_accumDepth->value() : 8;
    s.cwMHz = m_cwSpin->value();
    s.nanoPower = m_nanoPowerCombo->currentData().toInt();
    s.nanoIfBandwidthHz = m_ifBwCombo->currentData().toInt();
    s.litePowerLf = m_powerLfCombo->currentData().toInt();
    s.litePowerHf = m_powerHfCombo->currentData().toInt();
    s.liteChannels = m_channelsCombo->currentData().toInt();
    s.liteIfAverage = m_ifAvgCombo->currentData().toInt();
    s.librePowerDbm = m_librePowerSpin ? m_librePowerSpin->value() : -10.0;
    s.libreIfBandwidthHz = m_libreIfBwCombo ? m_libreIfBwCombo->currentData().toInt() : 1000;
    for (int i = 0; i < 4; ++i)
        s.slotKind[i] = m_slotKind[i];
    s.displayLayout = m_displayLayout;
    s.langCode = m_langChoice;
    for (int i = 0; i < 8 && i < m_traces.size(); ++i) {
        s.traces[i].channel = m_traces[i].channel;
        s.traces[i].fmt = int(m_traces[i].fmt);
        s.traces[i].chart = m_traces[i].chart;
        s.traces[i].color = m_traces[i].color.name();
        s.traces[i].smoothing = m_traces[i].smoothing;
        s.traces[i].perDiv = m_traces[i].perDiv;
        s.traces[i].ref = m_traces[i].ref;
        s.traces[i].refPos = m_traces[i].refPos;
        s.traces[i].autoScale = m_traces[i].autoScale;
        s.traces[i].mathPipeline = m_traces[i].mathPipeline;
    }
    s.logX = m_logCheck->isChecked();
    s.smithReadout = int(m_smithReadout);
    s.smithAdmittance = m_smithAdmittance;
    s.smithConstants = m_smithConstants;
    for (int i = 0; i < 8 && i < m_markers.size(); ++i) {
        s.markerHz[i] = m_markers[i].freqHz;
        s.markerOn[i] = m_markers[i].enabled;
        s.markerTrace[i] = m_markers[i].trace;
        s.markerTracking[i] = m_markers[i].tracking;
        s.markerGroup[i] = m_markers[i].group;
    }
    s.deltaRef = m_deltaRef;
    s.searchBwLevel = m_searchBwLevel ? m_searchBwLevel->value() : 3.0;
    s.searchTarget = m_searchTarget ? m_searchTarget->value() : 0.0;
    s.displayZ0 = m_displayZ0Spin ? m_displayZ0Spin->value() : m_referenceZ0;
    s.timeGateEnabled = m_timeGateCheck && m_timeGateCheck->isChecked();
    s.timeGateChannel = m_timeGateChannel ? m_timeGateChannel->currentData().toInt() : 0;
    s.timeGateBandStop = m_timeGateType && m_timeGateType->currentData().toInt() != 0;
    s.timeGateStartNs = m_timeGateStart ? m_timeGateStart->value() : 0.0;
    s.timeGateStopNs = m_timeGateStop ? m_timeGateStop->value() : 100.0;
    s.timeGateWindow = m_timeGateWindow ? m_timeGateWindow->currentData().toInt() : 1;
    s.twoThruEnabled = m_twoThruCheck && m_twoThruCheck->isChecked();
    s.matchingEnabled = m_matchingCheck && m_matchingCheck->isChecked();
    s.matchingDeembed = m_matchingOperation && m_matchingOperation->currentData().toInt() != 0;
    s.matchingPort = m_matchingPort ? m_matchingPort->currentData().toInt() : 1;
    s.matchingComponents.clear();
    for (const MatchingComponent &c : m_matchingComponents)
        s.matchingComponents.append({int(c.type), c.value});
    s.throughNormalizationEnabled = m_throughNormCheck && m_throughNormCheck->isChecked();
    s.measureMode = m_measureMode ? m_measureMode->currentData().toInt() : 0;
    s.measureReverse = m_measureDirection && m_measureDirection->currentData().toInt() != 0;
    s.measureVf = m_measureVf ? m_measureVf->value() : 0.66;
    s.measureSwrLimit = m_measureSwr ? m_measureSwr->value() : 2.0;
    s.measureCable = m_measureCable ? m_measureCable->currentData().toInt() : -1;
    s.measureLength = m_measureLength ? m_measureLength->value() : 0.0;
    s.filterType = m_filterType ? m_filterType->currentData().toInt() : 4;
    s.filterAutoMarkers = m_filterAutoMarkers && m_filterAutoMarkers->isChecked();
    s.tsFormat = m_tsFormat ? m_tsFormat->currentData().toInt() : 0;
    s.filePrefix = (m_filePrefix && !m_filePrefix->text().trimmed().isEmpty()) ? m_filePrefix->text().trimmed()
                                                                              : QStringLiteral("ZeenkoVNA");
    s.limitEnabled = m_limitEnabled;
    s.limitTrace = m_limitTrace;
    s.limitUpper = m_limitUpper;
    s.limitLower = m_limitLower;
    s.autoSave = m_autoSave;
    s.autoSaveDir = m_autoSaveDir;
    s.calApply = m_calApply;
    s.enhancedResponse = m_enhanced;
    s.deviceCal = m_deviceCal;
    s.startContinuous = m_startContinuous;
    s.segmentedSweep = m_segmentedSweep;
    s.segments = m_segments;
    // Keep "auto" so an exported profile follows the system again after importing it.
    s.langCode = m_langChoice.isEmpty() ? QStringLiteral("auto") : m_langChoice;
    return s;
}

void MainWindow::applySettings(const AppSettings &s)
{
    setStimulusRange(s.startMHz, s.stopMHz);
    m_pointsSpin->setValue(s.points);
    m_segmentedSweep = s.segmentedSweep;
    m_segments = s.segments;
    if (m_segmentedCheck) {
        const QSignalBlocker b(m_segmentedCheck);
        m_segmentedCheck->setChecked(m_segmentedSweep);
    }
    m_calApply = s.calApply;
    m_enhanced = s.enhancedResponse;
    m_deviceCal = s.deviceCal;
    if (m_segmentedSweep && m_deviceCal) {
        // Device calibration is forbidden with custom segments: its error terms would be
        // interpolated across them. Force it off when a stored profile asks for both.
        m_deviceCal = false;
        if (m_deviceCalCheck) {
            const QSignalBlocker b(m_deviceCalCheck);
            m_deviceCalCheck->setChecked(false);
        }
    }
    if (m_segmentedSweep && m_dev && m_dev->isOpen() && m_dev->supportsDeviceCal())
        m_dev->setDeviceCal(false);   // segmented mode always reads raw data
    m_startContinuous = s.startContinuous;
    if (m_startContinuousCheck) {
        const QSignalBlocker b(m_startContinuousCheck);
        m_startContinuousCheck->setChecked(m_startContinuous);
    }
    if (m_calApplyCheck) { const QSignalBlocker b(m_calApplyCheck); m_calApplyCheck->setChecked(m_calApply); }
    if (m_enhancedCheck) { const QSignalBlocker b(m_enhancedCheck); m_enhancedCheck->setChecked(m_enhanced); }
    if (m_deviceCalCheck) { const QSignalBlocker b(m_deviceCalCheck); m_deviceCalCheck->setChecked(m_deviceCal); }
    syncCalApplyAvailability();
    const int mi = m_modeCombo->findData(s.mode);
    if (mi >= 0)
        m_modeCombo->setCurrentIndex(mi);
    const int ai = m_averageCombo->findData(s.avg);
    if (ai >= 0)
        m_averageCombo->setCurrentIndex(ai);
    if (m_averageDiscard) {
        const QSignalBlocker b(m_averageDiscard);
        m_averageDiscard->setEnabled(s.avg > 1);
        m_averageDiscard->setValue(std::clamp(s.avgDiscard, 0, std::max(0, s.avg - 1)));
    }
    if (m_accumMode) {
        const QSignalBlocker b(m_accumMode);
        const int mi = m_accumMode->findData(s.accumMode);
        if (mi >= 0)
            m_accumMode->setCurrentIndex(mi);
    }
    if (m_accumDepth) {
        const QSignalBlocker b(m_accumDepth);
        m_accumDepth->setValue(s.accumDepth);
    }
    m_cwSpin->setValue(s.cwMHz);
    const auto select = [](QComboBox *combo, int value) {
        const QSignalBlocker blocker(combo);
        const int index = combo->findData(value);
        if (index >= 0)
            combo->setCurrentIndex(index);
    };
    select(m_nanoPowerCombo, s.nanoPower);
    if (s.nanoIfBandwidthHz > 0 && m_ifBwCombo->findData(s.nanoIfBandwidthHz) < 0) {
        const QSignalBlocker blocker(m_ifBwCombo);
        m_ifBwCombo->addItem(fmtHz(s.nanoIfBandwidthHz), s.nanoIfBandwidthHz);
    }
    select(m_ifBwCombo, s.nanoIfBandwidthHz);
    select(m_powerLfCombo, s.litePowerLf);
    select(m_powerHfCombo, s.litePowerHf);
    select(m_channelsCombo, s.liteChannels);
    select(m_ifAvgCombo, s.liteIfAverage);
    if (m_librePowerSpin) {
        const QSignalBlocker blocker(m_librePowerSpin);
        m_librePowerSpin->setRange(-327.68, 327.67);
        m_librePowerSpin->setValue(s.librePowerDbm);
    }
    if (m_libreIfBwCombo) {
        const QSignalBlocker blocker(m_libreIfBwCombo);
        const int bw = m_libreIfBwCombo->findData(s.libreIfBandwidthHz);
        if (bw >= 0) {
            m_libreIfBwCombo->setCurrentIndex(bw);
        } else {
            m_libreIfBwCombo->addItem(fmtHz(s.libreIfBandwidthHz), s.libreIfBandwidthHz);
            m_libreIfBwCombo->setCurrentIndex(m_libreIfBwCombo->count() - 1);
        }
    }
    if (!m_profileSwitchInProgress)
        applyDeviceProfileControls();
    m_displayLayout = std::clamp(s.displayLayout, 0, 7);
    for (int i = 0; i < 4; ++i)
        m_slotKind[i] = s.slotKind[i];
    // Trace colours: a stored colour wins, but a profile saved by a build that wrote no colour at
    // all (or the all-#000000 set it produced once the invalid QColor had been serialised) falls
    // back to the palette - otherwise every trace of that profile stays black for good.
    bool sameColour = true;
    for (int i = 1; i < 8; ++i) {
        if (s.traces[i].color != s.traces[0].color) {
            sameColour = false;
            break;
        }
    }
    const QStringList palette = traceColorNames();
    for (int i = 0; i < 8 && i < m_traces.size(); ++i) {
        m_traces[i].channel = s.traces[i].channel;
        m_traces[i].fmt = Format(s.traces[i].fmt);
        m_traces[i].chart = s.traces[i].chart;
        const QColor stored(s.traces[i].color);
        m_traces[i].color = (!stored.isValid() || sameColour) ? QColor(palette.value(i)) : stored;
        int smoothing = std::clamp(s.traces[i].smoothing, 1, 51);
        if ((smoothing & 1) == 0)
            smoothing = std::max(1, smoothing - 1);
        m_traces[i].smoothing = smoothing;
        if (i < m_traceSmoothSpins.size()) {
            const QSignalBlocker b(m_traceSmoothSpins[i]);
            m_traceSmoothSpins[i]->setValue(m_traces[i].smoothing);
        }
        m_traces[i].perDiv = s.traces[i].perDiv;
        m_traces[i].ref = s.traces[i].ref;
        m_traces[i].refPos = s.traces[i].refPos;
        m_traces[i].autoScale = s.traces[i].autoScale;
        repopulateTraceCombos(i);
        // Keep the Display panel in step: settings import and "Reset all settings" come through here
        // too, and the channel combos / colour swatches used to keep their old values.
        repopulateChannelCombos();
        if (i < m_traceColorButtons.size())
            m_traceColorButtons[i]->setStyleSheet(QStringLiteral("background:%1;").arg(m_traces[i].color.name()));
        // A profile carries no memory overlay (the memory slots are not part of AppSettings), so a
        // loaded/reset state starts with none - exactly like a fresh window.
        m_traces[i].memory = -1;
        m_traces[i].math = 0;
        m_traces[i].mathPipeline = formatDef(m_traces[i].fmt).circular
            ? QVector<TraceMathOperation>{} : s.traces[i].mathPipeline;
        if (traceMathNeedsMemory(m_traces[i].mathPipeline)) {
            QVector<TraceMathOperation> safe;
            for (const TraceMathOperation &op : m_traces[i].mathPipeline)
                if (!traceMathOperationNeedsMemory(op))
                    safe << op;
            m_traces[i].mathPipeline = safe;
            logLine(LogLevel::Warn, QStringLiteral("Trace %1: memory-dependent math stages were removed because settings do not include Memory.").arg(i + 1));
        }
    }
    m_logCheck->setChecked(s.logX);
    m_smithReadout = SmithReadout(s.smithReadout);
    m_smithAdmittance = s.smithAdmittance;
    m_smithConstants = s.smithConstants;
    if (m_smithAdmittanceCheck) {
        const QSignalBlocker b(m_smithAdmittanceCheck);
        m_smithAdmittanceCheck->setChecked(m_smithAdmittance);
    }
    if (m_smithConstantsCheck) {
        const QSignalBlocker b(m_smithConstantsCheck);
        m_smithConstantsCheck->setChecked(m_smithConstants);
    }
    for (ChartPane *p : m_panes) {
        p->setSmithReadout(m_smithReadout);
        p->setSmithAdmittance(m_smithAdmittance);
        p->setSmithConstants(SmithConstantOptions{m_smithConstants});
    }
    for (int i = 0; i < 8 && i < m_markers.size(); ++i) {
        m_markers[i].freqHz = s.markerHz[i];
        m_markers[i].tdrSeconds = -1;
        m_markers[i].enabled = s.markerOn[i];
        m_markers[i].trace = s.markerTrace[i];
        m_markers[i].tracking = s.markerTracking[i];
        m_markers[i].group = s.markerGroup[i] >= 0 && s.markerGroup[i] < 4 ? s.markerGroup[i] : -1;
    }
    for (int i = 0; i < m_markers.size(); ++i)
        claimMarkerTracking(i);
    m_deltaRef = (s.deltaRef >= 0 && s.deltaRef < m_markers.size() && m_markers[s.deltaRef].enabled) ? s.deltaRef : -1;
    {
        const QSignalBlocker b(m_deltaButton);
        m_deltaButton->setChecked(m_deltaRef == m_activeMarker);
    }
    if (m_searchBwLevel) {
        const QSignalBlocker b(m_searchBwLevel);
        m_searchBwLevel->setValue(s.searchBwLevel);
    }
    if (m_searchTarget) {
        const QSignalBlocker b(m_searchTarget);
        m_searchTarget->setValue(s.searchTarget);
    }
    if (m_displayZ0Spin) {
        const QSignalBlocker b(m_displayZ0Spin);
        m_displayZ0Spin->setValue(qBound(10.0, s.displayZ0, 1000.0));
        changeDisplayReference(m_displayZ0Spin->value());
    }
    if (m_timeGateCheck) {
        const QSignalBlocker b(m_timeGateCheck);
        m_timeGateCheck->setChecked(s.timeGateEnabled);
    }
    if (m_timeGateChannel) {
        const QSignalBlocker b(m_timeGateChannel);
        const int gi = m_timeGateChannel->findData(s.timeGateChannel);
        m_timeGateChannel->setCurrentIndex(gi >= 0 ? gi : 0);
    }
    if (m_timeGateType) {
        const QSignalBlocker b(m_timeGateType);
        m_timeGateType->setCurrentIndex(m_timeGateType->findData(s.timeGateBandStop ? 1 : 0));
    }
    if (m_timeGateStart) {
        const QSignalBlocker b(m_timeGateStart);
        m_timeGateStart->setValue(qMax(0.0, s.timeGateStartNs));
    }
    if (m_timeGateStop) {
        const QSignalBlocker b(m_timeGateStop);
        m_timeGateStop->setValue(qMax(0.0, s.timeGateStopNs));
    }
    if (m_timeGateWindow) {
        const QSignalBlocker b(m_timeGateWindow);
        const int wi = m_timeGateWindow->findData(s.timeGateWindow);
        m_timeGateWindow->setCurrentIndex(wi >= 0 ? wi : 1);
    }
    m_twoThruData.clear();
    m_throughNormData.clear();
    m_referenceCapturedUtc.clear();
    m_forwardThrough = false;
    m_throughDirection->setCurrentIndex(0);
    resetFixtureNetworks();
    if (m_twoThruCheck) {
        const QSignalBlocker b(m_twoThruCheck);
        m_twoThruCheck->setChecked(false);   // fixture captures are session data, not in AppSettings
    }
    if (m_throughNormCheck) {
        const QSignalBlocker b(m_throughNormCheck);
        m_throughNormCheck->setChecked(false);
    }
    if (m_matchingCheck) {
        const QSignalBlocker b(m_matchingCheck);
        m_matchingCheck->setChecked(s.matchingEnabled);
    }
    if (m_matchingOperation) {
        const QSignalBlocker b(m_matchingOperation);
        m_matchingOperation->setCurrentIndex(m_matchingOperation->findData(s.matchingDeembed ? 1 : 0));
    }
    if (m_matchingPort) {
        const QSignalBlocker b(m_matchingPort);
        const int pi = m_matchingPort->findData(s.matchingPort);
        m_matchingPort->setCurrentIndex(pi >= 0 ? pi : 0);
    }
    m_matchingComponents.clear();
    for (const auto &c : s.matchingComponents) {
        const int type = qBound(0, c.first, int(MatchingComponentType::ParallelC));
        const double value = c.second;
        if (value > 0.0 && std::isfinite(value))
            m_matchingComponents.append(MatchingComponent{MatchingComponentType(type), value});
    }
    updateAdvancedDeembeddingUi();
    if (m_measureMode) {
        const int mi = m_measureMode->findData(s.measureMode);
        if (mi >= 0)
            m_measureMode->setCurrentIndex(mi);
    }
    if (m_measureDirection) {
        const QSignalBlocker b(m_measureDirection);
        const int di = m_measureDirection->findData(s.measureReverse ? 1 : 0);
        if (di >= 0)
            m_measureDirection->setCurrentIndex(di);
    }
    if (m_measureVf) {
        const QSignalBlocker b(m_measureVf);
        m_measureVf->setValue(s.measureVf);
    }
    if (m_measureSwr) {
        const QSignalBlocker b(m_measureSwr);
        m_measureSwr->setValue(s.measureSwrLimit);
    }
    if (m_measureCable) {
        const QSignalBlocker b(m_measureCable);
        const int ci = m_measureCable->findData(s.measureCable);
        m_measureCable->setCurrentIndex(ci >= 0 ? ci : 0);
    }
    if (m_measureLength) {
        const QSignalBlocker b(m_measureLength);
        m_measureLength->setValue(s.measureLength);
    }
    if (m_filterType) {
        const int fi = m_filterType->findData(s.filterType);
        if (fi >= 0) {
            const QSignalBlocker b(m_filterType);
            m_filterType->setCurrentIndex(fi);
        }
    }
    if (m_filterAutoMarkers) {
        const QSignalBlocker b(m_filterAutoMarkers);
        m_filterAutoMarkers->setChecked(s.filterAutoMarkers);
    }
    if (m_tsFormat) {
        const int fi = m_tsFormat->findData(s.tsFormat);
        if (fi >= 0)
            m_tsFormat->setCurrentIndex(fi);
    }
    if (m_filePrefix)
        m_filePrefix->setText(s.filePrefix);
    m_autoSaveDir = s.autoSaveDir;
    if (m_autoSaveLabel) {
        m_autoSaveLabel->setText(s.autoSaveDir.isEmpty() ? QStringLiteral("not set") : QDir(s.autoSaveDir).dirName());
        m_autoSaveLabel->setToolTip(s.autoSaveDir);
    }
    m_autoSave = s.autoSave && !s.autoSaveDir.isEmpty();
    if (m_autoSaveCheck) {
        const QSignalBlocker b(m_autoSaveCheck);
        m_autoSaveCheck->setChecked(m_autoSave);
    }
    if (m_segmentedSweep && m_segments.isEmpty())
        m_segments.append(defaultSegment());
    if (m_segmentBox)
        rebuildSegmentRows();
    {
        // "auto" means "follow the system", it is not a language code itself.
        const bool autoLang = (s.langCode.isEmpty() || s.langCode == QLatin1String("auto"));
        setLanguage(autoLang ? systemLanguage() : languageFromCode(s.langCode));
        m_langChoice = autoLang ? QStringLiteral("auto") : languageCode(language());
        syncUiCombos();
        retranslateWidgets(this);
        syncStimulusModeUI();
    }
    m_limitEnabled = s.limitEnabled;
    m_limitTrace = s.limitTrace;
    m_limitUpper = s.limitUpper;
    m_limitLower = s.limitLower;
    if (m_limitEnable) {
        const QSignalBlocker b(m_limitEnable);
        m_limitEnable->setChecked(m_limitEnabled);
    }
    rebuildLimitEditors();
    updateLimitTest();
    syncSlotKinds(false);  // the loaded traces decide the chart kinds
    rebuildCharts();
    updateMarkers();
    // The scale section (auto-scale checkbox, /div, ref) belongs to the active trace and is not
    // rebuilt with the charts, so it has to be refreshed explicitly - otherwise the chart would
    // auto-scale while the Display panel still showed the old, unchecked state.
    syncScaleWidgets();
    syncMemoryCombo();
    if (m_accumDepth && m_accumMode) {
        const bool accumOn = m_accumMode->currentData().toInt() != int(SweepAccumulator::Mode::Off);
        m_accumDepth->setEnabled(accumOn);
        if (m_accumResetBtn)
            m_accumResetBtn->setEnabled(accumOn);
    }
    updateMeasurePanel();
}

// Files →"Reset all settings": back to the state a fresh window starts in (WebVNA resetSettings).
void MainWindow::resetAllSettings()
{
    if (QMessageBox::question(this, QStringLiteral("Reset all settings"),
                              QStringLiteral("Reset settings for this VNA profile?")) != QMessageBox::Yes)
        return;
    QSettings st;
    st.remove(profileKey(deviceProfileKey()) + QStringLiteral("/settings"));
    // Existing panel children (tabs, language, theme, dock geometry) are user-wide settings.
    // Data tied to a VNA family is stored separately and reset through the active profile only.
    const AppSettings current = captureSettings();
    DeviceSettingsProfiles defaults;
    AppSettings d = defaults.forProfile(deviceProfileKey(), current);
    m_kit = idealKit();
    writeKitToWidgets();
    // The per-family defaults now carry the palette colours themselves (traceColorNames()).

    m_fullCal.reset();
    m_fullStandards.clear();
    m_calDirty = false;
    m_calSnapshotValid = false;
    cancelPendingCapture();
    m_cal = CalData();
    m_correction = Correction();
    m_terms = ErrorTerms();
    m_calActive = false;
    saveActiveCalibration(deviceProfileKey());
    m_calApply = true;
    m_enhanced = false;
    m_deviceCal = false;
    m_activeTrace = 0;
    m_deltaRef = -1;
    m_memories.clear();
    for (auto &frame : m_memoryFrames)
        frame = {};
    m_memories.resize(4);
    syncMemoryCombo();
    m_refFiles.clear();
    m_refChannels.clear();
    m_refColors.clear();
    m_refNames.clear();
    m_refVisible.clear();
    m_refMode.clear();
    rebuildRefList();
    m_maximizedSlot = -1;
    m_layout2 = 0;
    m_layout3 = 0;
    m_displayLayout = 1;
    if (m_layoutCombo) {
        const QSignalBlocker b(m_layoutCombo);
        m_layoutCombo->setCurrentIndex(m_displayLayout);
    }
    m_limitEnabled = false;
    m_limitTrace = 0;
    m_limitUpper.clear();
    m_limitLower.clear();
    applySettings(d);
    syncUiCombos();
    saveCurrentProfile();
    if (m_enhancedCheck)
        m_enhancedCheck->setChecked(false);
    if (m_calApplyCheck)
        m_calApplyCheck->setChecked(true);
    if (m_deviceCalCheck)
        m_deviceCalCheck->setChecked(false);
    // Time-domain options and the continuous sweep are modes a fresh window does not have; the TDR
    // widgets keep their state outside AppSettings, so restore their construction defaults here.
    if (m_tdrEnable) {
        const QSignalBlocker b(m_tdrEnable);
        m_tdrEnable->setChecked(false);
    }
    if (m_tdrMode)
        m_tdrMode->setCurrentIndex(m_tdrMode->findData(0));
    if (m_tdrWindow)
        m_tdrWindow->setCurrentIndex(m_tdrWindow->findData(1));
    if (m_tdrVf)
        m_tdrVf->setValue(0.66);
    if (m_tdrXAxis)
        m_tdrXAxis->setCurrentIndex(m_tdrXAxis->findData(1));
    if (m_tdrYAxis)
        m_tdrYAxis->setCurrentIndex(m_tdrYAxis->findData(0));
    if (m_tdrMaxDist)
        m_tdrMaxDist->setValue(0);
    if (m_tdrPad)
        m_tdrPad->setCurrentIndex(m_tdrPad->findData(4));
    if (m_tdrDc)
        m_tdrDc->setChecked(true);
    if (m_tdrChannel)
        m_tdrChannel->setCurrentIndex(m_tdrChannel->findData(0));
    if (m_tdrCable)
        m_tdrCable->setCurrentIndex(0);
    applyTdr();
    // Panels: a fresh window has both docked, the log hidden and the first marker active. The
    // floating state is session data, but "reset everything" should not leave torn-out windows.
    m_activeMarker = 0;
    for (PanelHost *p : {m_markerPanel, m_measurePanel, m_logPanel})
        if (p && p->isFloating())
            p->setFloating(false);
    if (m_logPanel)
        m_logPanel->setVisible(false);
    if (m_showLogCheck) {
        const QSignalBlocker b(m_showLogCheck);
        m_showLogCheck->setChecked(false);
    }
    if (m_actShowLog) {
        const QSignalBlocker b(m_actShowLog);
        m_actShowLog->setChecked(false);
    }
    updateMarkers();
    if (m_continuous)
        toggleContinuous(false);
    updateCal();
}

// Replay a Touchstone file as the simulated DUT: the sweep is fitted to the file so every point
// lands on a stored sample, and the file is played back verbatim (see SimulatorVna::sweep).
bool MainWindow::importSimulatorFile(const QString &path)
{
    if (!m_dev || !m_dev->isSimulator()) {
        QMessageBox::information(this, trx(QStringLiteral("Import DUT file")),
                                 trx(QStringLiteral("Connect the simulator first (Device panel), then "
                                                    "import the file here.")));
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_deviceLabel->setText(trArgs(QStringLiteral("Cannot open {0}"), {path}));
        return false;
    }
    QVector<SweepPoint> data;
    QString err;
    bool reverseAvailable = false;
    bool hasTransmission = false;
    if (!parseTouchstone(QString::fromUtf8(f.readAll()), &data, &err, &reverseAvailable, &hasTransmission)) {
        QMessageBox::warning(this, trx(QStringLiteral("Import DUT file")), err);
        return false;
    }
    // Replacing a replay can keep the same simulator identity. Never let an
    // explicitly loaded network silently follow the next DUT file.
    resetFixtureNetworks();
    m_simFileHasTransmission = hasTransmission;
    m_dev->setSimFileData(data, reverseAvailable);
    const int idx = m_dutCombo->findData(QVariant::fromValue(int(Dut::File)));
    if (idx >= 0 && m_dutCombo->currentIndex() != idx)
        m_dutCombo->setCurrentIndex(idx);
    else if (idx >= 0)
        setSimDut(idx);
    // The file may raise the simulator's point ceiling (above the default 1001); refresh the
    // spin-box limit before applying the imported point count.
    refreshStimulusLimits();
    // Use the imported range and point count where the simulator supports them.
    if (data.size() >= 2) {
        const double loMHz = data.first().freqHz / 1e6;
        const double hiMHz = data.last().freqHz / 1e6;
        const double devLo = stimMinHz() / 1e6;
        const double devHi = std::max(devLo + 1e-6, stimMaxHz() / 1e6);
        const bool cw = hiMHz == loMHz;
        if (cw ? (loMHz >= devLo && loMHz <= devHi) : (hiMHz > devLo && loMHz < devHi)) {
            const int modeIndex = m_modeCombo->findData(cw ? 2 : 0);
            if (modeIndex >= 0)
                m_modeCombo->setCurrentIndex(modeIndex);
            {
                const QSignalBlocker b(m_pointsSpin);
                m_pointsSpin->setValue(std::clamp(int(data.size()), 2, stimMaxPoints()));
            }
            setStimulusRange(std::max(loMHz, devLo), std::min(hiMHz, devHi));
            syncPointsPreset();
        }
    }
    const QString name = QFileInfo(path).fileName();
    if (m_simFileLabel) {
        m_simFileLabel->setText(trArgs(QStringLiteral("Imported file: {0}"), {name})
                                + QStringLiteral("  \u00b7  ")
                                + trArgs(QStringLiteral("{0} points"), {QString::number(data.size())}));
        // Hidden until it has something to say; the simulator is connected here by definition.
        m_simFileLabel->setVisible(true);
    }
    m_deviceLabel->setText(trArgs(QStringLiteral("Simulator replaying {0}"), {name}));
    updateDeviceInfo();  // the Device panel reports the new point ceiling after a large file import
    logLine(LogLevel::Info, trArgs(QStringLiteral("Simulator replays the imported file {0} ({1} points)"),
                                  {name, QString::number(data.size())}));
    return true;
}

void MainWindow::importReference()
{    const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Import reference")), QString(),
                                                      QStringLiteral("Touchstone (*.s1p *.s2p)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_deviceLabel->setText(trArgs(QStringLiteral("Cannot open {0}"), {path}));
        return;
    }
    QVector<SweepPoint> data;
    QString err;
    MeasuredChannels channels;
    if (!parseTouchstone(QString::fromUtf8(f.readAll()), &data, &err, &channels.reverse, &channels.transmission)) {
        QMessageBox::warning(this, trx(QStringLiteral("Import reference")), err);
        return;
    }
    static const QColor palette[4] = {QColor(0x9a, 0x9a, 0x9a), QColor(0x6a, 0xc0, 0xff), QColor(0xff, 0x9a, 0x60), QColor(0xb0, 0xff, 0x90)};
    if (m_refFiles.size() >= 4) {
        m_refFiles.removeFirst();
        m_refChannels.removeFirst();
        m_refColors.removeFirst();
        m_refNames.removeFirst();
        m_refVisible.removeFirst();
        m_refMode.removeFirst();
    }
    m_refFiles << data;
    m_refChannels << channels;
    m_refColors << palette[(m_refFiles.size() - 1) % 4];
    m_refNames << QFileInfo(path).fileName();
    const bool isS1P = path.endsWith(QStringLiteral(".s1p"), Qt::CaseInsensitive);
    m_refVisible << true;
    m_refMode << (isS1P ? 1 : 0);
    rebuildRefList();
    pushRefs();
}

void MainWindow::rebuildRefList()
{
    if (!m_refListLayout)
        return;
    while (QLayoutItem *it = m_refListLayout->takeAt(0)) {
        if (QWidget *w = it->widget())
            w->deleteLater();
        delete it;
    }
    for (int i = 0; i < m_refFiles.size(); ++i) {
        auto *row = new QWidget(m_refListHost);
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        auto *modeBox = new QComboBox(row);
        modeBox->addItem(QStringLiteral("Both"), 0);
        modeBox->addItem(QStringLiteral("S11"), 1);
        modeBox->addItem(QStringLiteral("S21"), 2);
        modeBox->addItem(QStringLiteral("Off"), 3);
        modeBox->setCurrentIndex(modeBox->findData(m_refMode.value(i, 0)));
        auto *colBtn = new QPushButton(row);
        colBtn->setFixedWidth(22);
        colBtn->setStyleSheet(QStringLiteral("background:%1;").arg(m_refColors.value(i).name()));
        auto *name = new QLineEdit(m_refNames.value(i, QStringLiteral("ref%1").arg(i + 1)), row);
        name->setToolTip(m_refNames.value(i));
        connect(name, &QLineEdit::textChanged, this, [this, i](const QString &t) {
            if (i >= 0 && i < m_refNames.size())
                m_refNames[i] = t;
        });
        auto *rm = new QPushButton(QStringLiteral("Remove"), row);
        h->addWidget(modeBox);
        h->addWidget(colBtn);
        h->addWidget(name, 1);
        h->addWidget(rm);
        connect(modeBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i, modeBox](int) {
            if (i >= 0 && i < m_refMode.size())
                m_refMode[i] = modeBox->currentData().toInt();
            pushRefs();
        });
        connect(colBtn, &QPushButton::clicked, this, [this, i, colBtn] {
            if (i < 0 || i >= m_refColors.size())
                return;
            const QColor c = QColorDialog::getColor(m_refColors[i], this);
            if (c.isValid()) {
                m_refColors[i] = c;
                colBtn->setStyleSheet(QStringLiteral("background:%1;").arg(c.name()));
                pushRefs();
            }
        });
        connect(rm, &QPushButton::clicked, this, [this, i] {
            if (i < 0 || i >= m_refFiles.size())
                return;
            m_refFiles.removeAt(i);
            m_refChannels.removeAt(i);
            m_refColors.removeAt(i);
            m_refNames.removeAt(i);
            m_refVisible.removeAt(i);
            m_refMode.removeAt(i);
            rebuildRefList();
            pushRefs();
        });
        m_refListLayout->addWidget(row);
    }
}

// S12 / S22 only exist on an instrument that measures the reverse direction; on anything else they
// would be flat zero lines. The channel lists follow the connected device, and a trace left on a
// channel the device cannot measure falls back to the forward parameter.
void MainWindow::repopulateChannelCombos()
{
    const bool reverse = !m_dev || !m_dev->isOpen() || m_dev->supportsReverseParameters();
    if (reverse == m_channelsShowReverse && !m_traceChannelCombos.isEmpty()) {
        for (int i = 0; i < m_traceChannelCombos.size() && i < m_traces.size(); ++i) {
            const QSignalBlocker b(m_traceChannelCombos[i]);
            m_traceChannelCombos[i]->setCurrentIndex(m_traceChannelCombos[i]->findData(m_traces[i].channel));
        }
        return;
    }
    m_channelsShowReverse = reverse;
    for (int i = 0; i < m_traceChannelCombos.size() && i < m_traces.size(); ++i) {
        QComboBox *ch = m_traceChannelCombos[i];
        if (!ch)
            continue;
        const QSignalBlocker b(ch);
        const int wanted = m_traces[i].channel;
        ch->clear();
        ch->addItem(QStringLiteral("S11"), 0);
        ch->addItem(QStringLiteral("S21"), 1);
        if (reverse) {
            ch->addItem(QStringLiteral("S12"), 2);
            ch->addItem(QStringLiteral("S22"), 3);
        }
        int index = ch->findData(wanted);
        if (index < 0) {
            m_traces[i].channel = wanted >= 2 ? 1 : wanted;
            index = ch->findData(m_traces[i].channel);
        }
        ch->setCurrentIndex(index);
        repopulateTraceCombos(i);
    }
}

void MainWindow::repopulateTraceCombos(int i){
    if (i < 0 || i >= m_traces.size())
        return;
    QComboBox *fm = (i < m_traceFmtCombos.size()) ? m_traceFmtCombos[i] : nullptr;
    QComboBox *cs = (i < m_traceChartCombos.size()) ? m_traceChartCombos[i] : nullptr;
    if (!fm || !cs)
        return;
    const int ch = m_traces[i].channel;
    const bool reflection = ch == 0 || ch == 3;
    {
        const QSignalBlocker b(fm);
        fm->clear();
        for (const FormatDef &f : formats()) {
            if (reflection && f.id == Format::S21Gain)
                continue;
            if (!reflection && (f.id == Format::Swr || f.id == Format::ReturnLoss || f.id == Format::MismatchLoss))
                continue;
            fm->addItem(f.label, QVariant::fromValue(int(f.id)));
        }
        int fi = fm->findData(QVariant::fromValue(int(m_traces[i].fmt)));
        if (fi < 0) {
            m_traces[i].fmt = Format::LogMag;
            fi = fm->findData(QVariant::fromValue(int(Format::LogMag)));
        }
        fm->setCurrentIndex(fi);
    }
    {
        const QSignalBlocker b(cs);
        cs->clear();
        cs->addItem(QStringLiteral("Off"), -1);
        // Every chart of the current layout is offered, whatever its kind: like the reference implementation the chart
        // type follows the traces placed in it, so a Smith trace dropped on a rectangular chart
        // turns it into an overlay instead of being refused.
        const int chartCount = std::clamp(kLayoutShapes[m_displayLayout].count, 1, 4);
        for (int s = 0; s < chartCount; ++s)
            cs->addItem(QStringLiteral("C%1").arg(s + 1), s);
        int ci = cs->findData(m_traces[i].chart);
        if (ci < 0) {
            m_traces[i].chart = -1;
            ci = cs->findData(-1);
        }
        cs->setCurrentIndex(ci);
    }
}

void MainWindow::applyFastPaint()
{
    for (ChartPane *p : m_panes)
        p->setFastPaint(m_continuous && !m_fullscreenPane);
}

void MainWindow::syncSlotKinds(bool rebuild)
{
    const int slotCount = std::clamp(kLayoutShapes[m_displayLayout].count, 1, 4);
    QVector<Format> traceFormats;
    QVector<int> traceCharts;
    traceFormats.reserve(m_traces.size());
    traceCharts.reserve(m_traces.size());
    for (const TraceSpec &t : m_traces) {
        traceFormats.append(t.fmt);
        traceCharts.append(t.chart);
    }
    bool changed = false;
    QStringList summary;
    for (int slot = 0; slot < slotCount; ++slot) {
        const int kind = chartKindForSlot(traceFormats, traceCharts, slot);
        if (m_slotKind[slot] != kind) {
            m_slotKind[slot] = kind;
            changed = true;
        }
        const QString name = kind == 3 ? trx(QStringLiteral("rectangular + Smith"))
                                        : (kind == 2 ? trx(QStringLiteral("Smith")) : trx(QStringLiteral("rectangular")));
        summary << trArgs(QStringLiteral("Chart {0}: {1}"), {QString::number(slot + 1), name});
    }
    if (m_chartKindLabel)
        m_chartKindLabel->setText(summary.join(QStringLiteral("  ·  ")));
    if (changed && rebuild && !m_rebuilding)
        rebuildCharts();
}

void MainWindow::refreshTraceAssignments()
{
    for (ChartPane *p : m_panes) {
        QVector<TraceSpec> list;
        for (int ti = 0; ti < m_traces.size(); ++ti) {
            if (m_traces[ti].chart != p->slot())
                continue;
            TraceSpec t = m_traces[ti];
            t.trNumber = ti + 1;
            list << t;
        }
        p->setTraces(list);
    }
    const auto data = displayData();
    updateMarkers(data);
    updateLimitTest(data);
}

void MainWindow::pushRefs()
{
    QVector<QVector<SweepPoint>> vis;
    QVector<QColor> cols;
    QVector<int> masks;
    for (int i = 0; i < m_refFiles.size(); ++i) {
        const int mode = m_refMode.value(i, 0);
        if (mode == 3)
            continue;
        QVector<SweepPoint> reference = m_refFiles[i];
        if (m_referenceZ0 > 0.0 && std::abs(m_referenceZ0 - 50.0) > 1e-12) {
            const auto converted = changeReference(reference, m_refChannels.value(i), m_referenceZ0);
            if (!converted.ok) {
                logLine(LogLevel::Warn, QStringLiteral("Reference hidden: %1").arg(converted.error));
                continue;
            }
            reference = converted.data;
        }
        vis << reference;
        cols << m_refColors.value(i);
        masks << ((mode == 0 ? 3 : (mode == 1 ? 1 : 2)) & (m_refChannels.value(i).transmission ? 3 : 1));
    }
    for (ChartPane *p : m_panes)
        p->setRefFiles(vis, cols, masks);
}

TdrOptions MainWindow::currentTdrOptions() const
{
    TdrOptions o;
    o.enabled = m_tdrEnable && m_tdrEnable->isChecked();
    if (m_tdrMode)
        o.mode = m_tdrMode->currentData().toInt();
    if (m_tdrWindow)
        o.window = m_tdrWindow->currentData().toInt();
    if (m_tdrXAxis)
        o.xAxis = m_tdrXAxis->currentData().toInt();
    if (m_tdrYAxis)
        o.yAxis = m_tdrYAxis->currentData().toInt();
    if (m_tdrMaxDist)
        o.maxDist = m_tdrMaxDist->value();
    if (m_tdrVf)
        o.vf = m_tdrVf->value();
    if (m_tdrPad)
        o.padFactor = m_tdrPad->currentData().toInt();
    if (m_tdrDc)
        o.extrapolateDC = m_tdrDc->isChecked();
    if (m_tdrChannel && m_channelsShowReverse)
        o.channel = m_tdrChannel->currentData().toInt();
    return o;
}

bool MainWindow::tdrMarkersActive() const
{
    return m_tdrEnable && m_tdrEnable->isChecked();
}

void MainWindow::updateTdrInfo(const QVector<SweepPoint> &data)
{
    if (!m_tdrInfo)
        return;
    if (!tdrMarkersActive() || data.isEmpty()) {
        m_tdrInfo->setVisible(false);
        return;
    }
    const TdrResult r = computeTdrResult(data, currentTdrOptions());
    if (r.points.isEmpty()) {
        QString message;
        switch (r.status) {
        case TdrStatus::UnsupportedGrid:
            message = trx(QStringLiteral("Low-pass TDR needs uniform steps and a start at or below one step. Use band-pass otherwise."));
            break;
        case TdrStatus::ResourceLimit:
            message = trx(QStringLiteral("TDR exceeds the transform size limit. Widen the sweep or select band-pass mode."));
            break;
        case TdrStatus::AllocationFailure:
            message = trx(QStringLiteral("TDR could not allocate memory for this transform."));
            break;
        default:
            message = trx(QStringLiteral("TDR needs at least 4 valid sweep points with increasing frequency."));
            break;
        }
        m_tdrInfo->setText(message);
        m_tdrInfo->setVisible(true);
        return;
    }
    QString text = trArgs(QStringLiteral("TDR channel: {0}"), {channelLabel(currentTdrOptions().channel)});
    text += QLatin1Char('\n') + trArgs(QStringLiteral("Resolution: {0}"), {si(r.resolution, QStringLiteral("m"), 3)});
    text += QLatin1Char('\n') + trArgs(QStringLiteral("Unambiguous range: {0}"), {si(r.maxDistance, QStringLiteral("m"), 3)});
    if (r.largestIndex >= 0) {
        text += QLatin1Char('\n')
                + trArgs(QStringLiteral("Largest candidate peak: {0} · ρ {1} · {2}"),
                         {si(r.largestDistance, QStringLiteral("m"), 3),
                          QString::number(r.largestMagnitude, 'f', 3),
                          si(r.largestTime, QStringLiteral("s"), 3)});
    }
    text += QLatin1Char('\n') + trx(QStringLiteral("Candidate peaks may be window sidelobes or reference-plane leakage; verify independently."));
    if (r.peakSearchExcludesEnd)
        text += QLatin1Char('\n') + trArgs(QStringLiteral("Periodic boundary excluded from peak search after {0}; echoes there remain on the plot."),
            {si(r.peakSearchEndTime, QStringLiteral("s"), 3)});
    m_tdrInfo->setText(text);
    m_tdrInfo->setVisible(true);
}

void MainWindow::applyTdr()
{
    if (!m_tdrEnable)
        return;
    bool gappedSegmented = false;
    if (m_segmentedSweep) {
        SweepSegmentPlan plan;
        QString segmentError;
        if (segmentedSweepPlan(&plan, &segmentError))
            for (int i = 1; i < plan.segments.size(); ++i)
                if (plan.segments[i].startHz > plan.segments[i - 1].stopHz + 1.0)
                    gappedSegmented = true;
    }
    if (gappedSegmented) {
        if (m_tdrEnable->isChecked()) {
            const QSignalBlocker b(m_tdrEnable);
            m_tdrEnable->setChecked(false);
        }
        m_tdrEnable->setEnabled(false);
    } else {
        m_tdrEnable->setEnabled(true);
    }
    TdrOptions o = currentTdrOptions();
    o.enabled = m_tdrEnable->isChecked() && !gappedSegmented;
    if (m_peakTableBtn) {
        setKeyText(m_peakTableBtn, o.enabled ? QStringLiteral("TDR peak table...") : QStringLiteral("Peak table..."));
        setKeyTip(m_peakTableBtn, o.enabled ? QStringLiteral("Inspect impulse peaks and move the marker to an FFT sample")
                                           : QStringLiteral("List local maxima above a threshold on the Search on trace"));
    }
    for (ChartPane *p : m_panes)
        if (p->kind() == ChartPane::Kind::Cartesian)
            p->setTdr(o);
    // Markers in TDR mode live on the time/distance axis; refresh their positions and the
    // read-out table as soon as the transform options change, not only after the next sweep.
    updateMarkers();
    updateTdrInfo(displayData());
}

void MainWindow::storeMemory(int slot)
{
    if (slot < 0 || slot >= m_memories.size())
        return;
    // Store the same calibrated/accumulated frame that is plotted, not the raw sweep.
    const auto data = displayData();
    if (data.isEmpty())
        return;
    m_memories[slot] = data;
    m_memoryFrames[slot] = {data, {m_dataHasTransmission, m_dataHasReverse}, m_referenceZ0};
    syncMemoryCombo();
    for (ChartPane *p : m_panes)
        p->setMemories(m_memories);
    refreshTraceAssignments();
}

void MainWindow::clearMemory(int slot)
{
    if (slot < 0 || slot >= m_memories.size())
        return;
    m_memories[slot].clear();
    m_memoryFrames[slot] = {};
    bool removedMath = false;
    for (TraceSpec &trace : m_traces) {
        if (trace.memory != slot)
            continue;
        trace.memory = -1;
        if (trace.math >= 1 && trace.math <= 3) {
            trace.math = 0;
            removedMath = true;
        }
        QVector<TraceMathOperation> safe;
        for (const TraceMathOperation &op : trace.mathPipeline)
            if (!traceMathOperationNeedsMemory(op))
                safe << op;
        if (safe.size() != trace.mathPipeline.size()) {
            trace.mathPipeline = safe;
            removedMath = true;
        }
    }
    if (removedMath)
        logLine(LogLevel::Warn, QStringLiteral("Memory-dependent trace math was removed when Memory was cleared."));
    syncMemoryCombo();
    for (ChartPane *p : m_panes)
        p->setMemories(m_memories);
    refreshTraceAssignments();
}

void MainWindow::applyFormat()
{
    // Each trace carries its own format (WebVNA); the panes get the whole trace list, so there is
    // nothing global to push here beyond the active trace's format.
    const Format fmt = currentFormat();
    for (ChartPane *p : m_panes)
        if (p->kind() == ChartPane::Kind::Cartesian)
            p->setFormat(fmt);
    updateMarkerTable();
}

void MainWindow::applyLogX(bool on)
{
    {
        QSignalBlocker b(m_logCheck);
        m_logCheck->setChecked(on);
    }
    if (m_actLogX) {
        QSignalBlocker b(m_actLogX);
        m_actLogX->setChecked(on);
    }
    for (ChartPane *p : m_panes)
        p->setLogX(on);
}

// Smith marker readout format changed on one chart: apply it to every chart (WebVNA keeps a single
// `smithReadout` in the store) and refresh the marker table, which uses the same format.
void MainWindow::onSmithReadoutChanged(int mode)
{
    m_smithReadout = SmithReadout(mode);
    for (ChartPane *p : m_panes)
        p->setSmithReadout(m_smithReadout);
    updateMarkerTable();
}

void MainWindow::onSmithAdmittanceChanged(bool on)
{
    m_smithAdmittance = on;
    if (m_smithAdmittanceCheck) {
        const QSignalBlocker b(m_smithAdmittanceCheck);
        m_smithAdmittanceCheck->setChecked(on);
    }
    for (ChartPane *p : m_panes)
        p->setSmithAdmittance(on);
}

// "Auto" plus the WebVNA language list; the item data is the language code (or "auto").
void MainWindow::populateLanguageCombo(QComboBox *combo)
{
    if (!combo)
        return;
    const QSignalBlocker b(combo);
    combo->clear();
    combo->addItem(trx(QStringLiteral("Auto")), QStringLiteral("auto"));
    for (const LangDef &d : languages())
        combo->addItem(QString::fromUtf8(d.native), QString::fromLatin1(d.code));
}

void MainWindow::syncUiCombos()
{
    const QString code = (m_langChoice == QLatin1String("auto")) ? QStringLiteral("auto")
                                                                 : languageCode(language());
    for (QComboBox *c : {m_langCombo, m_statusLang}) {
        if (!c)
            continue;
        const QSignalBlocker b(c);
        const int i = c->findData(code);
        if (i >= 0)
            c->setCurrentIndex(i);
    }
    if (m_statusTheme) {
        const QSignalBlocker b(m_statusTheme);
        const int i = m_statusTheme->findData(themeSettingName(theme()));
        if (i >= 0)
            m_statusTheme->setCurrentIndex(i);
    }
}

// Language switch, shared by the status-bar select and the Files panel (WebVNA LangSelect).
int MainWindow::deviceProfileKey() const
{
    if (m_dev && m_dev->isOpen()) {
        if (m_dev->isSimulator())
            return m_dev->isTwoPortDemo() ? 2 : 1;
        // By driver, not by model name: the binary-protocol NanoVNA V2 models ("NanoVNA V2.2",
        // "V2 Plus4", ...) are driven by the LiteVNA driver and belong to the LiteVNA profile.
        if (m_dev->isLibreVna())
            return 2;
        if (m_dev->isLiteVna())
            return 1;
        return 0;   // nanoVNA text protocol
    }
    return m_lastDeviceProfile;
}

QString MainWindow::calibrationIdentity() const
{
    if (!m_linkUp || !m_dev || !m_dev->isOpen())
        return {};
    const QString family = QString::number(deviceProfileKey());
    if (m_dev->isSimulator() && m_simReplay)
        return QStringLiteral("replay/") + QString::number(m_connectionRevision);
    if (m_dev->isSimulator())
        return QStringLiteral("sim/") + family;
    const QString serial = m_dev->serial();
    if (serial.trimmed().isEmpty())
        return QStringLiteral("session/") + QString::number(m_connectionRevision);
    return QStringLiteral("device/") + family + QLatin1Char('/')
           + QString::fromLatin1(serial.toUtf8().toHex());
}

QString MainWindow::profileKey(int family) const
{
    static const char *names[] = {"profiles/nanovna", "profiles/litevna", "profiles/librevna"};
    return QString::fromLatin1(names[qBound(0, family, 2)]);
}

bool MainWindow::loadProfileSettings(int family, AppSettings *settings) const
{
    if (!settings)
        return false;
    QSettings st;
    const QByteArray json = st.value(profileKey(family) + QStringLiteral("/settings")).toByteArray();
    if (json.isEmpty())
        return false;
    if (!settingsFromJson(QJsonDocument::fromJson(json).object(), settings, nullptr))
        return false;
    if (migrateTraceDefaults(settings, family))
        logLine(LogLevel::Info, QStringLiteral("Trace defaults moved to the current set for profile %1").arg(family));
    return true;
}

void MainWindow::saveProfileSettings(int family, const AppSettings &settings) const
{
    QSettings st;
    const QString rootKey = family == 0 ? QStringLiteral("profiles/nanovna")
                           : family == 1 ? QStringLiteral("profiles/litevna")
                                         : QStringLiteral("profiles/librevna");
    st.setValue(rootKey + QStringLiteral("/settings"),
                QJsonDocument(settingsToJson(settings)).toJson(QJsonDocument::Compact));
    DeviceSettingsProfiles store = DeviceSettingsProfiles::load(
        st.value(QStringLiteral("profiles/store")).toByteArray(), settings);
    store.store(family, settings);
    st.setValue(QStringLiteral("profiles/store"), store.toJson());
}

void MainWindow::migrateLegacyProfiles()
{
    QSettings st;
    const QString activeKey = profileKey(1) + QStringLiteral("/settings");
    if (st.contains(activeKey))
        return;
    const QByteArray legacy = st.value(QStringLiteral("session/settings")).toByteArray();
    if (legacy.isEmpty())
        return;
    AppSettings migrated;
    const QJsonObject oldSettings = QJsonDocument::fromJson(legacy).object();
    if (settingsFromJson(oldSettings, &migrated, nullptr)) {
        if (!oldSettings.value(QStringLiteral("display")).toObject().contains(QStringLiteral("layout"))) {
            int charts = 0;
            for (int kind : migrated.slotKind)
                charts += kind != 0;
            const int twoChartLayout = st.value(QStringLiteral("session/layout2"), 0).toInt();
            const int threeChartLayout = st.value(QStringLiteral("session/layout3"), 0).toInt();
            migrated.displayLayout = charts <= 1 ? 0 : charts == 2 ? (twoChartLayout == 1 ? 2 : 1)
                                     : charts == 3 ? 3 + std::clamp(threeChartLayout, 0, 3) : 7;
        }
        saveProfileSettings(1, migrated);
        st.remove(QStringLiteral("session/settings"));
        logLine(LogLevel::Info, QStringLiteral("Migrated legacy settings into the LiteVNA profile"));
    }
}

void MainWindow::saveActiveCalibration(int family) const
{
    Q_UNUSED(family);
    if (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
        || m_activeCalIdentity.startsWith(QLatin1String("replay/")))
        return;
    QSettings st;
    const QString key = QStringLiteral("profiles/activeCalibrationV2/") + m_activeCalIdentity;
    const CalData &active = m_calDirty && m_calSnapshotValid ? m_calSnapshot : m_cal;
    if (!m_calActive || active.freqs.size() < 2) {
        st.remove(key);
    } else {
        st.setValue(key, QJsonDocument(calDataToJson(active, m_correction, m_fullCal)).toJson(QJsonDocument::Compact));
    }
}

bool MainWindow::loadActiveCalibration(int family)
{
    Q_UNUSED(family);
    QSettings st;
    const QString key = QStringLiteral("profiles/activeCalibrationV2/") + m_activeCalIdentity;
    const QByteArray data = (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
                             || m_activeCalIdentity.startsWith(QLatin1String("replay/")))
        ? QByteArray() : st.value(key).toByteArray();
    m_fullCal.reset();
    m_fullStandards.clear();
    m_calDirty = false;
    m_calSnapshotValid = false;
    m_kit = idealKit();
    if (data.isEmpty()) {
        m_cal = CalData();
        m_correction = Correction();
        m_terms = ErrorTerms();
        m_calActive = false;
        syncPortExtensionWidgets();
        return false;
    }
    CalData cal;
    Correction correction;
    QString error;
    if (!calDataFromJson(QJsonDocument::fromJson(data).object(), &cal, &correction, &error, &m_fullCal)) {
        logLine(LogLevel::Warn, QStringLiteral("Saved calibration ignored: ") + error);
        m_cal = CalData();
        m_correction = Correction();
        m_terms = ErrorTerms();
        m_calActive = false;
        syncPortExtensionWidgets();
        return false;
    }
    m_cal = cal;
    m_kit = cal.kit;
    m_correction = correction;
    m_terms = computeErrorTerms(m_cal);
    m_calActive = m_fullCal.has_value() || m_terms.valid;
    syncPortExtensionWidgets();
    return m_calActive;
}

void MainWindow::saveCurrentProfile()
{
    if (m_profileSwitchInProgress)
        return;
    const int family = m_activeDeviceProfile;
    const AppSettings settings = captureSettings();
    saveProfileSettings(family, settings);
    QSettings stored;
    stored.setValue(QStringLiteral("profile/active"), family);
    stored.setValue(QStringLiteral("files/prefix"), settings.filePrefix);
    stored.setValue(QStringLiteral("files/autoSaveDir"), settings.autoSaveDir);
    saveActiveCalibration(family);
    m_lastDeviceProfile = family;
}

bool MainWindow::saveCalibrationSlots(QString *error) const
{
    if (!m_calSlotReadError.isEmpty()) {
        *error = m_calSlotReadError;
        return false;
    }
    QJsonObject profiles;
    for (auto profile = m_calSlotProfiles.cbegin(); profile != m_calSlotProfiles.cend(); ++profile) {
        QJsonObject namedSlots;
        for (auto it = profile.value().cbegin(); it != profile.value().cend(); ++it)
            namedSlots.insert(it.key(), it.value());
        if (!namedSlots.isEmpty())
            profiles.insert(profile.key(), namedSlots);
    }
    QJsonObject root{{QStringLiteral("version"), 3}, {QStringLiteral("profiles"), profiles}};
    if (!m_legacyCalSlots.isEmpty())
        root.insert(QStringLiteral("legacy"), m_legacyCalSlots);
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (directory.isEmpty() || !QDir().mkpath(directory)) {
        *error = QStringLiteral("Could not create the calibration slot directory: %1").arg(directory);
        return false;
    }
    QSaveFile file(QDir(directory).filePath(QStringLiteral("cal-slots.json")));
    const QByteArray json = QJsonDocument(root).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

void MainWindow::loadCalibrationSlots()
{
    const QString slotPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                             + QStringLiteral("/cal-slots.json");
    QFile slotFile(slotPath);
    QJsonObject slotRoot;
    if (slotFile.exists()) {
        if (!slotFile.open(QIODevice::ReadOnly)) {
            m_calSlotReadError = slotFile.errorString();
        } else {
            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(slotFile.readAll(), &parseError);
            if (slotFile.error() != QFileDevice::NoError)
                m_calSlotReadError = slotFile.errorString();
            else if (parseError.error != QJsonParseError::NoError)
                m_calSlotReadError = parseError.errorString();
            else if (!document.isObject())
                m_calSlotReadError = QStringLiteral("Calibration slot file must contain a JSON object.");
            else
                slotRoot = document.object();
        }
        if (!m_calSlotReadError.isEmpty()) {
            logLine(LogLevel::Warn, QStringLiteral("Could not load calibration slots: %1").arg(m_calSlotReadError));
            return;
        }
    }
    const QJsonValue profileValue = slotRoot.value(QStringLiteral("profiles"));
    const QJsonValue versionValue = slotRoot.value(QStringLiteral("version"));
    const auto rejectUnsupported = [this]() {
        // Refuse later writes: an unrecognised file may have fields that a rewrite
        // with this version would silently discard.
        m_calSlotReadError = QStringLiteral("Unsupported calibration slot file format; existing file was not modified.");
        logLine(LogLevel::Warn, m_calSlotReadError);
    };
    if (!versionValue.isUndefined()) {
        if (!versionValue.isDouble() || (versionValue.toDouble() != 2.0 && versionValue.toDouble() != 3.0)
            || !profileValue.isObject()) {
            rejectUnsupported();
            return;
        }
        if (versionValue.toInt() == 3) {
            for (auto it = slotRoot.constBegin(); it != slotRoot.constEnd(); ++it) {
                if (it.key() != QLatin1String("version") && it.key() != QLatin1String("profiles")
                    && it.key() != QLatin1String("legacy")) {
                    rejectUnsupported();
                    return;
                }
            }
            const QJsonValue legacy = slotRoot.value(QStringLiteral("legacy"));
            if (!legacy.isUndefined() && !legacy.isObject()) {
                rejectUnsupported();
                return;
            }
        }
    } else if (!profileValue.isUndefined()) {
        rejectUnsupported();
        return;
    }
    if (slotRoot.value(QStringLiteral("version")).toInt() == 3 && profileValue.isObject()) {
        m_legacyCalSlots = slotRoot.value(QStringLiteral("legacy")).toObject();
        const QJsonObject profiles = profileValue.toObject();
        for (auto it = profiles.constBegin(); it != profiles.constEnd(); ++it) {
            if (!it.value().isObject()) {
                m_calSlotReadError = QStringLiteral("Invalid calibration slot profile.");
                return;
            }
            const QJsonObject entries = it.value().toObject();
            for (auto slot = entries.constBegin(); slot != entries.constEnd(); ++slot) {
                if (!slot.value().isObject()) {
                    m_calSlotReadError = QStringLiteral("Invalid calibration slot.");
                    return;
                }
                m_calSlotProfiles[it.key()].insert(slot.key(), slot.value().toObject());
            }
        }
        rebuildCalSlotList();
        return;
    }
    // Family-only records have unknown provenance and may contain simulator data.
    // Preserve them verbatim, but never assign them to a physical device automatically.
    if (!slotRoot.isEmpty()) {
        m_legacyCalSlots = slotRoot;
        logLine(LogLevel::Warn, QStringLiteral("Legacy calibration slots retained but not applied; device provenance is unknown."));
    }
    return;
}

// Save / recall (the reference implementation's calibration panel): the name field stores the active calibration under
// that name, every stored slot gets a row with Recall and ×.
void MainWindow::saveNamedCalSlot(const QString &name)
{
    if (name.isEmpty())
        return;
    if (!m_calActive || m_cal.freqs.size() < 2 || m_calDirty) {
        QMessageBox::warning(this, trx(QStringLiteral("Save calibration slot")),
                             QStringLiteral("Apply the calibration before saving it."));
        return;
    }
    if (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
        || m_activeCalIdentity.startsWith(QLatin1String("replay/"))) {
        QMessageBox::warning(this, trx(QStringLiteral("Save calibration slot")),
                             QStringLiteral("Connect a device with a known serial number before saving a calibration."));
        return;
    }
    const int family = m_activeDeviceProfile;
    const QJsonObject previous = m_calSlotProfiles[m_activeCalIdentity].value(name);
    m_calSlotProfiles[m_activeCalIdentity].insert(name, calDataToJson(m_cal, m_correction, m_fullCal));
    QString error;
    if (!saveCalibrationSlots(&error)) {
        if (previous.isEmpty())
            m_calSlotProfiles[m_activeCalIdentity].remove(name);
        else
            m_calSlotProfiles[m_activeCalIdentity].insert(name, previous);
        QMessageBox::warning(this, trx(QStringLiteral("Save calibration slot")), error);
        return;
    }
    if (m_calSlotName)
        m_calSlotName->clear();
    rebuildCalSlotList();
    logLine(LogLevel::Info, QStringLiteral("Saved named calibration slot '%1' for profile %2")
                                .arg(name).arg(family));
}

void MainWindow::loadNamedCalSlot(const QString &name)
{
    const int family = deviceProfileKey();
    if (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
        || m_activeCalIdentity.startsWith(QLatin1String("replay/"))
        || !m_calSlotProfiles[m_activeCalIdentity].contains(name))
        return;
    CalData cal;
    Correction correction;
    QString error;
    QJsonObject saved = m_calSlotProfiles[m_activeCalIdentity].value(name);
    if (saved.value(QStringLiteral("cal")).isObject())
        saved = saved.value(QStringLiteral("cal")).toObject();
    std::optional<calibration12::TwelveTerm> full;
    if (!calDataFromJson(saved, &cal, &correction, &error, &full)) {
        QMessageBox::warning(this, trx(QStringLiteral("Load calibration slot")), error);
        return;
    }
    if (full && m_activeDeviceProfile != 2) {
        QMessageBox::warning(this, trx(QStringLiteral("Load calibration slot")),
                             trx(QStringLiteral("This two-port calibration requires the LibreVNA profile.")));
        return;
    }
    cancelPendingCapture();
    m_fullCal = std::move(full);
    m_fullStandards.clear();
    m_calDirty = false;
    m_calSnapshotValid = false;
    m_cal = cal;
    m_kit = cal.kit;
    m_correction = correction;
    m_terms = computeErrorTerms(m_cal);
    m_calActive = m_fullCal.has_value() || m_terms.valid;
    saveActiveCalibration(family);
    writeKitToWidgets();
    syncPortExtensionWidgets();
    updateCalLabel();
    updatePaneData();
    logLine(LogLevel::Info, QStringLiteral("Loaded named calibration slot '%1' for profile %2")
                                .arg(name).arg(family));
}

void MainWindow::deleteCalSlot(const QString &name)
{
    const int family = deviceProfileKey();
    if (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
        || m_activeCalIdentity.startsWith(QLatin1String("replay/"))
        || !m_calSlotProfiles[m_activeCalIdentity].contains(name))
        return;
    const QJsonObject previous = m_calSlotProfiles[m_activeCalIdentity].value(name);
    m_calSlotProfiles[m_activeCalIdentity].remove(name);
    QString error;
    if (!saveCalibrationSlots(&error)) {
        m_calSlotProfiles[m_activeCalIdentity].insert(name, previous);   // keep the list in step with the file
        QMessageBox::warning(this, trx(QStringLiteral("Delete calibration slot")), error);
        return;
    }
    rebuildCalSlotList();
    logLine(LogLevel::Info, QStringLiteral("Deleted calibration slot '%1' for profile %2")
                                .arg(name).arg(family));
}

void MainWindow::rebuildCalSlotList()
{
    if (!m_calSlotList || !m_calSlotListLayout)
        return;
    while (QLayoutItem *item = m_calSlotListLayout->takeAt(0)) {
        if (QWidget *w = item->widget())
            w->deleteLater();
        delete item;
    }
    if (m_activeCalIdentity.isEmpty() || m_activeCalIdentity.startsWith(QLatin1String("session/"))
        || m_activeCalIdentity.startsWith(QLatin1String("replay/")))
        return;
    const auto &entries = m_calSlotProfiles[m_activeCalIdentity];
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        const QString name = it.key();
        auto *row = new QWidget(m_calSlotList);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(3);
        auto *label = new QLabel(name, row);
        auto *recall = new QPushButton(trx(QStringLiteral("Recall")), row);
        auto *remove = new QPushButton(QStringLiteral("×"), row);
        remove->setFixedWidth(26);
        remove->setToolTip(trx(QStringLiteral("Delete this calibration slot")));
        rowLayout->addWidget(label, 1);
        rowLayout->addWidget(recall);
        rowLayout->addWidget(remove);
        m_calSlotListLayout->addWidget(row);
        connect(recall, &QPushButton::clicked, this, [this, name] { loadNamedCalSlot(name); });
        connect(remove, &QPushButton::clicked, this, [this, name] { deleteCalSlot(name); });
    }
}

void MainWindow::loadProfile(int family)
{
    const QSettings stored;
    const DeviceSettingsProfiles profiles = DeviceSettingsProfiles::load(
        stored.value(QStringLiteral("profiles/store")).toByteArray(), defaultAppSettings());
    AppSettings settings = profiles.profiles.value(family, defaultAppSettingsForProfile(family));
    loadProfileSettings(family, &settings);
    migrateTraceDefaults(&settings, family);   // the store can hold an older default set as well
    settings.langCode = stored.value(QStringLiteral("ui/lang"), m_langChoice).toString();
    settings.filePrefix = stored.value(QStringLiteral("files/prefix"), settings.filePrefix).toString();
    settings.autoSaveDir = stored.value(QStringLiteral("files/autoSaveDir"), settings.autoSaveDir).toString();
    m_profileSwitchInProgress = true;
    m_calApply = true;
    m_enhanced = false;
    m_deviceCal = false;
    applySettings(settings);
    loadActiveCalibration(family);
    m_activeDeviceProfile = family;
    m_lastDeviceProfile = family;
    m_profileSwitchInProgress = false;
    writeKitToWidgets();
    updateCalLabel();
    rebuildCalSlotList();   // the slot list belongs to the device family
    updatePaneData();
}

void MainWindow::switchDeviceProfile(int family)
{
    family = qBound(0, family, 2);
    const QString identity = calibrationIdentity();
    if (family == m_activeDeviceProfile && identity == m_activeCalIdentity)
        return;
    saveCurrentProfile();
    m_data.clear();
    m_prevSweep.clear();
    m_dataSegments.clear();
    m_acquisitionError.clear();
    m_frameReplay = false;
    m_frameDeviceCal = false;
    m_captureReady = false;
    m_accumulator.reset();
    m_accumulatedData.clear();
    m_accumDataValid = false;
    m_accumDataSerial = -1;
    m_dataMetadata.clear();
    m_dataHasReverse = false;
    m_dataHasTransmission = false;
    m_activeCalIdentity = identity;
    loadProfile(family);
    if (!m_calActive && m_dev && m_dev->isOpen()) {
        logLine(LogLevel::Warn, QStringLiteral("No calibration for this device; recalibration is required. Legacy family calibrations were retained but not applied."));
        if (m_calLabel)
            m_calLabel->setToolTip(trx(QStringLiteral("No calibration for this device. Legacy family calibrations are retained but are not automatically applied; recalibration is required.")));
    } else if (m_calLabel) {
        m_calLabel->setToolTip(QString());
    }
    QSettings().setValue(QStringLiteral("profile/active"), family);
    logLine(LogLevel::Info, QStringLiteral("Settings profile: %1").arg(family == 0 ? "nanoVNA" : family == 1 ? "LiteVNA" : "LibreVNA"));
}

void MainWindow::notifySaved(const QString &path)
{
    const QString message = QStringLiteral("Saved to %1").arg(QDir::toNativeSeparators(path));
    logLine(LogLevel::Info, message);
    if (!m_savedToast) {
        m_savedToast = new QLabel(this);
        m_savedToast->setObjectName(QStringLiteral("savedToast"));
        m_savedToast->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_savedToast->setStyleSheet(QStringLiteral("QLabel#savedToast { background: rgba(20,20,24,210); color: white; border-radius: 5px; padding: 8px 12px; }"));
        m_savedToast->hide();
    }
    m_savedToast->setText(message);
    m_savedToast->adjustSize();
    m_savedToast->move(width() - m_savedToast->width() - 20, height() - m_savedToast->height() - 28);
    m_savedToast->show();
    m_savedToast->raise();
    if (m_savedToastTimer)
        m_savedToastTimer->start(3500);
}

void MainWindow::setUiLanguage(const QString &code)
{
    if (code.isEmpty() || code == m_langChoice)
        return;
    m_langChoice = code;
    setLanguage(code == QLatin1String("auto") ? systemLanguage() : languageFromCode(code));
    QSettings().setValue(QStringLiteral("ui/lang"), m_langChoice);
    saveProfileSettings(m_activeDeviceProfile, captureSettings());
    QSettings().setValue(profileKey(m_activeDeviceProfile) + QStringLiteral("/lang"), m_langChoice);
    retranslateWidgets(this);
    for (PanelHost *p : {m_markerPanel, m_measurePanel, m_logPanel})
        if (p)
            retranslateWidgets(p);
    // The language select itself has a translated "Auto" entry.
    for (QComboBox *c : {m_langCombo, m_statusLang}) {
        if (!c)
            continue;
        const QSignalBlocker b(c);
        c->setItemText(0, trx(QStringLiteral("Auto")));
    }
    syncUiCombos();
    updateMarkerTable();
    updateCalLabel();
    updatePaneData();   // re-plot: the chart axis labels and badges are set at draw time
    scheduleHeaderFit();   // translated labels have a different width
    logLine(LogLevel::Info, QStringLiteral("Language: %1").arg(languageCode(language())));
}

// Light / dark theme switch (WebVNA Toolbar theme select).
void MainWindow::setUiThemeChoice(Theme choice)
{
    setTheme(choice);
    QSettings().setValue(QStringLiteral("ui/theme"), themeSettingName(choice));
    for (ChartPane *p : m_panes)
        p->applyTheme();
    applyMarkerHeaderStyle();
    syncUiCombos();
    updateMarkerTable();
    // Torn-out panels keep their own style sheet, so they need the new colours explicitly.
    for (PanelHost *p : {m_markerPanel, m_measurePanel, m_logPanel})
        if (p)
            p->refreshTheme();
    if (m_measurePanel)   // the readout follows the chart surface colour
        m_measurePanel->setTextSurface(themeColors().chartBg, themeColors().chartText);
    if (m_windowFrame)
        m_windowFrame->update();
    update();
}

// The marker table's section headings are painted by TraceHeader, which needs the *default* text
// colour from the style sheet, so only the background and the separator are set here.
void MainWindow::applyMarkerHeaderStyle()
{
    if (!m_markerTable)
        return;
    m_markerTable->horizontalHeader()->setStyleSheet(
        QStringLiteral("QHeaderView::section { background-color: %1; border: none;"
                       " border-bottom: 1px solid %2; padding: 3px 6px; font-weight: bold; }")
            .arg(themeColors().panelBg.name(), themeColors().border.name()));
}

// While disconnected, re-enumerate the serial ports every couple of seconds so a VNA plugged in
// after start-up shows up on its own (the combo is only rebuilt when the list really changed).
// One non-modal dialog for every entry point (menu, Device panel, Files panel, auto-detect): a
// modal copy per click would leave the window blocked while a bootloader is attached.
void MainWindow::openFirmwareDialog()
{
    if (!m_fwDialog) {
        m_fwDialog = new FirmwareDialog(this);
        m_fwDialog->setModal(false);
        m_fwDialog->setAttribute(Qt::WA_DeleteOnClose, false);
        retranslateWidgets(m_fwDialog);   // built after the start-up pass: translate now
    }
    m_fwDialog->refreshDevices();
    m_fwDialog->show();
    m_fwDialog->raise();
    m_fwDialog->activateWindow();
}

// A LiteVNA that booted into its own serial bootloader still answers on its CDC port (identify
// reports maxPoints 0), so connecting to it is what discovers the bootloader - exactly like WebVNA's
// connectSerial()/attach() setting `bootloader: info.maxPoints === 0` and showing its updater.
void MainWindow::openSerialFlashDialog()
{
    // The upload shares the instrument link with a sweep, and a LibreVNA update fails while the
    // device is streaming: stop sweeping before the updater opens.
    if (m_continuous)
        toggleContinuous(false);
    m_sweepPending = false;
    m_activeSweepId = 0;
    m_sweepWatchdog->stop();
    if (!m_serialFlash) {
        m_serialFlash = new SerialFlashDialog(m_dev, this);
        m_serialFlash->setAttribute(Qt::WA_DeleteOnClose, false);
        retranslateWidgets(m_serialFlash);
    }
    if (m_dev) {
        m_serialFlash->setModal(m_dev->isLibreVna());
        m_serialFlash->setDeviceText(m_dev->info().model);
    }
    m_serialFlash->show();
    m_serialFlash->raise();
    m_serialFlash->activateWindow();
}

void MainWindow::pollPorts()
{
    if (m_dev && m_dev->isOpen()) {
        if (m_portTimer)
            m_portTimer->stop();
        return;
    }
    QStringList now;
    for (const QSerialPortInfo &p : QSerialPortInfo::availablePorts())
        if (p.vendorIdentifier() != LIBRECAL_VID || p.productIdentifier() != LIBRECAL_PID)
            now << p.portName();
    for (const QString &serial : LibreVnaDevice::availableDevices())
        now << QStringLiteral("usb:") + serial;
    // A device that vanished mid-sweep comes back on the same port (or USB family): reconnect on
    // its own so a brief cable glitch looks like a hiccup instead of requiring manual Connect.
    if (m_autoReconnect && !m_lastDevicePort.isEmpty()
        && now.contains(m_lastDevicePort, Qt::CaseInsensitive)) {
        tryAutoReconnect();
        if (m_dev && m_dev->isOpen())
            return;
    }
    QStringList shown;
    for (int i = 0; i < m_portCombo->count(); ++i) {
        const QString d = m_portCombo->itemData(i).toString();
        if (!d.isEmpty())
            shown << d;
    }
    now.sort();
    shown.sort();
    if (now != shown)
        refreshPorts();
}

// Re-open the device that disappeared (called from pollPorts when its port shows up again).
void MainWindow::tryAutoReconnect()
{
    if (!m_dev || m_dev->isOpen() || m_lastDevicePort.isEmpty() || m_connecting)
        return;
    m_connecting = true;
    m_connectingAuto = true;
    m_openDiscard = false;
    m_dev->requestOpen({m_lastDevicePort});
}

void MainWindow::refreshPorts()
{
    const QString current = m_portCombo->currentData().toString();
    m_portCombo->clear();
    // List recognized VNA ports and LibreVNA USB devices ahead of unclassified serial ports.
    QVector<QSerialPortInfo> vna, other;
    for (const QSerialPortInfo &p : QSerialPortInfo::availablePorts()) {
        // Never offer a LibreCAL port: probing it with binary VNA bytes would leave its SCPI
        // parser stuck (that made the electronic-calibration dialog time out afterwards).
        if (p.vendorIdentifier() == LIBRECAL_VID && p.productIdentifier() == LIBRECAL_PID)
            continue;
        if ((p.vendorIdentifier() == USB_VID_STM32 && p.productIdentifier() == USB_PID_NANOVNA)
            || (p.vendorIdentifier() == USB_VID_CYPRESS && p.productIdentifier() == USB_PID_LITEVNA)
            || p.description().contains(QLatin1String("NanoVNA"), Qt::CaseInsensitive)
            || p.description().contains(QLatin1String("LiteVNA"), Qt::CaseInsensitive))
            vna << p;
        else
            other << p;
    }
    for (const QSerialPortInfo &p : vna)
        m_portCombo->addItem(QStringLiteral("%1  (VNA)").arg(p.portName()), p.portName());
    for (const QString &serial : LibreVnaDevice::availableDevices()) {
        const QString label = serial.isEmpty() ? QStringLiteral("LibreVNA (USB)")
                                               : QStringLiteral("LibreVNA (USB) · %1").arg(serial);
        m_portCombo->addItem(label, QStringLiteral("usb:") + serial);
    }
    for (const QSerialPortInfo &p : other)
        m_portCombo->addItem(p.portName(), p.portName());
    if (m_portCombo->count() == 0) {
        m_portCombo->addItem(QStringLiteral("(no ports)"), QString());
        retranslateWidgets(m_portCombo);
        return;
    }
    int idx = m_portCombo->findData(current);
    if (idx < 0)
        idx = m_portCombo->findText(current);
    m_portCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    // A LibreCAL plugged in after start-up should re-enable electronic calibration right away, so a
    // manual port refresh also refreshes the device-dependent controls (not before the panels exist,
    // which is when the constructor does its first port scan).
    if (m_ecalBtn)
        syncDeviceControls();
}

void MainWindow::disconnectDevice()
{
    m_captureReady = false;
    ++m_connectionRevision;
    // Never wait for the worker here: a lost device can keep it busy for several seconds of serial
    // timeouts, and blocking the UI thread made "Disconnect" look like a freeze. requestClose()
    // flips the visible state immediately and tears the driver down as soon as the worker is free.
    if (m_dev)
        m_dev->requestClose();
    m_linkUp = false;
    m_simReplay = false;
    m_openDiscard = true;   // a probe that is still running must not flip the UI back to "connected"
    m_connecting = false;
    m_connectingAuto = false;
    m_manualConnectRequested = false;
    m_sweepPending = false;
    m_activeSweepId = 0;
    m_sweepWatchdog->stop();
    cancelPendingCapture();
    m_serial.clear();
    if (m_timer)
        m_timer->stop();    // no more continuous sweeps on a closed link
    m_continuous = false;
    {
        const QSignalBlocker b(m_continuousButton);
        m_continuousButton->setChecked(false);
    }
    if (m_tbContinuous) {
        const QSignalBlocker b(m_tbContinuous);
        m_tbContinuous->setChecked(false);
    }
    if (m_headerRun) {
        const QSignalBlocker b(m_headerRun);
        m_headerRun->setChecked(false);
        setKeyText(m_headerRun, QStringLiteral("Run"));
    }
    m_connectButton->setEnabled(true);
    m_connectButton->setChecked(false);
    setKeyText(m_connectButton, QStringLiteral("Connect"));
    m_deviceLabel->setText(trx(QStringLiteral("Disconnected")));
    logLine(LogLevel::Info, QStringLiteral("Disconnected"));
    if (m_portTimer) {
        refreshPorts();
        m_portTimer->start();  // resume hot-plug detection
    }
    updateDeviceInfo();
}

void MainWindow::toggleConnect()
{
    // m_linkUp, not m_dev->isOpen(): the driver clears its own "open" flag as soon as a pull is
    // detected, but the deviceLost() slot that updates the buttons runs later. A click in that
    // window must still mean "Disconnect", otherwise it started a connect probe and left the
    // button in the wrong state.
    if (m_linkUp || m_connecting) {
        disconnectDevice();
        return;
    }
    if (m_connecting)
        return;
    m_autoReconnect = false;  // a manual connect cancels any pending automatic re-open
    m_openDiscard = false;
    m_resumeContinuousAfterReconnect = false;

    refreshPorts();
    // Use what the (possibly rebuilt) list actually offers; a port that disappeared with the lost
    // device must not be tried again instead of whatever is plugged in now.
    const QString selected = m_portCombo->currentData().toString();
    // Probe the selected port first, then every other listed port whatever its kind. After a device
    // is unplugged mid-scan the combo's selection falls back to a serial port while the replacement
    // hardware can be a LibreVNA (USB) - and a stale USB selection can hide a serial device. Only
    // probing the selected port's transport made Connect fail in exactly that case.
    QStringList candidates;
    if (!selected.isEmpty())
        candidates.append(selected);
    for (int i = 0; i < m_portCombo->count(); ++i) {
        const QString port = m_portCombo->itemData(i).toString();
        if (!port.isEmpty() && port != selected)
            candidates.append(port);
    }
    if (candidates.isEmpty()) {
        m_connectButton->setChecked(false);
        // The STM32 ROM bootloader has no serial port at all: if one is attached, that is what the
        // user plugged in, so route to the USB DFU updater instead of reporting "no port".
        if (!findDfuDevices().isEmpty()) {
            logLine(LogLevel::Warn, trx(QStringLiteral("This is a DFU (bootloader) device - use the firmware "
                                                       "update window to flash it.")));
            openFirmwareDialog();
            return;
        }
        m_deviceLabel->setText(trx(QStringLiteral("No serial port found - plug the VNA in and try again")));
        logLine(LogLevel::Warn, QStringLiteral("Connect: no serial port available"));
        return;
    }

    // Probing a port that is not a VNA costs two serial timeouts per candidate, so the whole scan
    // runs on the worker thread; the UI just shows "Connecting…" and waits for opened().
    m_connecting = true;
    m_connectButton->setChecked(true);
    setKeyText(m_connectButton, QStringLiteral("Connecting…"));
    m_connectButton->setEnabled(false);
    m_deviceLabel->setText(trx(QStringLiteral("Connecting…")));
    m_dev->requestOpen(candidates);
}

// ZEENKOVNA_AUTOCONNECT=<port|auto>: open a device right after start-up (measurement runs, scripted
// checks). "auto" takes the first LibreVNA, else the first serial port.
void MainWindow::autoConnect()
{
    const QString wanted = qEnvironmentVariable("ZEENKOVNA_AUTOCONNECT").trimmed();
    if (wanted.isEmpty() || m_linkUp || m_connecting)
        return;
    refreshPorts();
    QStringList candidates;
    for (int i = 0; i < m_portCombo->count(); ++i) {
        const QString port = m_portCombo->itemData(i).toString();
        if (port.isEmpty())
            continue;
        if (wanted.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0
            ? (candidates.isEmpty() || port.startsWith(QLatin1String("usb:")))
            : port == wanted) {
            if (wanted.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0 && port.startsWith(QLatin1String("usb:"))) {
                candidates.clear();
                candidates.append(port);
                break;
            }
            candidates.append(port);
        }
    }
    if (candidates.isEmpty()) {
        logLine(LogLevel::Warn, QStringLiteral("ZEENKOVNA_AUTOCONNECT: no matching port"));
        return;
    }
    m_autoReconnect = false;
    m_openDiscard = false;
    m_connecting = true;
    m_connectButton->setChecked(true);
    m_dev->requestOpen(candidates);
}

// The worker finished probing the candidate ports (or gave up): reflect the result in the header.
void MainWindow::onDeviceOpened(bool ok, const QString &port, const QString &error)
{
    const bool wasAutoReconnect = m_connectingAuto;
    if (m_openDiscard) {
        // The user disconnected while the probe ran: drop its result. If it did open a port, close
        // it again so the device is not left claimed behind a "Connect" button.
        m_openDiscard = false;
        m_connecting = false;
        m_connectingAuto = false;
        m_connectButton->setEnabled(true);
        m_connectButton->setChecked(false);
        setKeyText(m_connectButton, QStringLiteral("Connect"));
        if (ok && m_dev)
            m_dev->requestClose();
        updateDeviceInfo();
        return;
    }
    m_connecting = false;
    m_connectingAuto = false;
    m_linkUp = ok;
    m_connectButton->setEnabled(true);
    m_connectButton->setChecked(ok);
    if (!ok) {
        if (wasAutoReconnect) {
            // Keep m_autoReconnect armed: pollPorts retries when the port shows up again.
            m_autoReconnect = !m_lastDevicePort.isEmpty();
            logLine(LogLevel::Warn, QStringLiteral("Auto-reconnect to %1 failed: %2").arg(m_lastDevicePort, error));
            updateDeviceInfo();
            if (m_manualConnectRequested) {
                m_manualConnectRequested = false;
                toggleConnect();  // the user pressed Connect while the probe was running
            }
            return;
        }
        setKeyText(m_connectButton, QStringLiteral("Connect"));
        m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {error}));
        logLine(LogLevel::Error, QStringLiteral("Connect failed: ") + error);
        updateDeviceInfo();
        return;
    }

    ++m_connectionRevision;
    m_autoReconnect = false;
    m_manualConnectRequested = false;
    switchDeviceProfile(deviceProfileKey());
    applyDeviceProfileControls();
    m_serial = m_dev->serial();
    const DeviceInfo info = m_dev->info();
    setKeyText(m_connectButton, QStringLiteral("Disconnect"));
    if (port.isEmpty() && m_dev->isSimulator()) {
        m_deviceLabel->setText(trx(info.model) + QStringLiteral(" · ") + trx(QStringLiteral("Synthetic DUT")));
        logLine(LogLevel::Info, QStringLiteral("%1 connected (%2)")
                                .arg(info.model, m_dev->isTwoPortDemo() ? trx(QStringLiteral("Filter")) : m_dutCombo->currentText()));
    } else {
        m_deviceLabel->setText(QStringLiteral("%1  ·  fw %2.%3")
                                   .arg(trx(info.model))
                                   .arg(info.fwMajor)
                                   .arg(info.fwMinor));
        logLine(LogLevel::Info,
                wasAutoReconnect
                    ? QStringLiteral("Reconnected to %1 on %2").arg(info.model, port)
                    : QStringLiteral("Connected to %1 on %2").arg(info.model, port));
    }
    if (m_portCombo && m_portCombo->findData(port) >= 0)
        m_portCombo->setCurrentIndex(m_portCombo->findData(port));
    if (m_portTimer)
        m_portTimer->stop();  // a link is up: stop polling for new ports
    updateDeviceInfo();
    if (const auto mismatch = m_dev->protocolMismatch()) {
        // The firmware protocol is a hard contract: nothing may be driven, but the firmware
        // updater can still reach the device (its commands predate the revision).
        QString status;
        if (mismatch->first < mismatch->second)
            status = trArgs(QStringLiteral("The LibreVNA firmware speaks protocol {0}, but this build needs {1}. "
                                           "Update the LibreVNA firmware."),
                            {QString::number(mismatch->first), QString::number(mismatch->second)});
        else
            status = trArgs(QStringLiteral("The LibreVNA firmware speaks protocol {0}, but this build only "
                                           "understands {1}. Update ZeenkoVNA."),
                            {QString::number(mismatch->first), QString::number(mismatch->second)});
        m_deviceLabel->setText(status);
        logLine(LogLevel::Warn, status);
        if (mismatch->first < mismatch->second)
            openSerialFlashDialog();
        return;
    }
    if (m_dev->isBootloader()) {
        const QString status = trx(QStringLiteral("This device is in bootloader mode - use the firmware update window."));
        m_deviceLabel->setText(status);
        logLine(LogLevel::Warn, status);
        openSerialFlashDialog();
        return;
    }
    if (wasAutoReconnect) {
        const bool resume = m_resumeContinuousAfterReconnect || m_startContinuous;
        m_resumeContinuousAfterReconnect = false;
        if (resume)
            toggleContinuous(true);
        else
            runSweep();
        return;
    }
    // --sim --run arms the continuous sweep before the link is up: start it now so the demo runs
    // by itself (the click-time guard still refuses a manual "Run" without a device). The Device
    // profile option does the same for a normal connection, independently of --run.
    if (m_pendingContinuous || m_startContinuous) {
        m_pendingContinuous = false;
        toggleContinuous(true);
        return;
    }
    runSweep();
}

void MainWindow::armContinuous()
{
    m_pendingContinuous = true;
    if (m_linkUp && m_dev && m_dev->isOpen()) {
        m_pendingContinuous = false;
        toggleContinuous(true);
    }
}

void MainWindow::connectSimulator()
{
    connectDemo(false);
}

void MainWindow::connectDemo(bool twoPort)
{
    if (m_connecting)
        return;
    m_connecting = true;
    m_connectingAuto = false;
    m_openDiscard = false;
    m_autoReconnect = false;
    m_connectButton->setChecked(true);
    setKeyText(m_connectButton, QStringLiteral("Connecting…"));
    m_connectButton->setEnabled(false);
    // Imported file data belongs to the previous simulator instance and is not
    // retained on reconnect. Do not reopen in an empty replay mode.
    int dut = twoPort ? int(Dut::Filter) : m_dutCombo->currentData().toInt();
    if (dut == int(Dut::File)) {
        dut = int(Dut::Antenna);
        const QSignalBlocker blocker(m_dutCombo);
        m_dutCombo->setCurrentIndex(m_dutCombo->findData(dut));
    }
    m_simReplay = false;
    m_dev->requestOpenSimulator(dut, twoPort);
}

// Progressive redraw while a sweep is still running (WebVNA SweepOptions.onPartial): the driver
// publishes the points it already has, so the trace grows left to right instead of appearing all at
// once when the sweep finishes.
void MainWindow::setSimDut(int idx)
{
    if (!m_dev || idx < 0)
        return;
    const int dut = m_dutCombo->itemData(idx).toInt();
    if (m_dev->isOpen() && m_dev->isSimulator()) {
        // Invalidate a pending sweep before switching data sources and calibration domains.
        cancelSweepForPlanChange();
        m_simReplay = dut == int(Dut::File);
        switchDeviceProfile(deviceProfileKey());
    }
    m_dev->setSimDut(dut);
    refreshStimulusLimits();
    if (m_dev->isOpen())
        runSweep();
}

void MainWindow::setStimulusRange(double startMHz, double stopMHz)
{
    // WebVNA setRange(): clamp hand entry to [MIN_HZ, maxHz], keep the order, round to whole Hz.
    const double loMHz = stimMinHz() / 1e6;
    const double hiMHz = std::max(loMHz + 1e-6, stimMaxHz() / 1e6);
    startMHz = std::round(std::clamp(startMHz, loMHz, hiMHz) * 1e6) / 1e6;
    stopMHz = std::round(std::clamp(stopMHz, loMHz, hiMHz) * 1e6) / 1e6;
    m_updatingStim = true;
    if (stopMHz < startMHz) std::swap(startMHz, stopMHz);
    if (stopMHz - startMHz > 1e-6)
        m_lastSpanMHz = stopMHz - startMHz;   // remembered to leave zero span again
    // Start/Stop fix the centre and span, and centre/span fix Start/Stop. A box is only rewritten
    // when its value really differs, so the field being edited (already holding the typed number)
    // is left alone, while a clamped/rounded value is still pushed back into it.
    auto setSpin = [this](QDoubleSpinBox *sp, double v) {
        if (!sp || std::abs(sp->value() - v) < 5e-7)
            return;
        QSignalBlocker b(sp);
        sp->setValue(v);
    };
    setSpin(m_startSpin, startMHz);
    setSpin(m_stopSpin, stopMHz);
    setSpin(m_centerSpin, (startMHz + stopMHz) / 2.0);
    setSpin(m_spanSpin, stopMHz - startMHz);
    m_updatingStim = false;
    updateStimulusHints();
    // Show the new span right away (the next sweep only refreshes the trace data).
    if (!m_rebuilding && !m_panes.isEmpty() && !m_data.isEmpty() && !m_continuous)
        updatePaneData();
}

// ---- Stimulus limits, all coming from the connected device (WebVNA's `info`) ----
// Without a device the limits follow the profile that was active last, so unplugging a nanoVNA or
// a LibreVNA does not flip the panel to the LiteVNA's range and point presets.
double MainWindow::stimMinHz() const
{
    const DeviceInfo i = m_dev ? m_dev->info() : DeviceInfo();
    if (m_dev && m_dev->isOpen() && i.minHz > 0)
        return i.minHz;
    return 10e3;  // MIN_HZ
}

double MainWindow::stimMaxHz() const
{
    const DeviceInfo i = m_dev ? m_dev->info() : DeviceInfo();
    if (m_dev && m_dev->isOpen() && i.maxHz > 0)
        return i.maxHz;
    switch (m_lastDeviceProfile) {
    case 0: return 900e6;    // nanoVNA-H
    case 2: return 6.0e9;    // LibreVNA
    default: return 6.3e9;   // LiteVNA
    }
}

double MainWindow::stimSweepMaxHz() const
{
    const DeviceInfo i = m_dev ? m_dev->info() : DeviceInfo();
    if (m_dev && m_dev->isOpen() && i.sweepMaxHz > 0)
        return i.sweepMaxHz;
    return stimMaxHz();
}

int MainWindow::stimMaxPoints() const
{
    const DeviceInfo i = m_dev ? m_dev->info() : DeviceInfo();
    if (m_dev && m_dev->isOpen() && i.maxPoints > 0)
        return i.maxPoints;
    switch (m_lastDeviceProfile) {
    case 0: return 401;      // nanoVNA-H / H4
    case 2: return 4501;     // LibreVNA
    default: return 65535;   // LiteVNA
    }
}

// nanoVNA-family normal sweeps may ask for up to 2001 points; DeviceService splits any request
// above the instrument's own per-pass limit into contiguous pieces and joins them. Other devices
// keep their native maximum, while a nanoVNA model that already supports more is not reduced.
int MainWindow::normalSweepPointLimit() const
{
    const int deviceMax = stimMaxPoints();
    bool nano = false;
    if (m_dev && m_dev->isOpen()) {
        nano = m_dev->kind() == VnaKind::NanoVNA;
        if (!nano)
            nano = m_dev->info().model.contains(QStringLiteral("NanoVNA"), Qt::CaseInsensitive);
    } else if (m_lastDeviceProfile == 0) {
        nano = true;
    }
    return nano ? std::max(deviceMax, 2001) : deviceMax;
}

// Points combo: every WebVNA preset the device supports, plus "Custom…" for anything else.
void MainWindow::syncPointsPreset()
{
    if (!m_pointsPreset || !m_pointsSpin)
        return;
    const QSignalBlocker b(m_pointsPreset);
    m_pointsPreset->clear();
    for (int p : {11, 51, 101, 201, 401, 801, 1001, 1601, 2001, 4001, 10001, 20001, 65535})
        if (p <= normalSweepPointLimit())
            m_pointsPreset->addItem(QString::number(p), p);
    m_pointsPreset->addItem(trx(QStringLiteral("Custom\u2026")), -1);
    const int idx = m_pointsPreset->findData(m_pointsSpin->value());
    m_pointsPreset->setCurrentIndex(idx >= 0 ? idx : m_pointsPreset->count() - 1);
}

// Start == Stop is a zero span (CW): every sample sits on one frequency. Keep the mode combo in
// step so the panel shows which mode is active, and the CW frequency field matches the frequency.
void MainWindow::syncZeroSpanMode(double startMHz, double stopMHz)
{
    if (!m_modeCombo || m_updatingStim)
        return;
    const bool zero = std::abs(stopMHz - startMHz) < 1e-9;
    const int want = zero ? 2 : 0;
    if (m_modeCombo->currentData().toInt() == want)
        return;
    if (zero && m_cwSpin) {
        const QSignalBlocker b(m_cwSpin);
        m_cwSpin->setValue(startMHz);
    }
    {
        const QSignalBlocker b(m_modeCombo);
        const int i = m_modeCombo->findData(want);
        if (i >= 0)
            m_modeCombo->setCurrentIndex(i);
    }
    updateStimulusHints();
}

void MainWindow::updateStimulusHints()
{
    if (!m_stimHint || !m_startSpin || !m_stopSpin || !m_pointsSpin)
        return;
    const double start = m_startSpin->value() * 1e6;
    const double stop = m_stopSpin->value() * 1e6;
    const int pts = m_pointsSpin->value();
    const double step = pts > 1 ? (stop - start) / (pts - 1) : 0.0;
    if (std::abs(stop - start) < 1.0) {
        m_stimHint->setText(trx(QStringLiteral("Zero span (CW): all points are measured at the same frequency.")));
    } else {
        m_stimHint->setText(trArgs(QStringLiteral("Type MHz values (e.g. 435). Step {0}. Range {1} – {2}."),
                                    {fmtHz(step), fmtHz(stimMinHz()), fmtHz(stimMaxHz())}));
    }
    const int mode = m_modeCombo ? m_modeCombo->currentData().toInt() : 0;
    const bool cw = !m_segmentedSweep && mode == 2;
    if (m_cwLabel)
        m_cwLabel->setVisible(cw);
    if (m_cwSpin)
        m_cwSpin->setVisible(cw);
    if (m_logHint)
        m_logHint->setVisible(!m_segmentedSweep && mode == 1);
    if (m_spliceHint) {
        const bool spliced = !m_segmentedSweep && m_pointsSpin
                             && m_pointsSpin->value() > stimMaxPoints();
        m_spliceHint->setVisible(spliced);
        if (spliced)
            m_spliceHint->setText(trArgs(QStringLiteral(
                "Spliced sweep: the device's single-pass limit is {0} points; multiple passes are stitched automatically."),
                {QString::number(stimMaxPoints())}));
    }
}


bool MainWindow::segmentedSweepPlan(SweepSegmentPlan *plan, QString *error) const
{
    QVector<SweepSegment> segments;
    segments.reserve(m_segments.size());
    const double lo = stimMinHz();
    const double hi = stimMaxHz();
    const int maxPoints = stimMaxPoints();
    for (const FrequencySegment &s : m_segments) {
        const double start = s.startMHz * 1e6;
        const double stop = s.stopMHz * 1e6;
        if (start < lo || stop > hi) {
            if (error)
                *error = QStringLiteral("A sweep segment lies outside the device's frequency range.");
            return false;
        }
        if (s.points > maxPoints) {
            if (error)
                *error = trArgs(QStringLiteral("The device supports at most {0} points per segment."),
                                {QString::number(maxPoints)});
            return false;
        }
        segments.append(SweepSegment{start, stop, s.points});
    }
    return planSweepSegments(segments, maxPoints, plan, error);
}

FrequencySegment MainWindow::defaultSegment() const
{
    FrequencySegment segment;
    const double lo = stimMinHz() / 1e6;
    const double hi = std::max(lo + 1e-6, stimMaxHz() / 1e6);
    double start = m_startSpin ? std::clamp(m_startSpin->value(), lo, hi) : lo;
    double stop = m_stopSpin ? std::clamp(m_stopSpin->value(), lo, hi) : hi;
    if (!(start < stop)) {
        start = lo;
        stop = hi;
    }
    segment.startMHz = start;
    segment.stopMHz = stop;
    segment.points = std::clamp(kDefaultSweepSegmentPoints, 2, std::max(2, stimMaxPoints()));
    return segment;
}

void MainWindow::addSegment()
{
    if (!m_segmentedSweep || m_segments.size() >= kMaxSweepSegments)
        return;
    m_segments.append(defaultSegment());
    rebuildSegmentRows();
    updateSegmentStatus();
    stimulusPlanChanged(false);
    if (m_continuous && m_timer)
        m_timer->start(0);
    scheduleSessionSave();
}

void MainWindow::removeSegment(int index)
{
    if (index < 0 || index >= m_segments.size() || m_segments.size() <= 1)
        return;
    m_segments.removeAt(index);
    rebuildSegmentRows();
    updateSegmentStatus();
    stimulusPlanChanged(false);
    if (m_continuous && m_timer)
        m_timer->start(0);
    scheduleSessionSave();
}

void MainWindow::rebuildSegmentRows()
{
    if (!m_segmentGrid || !m_segmentBox)
        return;
    for (QWidget *w : m_segmentRowWidgets) {
        if (!w)
            continue;
        m_segmentGrid->removeWidget(w);
        w->hide();   // a deferred delete must not leave the old row visibly painted
        w->deleteLater();
    }
    m_segmentRowWidgets.clear();
    if (m_segmentStatus)
        m_segmentStatus->clear();

    const double lo = stimMinHz() / 1e6;
    const double hi = std::max(lo + 1e-6, stimMaxHz() / 1e6);
    const int maxPoints = std::max(2, stimMaxPoints());
    for (int i = 0; i < m_segments.size(); ++i) {
        FrequencySegment &seg = m_segments[i];
        seg.startMHz = qBound(lo, seg.startMHz, hi);
        seg.stopMHz = qBound(lo, seg.stopMHz, hi);
        seg.points = qBound(2, seg.points, maxPoints);

        auto *num = new QLabel(QString::number(i + 1), m_segmentBox);
        num->setAlignment(Qt::AlignCenter);
        num->setMinimumWidth(14);
        num->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        auto *start = new QDoubleSpinBox(m_segmentBox);
        auto *stop = new QDoubleSpinBox(m_segmentBox);
        for (QDoubleSpinBox *sp : {start, stop}) {
            sp->setRange(lo, hi);
            sp->setDecimals(6);
            sp->setKeyboardTracking(false);
            sp->setButtonSymbols(QAbstractSpinBox::NoButtons);
            sp->setMinimumWidth(95);
            sp->setMaximumWidth(105);
        }
        start->setValue(seg.startMHz);
        stop->setValue(seg.stopMHz);
        auto *points = new QSpinBox(m_segmentBox);
        points->setRange(2, maxPoints);
        points->setValue(seg.points);
        points->setButtonSymbols(QAbstractSpinBox::NoButtons);
        points->setMinimumWidth(58);
        points->setMaximumWidth(65);
        auto *remove = new QPushButton(QStringLiteral("×"), m_segmentBox);
        remove->setToolTip(QStringLiteral("Remove this segment"));
        remove->setFixedWidth(34);   // leave room for the × inside the button's 10 px side padding
        remove->setEnabled(m_segments.size() > 1);

        connect(start, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, i](double v) {
            if (i < m_segments.size())
                m_segments[i].startMHz = v;
            updateSegmentStatus();
            stimulusPlanChanged(false);
            if (m_continuous && m_timer)
                m_timer->start(0);
            scheduleSessionSave();
        });
        connect(stop, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, i](double v) {
            if (i < m_segments.size())
                m_segments[i].stopMHz = v;
            updateSegmentStatus();
            stimulusPlanChanged(false);
            if (m_continuous && m_timer)
                m_timer->start(0);
            scheduleSessionSave();
        });
        connect(points, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, i](int v) {
            if (i < m_segments.size())
                m_segments[i].points = v;
            updateSegmentStatus();
            stimulusPlanChanged(false);
            if (m_continuous && m_timer)
                m_timer->start(0);
            scheduleSessionSave();
        });
        connect(remove, &QPushButton::clicked, this, [this, i] { removeSegment(i); });

        m_segmentGrid->addWidget(num, i + 1, 0);
        m_segmentGrid->addWidget(start, i + 1, 1);
        m_segmentGrid->addWidget(stop, i + 1, 2);
        m_segmentGrid->addWidget(points, i + 1, 3);
        m_segmentGrid->addWidget(remove, i + 1, 4);
        m_segmentRowWidgets << num << start << stop << points << remove;
    }
    if (m_addSegmentBtn)
        m_addSegmentBtn->setEnabled(m_segmentedSweep && m_segments.size() < kMaxSweepSegments);
    retranslateWidgets(m_segmentBox);
}

void MainWindow::updateSegmentStatus()
{
    if (!m_segmentStatus)
        return;
    if (m_segments.isEmpty()) {
        m_segmentStatus->clear();
    } else {
        SweepSegmentPlan plan;
        QString error;
        if (segmentedSweepPlan(&plan, &error)) {
            m_segmentStatus->setText(trArgs(QStringLiteral("Total: {0} points in {1} segment(s)."),
                                            {QString::number(plan.totalPoints),
                                             QString::number(plan.segments.size())}));
        } else {
            m_segmentStatus->setText(trx(error.isEmpty() ? QStringLiteral("Invalid segmented sweep.") : error));
        }
    }
    if (m_addSegmentBtn)
        m_addSegmentBtn->setEnabled(m_segmentedSweep && m_segments.size() < kMaxSweepSegments);
    // TDR resamples the frequency axis; a gap between custom segments would be filled with
    // invented data. Reflect the current plan in the TDR switch as soon as it changes.
    applyTdr();
}

void MainWindow::syncStimulusModeUI()
{
    if (m_segmentedCheck) {
        const QSignalBlocker b(m_segmentedCheck);
        m_segmentedCheck->setChecked(m_segmentedSweep);
    }
    if (m_stimFreqBox)
        m_stimFreqBox->setVisible(!m_segmentedSweep);
    if (m_segmentBox)
        m_segmentBox->setVisible(m_segmentedSweep);
    if (m_stimBandBox)
        m_stimBandBox->setVisible(!m_segmentedSweep);
    for (QWidget *w : m_normalStimulusOnly)
        if (w)
            w->setVisible(!m_segmentedSweep);
    updateStimulusHints();
    updateSegmentStatus();
}

// A segment/mode edit invalidates an in-flight sweep: its samples belong to the old plan and
// must not be painted through the new one. Returns true if anything was in flight.
bool MainWindow::cancelSweepForPlanChange()
{
    bool canceled = false;
    if (m_pendingCapture) {
        cancelPendingCapture();
        canceled = true;
    }
    if (m_activeSweepId != 0 || m_sweepPending) {
        m_activeSweepId = 0;
        m_sweepPending = false;
        if (m_sweepWatchdog)
            m_sweepWatchdog->stop();
        canceled = true;
    }
    return canceled;
}

void MainWindow::refreshGraphsNow()
{
    // updatePaneData() normally refuses to repaint a continuous chart without a new sweep. A
    // segment/mode edit is exactly such an out-of-band axis change, so mark the current data as
    // unpainted and clear the throttle.
    m_paintedSerial = (m_dataSerial == 0) ? 1 : 0;
    m_lastChartUpdateMs = 0;
    m_lastPanelUpdateMs = 0;
    updatePaneData();
}

void MainWindow::stimulusPlanChanged(bool segmentedOff)
{
    const bool canceled = cancelSweepForPlanChange();
    if (canceled || segmentedOff || m_data.isEmpty())
        refreshGraphsNow();
}

void MainWindow::enforceSegmentedDeviceCal()
{
    if (!m_segmentedSweep || !m_deviceCal)
        return;
    m_deviceCal = false;
    if (m_deviceCalCheck) {
        const QSignalBlocker b(m_deviceCalCheck);
        m_deviceCalCheck->setChecked(false);
    }
    changeDeviceCalSource();
    syncCalApplyAvailability();
    updatePaneData();
    updateCalLabel();
    logLine(LogLevel::Info, QStringLiteral("Device calibration disabled in segmented sweep mode"));
}

// Re-apply the device limits to the widgets (on connect / disconnect / device change).
void MainWindow::refreshStimulusLimits()
{
    if (!m_startSpin || !m_pointsSpin)
        return;
    const double loMHz = stimMinHz() / 1e6;
    const double hiMHz = std::max(loMHz + 1e-6, stimMaxHz() / 1e6);
    for (QDoubleSpinBox *sp : {m_startSpin, m_stopSpin, m_centerSpin, m_cwSpin}) {
        if (!sp)
            continue;
        sp->setRange(loMHz, hiMHz);
    }
    if (m_spanSpin)
        m_spanSpin->setRange(0.0, std::max(1e-6, hiMHz - loMHz));  // 0 = zero span (CW)
    m_pointsSpin->setRange(2, normalSweepPointLimit());
    // Bands above the device's tuning range are hidden, exactly like WebVNA's BANDS.filter().
    const double maxHz = stimMaxHz();
    for (const StimBand &b : m_stimBands) {
        if (!b.button)
            continue;
        b.button->setVisible(!b.exact ? b.lo < maxHz : true);
        const double limit = b.exact ? stimSweepMaxHz() : maxHz;
        b.button->setToolTip(QStringLiteral("%1 \u2013 %2").arg(fmtHz(b.lo), fmtHz(std::min(b.hi, limit))));
    }
    syncPointsPreset();
    updateStimulusHints();
    // Keep the current stimulus inside the new limits without moving the user's favourites.
    setStimulusRange(m_startSpin->value(), m_stopSpin->value());
    if (m_segmentBox) {
        const double segLo = stimMinHz() / 1e6;
        const double segHi = std::max(segLo + 1e-6, stimMaxHz() / 1e6);
        const int segMaxPoints = std::max(2, stimMaxPoints());
        for (FrequencySegment &g : m_segments) {
            g.startMHz = qBound(segLo, g.startMHz, segHi);
            g.stopMHz = qBound(segLo, g.stopMHz, segHi);
            g.points = qBound(2, g.points, segMaxPoints);
        }
        if (!m_segments.isEmpty())
            rebuildSegmentRows();
        updateSegmentStatus();
    }
}

QVector<SweepPoint> MainWindow::sweepRaw(QString *error)
{
    if (!m_dev || !m_dev->isOpen()) {
        if (error)
            *error = QStringLiteral("Not connected");
        return {};
    }
    // One-shot sweeps (measure/calibration/…) use the blocking path: they need the result right
    // away, and the device service does the transfer in its worker thread anyway.
    QString requestError;
    const SweepRequest request = makeSweepRequest(&requestError);
    if (!requestError.isEmpty()) {
        if (error)
            *error = requestError;
        return {};
    }
    return m_dev->sweep(request, error);
}

quint64 MainWindow::displayTransformHash(bool planeOnly) const
{
    // FNV-1a over the state that changes what displayData() produces. This lets the display
    // accumulator notice a calibration/port-extension change and restart, instead of averaging
    // frames from two different correction states.
    quint64 h = 1469598103934665603ULL;
    auto mixBytes = [&](const void *data, size_t size) {
        const auto *p = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < size; ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
    };
    const auto mixDouble = [&](double v) { mixBytes(&v, sizeof(v)); };
    const auto mixString = [&](const QString &v) {
        const QByteArray bytes = v.toUtf8();
        mixDouble(double(bytes.size()));
        mixBytes(bytes.constData(), bytes.size());
    };
    const auto mixComplex = [&](const Complex &v) {
        mixDouble(v.real());
        mixDouble(v.imag());
    };
    const auto mixVecD = [&](const QVector<double> &v) {
        mixDouble(double(v.size()));
        for (double x : v)
            mixDouble(x);
    };
    const auto mixVecC = [&](const QVector<Complex> &v) {
        mixDouble(double(v.size()));
        for (const Complex &x : v)
            mixComplex(x);
    };
    const auto mixSweep = [&](const QVector<SweepPoint> &v) {
        mixDouble(double(v.size()));
        for (const SweepPoint &p : v) {
            mixDouble(p.freqHz);
            mixComplex(p.s11);
            mixComplex(p.s21);
            mixComplex(p.s12);
            mixComplex(p.s22);
        }
    };
    if (!planeOnly) {
        mixBytes(&m_connectionRevision, sizeof(m_connectionRevision));
        mixDouble(m_dataHasTransmission);
        mixDouble(m_dataHasReverse);
        mixString(m_acquisitionError);
    }
    mixDouble(m_frameReplay);
    mixDouble(m_simReplay);
    mixString(m_activeCalIdentity);
    mixDouble(m_frameDeviceCal);
    mixDouble(m_calActive ? 1.0 : 0.0);
    mixDouble(m_calApply ? 1.0 : 0.0);
    mixDouble(m_deviceCal ? 1.0 : 0.0);
    mixDouble(m_correction.s11Delay);
    mixDouble(m_correction.s21Delay);
    mixDouble(m_correction.s21OffsetDb);
    mixDouble(m_correction.s12Delay);
    mixDouble(m_correction.s12OffsetDb);
    mixDouble(m_correction.s11DcLossDb);
    mixDouble(m_correction.s11LossDb);
    mixDouble(m_correction.s11LossFreq);
    mixDouble(m_correction.s22Delay);
    mixDouble(m_correction.s22DcLossDb);
    mixDouble(m_correction.s22LossDb);
    mixDouble(m_correction.s22LossFreq);
    mixDouble(m_terms.valid ? 1.0 : 0.0);
    mixVecD(m_terms.freqs);
    mixVecC(m_terms.e00);
    mixVecC(m_terms.e11);
    mixVecC(m_terms.T);
    mixVecC(m_terms.iso);
    mixVecC(m_terms.tr);
    mixVecC(m_terms.e22);
    mixVecC(m_terms.thruTrue);
    mixDouble(m_fullCal.has_value() ? 1.0 : 0.0);
    if (m_fullCal) {
        const auto mixDirection = [&](const calibration12::Direction &d) {
            mixVecC(d.directivity);
            mixVecC(d.sourceMatch);
            mixVecC(d.reflectionTracking);
            mixVecC(d.loadMatch);
            mixVecC(d.transmissionTracking);
            mixVecC(d.isolation);
        };
        mixDirection(m_fullCal->forward);
        mixDirection(m_fullCal->reverse);
        mixVecD(m_fullCal->freqs);
    }
    if (planeOnly)
        return h;
    mixDouble(m_referenceZ0);
    mixBytes(&m_networkRevision, sizeof(m_networkRevision));
    mixDouble(m_networkEnabled && m_networkEnabled->isChecked());
    mixDouble(m_networkOperation ? m_networkOperation->currentIndex() : 0);
    for (const auto &side : m_fixture)
        mixDouble(side.flip && side.flip->isChecked());
    mixDouble(m_forwardThrough);
    mixDouble(m_throughNormCheck && m_throughNormCheck->isChecked() ? 1.0 : 0.0);
    mixSweep(m_throughNormData);
    mixDouble(m_twoThruCheck && m_twoThruCheck->isChecked() ? 1.0 : 0.0);
    mixSweep(m_twoThruData);
    const MatchingNetworkOptions matching = currentMatchingOptions();
    mixDouble(matching.enabled ? 1.0 : 0.0);
    mixDouble(matching.deembed ? 1.0 : 0.0);
    mixDouble(double(matching.port));
    mixDouble(double(matching.components.size()));
    for (const MatchingComponent &c : matching.components) {
        mixDouble(double(int(c.type)));
        mixDouble(c.value);
    }
    const TimeGateOptions gate = currentTimeGateOptions();
    mixDouble(gate.enabled ? 1.0 : 0.0);
    mixDouble(double(gate.channel));
    mixDouble(gate.bandStop ? 1.0 : 0.0);
    mixDouble(gate.startSeconds);
    mixDouble(gate.stopSeconds);
    mixDouble(double(gate.window));
    mixDouble(double(gate.padFactor));
    return h;
}

QVector<SweepPoint> MainWindow::processDisplayAccumulation()
{
    if (!m_accumMode)
        return {};
    const SweepAccumulator::Mode mode = SweepAccumulator::Mode(m_accumMode->currentData().toInt());
    const int depth = m_accumDepth ? m_accumDepth->value() : 8;
    const bool changed = m_accumulator.mode() != mode || m_accumulator.depth() != depth;
    m_accumulator.setMode(mode);
    m_accumulator.setDepth(depth);
    if (changed)
        m_accumDataSerial = -1;

    const quint64 hash = displayTransformHash();
    if (hash != m_accumTransformHash) {
        m_accumulator.reset();
        m_accumDataSerial = -1;
        m_accumTransformHash = hash;
    }
    if (m_data.isEmpty()) {
        reportProcessing(m_acquisitionError);
        m_accumulator.reset();
        m_accumulatedData.clear();
        m_accumDataValid = false;
        m_accumDataSerial = m_dataSerial;
        return {};
    }
    if (m_accumDataSerial != m_dataSerial || mode == SweepAccumulator::Mode::Off) {
        const auto incoming = processFrame(m_data);
        reportProcessing(incoming.error);
        if (incoming.data.isEmpty() || mode == SweepAccumulator::Mode::Off) {
            m_accumulator.reset();
            m_accumulatedData.clear();
        } else {
            m_accumulatedData = m_accumulator.process(incoming.data);
        }
        m_accumDataSerial = m_dataSerial;
        m_accumDataValid = !m_accumulatedData.isEmpty();
        if (!m_accumDataValid)
            return incoming.data;
    }
    return m_accumulatedData;
}

QVector<SweepPoint> MainWindow::displayData() const
{
    if (m_accumDataValid && m_accumDataSerial == m_dataSerial && m_accumTransformHash == displayTransformHash())
        return m_accumulatedData;
    return displayData(m_data);
}

TimeGateOptions MainWindow::currentTimeGateOptions() const
{
    TimeGateOptions o;
    if (!m_timeGateCheck)
        return o;
    o.enabled = m_timeGateCheck->isChecked();
    o.channel = m_timeGateChannel ? m_timeGateChannel->currentData().toInt() : 0;
    o.bandStop = m_timeGateType && m_timeGateType->currentData().toInt() != 0;
    o.startSeconds = (m_timeGateStart ? m_timeGateStart->value() : 0.0) * 1e-9;
    o.stopSeconds = (m_timeGateStop ? m_timeGateStop->value() : 100.0) * 1e-9;
    o.window = m_timeGateWindow ? m_timeGateWindow->currentData().toInt() : 1;
    return o;
}

MatchingNetworkOptions MainWindow::currentMatchingOptions() const
{
    MatchingNetworkOptions o;
    o.enabled = m_matchingCheck && m_matchingCheck->isChecked();
    o.deembed = m_matchingOperation && m_matchingOperation->currentData().toInt() != 0;
    o.port = m_matchingPort ? m_matchingPort->currentData().toInt() : 1;
    o.components = m_matchingComponents;
    return o;
}

void MainWindow::updateAdvancedDeembeddingUi()
{
    m_twoThruCheck->setEnabled(!m_twoThruData.isEmpty());
    m_throughNormCheck->setEnabled(!m_throughNormData.isEmpty());
    m_throughDirection->setEnabled(m_throughNormData.isEmpty());
    m_saveReference->setEnabled(!m_twoThruData.isEmpty() || !m_throughNormData.isEmpty());
    if (m_twoThruLabel) {
        if (m_twoThruData.size() < 2)
            m_twoThruLabel->setText(trx(QStringLiteral("No 2xThru fixture captured")));
        else
            m_twoThruLabel->setText(trArgs(QStringLiteral("2xThru: {0} points ({1} – {2})"),
                {QString::number(m_twoThruData.size()),
                 fmtHz(m_twoThruData.first().freqHz), fmtHz(m_twoThruData.last().freqHz)}));
    }
    if (m_throughNormLabel) {
        if (m_throughNormData.size() < 2)
            m_throughNormLabel->setText(trx(QStringLiteral("No through standard captured")));
        else
            m_throughNormLabel->setText((m_forwardThrough ? QStringLiteral("S21 · ") : QStringLiteral("S21/S12 · "))
                + trArgs(QStringLiteral("Through: {0} points ({1} – {2})"),
                {QString::number(m_throughNormData.size()),
                 fmtHz(m_throughNormData.first().freqHz), fmtHz(m_throughNormData.last().freqHz)}));
    }
    if (m_matchingLabel) {
        if (m_matchingComponents.isEmpty()) {
            m_matchingLabel->setText(QStringLiteral("No matching components"));
        } else {
            QStringList parts;
            for (const MatchingComponent &c : m_matchingComponents) {
                QString value;
                switch (c.type) {
                case MatchingComponentType::SeriesR:
                case MatchingComponentType::ParallelR:
                    value = QStringLiteral("%1 Ω").arg(c.value, 0, 'g', 6);
                    break;
                case MatchingComponentType::SeriesL:
                case MatchingComponentType::ParallelL:
                    value = QStringLiteral("%1 nH").arg(c.value * 1e9, 0, 'g', 6);
                    break;
                case MatchingComponentType::SeriesC:
                case MatchingComponentType::ParallelC:
                    value = QStringLiteral("%1 pF").arg(c.value * 1e12, 0, 'g', 6);
                    break;
                }
                const QString kind = (c.type == MatchingComponentType::SeriesR
                                     || c.type == MatchingComponentType::SeriesL
                                     || c.type == MatchingComponentType::SeriesC)
                    ? QStringLiteral("Series") : QStringLiteral("Shunt");
                const QString what = (c.type == MatchingComponentType::SeriesR
                                      || c.type == MatchingComponentType::ParallelR) ? QStringLiteral("R")
                    : (c.type == MatchingComponentType::SeriesL
                       || c.type == MatchingComponentType::ParallelL) ? QStringLiteral("L") : QStringLiteral("C");
                parts << QStringLiteral("%1 %2 %3").arg(kind, what, value);
            }
            m_matchingLabel->setText(parts.join(QStringLiteral(" → ")));
        }
    }
}

void MainWindow::captureTwoThruFixture()
{
    captureReference(true);
}

void MainWindow::clearTwoThruFixture()
{
    m_twoThruData.clear();
    if (m_twoThruCheck) {
        const QSignalBlocker b(m_twoThruCheck);
        m_twoThruCheck->setChecked(false);
    }
    updateAdvancedDeembeddingUi();
    updatePaneData();
    scheduleSessionSave();
}

void MainWindow::captureThroughNormalization()
{
    captureReference(false);
}

void MainWindow::clearThroughNormalization()
{
    m_throughNormData.clear();
    m_forwardThrough = false;
    if (m_throughDirection) {
        const QSignalBlocker b(m_throughDirection);
        m_throughDirection->setCurrentIndex(0);
    }
    if (m_throughNormCheck) {
        const QSignalBlocker b(m_throughNormCheck);
        m_throughNormCheck->setChecked(false);
    }
    updateAdvancedDeembeddingUi();
    updatePaneData();
    scheduleSessionSave();
}

void MainWindow::addMatchingComponent()
{
    if (!m_matchingComponentType || !m_matchingComponentValue)
        return;
    const double v = m_matchingComponentValue->value();
    if (!(v > 0.0))
        return;
    const auto type = MatchingComponentType(m_matchingComponentType->currentData().toInt());
    double base = v;
    if (type == MatchingComponentType::SeriesL || type == MatchingComponentType::ParallelL)
        base *= 1e-9;
    else if (type == MatchingComponentType::SeriesC || type == MatchingComponentType::ParallelC)
        base *= 1e-12;
    m_matchingComponents.append(MatchingComponent{type, base});
    if (m_matchingCheck && !m_matchingCheck->isChecked()) {
        const QSignalBlocker b(m_matchingCheck);
        m_matchingCheck->setChecked(true);
    }
    updateAdvancedDeembeddingUi();
    updatePaneData();
    scheduleSessionSave();
}

void MainWindow::clearMatchingNetwork()
{
    m_matchingComponents.clear();
    if (m_matchingCheck) {
        const QSignalBlocker b(m_matchingCheck);
        m_matchingCheck->setChecked(false);
    }
    updateAdvancedDeembeddingUi();
    updatePaneData();
    scheduleSessionSave();
}

QVector<SweepPoint> MainWindow::displayData(const QVector<SweepPoint> &raw, bool applyPortExtension) const
{
    if (applyPortExtension)
        return processFrame(raw).data;
    // Calibration-only view, on the original basis, independent of post-processing.
    if (m_frameReplay || m_simReplay || m_frameDeviceCal)
        return raw;
    if (m_calActive && m_calApply) {
        if (m_fullCal && m_activeDeviceProfile == 2)
            return m_fullCal->apply(raw);
        return applyCalibration(raw, m_terms, noCorrection());
    }
    return raw;
}

void MainWindow::sweepOnce()
{
    runSweep();
}

void MainWindow::toggleContinuous(bool on)
{
    // A firmware upload owns the instrument link: no sweep may run while it is in progress.
    if (on && m_dev && m_dev->isFlashing())
        return;
    if (on && !m_linkUp) {
        // Nothing is connected (or the UI has not caught up with a pull yet): refuse to arm the
        // continuous sweep, otherwise the button says "Stop" with no device behind it and the next
        // Disconnect click finds a half-armed state.
        if (m_deviceLabel)
            m_deviceLabel->setText(trx(QStringLiteral("Not connected")));
        m_continuous = false;
        {
            const QSignalBlocker b(m_continuousButton);
            m_continuousButton->setChecked(false);
        }
        if (m_tbContinuous) {
            const QSignalBlocker b(m_tbContinuous);
            m_tbContinuous->setChecked(false);
        }
        if (m_headerRun) {
            const QSignalBlocker b(m_headerRun);
            m_headerRun->setChecked(false);
            setKeyText(m_headerRun, QStringLiteral("Run"));
        }
        if (m_timer)
            m_timer->stop();
        return;
    }
    m_continuous = on;
    applyFastPaint();
    {
        QSignalBlocker b(m_continuousButton);
        m_continuousButton->setChecked(on);
    }
    if (m_tbContinuous) {
        QSignalBlocker b(m_tbContinuous);
        m_tbContinuous->setChecked(on);
    }
    if (m_headerRun) {
        const QSignalBlocker b(m_headerRun);
        m_headerRun->setChecked(on);
        setKeyText(m_headerRun, on ? QStringLiteral("Stop") : QStringLiteral("Run"));
    }
    if (!on) {
        m_timer->stop();
        m_sweepWatchdog->stop();
        cancelPendingCapture();
        // Stopping the continuous sweep gives the device back to its own firmware (WebVNA stop()).
        if (m_dev && m_dev->isOpen())
            m_dev->releaseDevice();
    }
    if (on)
        m_timer->start(0);
}

void MainWindow::runSweep()
{
    if (m_rebuilding) {
        if (m_continuous)
            m_timer->start(50);
        return;
    }
    if (!m_linkUp || !m_dev || !m_dev->isOpen() || m_dev->isBootloader() || m_dev->isFlashing()) {
        if (m_continuous)
            toggleContinuous(false);
        // A firmware upload keeps the link up: do not claim it is gone.
        if (m_deviceLabel && (!m_dev || !m_dev->isOpen() || m_dev->isBootloader()))
            m_deviceLabel->setText(trx(QStringLiteral("Not connected")));
        return;
    }
    if (m_sweepPending)
        return;
    startSweep();
}

// Queue one sweep on the worker. The caller has already checked that a sweep may start.
void MainWindow::startSweep()
{
    m_captureReady = false;
    QString requestError;
    const SweepRequest request = makeSweepRequest(&requestError);
    if (!requestError.isEmpty()) {
        if (m_deviceLabel)
            m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {trx(requestError)}));
        logLine(LogLevel::Warn, requestError);
        if (m_continuous && m_timer)
            toggleContinuous(false);
        return;
    }
    const quint64 id = m_dev->reserveSweepId();
    m_activeSweepId = id;
    m_activeRequest = request;
    m_sweepPending = true;
    m_dev->requestSweep(request, id);
    if (m_continuous) {
        const double previousMs = std::max(0.0, m_dev->stats().lastSweepMs);
        const double estimateMs = request.points * 50.0 * request.avg;
        m_sweepWatchdog->start(int(std::clamp(10000.0 + 4.0 * std::max(previousMs, estimateMs), 10000.0, 3600000.0)));
    }
}

// Build the request from the Stimulus widgets (mode/points/averaging/CW).
SweepRequest MainWindow::makeSweepRequest(QString *error) const
{
    SweepRequest r;
    r.deviceCal = m_deviceCal;
    r.mode = m_modeCombo ? m_modeCombo->currentData().toInt() : 0;
    r.startHz = m_startSpin->value() * 1e6;
    r.stopHz = m_stopSpin->value() * 1e6;
    r.points = m_pointsSpin->value();
    r.avg = m_averageCombo ? std::max(1, m_averageCombo->currentData().toInt()) : 1;
    r.discard = m_averageDiscard ? std::clamp(m_averageDiscard->value(), 0, r.avg - 1) : 0;
    r.cwHz = m_cwSpin ? m_cwSpin->value() * 1e6 : 0.0;
    r.continuous = m_continuous;   // only the continuous loop may reuse a free-running sweep
    if (m_segmentedSweep) {
        SweepSegmentPlan plan;
        QString planError;
        if (!segmentedSweepPlan(&plan, &planError)) {
            if (error)
                *error = planError;
            return r;
        }
        r.mode = 3;   // custom segments; start/stop/points describe the combined sweep
        r.segments = plan.segments;
        r.startHz = plan.startHz;
        r.stopHz = plan.stopHz;
        r.points = plan.totalPoints;
        r.cwHz = 0.0;
        return r;
    }
    if (r.mode == 2) {  // CW: zero span, still `points` samples at one frequency
        r.startHz = r.stopHz = r.cwHz;
    }
    return r;
}

// The sweep finished in the worker thread: publish the data and re-arm the timer.
void MainWindow::onSweepFinished(const QVector<SweepPoint> &points, const QString &error)
{
    // Save it before startSweep() below can overwrite m_activeRequest for the chained pass.
    const SweepRequest completedRequest = m_activeRequest;
    if (timingEnabled())
        std::fprintf(stderr, "TIMING finished: %d pts error=%s at=%lld\n", int(points.size()),
                     error.toUtf8().constData(),
                     static_cast<long long>(QDateTime::currentMSecsSinceEpoch()));
    m_sweepPending = false;
    if (!m_linkUp) {
        // The sweep that was in flight when the link went away: publish neither stale trace nor
        // a queued calibration standard, and do not overwrite the disconnect status.
        cancelPendingCapture();
        return;
    }
    // Keep the instrument busy while this frame is repainted. A maximized window with many points
    // can spend a long time in the chart rebuild, and queueing the next pass only afterwards showed
    // up as a pause between two sweeps. Only for a device that actually takes time to sweep: an
    // instant one (the simulator) would otherwise spin the loop as fast as the UI can repaint.
    const bool deviceTakesTime = m_dev && m_dev->stats().lastSweepMs >= 20.0;
    const bool chained = m_continuous && error.isEmpty() && !points.isEmpty() && !m_pendingCapture
                         && !m_rebuilding && deviceTakesTime && m_dev->isOpen()
                         && !m_dev->isFlashing();
    if (chained)
        startSweep();
    if (m_pendingCapture) {
        const SweepRequest &request = m_pendingCapture->request;
        double endToleranceHz = 1.0;
        if (m_dev->isLiteVna()) {
            if (request.mode == 3 && !request.segments.isEmpty()) {
                // The last custom segment determines the final endpoint; its integer-Hz start/step
                // rounding can accumulate over that segment's own point count.
                endToleranceHz += 0.5 * (request.segments.last().points - 1);
            } else if (request.startHz != request.stopHz) {
                // The device rounds the start and the step to whole Hz. In a log sweep,
                // rounding in the final linear segment determines the end-point error.
                const int segments = request.mode == 1 && request.startHz > 0
                    ? std::clamp(request.points / 10, 1, 32) : 1;
                endToleranceHz += 0.5 * ((request.points - 1) / segments);
            }
        }
        if (m_pendingCaptureId != m_captureSweepId) {
            cancelPendingCapture(trx(QStringLiteral("Capture sweep identity did not match.")));
        } else if (!error.isEmpty()) {
            cancelPendingCapture(trArgs(QStringLiteral("Standard capture failed: {0}"), {error}));
        } else if (points.size() != request.points || points.isEmpty()
                   || std::abs(points.first().freqHz - request.startHz) > 1.0
                   || std::abs(points.last().freqHz - request.stopHz) > endToleranceHz) {
            cancelPendingCapture(trx(QStringLiteral("Capture sweep returned an incomplete trace.")));
        } else if (!(m_dev && m_dev->isTwoPortDemo()) && !m_captureBaseline.isEmpty()
                   && !sweepsDiffer(m_captureBaseline, points, 1e-12)) {
            cancelPendingCapture(trx(QStringLiteral("Capture sweep did not change after the standard was selected.")));
        } else {
            applyPendingCapture(points);
        }
    }
    const bool measurement = !completedRequest.rawData && completedRequest.deviceCal.value_or(false) == m_deviceCal;
    if (!error.isEmpty()) {
        m_captureReady = false;
        if (measurement) {
            m_acquisitionError = error;
            m_prevSweep.clear();
        }
        // When the link died the device-lost handler owns the status line; don't overwrite it with
        // a generic "Error: timeout".
        if (m_deviceLabel && m_dev && m_dev->isOpen())
            m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {error}));
        m_lastChartUpdateMs = 0;
        updatePaneData();
    } else if (measurement) {
        m_frameDeviceCal = completedRequest.deviceCal.value_or(false);
        m_frameReplay = m_simReplay;
        const bool fileMode = m_dev && m_dev->isSimulator() && m_dutCombo
            && m_dutCombo->currentData().toInt() == int(Dut::File);
        const bool expectedTransmission = !points.isEmpty() && (!fileMode || m_simFileHasTransmission);
        const bool expectedReverse = m_dev && m_dev->supportsReverseParameters();
        QString invalidChannel;
        const auto finite = [](const Complex &z) {
            return std::isfinite(z.real()) && std::isfinite(z.imag());
        };
        for (const SweepPoint &p : points) {
            if (!std::isfinite(p.freqHz) || !finite(p.s11)) { invalidChannel = QStringLiteral("S11"); break; }
            if (expectedTransmission && !finite(p.s21)) { invalidChannel = QStringLiteral("S21"); break; }
            if (expectedReverse && (!finite(p.s12) || !finite(p.s22))) {
                invalidChannel = QStringLiteral("S12/S22");
                break;
            }
        }
        if (!invalidChannel.isEmpty()) {
            m_acquisitionError = QStringLiteral("Invalid %1 data from the device.").arg(invalidChannel);
            m_captureReady = false;
            m_prevSweep.clear();
            m_data.clear();
            m_dataSegments.clear();
            m_dataHasTransmission = expectedTransmission;
            m_dataHasReverse = expectedReverse;
            ++m_dataSerial;
            m_lastChartUpdateMs = 0;
            updatePaneData();
        } else {
            m_acquisitionError.clear();
            m_captureReady = !points.isEmpty();
            m_data = points;
            m_dataSegments = completedRequest.mode == 3 ? completedRequest.segments : QVector<SweepSegment>{};
            ++m_dataSerial;
            m_dataHasReverse = expectedReverse;
            m_dataHasTransmission = expectedTransmission;
            if (!m_dataHasTransmission) {
                const auto missing = std::numeric_limits<double>::quiet_NaN();
                for (auto &p : m_data)
                    p.s21 = {missing, missing};
            }
            m_dataMetadata.clear();
            if (m_dev && m_dev->isOpen()) {
                const DeviceInfo info = m_dev->info();
                m_dataMetadata << QStringLiteral("Hardware: %1").arg(info.model)
                               << QStringLiteral("Firmware: %1.%2  Protocol: %3").arg(info.fwMajor).arg(info.fwMinor).arg(info.protocol);
            }
            updatePaneData();
            m_prevSweep = m_data;  // background for the next sweep's progressive redraw
        }
    }
    if (!m_continuous && m_dev && m_dev->isOpen())
        updateDeviceInfo();
    // In continuous mode just keep the header counters fresh (updateDeviceInfo() would rebuild the
    // device controls on every frame).
    if (m_continuous && m_dev && m_headerInfo)
        m_headerInfo->setText(QStringLiteral("%1 %2 · %3 %4")
                                         .arg(m_data.size()).arg(trx(QStringLiteral("pts")))
                                         .arg(m_dev->stats().records).arg(trx(QStringLiteral("records"))));
    if (measurement && error.isEmpty() && !points.isEmpty())
        autoSaveSweep();
    if (m_continuous) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (nowMs - m_lastStatLogMs >= 2000) {
            m_lastStatLogMs = nowMs;
            logLine(LogLevel::Info, QStringLiteral("Continuous: %1 points, sweep %2 ms")
                                        .arg(m_data.size())
                                        .arg(int(m_dev->stats().lastSweepMs)));
        }
        // The next pass was already queued above, so only the paths that could not chain (an error,
        // a capture, a chart rebuild) fall back to the timer. Errors keep a small gap so a failing
        // device cannot spin the event loop; the simulator keeps a frame floor because it returns
        // instantly.
        if (!chained) {
            const bool instant = m_dev && m_dev->isSimulator();
            m_timer->start(error.isEmpty() && !points.isEmpty() ? (instant ? 30 : 0) : 50);
        }
    } else if (error.isEmpty() && m_dev && m_dev->isOpen()) {
        // A one-shot sweep is done: hand the device back so its own screen sweeps again (WebVNA's
        // stop() -> exitUsbMode()). The next sweep re-enters USB mode automatically.
        m_dev->releaseDevice();
    }
}

// The worker thread noticed that the device stopped answering: fall back to "disconnected" so the
// UI does not keep showing stale data behind a live-looking header.
void MainWindow::onDeviceLost(const QString &reason, const QString &port, bool simulated)
{
    // Test hook for the interval between the driver noticing a loss and the UI processing it.
    const int deferMs = qEnvironmentVariableIntValue("ZEENKOVNA_UI_LOST_DELAY_MS");
    if (deferMs > 0) {
        const quint64 connection = m_connectionRevision;
        QTimer::singleShot(deferMs, this, [this, connection, reason, port, simulated] {
            if (connection == m_connectionRevision)
                handleDeviceLost(reason, port, simulated);
        });
    } else {
        handleDeviceLost(reason, port, simulated);
    }
}

void MainWindow::handleDeviceLost(const QString &reason, const QString &port, bool simulated)
{
    if (!m_linkUp || !m_dev || m_dev->isOpen())
        return;
    waitForDeviceReconnect(simulated ? QString() : port, m_continuous);
    if (m_deviceLabel)
        m_deviceLabel->setText(trArgs(QStringLiteral("Device disconnected ({0})"), {reason}));
    logLine(LogLevel::Warn, QStringLiteral("Device disconnected unexpectedly: ") + reason);
    if (m_autoReconnect)
        logLine(LogLevel::Info, QStringLiteral("Waiting for %1 to come back…").arg(m_lastDevicePort));
}

void MainWindow::waitForDeviceReconnect(const QString &port, bool resumeContinuous)
{
    m_captureReady = false;
    m_acquisitionError = trx(QStringLiteral("Not connected"));
    ++m_connectionRevision;
    m_sweepPending = false;
    m_activeSweepId = 0;
    m_sweepWatchdog->stop();
    cancelPendingCapture();
    m_connecting = false;
    m_connectingAuto = false;
    m_manualConnectRequested = false;
    m_linkUp = false;
    m_simReplay = false;
    m_openDiscard = true;   // a probe still running must not resurrect the link
    m_lastDevicePort = port;
    m_autoReconnect = !m_lastDevicePort.isEmpty();
    m_resumeContinuousAfterReconnect = resumeContinuous;
    if (m_continuous) {
        m_continuous = false;
        m_timer->stop();
        if (m_continuousButton)
            m_continuousButton->setChecked(false);
        if (m_tbContinuous)
            m_tbContinuous->setChecked(false);
        if (m_headerRun) {
            const QSignalBlocker b(m_headerRun);
            m_headerRun->setChecked(false);
            setKeyText(m_headerRun, QStringLiteral("Run"));
        }
    }
    // Drop the link state first so the header, the Connect button and the sweep controls flip to
    // "disconnected" on this repaint instead of after the worker has finished tearing down.
    if (m_dev)
        m_dev->requestClose();
    m_serial.clear();
    m_connectButton->setEnabled(true);
    m_connectButton->setChecked(false);
    setKeyText(m_connectButton, QStringLiteral("Connect"));
    if (m_portTimer) {
        refreshPorts();
        m_portTimer->start();
    }
    updateDeviceInfo();
    updatePaneData();
}

// Mid-sweep data from the worker thread: merge it onto the previous sweep and repaint.
void MainWindow::publishPartial(const QVector<SweepPoint> &pts)
{
    if (!m_linkUp)
        return;  // late chunk from a sweep that outlived the link
    // A preview may mix adjacent passes. Never transform it as a complete
    // spectrum or put it underneath a verdict belonging to a finished sweep.
    if (m_activeRequest.rawData || m_limitEnabled || m_frameDeviceCal != m_deviceCal
        || m_timeGateCheck->isChecked() || m_twoThruCheck->isChecked() || m_throughNormCheck->isChecked()
        || m_matchingCheck->isChecked() || m_networkEnabled->isChecked() || m_referenceZ0 != 50.0 || tdrMarkersActive())
        return;
    // Accumulation/hold displays must only publish completed frames; flashing the raw partial
    // sweep would unmask every held peak between passes.
    if (m_accumMode && m_accumMode->currentData().toInt() != int(SweepAccumulator::Mode::Off))
        return;

    if (pts.isEmpty() || m_rebuilding || m_panes.isEmpty())
        return;
    // One repaint gate for both paths: a finished sweep and a mid-sweep partial used to have
    // separate throttles, so they could repaint ~18 times a second together.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastChartUpdateMs < 200)
        return;
    // A mid-sweep repaint only exists to keep a slow sweep looking alive. When a pass takes well
    // under a second the finished frame follows soon after, so painting both doubled the work for
    // no visible gain (that was the CPU load at fast IF bandwidths).
    if (m_continuous && m_dev && m_dev->isOpen() && m_dev->stats().lastSweepMs > 0.0
        && m_dev->stats().lastSweepMs < 800.0)
        return;
    m_lastChartUpdateMs = now;
    // Points that have not arrived yet keep the previous sweep's value, so the curve stays whole
    // while it is being refreshed.
    QVector<SweepPoint> preview = pts;
    // The partially received samples belong to the request that is in flight, not necessarily to
    // the current segment editor contents (a plan edit cancels the sweep, but keeping the request
    // here also makes the axis/mapping consistent during a running capture).
    const int points = m_activeRequest.points;
    const double startHz = m_activeRequest.startHz;
    const double stopHz = m_activeRequest.stopHz;
    const double loMHz = startHz / 1e6;
    const double hiMHz = stopHz / 1e6;
    const QVector<SweepSegment> xSegments =
        m_activeRequest.mode == 3 ? m_activeRequest.segments : QVector<SweepSegment>{};
    auto sameSegments = [](const QVector<SweepSegment> &a, const QVector<SweepSegment> &b) {
        if (a.size() != b.size())
            return false;
        for (int i = 0; i < a.size(); ++i)
            if (a[i].startHz != b[i].startHz || a[i].stopHz != b[i].stopHz || a[i].points != b[i].points)
                return false;
        return true;
    };
    const bool sameGrid = points > 1 && m_prevSweep.size() == points
                          && std::abs(m_prevSweep.first().freqHz - startHz) < 1.0
                          && std::abs(m_prevSweep.last().freqHz - stopHz) < 1.0
                          && (xSegments.isEmpty() || sameSegments(xSegments, m_dataSegments));
    if (sameGrid) {
        preview = m_prevSweep;
        for (const SweepPoint &point : pts) {
            const int index = nearestIndex(m_prevSweep, point.freqHz);
            if (std::abs(m_prevSweep[index].freqHz - point.freqHz) > 1.0) {
                preview = pts;
                break;
            }
            preview[index] = point;
        }
    }
    // ZEENKOVNA_LOG_PARTIAL=1 traces every mid-sweep paint (points shown / head values).
    if (qEnvironmentVariableIsSet("ZEENKOVNA_LOG_PARTIAL")) {
        const SweepPoint &h = preview.first();
        logLine(LogLevel::Info,
                QStringLiteral("paint: %1 pts, new %2, head S11 %3 dB S21 %4 dB")
                    .arg(preview.size())
                    .arg(pts.size())
                    .arg(20.0 * std::log10(std::abs(h.s11) + 1e-12), 0, 'f', 1)
                    .arg(20.0 * std::log10(std::abs(h.s21) + 1e-12), 0, 'f', 1));
    }
    // ZEENKOVNA_LOG_TIMING=1 reports how long a mid-sweep repaint takes (diagnosing UI lag).
    const bool logTiming = timingEnabled();
    QElapsedTimer paintTimer;
    if (logTiming)
        paintTimer.start();
    // Calibrated data, exactly like the finished sweep below: publishing the raw m_data here made
    // the curve alternate between calibrated (finished frame) and raw (partial frames).
    const QVector<SweepPoint> shown = displayData(preview);
    for (ChartPane *p : m_panes) {
        if (!p->isVisible())
            continue;
        p->setXSegments(xSegments);
        p->setXSpan(loMHz, hiMHz);
        p->setData(shown);
    }
    if (logTiming)
        std::fprintf(stderr, "TIMING partial: %d pts repaint %lld ms\n", int(preview.size()),
                     static_cast<long long>(paintTimer.elapsed()));
}


void MainWindow::measureOpen()   { measureStandard(0); }
void MainWindow::measureShort()  { measureStandard(1); }
void MainWindow::measureLoad()   { measureStandard(2); }
void MainWindow::measureThru()   { measureStandard(3); }
void MainWindow::measureIsolation() { measureStandard(4); }

static QString calibrationStandardName(int which)
{
    switch (which) {
    case 0: return QStringLiteral("OPEN");
    case 1: return QStringLiteral("SHORT");
    case 2: return QStringLiteral("LOAD");
    case 3: return QStringLiteral("THRU");
    case 4: return QStringLiteral("ISOLATION");
    case 5: return QStringLiteral("OPEN (port 2)");
    case 6: return QStringLiteral("SHORT (port 2)");
    case 7: return QStringLiteral("LOAD (port 2)");
    default: return QString();
    }
}

void MainWindow::measureStandard(int which)
{
    m_captureReady = false;
    if (!m_dev || !m_dev->isOpen() || m_dev->isBootloader() || m_dev->isFlashing() || which < 0
        || which > ((m_dev->isLibreVna() || m_dev->isTwoPortDemo()) ? 7 : 4))
        return;
    if (m_segmentedSweep) {
        SweepSegmentPlan plan;
        QString segmentError;
        if (!segmentedSweepPlan(&plan, &segmentError)) {
            if (m_deviceLabel)
                m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {trx(segmentError)}));
            logLine(LogLevel::Warn, segmentError);
            return;
        }
        // A calibration captured with a gap would interpolate its error terms across frequencies
        // that were never measured. Refuse the capture; the user can close the gaps or calibrate
        // with a normal sweep (a calibration captured on a full sweep is still valid here).
        bool gapped = false;
        for (int i = 1; i < plan.segments.size(); ++i)
            if (plan.segments[i].startHz > plan.segments[i - 1].stopHz + 1.0)
                gapped = true;
        if (gapped) {
            const QString message = trx(QStringLiteral(
                "Calibration cannot be captured across a gap between sweep segments. Close the gaps or use a normal sweep to calibrate."));
            if (m_deviceLabel)
                m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {message}));
            logLine(LogLevel::Warn, message);
            return;
        }
    }
    // A sweep that is already running is superseded, not refused. Continuous mode chains the next
    // pass immediately, so a sweep is almost always in flight and refusing made every calibration
    // button look dead. Reserving a new id makes the worker drop the running sweep without
    // reporting it, and the capture starts from a fresh stimulus.
    if (m_pendingCapture)
        cancelPendingCapture();
    if (m_sweepWatchdog)
        m_sweepWatchdog->stop();
    // The pressed standard loses its mark right away: what is on the port now is a new measurement,
    // and the old value must not look valid while the new one is being taken.
    clearStandardState(which);
    if (m_dev->isTwoPortDemo()) {
        static const Dut standards[] = {Dut::Open, Dut::Short, Dut::Load, Dut::Thru, Dut::Isolation,
                                        Dut::Open2, Dut::Short2, Dut::Load2};
        m_dev->setSimDut(int(standards[which]));
    }
    m_captureSweepId = m_dev->reserveSweepId();
    m_activeSweepId = m_captureSweepId;
    m_captureBaseline = m_data;  // Only a trace from before the button press is valid as a comparison baseline.
    QString requestError;
    SweepRequest request = makeSweepRequest(&requestError);
    if (!requestError.isEmpty()) {
        if (m_deviceLabel)
            m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {trx(requestError)}));
        logLine(LogLevel::Warn, requestError);
        return;
    }
    // A standard was just connected: the capture must start from a fresh stimulus, never from a
    // sample carried over from the pass that was running before the click.
    request.continuous = false;
    // The solver needs the device's uncalibrated data, whatever the display is set to.
    request.rawData = true;
    m_pendingCapture = PendingCapture{which, request};
    m_activeRequest = request;
    m_sweepPending = true;
    updateCalButtonsEnabled();   // nothing else may be pressed while the standard is measured
    if (m_calProgress) {
        const QString name = calibrationStandardName(which);
        const int avg = std::max(1, request.avg);
        m_calProgress->setFormat(avg > 1
            ? trArgs(QStringLiteral("Measuring {0}... ({1} sweeps)"), {name, QString::number(avg)})
            : trArgs(QStringLiteral("Measuring {0}..."), {name}));
        m_calProgress->setRange(0, 0);
        m_calProgress->setVisible(true);
    }
    logLine(LogLevel::Info, QStringLiteral("Queued standard capture sweep %1").arg(m_captureSweepId));
    m_dev->requestSweep(request, m_captureSweepId);
}

// Drop what is stored for one standard, so its button loses the ✓ until the new measurement lands.
void MainWindow::clearStandardState(int which)
{
    const bool twoPort = m_dev && (m_dev->isLibreVna() || m_dev->isTwoPortDemo());
    if (twoPort) {
        if (m_fullStandards.remove(which) > 0) {
            m_calDirty = true;
            updateCalLabel();
        }
        return;
    }
    if (!m_calDirty) {
        m_calSnapshot = m_cal;   // "Discard" can still bring the previous calibration back
        m_calSnapshotValid = true;
    }
    switch (which) {
    case 0: m_cal.open.clear(); break;
    case 1: m_cal.shrt.clear(); break;
    case 2: m_cal.load.clear(); break;
    case 3: m_cal.thru.clear(); m_cal.thru11.clear(); break;
    case 4: m_cal.isolation.clear(); break;
    default: break;
    }
    m_calDirty = true;
    updateCalLabel();
}

// While a standard is being measured every other calibration control is disabled: a second click
// would supersede the capture that is already running.
void MainWindow::updateCalButtonsEnabled()
{
    const bool busy = m_pendingCapture.has_value();
    const QVector<QPushButton *> buttons{m_calOpenBtn, m_calShortBtn, m_calLoadBtn, m_calIsoBtn,
                                         m_calThruBtn};
    for (QPushButton *b : buttons) {
        if (b)
            b->setEnabled(!busy);
    }
    for (QPushButton *b : m_port2CalButtons)
        b->setEnabled(!busy);
    for (QPushButton *b : {m_calDoneBtn, m_calDiscardBtn, m_calClearBtn, m_ecalBtn}) {
        if (b)
            b->setEnabled(!busy);
    }
}

void MainWindow::cancelPendingCapture(const QString &reason)
{
    if (!m_pendingCapture)
        return;
    m_pendingCapture.reset();
    m_captureBaseline.clear();
    if (m_calProgress)
        m_calProgress->setVisible(false);
    updateCalButtonsEnabled();
    if (!reason.isEmpty()) {
        if (m_deviceLabel)
            m_deviceLabel->setText(reason);
        logLine(LogLevel::Warn, reason);
    }
}

void MainWindow::applyPendingCapture(const QVector<SweepPoint> &points)
{
    if (!m_pendingCapture)
        return;
    const int which = m_pendingCapture->standard;
    m_pendingCapture.reset();
    m_captureBaseline.clear();
    if (m_calProgress)
        m_calProgress->setVisible(false);
    if (m_dev && (m_dev->isLibreVna() || m_dev->isTwoPortDemo())) {
        m_fullStandards.insert(which, points);
        m_calDirty = true;
        updateCalLabel();
        updateCalButtonsEnabled();
        return;
    }
    if (!m_calDirty) {
        m_calSnapshot = m_cal;
        m_calSnapshotValid = true;
    }
    bool reset = m_cal.freqs.size() != points.size();
    if (!reset) {
        for (int i = 0; i < points.size(); ++i)
            if (!std::isfinite(points[i].freqHz) || std::abs(m_cal.freqs[i] - points[i].freqHz) > 1.0) {
                reset = true;
                break;
            }
    }
    if (reset) {
        m_cal = CalData();
        m_cal.freqs.reserve(points.size());
        for (const SweepPoint &point : points)
            m_cal.freqs << point.freqHz;
    }
    QVector<Complex> s11, s21;
    s11.reserve(points.size());
    s21.reserve(points.size());
    for (const SweepPoint &point : points) {
        s11 << point.s11;
        s21 << point.s21;
    }
    switch (which) {
    case 0: m_cal.open = s11; break;
    case 1: m_cal.shrt = s11; break;
    case 2: m_cal.load = s11; break;
    case 3: m_cal.thru = s21; m_cal.thru11 = s11; break;
    case 4: m_cal.isolation = s21; break;
    }
    // Appending a through or isolation must not reinterpret measured ECal OSL
    // as ideal standards. A manual reflection starts a new, unmixed OSL set.
    if (which <= 2 && !m_cal.stdOpen.isEmpty()) {
        if (which != 0) m_cal.open.clear();
        if (which != 1) m_cal.shrt.clear();
        if (which != 2) m_cal.load.clear();
        m_cal.stdOpen.clear();
        m_cal.stdShort.clear();
        m_cal.stdLoad.clear();
    }
    if (which == 3)
        m_cal.stdThru.clear();
    m_calDirty = true;
    static const char *names[] = {"OPEN", "SHORT", "LOAD", "THRU", "ISOLATION"};
    logLine(LogLevel::Info, QStringLiteral("Staged %1 (%2 points) — press Done (apply)")
                                .arg(QString::fromLatin1(names[which])).arg(points.size()));
    updateCalLabel();
    updateCalButtonsEnabled();
}

void MainWindow::applyCalStaged()
{
    if (m_pendingCapture) {
        m_deviceLabel->setText(trx(QStringLiteral("Wait for the current sweep before capturing a standard.")));
        return;
    }
    if (m_dev && (m_dev->isLibreVna() || m_dev->isTwoPortDemo())) {
        if (m_fullStandards.isEmpty())
            return;
        calibration12::TwelveTermInput input;
        input.openP1 = m_fullStandards.value(0);
        input.shortP1 = m_fullStandards.value(1);
        input.loadP1 = m_fullStandards.value(2);
        input.thru = m_fullStandards.value(3);
        if (m_fullStandards.contains(4))
            input.isolation = m_fullStandards.value(4);
        input.openP2 = m_fullStandards.value(5);
        input.shortP2 = m_fullStandards.value(6);
        input.loadP2 = m_fullStandards.value(7);

        CalData cal;
        cal.name = QStringLiteral("Two-port SOLT");
        cal.kit = m_kit;
        for (const SweepPoint &point : input.openP1) {
            const double hz = point.freqHz;
            cal.freqs.append(hz);
            input.gammas.open.append(kitGamma(m_kit, Std::Open, hz));
            input.gammas.shrt.append(kitGamma(m_kit, Std::Short, hz));
            input.gammas.load.append(kitGamma(m_kit, Std::Load, hz));
        }
        input.thruTrue.emplace();
        for (const SweepPoint &point : input.thru) {
            constexpr double pi = 3.14159265358979323846;
            const double delay = m_kit.thru.delayPs * 1e-12;
            const double loss = m_kit.thru.loss * 1e9 * delay / (2.0 * Z0) * std::sqrt(point.freqHz / 1e9);
            const Complex transmission = std::polar(std::exp(-loss), -(2.0 * pi * point.freqHz * delay + loss));
            input.thruTrue->append(SweepPoint{point.freqHz, {}, transmission, transmission, {}});
        }
        calibration12::SolveError error;
        const auto solved = calibration12::TwelveTerm::solve(input, &error);
        if (!solved) {
            const calibration12::SolveErrorText reason = calibration12::describe(error);
            const QString message = trArgs(reason.text, reason.args);
            m_deviceLabel->setText(message);
            logLine(LogLevel::Warn, message);
            return;
        }
        for (qsizetype i = 0; i < cal.freqs.size(); ++i) {
            cal.open.append(input.openP1[i].s11);
            cal.shrt.append(input.shortP1[i].s11);
            cal.load.append(input.loadP1[i].s11);
            cal.thru.append(input.thru[i].s21);
            cal.thru11.append(input.thru[i].s11);
        }
        m_cal = std::move(cal);
        m_fullCal = solved;
        if (m_dev->isTwoPortDemo())
            m_dev->setSimDut(int(Dut::Filter));
        m_fullStandards.clear();
        m_calDirty = false;
        updateCal();
        saveActiveCalibration(deviceProfileKey());
        return;
    }
    if (!m_calDirty)
        return;
    CalData candidate = m_cal;
    candidate.kit = m_kit;
    candidate.enhancedResponse = m_enhanced;
    ErrorTerms terms = computeErrorTerms(candidate);
    if (!terms.valid) {
        const QString message = trx(QStringLiteral("Calibration incomplete. Check the measured standards."));
        m_deviceLabel->setText(message);
        logLine(LogLevel::Warn, message);
        return;
    }
    m_fullCal.reset();
    m_cal = std::move(candidate);
    m_terms = std::move(terms);
    m_calActive = true;
    m_calDirty = false;
    m_calSnapshotValid = false;
    saveActiveCalibration(m_activeDeviceProfile);
    updatePaneData();
    logLine(LogLevel::Info, QStringLiteral("Calibration applied (%1 points)").arg(m_cal.freqs.size()));
}

// "Discard": restore the calibration that was active before the staged measurements.
void MainWindow::discardCalStaged()
{
    cancelPendingCapture();
    m_fullStandards.clear();
    if (m_calSnapshotValid) {
        m_cal = m_calSnapshot;
        m_calSnapshotValid = false;
    }
    m_calDirty = false;
    logLine(LogLevel::Info, QStringLiteral("Discarded the staged standards"));
    updateCalLabel();
    updatePaneData();
}

void MainWindow::clearCal()
{
    cancelPendingCapture();
    m_fullStandards.clear();
    m_fullCal.reset();
    m_cal = CalData();
    m_terms = ErrorTerms();
    m_calActive = false;
    m_calDirty = false;
    m_calSnapshotValid = false;
    saveActiveCalibration(deviceProfileKey());
    logLine(LogLevel::Info, QStringLiteral("Calibration reset"));
    updateCalLabel();
    updatePaneData();
}

void MainWindow::updateCal()
{
    if (!(m_calDirty && m_calSnapshotValid)) {
        if (!m_fullCal) {
            m_cal.kit = m_kit;
            m_cal.enhancedResponse = m_enhanced;
        }
        m_terms = computeErrorTerms(m_cal);
        m_calActive = m_fullCal.has_value() || m_terms.valid;
    }
    updateCalLabel();
    updatePaneData();
}

// With the device's own calibration switched on the app's calibration is not applied, so the
// "Apply calibration" box is disabled to say so instead of silently doing nothing.
void MainWindow::syncCalApplyAvailability()
{
    if (!m_calApplyCheck)
        return;
    m_calApplyCheck->setEnabled(!m_deviceCal);
    m_calApplyCheck->setToolTip(m_deviceCal
        ? trx(QStringLiteral("The device's own calibration is in use, so the app's calibration is not applied."))
        : trx(QStringLiteral("Show calibrated traces; turn off to see the raw measurement")));
}

void MainWindow::updateCalLabel()
{
    // The check mark is re-applied on every call (the badge is refreshed after each sweep), so
    // the old one has to go together with the space before it - otherwise one more space was
    // added every pass and the buttons grew wider and wider.
    auto mark = [](QPushButton *b, bool done) {
        QString text = b->text();
        text.remove(QChar(0x2713));
        text = text.trimmed();
        if (done)
            text += QStringLiteral(" ✓");
        if (b->text() != text)
            b->setText(text);
    };
    const bool o = !m_cal.open.isEmpty(), s = !m_cal.shrt.isEmpty(), l = !m_cal.load.isEmpty(),
               t = !m_cal.thru.isEmpty(), iz = !m_cal.isolation.isEmpty();
    const bool stagedFull = !m_fullStandards.isEmpty();
    mark(m_calOpenBtn, stagedFull ? m_fullStandards.contains(0) : o);
    mark(m_calShortBtn, stagedFull ? m_fullStandards.contains(1) : s);
    mark(m_calLoadBtn, stagedFull ? m_fullStandards.contains(2) : l);
    mark(m_calThruBtn, stagedFull ? m_fullStandards.contains(3) : t);
    mark(m_calIsoBtn, stagedFull ? m_fullStandards.contains(4) : iz);
    for (int i = 0; i < m_port2CalButtons.size(); ++i)
        mark(m_port2CalButtons[i], stagedFull ? m_fullStandards.contains(5 + i) : m_fullCal.has_value());

    QString text;
    const QString staged = m_calDirty ? trx(QStringLiteral(" · staged")) : QString();
    if (m_calActive) {
        const QString active = m_fullCal ? trx(QStringLiteral("CAL: 12-term SOLT ✓"))
                                        : t ? trx(QStringLiteral("CAL: SOLT ✓")) : trx(QStringLiteral("CAL: SOL ✓"));
        text = active + staged;
    } else if (o || s || l || t || iz) {
        QStringList p;
        if (o) p << QStringLiteral("O");
        if (s) p << QStringLiteral("S");
        if (l) p << QStringLiteral("L");
        if (t) p << QStringLiteral("T");
        if (iz) p << QStringLiteral("I");
        text = trArgs(QStringLiteral("CAL: {0} (incomplete)"), {p.join(QLatin1Char('+'))}) + staged;
    } else {
        text = trx(QStringLiteral("CAL: none"));
    }
    m_calLabel->setText(text);
    if (m_calResidualLabel) {
        const double residual = (m_calActive && m_terms.valid)
            ? residualDirectivityDb(m_cal, m_terms) : std::numeric_limits<double>::quiet_NaN();
        if (std::isfinite(residual)) {
            m_calResidualLabel->setText(trArgs(QStringLiteral("LOAD fit residual (not independent verification): {0} dB"),
                                               {QString::number(residual, 'f', 1)}));
            m_calResidualLabel->setVisible(true);
        } else {
            m_calResidualLabel->setVisible(false);
        }
    }
    if (m_headerCal) {
        // The badge says what the calibration means for the data on screen, not just on/off:
        // green = point-for-point, yellow = interpolated / device cal / not applied yet,
        // red = raw, switched off, or extrapolated outside the calibrated range.
        QString badge, tip;
        QColor colour;
        if (m_deviceCal) {
            badge = trx(QStringLiteral("Device cal"));
            tip = trx(QStringLiteral("The device does its own calibration; it cannot report whether "
                                     "its error terms interpolate."));
            colour = themeColors().warn;
        } else if (m_calActive && !m_calApply) {
            badge = trx(QStringLiteral("Cal off"));
            tip = trx(QStringLiteral("Calibration data exists but is switched off."));
            colour = themeColors().fail;
        } else if (m_calActive && !m_terms.freqs.isEmpty()) {
            if (calOutOfRange(m_data, m_terms)) {
                badge = trx(QStringLiteral("Out of cal range"));
                tip = trx(QStringLiteral("Part of the sweep lies outside the calibrated range; the "
                                         "error terms are extrapolated there."));
                colour = themeColors().fail;
            } else if (calInterpolates(m_data, m_terms)) {
                badge = trx(QStringLiteral("Interpolated"));
                tip = trx(QStringLiteral("The sweep points differ from the calibration grid, so the "
                                         "error terms are interpolated."));
                colour = themeColors().warn;
            } else {
                badge = trx(QStringLiteral("Calibrated"));
                tip = trx(QStringLiteral("Calibration applied point for point."));
                colour = themeColors().pass;
            }
        } else if (o || s || l || t || iz) {
            badge = trx(QStringLiteral("Cal incomplete"));
            tip = trx(QStringLiteral("Standards are measured but not applied yet."));
            colour = themeColors().warn;
        } else if (!m_cal.freqs.isEmpty()) {
            badge = trx(QStringLiteral("Cal off"));
            tip = trx(QStringLiteral("Calibration data exists but is switched off."));
            colour = themeColors().fail;
        } else {
            badge = trx(QStringLiteral("Not calibrated"));
            tip = trx(QStringLiteral("No calibration applied: the traces show raw measurements."));
            colour = themeColors().fail;
        }
        m_headerCal->setText(badge);
        m_headerCal->setToolTip(tip + QStringLiteral("  \u2014  ")
                                + trx(QStringLiteral("Calibration state - click to open the Calibrate panel")));
        m_headerCal->setStyleSheet(
            QStringLiteral("QPushButton { background:transparent; border:none; color:%1; font-weight:700;"
                           " padding:0px 6px; } QPushButton:hover { text-decoration:underline; }")
                .arg(colour.name()));
    }
    if (m_calDoneBtn)
        m_calDoneBtn->setEnabled(m_calDirty);
    if (m_calDiscardBtn)
        m_calDiscardBtn->setEnabled(m_calDirty);
    if (m_calClearBtn)
        m_calClearBtn->setEnabled(m_calActive || m_calDirty || o || s || l || t || iz);
}

void MainWindow::toggleEnhanced(bool on)
{
    m_enhanced = on;
    updateCal();
}

CalKit MainWindow::kitFromWidgets() const
{
    CalKit k = m_kit;
    k.name = m_kit.name.isEmpty() ? QStringLiteral("Custom") : m_kit.name;
    if (m_kitSpins.size() < 19)
        return k;
    k.open.c0 = m_kitSpins[0]->value(); k.open.c1 = m_kitSpins[1]->value();
    k.open.c2 = m_kitSpins[2]->value(); k.open.c3 = m_kitSpins[3]->value();
    k.open.delayPs = m_kitSpins[4]->value(); k.open.loss = m_kitSpins[5]->value();
    k.shrt.l0 = m_kitSpins[6]->value(); k.shrt.l1 = m_kitSpins[7]->value();
    k.shrt.l2 = m_kitSpins[8]->value(); k.shrt.l3 = m_kitSpins[9]->value();
    k.shrt.delayPs = m_kitSpins[10]->value(); k.shrt.loss = m_kitSpins[11]->value();
    k.load.r = m_kitSpins[12]->value(); k.load.lPh = m_kitSpins[13]->value();
    k.load.cParallel = m_kitSpins[14]->value(); k.load.delayPs = m_kitSpins[15]->value();
    k.load.loss = m_kitSpins[16]->value();
    k.load.cFirst = m_kitCFirst ? m_kitCFirst->isChecked() : true;
    k.thru.delayPs = m_kitSpins[17]->value(); k.thru.loss = m_kitSpins[18]->value();
    return k;
}

void MainWindow::writeKitToWidgets()
{
    if (m_kitSpins.size() < 19)
        return;
    m_updatingKit = true;
    const CalKit &k = m_kit;
    m_kitSpins[0]->setValue(k.open.c0); m_kitSpins[1]->setValue(k.open.c1);
    m_kitSpins[2]->setValue(k.open.c2); m_kitSpins[3]->setValue(k.open.c3);
    m_kitSpins[4]->setValue(k.open.delayPs); m_kitSpins[5]->setValue(k.open.loss);
    m_kitSpins[6]->setValue(k.shrt.l0); m_kitSpins[7]->setValue(k.shrt.l1);
    m_kitSpins[8]->setValue(k.shrt.l2); m_kitSpins[9]->setValue(k.shrt.l3);
    m_kitSpins[10]->setValue(k.shrt.delayPs); m_kitSpins[11]->setValue(k.shrt.loss);
    m_kitSpins[12]->setValue(k.load.r); m_kitSpins[13]->setValue(k.load.lPh);
    m_kitSpins[14]->setValue(k.load.cParallel); m_kitSpins[15]->setValue(k.load.delayPs);
    m_kitSpins[16]->setValue(k.load.loss);
    m_kitCFirst->setChecked(k.load.cFirst);
    m_kitSpins[17]->setValue(k.thru.delayPs); m_kitSpins[18]->setValue(k.thru.loss);
    m_updatingKit = false;
}

void MainWindow::onKitChanged()
{
    if (m_updatingKit)
        return;
    m_kit = kitFromWidgets();
    if (m_kit.name.isEmpty() || m_kit.name == QStringLiteral("Ideal") || m_kit.name == QStringLiteral("Generic SMA"))
        m_kit.name = QStringLiteral("Custom");
    if (m_kitNameLabel)
        m_kitNameLabel->setText(QStringLiteral("Coefficients: %1").arg(m_kit.name));
    updateCal();
}

void MainWindow::resetIdealKit()
{
    m_kit = idealKit();
    writeKitToWidgets();
    onKitChanged();
}

void MainWindow::importKit()
{
    const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Import coefficients")), QString(),
                                                      QStringLiteral("LibreVNA calkit (*.calkit *.json)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_deviceLabel->setText(trArgs(QStringLiteral("Cannot open {0}"), {path}));
        return;
    }
    CalKit kit, male, female;
    bool separate = false;
    QString err;
    if (!parseLibreVnaCalkit(QString::fromUtf8(f.readAll()), &kit, &male, &female, &separate, &err)) {
        QMessageBox::warning(this, trx(QStringLiteral("Import coefficients")), err);
        return;
    }
    if (separate) {
        const auto b = QMessageBox::question(this, QStringLiteral("Import coefficients"),
            QStringLiteral("This kit has separate male and female standards.\nUse the female standards?"),
            QMessageBox::Yes | QMessageBox::No);
        m_kit = (b == QMessageBox::Yes) ? female : male;
    } else {
        m_kit = kit;
    }
    if (m_kit.name.isEmpty())
        m_kit.name = QStringLiteral("Imported kit");
    writeKitToWidgets();
    onKitChanged();
}

void MainWindow::exportKit()
{
    if (m_kitSpins.size() >= 19)
        m_kit = kitFromWidgets();
    const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Export coefficients")),
                                                      QStringLiteral("ZeenkoVNA-coeffs.calkit"),
                                                      QStringLiteral("LibreVNA calkit (*.calkit)"));
    if (path.isEmpty())
        return;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, trx(QStringLiteral("Export coefficients")), f.errorString());
        return;
    }
    const QByteArray payload = serializeLibreVnaCalkit(m_kit).toUtf8();
    if (f.write(payload) != payload.size() || !f.commit()) {
        QMessageBox::warning(this, trx(QStringLiteral("Export coefficients")), f.errorString());
        return;
    }
    notifySaved(path);
}

void MainWindow::openEcal()
{
    if (!m_dev || !m_dev->isOpen() || m_dev->isBootloader() || m_dev->isFlashing()) {
        m_deviceLabel->setText(trx(QStringLiteral("Connect a device ready to sweep")));
        return;
    }
    // The panel disables the entry without a module, but the module can also be unplugged between
    // two syncDeviceControls() passes - re-check instead of opening a dialog that cannot start.
    if (LibreCal::availablePorts().isEmpty()) {
        const QString message = trx(QStringLiteral("Plug in a LibreCAL module to use electronic calibration."));
        m_deviceLabel->setText(message);
        logLine(LogLevel::Warn, message);
        return;
    }
    // The calibration measures through the VNA itself, so stop any running sweep first and
    // resume it afterwards if it was continuous (WebVNA ECalPanel restore semantics).
    const bool wasContinuous = m_continuous;
    const QString deviceSerial = m_dev->serial();
    const int family = deviceProfileKey();
    const auto revision = m_connectionRevision;
    const bool twoPort = m_dev->isLibreVna();
    m_captureReady = false;
    if (wasContinuous)
        toggleContinuous(false);
    ECalDialog dlg(m_dev, m_startSpin->value() * 1e6, m_stopSpin->value() * 1e6,
                   m_pointsSpin->value(), this);
    retranslateWidgets(&dlg);   // built on demand, so it needs its own translation pass
    // A finished calibration should show its result right away (continuous sweep); a cancelled one
    // must leave the run state exactly as it was before the dialog opened.
    const bool accepted = dlg.exec() == QDialog::Accepted;
    const bool sameDevice = m_dev->isOpen() && deviceProfileKey() == family && m_dev->serial() == deviceSerial
        && revision == m_connectionRevision;
    if (accepted && sameDevice) {
        auto candidate = dlg.result();
        candidate.kit = m_kit;
        candidate.enhancedResponse = m_enhanced;
        auto full = dlg.fullResult();
        QString error;
        if (!ecal::validateCandidate(candidate, full, twoPort, &error)) {
            m_deviceLabel->setText(trx(error));
            logLine(LogLevel::Warn, error);
            if (wasContinuous)
                toggleContinuous(true);
            return;
        }
        m_cal = std::move(candidate);
        m_fullCal = std::move(full);
        m_fullStandards.clear();
        m_calDirty = false;
        m_calSnapshotValid = false;
        updateCal();
        saveActiveCalibration(deviceProfileKey());
        m_deviceLabel->setText(trx(QStringLiteral("Electronic calibration applied")));
        logLine(LogLevel::Info, trx(QStringLiteral("Electronic calibration applied")));
        if (wasContinuous)
            toggleContinuous(true);
        else
            runSweep();
    } else if (sameDevice && wasContinuous && !m_continuous) {
        toggleContinuous(true);
    }
}

void MainWindow::measurePortExtension(int port, int which)
{
    // Open and Short differ in the standard that has to be on the port. The simulator and the
    // two-port demo can present it themselves (the reference implementation does the same), so the two buttons are
    // distinct there; on real hardware the user connects the standard and the maths is the same.
    const bool simulated = m_dev && m_dev->isOpen() && m_dev->isSimulator();
    int previousDut = -1;
    if (simulated) {
        static const Dut twoPortStandards[] = {Dut::Open, Dut::Short, Dut::Open2, Dut::Short2};
        const int index = (port == 2 ? 2 : 0) + (which == 1 ? 1 : 0);
        previousDut = m_dev->simDut();
        m_dev->setSimDut(m_dev->isTwoPortDemo() ? int(twoPortStandards[index])
                                                : int(which == 1 ? Dut::Short : Dut::Open));
    }
    QString error;
    const QVector<SweepPoint> raw = sweepRaw(&error);
    if (simulated && previousDut >= 0)
        m_dev->setSimDut(previousDut);
    if (!error.isEmpty()) {
        m_deviceLabel->setText(trArgs(QStringLiteral("Error: {0}"), {error}));
        return;
    }
    // The extension is measured at the calibration reference plane: the raw sweep still carries the
    // calibration error terms, so measuring from it produced a wrong delay and the extended trace
    // looked like the uncalibrated measurement. Measure the calibrated reflection instead, without
    // the extension that is currently applied (the standard sits at the far end of it).
    const QVector<SweepPoint> data = displayData(raw, false);
    if (data.size() < 2 || data.first().freqHz >= data.last().freqHz) {
        m_deviceLabel->setText(trx(QStringLiteral("Port extension requires a sweep with a nonzero span.")));
        return;
    }
    QVector<Complex> refl;
    QVector<double> freqs;
    refl.reserve(data.size());
    freqs.reserve(data.size());
    for (const SweepPoint &p : data) {
        refl << (port == 2 ? p.s22 : p.s11);
        freqs << p.freqHz;
    }
    const PortExtension pe = portExtensionMeasure(refl, freqs);
    if (!pe.ok) {
        m_deviceLabel->setText(trx(QStringLiteral("Port extension measurement is invalid; check the sweep and standard.")));
        return;
    }
    const double vf = std::max(0.1, m_peVf->value());
    m_updatingPe = true;
    if (port == 2) {
        m_correction.s22Delay = pe.delay;
        m_correction.s22DcLossDb = pe.dcLossDb;
        m_correction.s22LossDb = pe.lossDb;
        m_correction.s22LossFreq = pe.lossFreq;
        m_peS22Delay->setValue(pe.delay);
        m_peS22Len->setValue(pe.delay / 2.0 * SPEED_OF_LIGHT * vf);
        m_peS22DcLoss->setValue(pe.dcLossDb);
        m_peS22Loss->setValue(pe.lossDb);
        m_peS22LossFreq->setValue(pe.lossFreq);
    } else {
        m_correction.s11Delay = pe.delay;
        m_correction.s11DcLossDb = pe.dcLossDb;
        m_correction.s11LossDb = pe.lossDb;
        m_correction.s11LossFreq = pe.lossFreq;
        m_peS11Delay->setValue(pe.delay);
        m_peS11Len->setValue(pe.delay / 2.0 * SPEED_OF_LIGHT * vf);
        m_peS11DcLoss->setValue(pe.dcLossDb);
        m_peS11Loss->setValue(pe.lossDb);
        m_peS11LossFreq->setValue(pe.lossFreq);
    }
    m_updatingPe = false;
    updatePaneData();
}

void MainWindow::resetPortExtension()
{
    m_correction = Correction();
    m_updatingPe = true;
    for (QDoubleSpinBox *sp : {m_peS11Delay, m_peS11Len, m_peS11DcLoss, m_peS11Loss, m_peS11LossFreq,
                               m_peS22Delay, m_peS22Len, m_peS22DcLoss, m_peS22Loss, m_peS22LossFreq,
                               m_peS21Delay, m_peS21Offset, m_peS12Delay, m_peS12Offset})
        sp->setValue(0);
    m_updatingPe = false;
    updatePaneData();
}

void MainWindow::syncPortExtensionWidgets()
{
    if (!m_peS11Delay)
        return;
    m_updatingPe = true;
    m_peS11Delay->setValue(m_correction.s11Delay);
    m_peS11DcLoss->setValue(m_correction.s11DcLossDb);
    m_peS11Loss->setValue(m_correction.s11LossDb);
    m_peS11LossFreq->setValue(m_correction.s11LossFreq);
    m_peS22Delay->setValue(m_correction.s22Delay);
    m_peS22DcLoss->setValue(m_correction.s22DcLossDb);
    m_peS22Loss->setValue(m_correction.s22LossDb);
    m_peS22LossFreq->setValue(m_correction.s22LossFreq);
    m_peS21Delay->setValue(m_correction.s21Delay);
    m_peS21Offset->setValue(m_correction.s21OffsetDb);
    m_peS12Delay->setValue(m_correction.s12Delay);
    m_peS12Offset->setValue(m_correction.s12OffsetDb);
    const double vf = std::max(0.1, m_peVf->value());
    m_peS11Len->setValue(m_correction.s11Delay / 2.0 * SPEED_OF_LIGHT * vf);
    m_peS22Len->setValue(m_correction.s22Delay / 2.0 * SPEED_OF_LIGHT * vf);
    m_updatingPe = false;
}

void MainWindow::applyPortExtensionFromWidgets()
{
    if (m_updatingPe)
        return;
    m_correction.s11Delay = m_peS11Delay->value();
    m_correction.s11DcLossDb = m_peS11DcLoss->value();
    m_correction.s11LossDb = m_peS11Loss->value();
    m_correction.s11LossFreq = m_peS11LossFreq->value();
    m_correction.s22Delay = m_peS22Delay->value();
    m_correction.s22DcLossDb = m_peS22DcLoss->value();
    m_correction.s22LossDb = m_peS22Loss->value();
    m_correction.s22LossFreq = m_peS22LossFreq->value();
    m_correction.s21Delay = m_peS21Delay->value();
    m_correction.s21OffsetDb = m_peS21Offset->value();
    m_correction.s12Delay = m_peS12Delay->value();
    m_correction.s12OffsetDb = m_peS12Offset->value();
    updatePaneData();
}

// Write every complete sweep into the auto-save folder.
void MainWindow::autoSaveSweep()
{
    if (!m_autoSave || m_autoSaveDir.isEmpty() || m_data.isEmpty())
        return;
    const auto frame = exportFrame();
    const auto &d = frame.data;
    if (d.isEmpty()) {
        if (!frame.error.isEmpty())
            logLine(LogLevel::Warn, QStringLiteral("Auto-save skipped: ") + frame.error);
        return;
    }
    const TouchstoneFormat fmt = m_tsFormat ? TouchstoneFormat(m_tsFormat->currentData().toInt()) : TouchstoneFormat::RI;
    const QString prefix = (m_filePrefix && !m_filePrefix->text().trimmed().isEmpty())
                               ? m_filePrefix->text().trimmed()
                               : QStringLiteral("ZeenkoVNA");
    // Reverse capability is not the same as the presence of forward transmission.
    const bool onePort = !frame.channels.transmission && !frame.channels.reverse;
    ++m_autoSaveCount;
    const QString name = QStringLiteral("%1-%2-%3.%4")
                             .arg(prefix,
                                  QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")),
                                  QString::number(m_autoSaveCount),
                                  onePort ? QStringLiteral("s1p") : QStringLiteral("s2p"));
    const QString path = QDir(m_autoSaveDir).filePath(name);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        logLine(LogLevel::Error, QStringLiteral("Auto-save failed: cannot write %1").arg(path));
        return;
    }
    const bool reverse = frame.channels.reverse;
    const QByteArray bytes = (onePort ? touchstoneS1P(d, frame.reference, fmt, frame.metadata)
                                     : touchstoneS2P(d, frame.reference, fmt, frame.metadata, reverse)).toUtf8();
    if (f.write(bytes) != bytes.size() || !f.commit())
        logLine(LogLevel::Error, QStringLiteral("Auto-save failed: %1 (%2)").arg(path, f.errorString()));
    else
        notifySaved(path);
}

static bool saveTextFile(QWidget *parent, const QString &path, const QString &text, const QString &title)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(parent, title, f.errorString());
        return false;
    }
    const QByteArray bytes = text.toUtf8();
    if (f.write(bytes) != bytes.size()) {
        QMessageBox::warning(parent, title, f.errorString());
        return false;
    }
    if (!f.commit()) {
        QMessageBox::warning(parent, title, f.errorString());
        return false;
    }
    return true;
}

void MainWindow::saveS1P()
{
    const auto frame = exportFrame();
    if (frame.data.isEmpty()) {
        if (!frame.error.isEmpty())
            QMessageBox::warning(this, trx(QStringLiteral("Save S1P")), trx(frame.error));
        return;
    }
    const TouchstoneFormat fmt = m_tsFormat ? TouchstoneFormat(m_tsFormat->currentData().toInt()) : TouchstoneFormat::RI;
    const QString prefix = (m_filePrefix && !m_filePrefix->text().trimmed().isEmpty())
                               ? m_filePrefix->text().trimmed() : QStringLiteral("ZeenkoVNA");
    const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Save S1P")), prefix + QStringLiteral(".s1p"),
                                                       QStringLiteral("Touchstone (*.s1p)"));
    if (path.isEmpty())
        return;
    if (saveTextFile(this, path, touchstoneS1P(frame.data, frame.reference, fmt, frame.metadata), QStringLiteral("Save S1P")))
        notifySaved(path);
}

void MainWindow::saveS2P()
{
    const auto frame = exportFrame();
    if (frame.data.isEmpty()) {
        if (!frame.error.isEmpty())
            QMessageBox::warning(this, trx(QStringLiteral("Save S2P")), trx(frame.error));
        return;
    }
    if (!frame.channels.transmission) {
        QMessageBox::warning(this, trx(QStringLiteral("Save S2P")),
                             trx(QStringLiteral("Transmission data is not available for this sweep.")));
        return;
    }
    const TouchstoneFormat fmt = m_tsFormat ? TouchstoneFormat(m_tsFormat->currentData().toInt()) : TouchstoneFormat::RI;
    const QString prefix = (m_filePrefix && !m_filePrefix->text().trimmed().isEmpty())
                               ? m_filePrefix->text().trimmed() : QStringLiteral("ZeenkoVNA");
    const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Save S2P")), prefix + QStringLiteral(".s2p"),
                                                       QStringLiteral("Touchstone (*.s2p)"));
    if (path.isEmpty())
        return;
    if (saveTextFile(this, path, touchstoneS2P(frame.data, frame.reference, fmt, frame.metadata, frame.channels.reverse), QStringLiteral("Save S2P")))
        notifySaved(path);
}

void MainWindow::saveCsv()
{
    const auto frame = exportFrame();
    if (frame.data.isEmpty()) {
        if (!frame.error.isEmpty())
            QMessageBox::warning(this, trx(QStringLiteral("Save CSV")), trx(frame.error));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, trx(QStringLiteral("Save CSV")), QStringLiteral("trace.csv"),
                                                       QStringLiteral("CSV (*.csv)"));
    if (path.isEmpty())
        return;
    if (saveTextFile(this, path, csvExport(frame.data, frame.channels.reverse), QStringLiteral("Save CSV")))
        notifySaved(path);
}

void MainWindow::placeMarker(int idx)
{
    if (idx < 0 || idx >= m_data.size())
        return;
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
        m_activeMarker = 0;
    MarkerState &m = m_markers[m_activeMarker];
    m.enabled = true;
    m.freqHz = m_data[idx].freqHz;
    m.tdrSeconds = -1;
    m.tracking = -1;
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

// The trace a marker searches/tracks on (falls back to the first trace).
static int markerTraceIndex(const QVector<TraceSpec> &traces, const MarkerState &m)
{
    return (m.trace >= 0 && m.trace < traces.size()) ? m.trace : 0;
}

void MainWindow::selectMarker(int index)
{
    if (index < 0 || index >= m_markers.size())
        return;
    m_activeMarker = index;
    MarkerState &m = m_markers[index];
    if (!m.enabled) {
        m.enabled = true;
        const QVector<SweepPoint> data = displayData();
        if (m.freqHz <= 0 && !data.isEmpty())
            m.freqHz = data[data.size() / 2].freqHz;
    }
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

// Turn one marker on/off without going through the 启用 checkbox (double-click on M1..M8).
void MainWindow::setMarkerEnabled(int index, bool on)
{
    if (index < 0 || index >= m_markers.size())
        return;
    MarkerState &m = m_markers[index];
    if (m.enabled == on) {
        syncMarkerControls();
        return;
    }
    m.enabled = on;
    if (on) {
        const QVector<SweepPoint> data = displayData();
        if (m.freqHz <= 0 && !data.isEmpty())
            m.freqHz = data[data.size() / 2].freqHz;
    } else if (m_deltaRef == index) {
        m_deltaRef = -1;
        if (m_deltaButton) {
            const QSignalBlocker b(m_deltaButton);
            m_deltaButton->setChecked(false);
        }
    }
    m_activeMarker = index;
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::toggleMarkerEnabled(int index)
{
    if (index < 0 || index >= m_markers.size())
        return;
    setMarkerEnabled(index, !m_markers[index].enabled);
}

void MainWindow::syncMarkerControls()
{
    const bool valid = m_activeMarker >= 0 && m_activeMarker < m_markers.size();
    for (int i = 0; i < m_markerButtons.size(); ++i) {
        QToolButton *b = m_markerButtons[i];
        const bool on = (i == m_deltaRef);
        const QString label = on ? QStringLiteral("Δ%1").arg(i + 1) : QStringLiteral("M%1").arg(i + 1);
        if (b->text() != label)
            b->setText(label);
        if (b->isChecked() != (valid && i == m_activeMarker))
            b->setChecked(valid && i == m_activeMarker);
        const bool enabled = (i < m_markers.size()) && m_markers[i].enabled;
        const QString sheet = enabled ? QString() : QStringLiteral("color:#707078;");
        if (b->styleSheet() != sheet)
            b->setStyleSheet(sheet);
    }

    // "Search on" list: one entry per trace that is assigned to a chart.
    if (m_markerTraceCombo) {
        QStringList want;
        QVector<int> ids;
        for (int ti = 0; ti < m_traces.size(); ++ti) {
            if (m_traces[ti].chart < 0)
                continue;
            ids << ti;
            want << QStringLiteral("TR%1 %2 %3")
                        .arg(ti + 1)
                        .arg(channelLabel(m_traces[ti].channel))
                        .arg(formatDef(m_traces[ti].fmt).label);
        }
        bool same = (m_markerTraceCombo->count() == want.size());
        for (int i = 0; same && i < want.size(); ++i)
            same = (m_markerTraceCombo->itemText(i) == want[i]) && (m_markerTraceCombo->itemData(i).toInt() == ids[i]);
        if (!same) {
            const QSignalBlocker b(m_markerTraceCombo);
            m_markerTraceCombo->clear();
            for (int i = 0; i < want.size(); ++i)
                m_markerTraceCombo->addItem(want[i], ids[i]);
        }
        if (valid) {
            int idx = m_markerTraceCombo->findData(m_markers[m_activeMarker].trace);
            if (idx < 0 && m_markerTraceCombo->count() > 0) {
                m_markers[m_activeMarker].trace = m_markerTraceCombo->itemData(0).toInt();
                idx = 0;
            }
            if (idx >= 0 && m_markerTraceCombo->currentIndex() != idx) {
                const QSignalBlocker b(m_markerTraceCombo);
                m_markerTraceCombo->setCurrentIndex(idx);
            }
        }
    }
    if (!valid)
        return;

    const MarkerState &m = m_markers[m_activeMarker];
    {
        const QSignalBlocker b(m_markerEnabled);
        m_markerEnabled->setChecked(m.enabled);
    }
    {
        int ti = m_trackingCombo->findData(m.tracking);
        if (ti < 0)
            ti = 0;
        if (m_trackingCombo->currentIndex() != ti) {
            const QSignalBlocker b(m_trackingCombo);
            m_trackingCombo->setCurrentIndex(ti);
        }
    }
    if (m_markerGroupCombo) {
        const int gi = m_markerGroupCombo->findData(m.group);
        if (gi >= 0 && m_markerGroupCombo->currentIndex() != gi) {
            const QSignalBlocker b(m_markerGroupCombo);
            m_markerGroupCombo->setCurrentIndex(gi);
        }
    }
    {
        const QSignalBlocker b(m_deltaButton);
        m_deltaButton->setChecked(m_deltaRef == m_activeMarker);
    }
    if (m_markerFreqEdit && !m_markerFreqEdit->hasFocus())
        m_markerFreqEdit->setText(m.enabled ? fmtHz(m.freqHz) : QString());
}

void MainWindow::applyMarkerFrequency()
{
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size() || !m_markerFreqEdit)
        return;
    const QString text = m_markerFreqEdit->text().trimmed();
    if (text.isEmpty()) {
        syncMarkerControls();
        return;
    }
    bool ok = false;
    double hz = 0;
    // Bare numbers are MHz (WebVNA FreqInput); a unit suffix selects the unit explicitly.
    const bool hasUnit = std::any_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.isLetter() && c != QLatin1Char('e') && c != QLatin1Char('E');
    });
    if (hasUnit)
        hz = parseHz(text, &ok);
    else
        hz = text.toDouble(&ok) * 1e6;
    if (!ok) {
        syncMarkerControls();
        return;
    }
    MarkerState &m = m_markers[m_activeMarker];
    m.enabled = true;
    m.freqHz = hz;
    m.tdrSeconds = -1;
    m.tracking = -1;
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::stepMarker(int dir)
{
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
        return;
    const QVector<SweepPoint> data = displayData();
    if (data.isEmpty())
        return;
    MarkerState &m = m_markers[m_activeMarker];
    if (tdrMarkersActive()) {
        const auto options = currentTdrOptions();
        const auto tdr = computeTdrResult(data, options);
        if (tdr.points.isEmpty()) return;
        const int index = m.tdrSeconds >= 0
            ? tdrIndexAtDelay(options, m.tdrSeconds, tdr.df, int(tdr.points.size()))
            : tdrPointForDataIndex(options, nearestIndex(data, m.freqHz), int(data.size()), int(tdr.points.size()));
        if (index >= 0) placeTdrPeak(tdr, index + dir);
        return;
    }
    const int i = nearestIndex(data, m.freqHz) + dir;
    if (i < 0 || i >= data.size())
        return;
    m.enabled = true;
    m.freqHz = data[i].freqHz;
    m.tdrSeconds = -1;
    m.tracking = -1;
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::markerOperation(int kind)
{
    if (kind == 5) {   // Zoom to every enabled marker
        QVector<double> freqs;
        for (const MarkerState &mk : m_markers)
            if (mk.enabled)
                freqs << mk.freqHz;
        if (freqs.size() < 2)
            return;
        std::sort(freqs.begin(), freqs.end());
        if (!(freqs.last() > freqs.first()))
            return;
        setStimulusRange(freqs.first() / 1e6, freqs.last() / 1e6);
        if (m_dev && m_dev->isOpen() && !m_continuous)
            runSweep();
        return;
    }
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
        return;
    const MarkerState &m = m_markers[m_activeMarker];
    if (!m.enabled)
        return;
    const QVector<SweepPoint> data = displayData();
    if (data.isEmpty())
        return;
    const double f = m.freqHz;
    const double startHz = m_startSpin->value() * 1e6;
    const double stopHz = m_stopSpin->value() * 1e6;
    bool resize = false;
    switch (kind) {
    case 0:  // →Start
        setStimulusRange(f / 1e6, std::max(stopHz, f + 1e3) / 1e6);
        resize = true;
        break;
    case 1:  // →Stop
        setStimulusRange(std::min(startHz, f - 1e3) / 1e6, f / 1e6);
        resize = true;
        break;
    case 2: {  // →Center
        const double span = std::max(1e3, stopHz - startHz);
        setStimulusRange(std::max(10e3, f - span / 2.0) / 1e6, (f + span / 2.0) / 1e6);
        resize = true;
        break;
    }
    case 3: {  // →Span (to the Δ reference, else around the centre)
        const double refHz = (m_deltaRef >= 0 && m_deltaRef < m_markers.size() && m_markers[m_deltaRef].enabled)
                                 ? m_markers[m_deltaRef].freqHz
                                 : (startHz + stopHz) / 2.0;
        const double a = std::min(f, refHz), b = std::max(f, refHz);
        if (b - a > 0) {
            setStimulusRange(a / 1e6, b / 1e6);
            resize = true;
        }
        break;
    }
    case 4: {  // →E-delay: add the group delay at the marker to the electrical delay
        const int ti = markerTraceIndex(m_traces, m);
        const int channel = m_traces[ti].channel;
        const QVector<SweepPoint> traceData = smoothSweep(data, m_traces[ti].smoothing);
        const QVector<double> gd = (channel < 2)
            ? groupDelay(traceData, channel == 0)
            : traceValues(traceData, channel, Format::Delay);
        const int i = nearestIndex(data, f);
        const double d = (i >= 0 && i < gd.size() && std::isfinite(gd[i])) ? gd[i] : 0.0;
        m_updatingPe = true;
        switch (channel) {
        case 0:
            m_correction.s11Delay += d;
            m_peS11Delay->setValue(m_correction.s11Delay);
            break;
        case 1:
            m_correction.s21Delay += d;
            m_peS21Delay->setValue(m_correction.s21Delay);
            break;
        case 2:
            m_correction.s12Delay += d;
            m_peS12Delay->setValue(m_correction.s12Delay);
            break;
        default:
            m_correction.s22Delay += d;
            m_peS22Delay->setValue(m_correction.s22Delay);
            break;
        }
        m_updatingPe = false;
        syncPortExtensionWidgets();
        updatePaneData();
        break;
    }
    default:
        break;
    }
    if (resize && m_dev && m_dev->isOpen() && !m_continuous)
        runSweep();
}

void MainWindow::searchMarker()
{
    const QVector<SweepPoint> data = displayData();
    if (data.isEmpty())
        return;
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
        m_activeMarker = 0;
    MarkerState &m = m_markers[m_activeMarker];
    const SearchMode mode = SearchMode(m_searchCombo->currentData().toInt());
    const int ti = markerTraceIndex(m_traces, m);
    const bool classic = classicSearchMode(mode);
    int found = -1;
    double foundHz = m.freqHz;
    double foundDelay = -1;
    bool foundByHz = false;
    if (tdrMarkersActive() && classic) {
        const TdrMarkerFrame tdr = makeTdrMarkerFrame(data, currentTdrOptions());
        if (tdr.valid) {
            const int from = tdr.valueIndexForData(trackingStartIndex(data, m.freqHz, mode));
            const int valueIndex = searchIndex(tdr.values, mode, from);
            if (valueIndex >= 0) {
                found = tdr.dataIndexForValue(valueIndex);
                foundDelay = tdr.points[tdr.offset + valueIndex].t;
            }
        }
    }
    if (found < 0) {
        Format fmt = m_traces[ti].fmt;
        if (formatDef(fmt).circular)
            fmt = Format::LogMag;
        const QVector<SweepPoint> trace = smoothSweep(data, m_traces[ti].smoothing);
        const TraceSpec &spec = m_traces[ti];
        const QVector<SweepPoint> *memory = spec.memory >= 0 && spec.memory < m_memories.size()
            ? &m_memories[spec.memory] : nullptr;
        if (mode == SearchMode::BandwidthLower || mode == SearchMode::BandwidthUpper) {
            const QVector<double> v = processedTraceValues(data, spec.channel, fmt, spec.smoothing, spec.math,
                                                           memory, &spec.mathPipeline);
            const double drop = m_searchBwLevel ? m_searchBwLevel->value() : 3.0;
            const BandwidthCrossings bw = bandwidthCrossings(v, trace, m_traces[ti].fmt == Format::Swr, drop);
            if (bw.ok) {
                foundByHz = true;
                foundHz = mode == SearchMode::BandwidthLower ? bw.lowerHz : bw.upperHz;
            }
        } else if (mode == SearchMode::Resonance) {
            const double f = resonanceFrequency(trace, m_traces[ti].channel, m.freqHz);
            if (f > 0) {
                foundByHz = true;
                foundHz = f;
            }
        } else {
            const QVector<double> v = processedTraceValues(data, spec.channel, fmt, spec.smoothing, spec.math,
                                                           memory, &spec.mathPipeline);
            const double target = m_searchTarget ? m_searchTarget->value() : 0.0;
            found = searchIndex(v, mode, trackingStartIndex(data, m.freqHz, mode), target);
            if (found >= 0 && found < data.size()) {
                foundByHz = true;
                foundHz = data[found].freqHz;
            }
        }
    }
    if (!foundByHz && found >= 0 && found < data.size())
        foundHz = data[found].freqHz;
    m.enabled = true;
    if (foundByHz || (found >= 0 && found < data.size())) {
        m.freqHz = foundHz;
        m.tdrSeconds = foundDelay;
    }
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::toggleDelta(bool on)
{
    m_deltaRef = on ? m_activeMarker : -1;
    updateMarkerTable();
    syncMarkerControls();
}

void MainWindow::clearMarkers()
{
    for (MarkerState &m : m_markers)
        m.enabled = false;
    m_deltaRef = -1;
    {
        const QSignalBlocker b(m_deltaButton);
        m_deltaButton->setChecked(false);
    }
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::onMarkerRow(int row, int)
{
    if (row < 0 || row >= m_rowToMarker.size())
        return;
    selectMarker(m_rowToMarker[row]);
}

void MainWindow::propagateMarkerGroup(int sourceIndex)
{
    if (sourceIndex < 0 || sourceIndex >= m_markers.size())
        return;
    const int group = m_markers[sourceIndex].group;
    if (group < 0)
        return;
    const double hz = m_markers[sourceIndex].freqHz;
    for (int i = 0; i < m_markers.size(); ++i)
        if (i != sourceIndex && m_markers[i].enabled && m_markers[i].group == group) {
            m_markers[i].freqHz = hz;
            m_markers[i].tdrSeconds = m_markers[sourceIndex].tdrSeconds;
        }
}

void MainWindow::showPeakTable()
{
    if (tdrMarkersActive()) {
        showTimePeaks();
        return;
    }
    if (m_data.isEmpty())
        return;
    const int ti = markerTraceIndex(m_traces,
        (m_activeMarker >= 0 && m_activeMarker < m_markers.size()) ? m_markers[m_activeMarker] : MarkerState{});
    if (ti < 0 || ti >= m_traces.size())
        return;
    const TraceSpec &spec = m_traces[ti];
    Format fmt = spec.fmt;
    if (formatDef(fmt).circular)
        fmt = Format::LogMag;
    const QVector<SweepPoint> data = displayData();
    if (data.isEmpty() || !MeasuredChannels{m_dataHasTransmission, m_dataHasReverse}.has(spec.channel))
        return;
    const auto segments = m_dataSegments;
    const QVector<SweepPoint> *memory = spec.memory >= 0 && spec.memory < m_memories.size()
        ? &m_memories[spec.memory] : nullptr;
    const QVector<double> values = processedTraceValues(data, spec.channel, fmt, spec.smoothing,
                                                        spec.math, memory, &spec.mathPipeline);
    double initialThreshold = -40.0;
    if (fmt == Format::Swr)
        initialThreshold = 2.0;
    else if (fmt == Format::Linear || fmt == Format::Real || fmt == Format::Imag
             || fmt == Format::ReturnLoss || fmt == Format::MismatchLoss)
        initialThreshold = 0.0;

    QDialog dlg(this);
    dlg.setWindowTitle(trx(QStringLiteral("Peak table")));
    auto *layout = new QVBoxLayout(&dlg);
    auto *controls = new QHBoxLayout();
    controls->addWidget(new QLabel(trx(QStringLiteral("Threshold")), &dlg));
    auto *threshold = new QDoubleSpinBox(&dlg);
    threshold->setRange(-1e9, 1e9);
    threshold->setDecimals(4);
    threshold->setValue(initialThreshold);
    controls->addWidget(threshold);
    auto *countLabel = new QLabel(&dlg);
    controls->addWidget(countLabel, 1);
    layout->addLayout(controls);
    auto *table = new QTableWidget(&dlg);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({trx(QStringLiteral("Frequency")),
                                      trx(QStringLiteral("Value")),
                                      trx(QStringLiteral("Trace"))});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table);
    auto *close = new QPushButton(trx(QStringLiteral("Close")), &dlg);
    layout->addWidget(close);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);

    QVector<Peak> peaks;
    const auto refresh = [&] {
        peaks = findPeaks(values, data, threshold->value(), 256, segments);
        table->setRowCount(peaks.size());
        for (int row = 0; row < peaks.size(); ++row) {
            const Peak &peak = peaks.at(row);
            table->setItem(row, 0, new QTableWidgetItem(fmtHz(peak.freqHz)));
            table->setItem(row, 1, new QTableWidgetItem(markerValueText(fmt, peak.value)));
            table->setItem(row, 2, new QTableWidgetItem(QStringLiteral("TR%1 %2")
                .arg(ti + 1).arg(channelLabel(spec.channel))));
        }
        countLabel->setText(trArgs(QStringLiteral("{0} peaks"), {QString::number(peaks.size())}));
    };
    connect(threshold, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dlg,
            [&](double) { refresh(); });
    connect(table, &QTableWidget::cellDoubleClicked, &dlg, [&](int row, int) {
        if (row < 0 || row >= peaks.size())
            return;
        const double hz = peaks.at(row).freqHz;
        if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
            m_activeMarker = 0;
        MarkerState &marker = m_markers[m_activeMarker];
        marker.enabled = true;
        marker.freqHz = hz;
        marker.tdrSeconds = -1;
        marker.trace = ti;
        marker.tracking = -1;
        propagateMarkerGroup(m_activeMarker);
        updateMarkerTable();
        syncMarkerLines();
        syncMarkerControls();
    });
    refresh();
    dlg.resize(520, 360);
    dlg.exec();
}

void MainWindow::onMarkerDragged(int index)
{
    if (index < 0 || index >= m_data.size())
        return;
    if (m_activeMarker < 0 || m_activeMarker >= m_markers.size())
        return;
    m_markers[m_activeMarker].enabled = true;
    m_markers[m_activeMarker].freqHz = m_data[index].freqHz;
    m_markers[m_activeMarker].tdrSeconds = -1;
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::addMarkerAt(double freqHz)
{
    int target = -1;
    for (int i = 0; i < m_markers.size(); ++i) {
        if (!m_markers[i].enabled) {
            target = i;
            break;
        }
    }
    if (target < 0)
        return;
    m_markers[target].enabled = true;
    m_markers[target].freqHz = freqHz;
    m_markers[target].tdrSeconds = -1;
    m_activeMarker = target;
    propagateMarkerGroup(target);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::deleteMarker(int number)
{
    const int idx = number - 1;
    if (idx < 0 || idx >= m_markers.size())
        return;
    m_markers[idx].enabled = false;
    if (m_deltaRef == idx) {
        m_deltaRef = -1;
        QSignalBlocker b(m_deltaButton);
        m_deltaButton->setChecked(false);
    }
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}

void MainWindow::onMarkerContextMenu(const QPoint &globalPos, int index, int markerNumber)
{
    QMenu menu(this);
    QAction *addAct = menu.addAction(QStringLiteral("Add marker"));
    QAction *delAct = nullptr;
    if (markerNumber >= 1)
        delAct = menu.addAction(trArgs(QStringLiteral("Delete M{0}"), {QString::number(markerNumber)}));
    QAction *chosen = menu.exec(globalPos);
    if (chosen == addAct) {
        const double f = (index >= 0 && index < m_data.size()) ? m_data[index].freqHz : 0.0;
        addMarkerAt(f);
    } else if (chosen == delAct && markerNumber >= 1) {
        deleteMarker(markerNumber);
    }
}

void MainWindow::onMarkerTableContextMenu(const QPoint &pos)
{
    const QModelIndex idx = m_markerTable->indexAt(pos);
    int markerNumber = -1;
    if (idx.isValid()) {
        const int row = idx.row();
        if (row >= 0 && row < m_rowToMarker.size())
            markerNumber = m_rowToMarker[row] + 1;
    }
    QMenu menu(this);
    QAction *addAct = menu.addAction(QStringLiteral("Add marker"));
    QAction *delAct = nullptr;
    if (markerNumber >= 1)
        delAct = menu.addAction(trArgs(QStringLiteral("Delete M{0}"), {QString::number(markerNumber)}));
    QAction *chosen = menu.exec(m_markerTable->viewport()->mapToGlobal(pos));
    if (chosen == addAct) {
        const QVector<SweepPoint> data = displayData();
        const double f = data.isEmpty() ? 0.0 : data[data.size() / 2].freqHz;
        addMarkerAt(f);
    } else if (chosen == delAct && markerNumber >= 1) {
        deleteMarker(markerNumber);
    }
}

Format MainWindow::currentFormat() const
{
    if (m_activeTrace >= 0 && m_activeTrace < m_traces.size())
        return m_traces[m_activeTrace].fmt;
    return Format::LogMag;
}

void MainWindow::updateMarkers()
{
    updateMarkers(displayData());
}

void MainWindow::updateMarkers(const QVector<SweepPoint> &data)
{
    if (!data.isEmpty()) {
        const double f0 = data.first().freqHz;
        const double f1 = data.last().freqHz;
        // In TDR mode markers track/search the transformed positive-time response, not the
        // frequency-domain trace. One transform per sweep is shared by all tracked markers; if
        // none is tracking, the table's own transform is the only one needed.
        bool anyTracking = false;
        for (const MarkerState &m : m_markers)
            if (m.enabled && m.tracking >= 0) { anyTracking = true; break; }
        const TdrMarkerFrame tdr = (tdrMarkersActive() && anyTracking)
            ? makeTdrMarkerFrame(data, currentTdrOptions()) : TdrMarkerFrame();
        // Per-trace value arrays are built lazily, once per sweep.
        QVector<QVector<double>> cache(m_traces.size());
        QVector<bool> cached(m_traces.size(), false);
        for (MarkerState &m : m_markers) {
            if (!m.enabled)
                continue;
            if (!(m.freqHz >= f0 && m.freqHz <= f1))
                m.freqHz = data[data.size() / 2].freqHz;
            if (m.tracking < 0)
                continue;
            m.tdrSeconds = -1;
            // Tracked marker: re-run the search after every sweep (WebVNA controller.updateMarkers).
            const SearchMode mode = SearchMode(m.tracking);
            const int from = trackingStartIndex(data, m.freqHz, mode);
            const int ti = markerTraceIndex(m_traces, m);
            if (tdr.valid && classicSearchMode(mode)) {
                const int valueIndex = searchIndex(tdr.values, mode, tdr.valueIndexForData(from));
                if (valueIndex >= 0) {
                    const int i = tdr.dataIndexForValue(valueIndex);
                    m.tdrSeconds = tdr.points[tdr.offset + valueIndex].t;
                    if (i >= 0 && i < data.size())
                        m.freqHz = data[i].freqHz;
                }
                continue;
            }
            if (mode == SearchMode::BandwidthLower || mode == SearchMode::BandwidthUpper) {
                if (!cached[ti]) {
                    Format fmt = m_traces[ti].fmt;
                    if (formatDef(fmt).circular)
                        fmt = Format::LogMag;
                    const TraceSpec &spec = m_traces[ti];
                    cache[ti] = processedTraceValues(data, spec.channel, fmt, spec.smoothing, spec.math,
                        spec.memory >= 0 && spec.memory < m_memories.size() ? &m_memories[spec.memory] : nullptr,
                        &spec.mathPipeline);
                    cached[ti] = true;
                }
                const double drop = m_searchBwLevel ? m_searchBwLevel->value() : 3.0;
                const BandwidthCrossings bw = bandwidthCrossings(cache[ti], data,
                                                                 m_traces[ti].fmt == Format::Swr, drop);
                if (bw.ok)
                    m.freqHz = mode == SearchMode::BandwidthLower ? bw.lowerHz : bw.upperHz;
                continue;
            }
            if (mode == SearchMode::Resonance) {
                const double f = resonanceFrequency(smoothSweep(data, m_traces[ti].smoothing),
                                                    m_traces[ti].channel, m.freqHz);
                if (f > 0)
                    m.freqHz = f;
                continue;
            }
            if (!cached[ti]) {
                Format fmt = m_traces[ti].fmt;
                if (formatDef(fmt).circular)
                    fmt = Format::LogMag;
                const TraceSpec &spec = m_traces[ti];
                cache[ti] = processedTraceValues(data, spec.channel, fmt, spec.smoothing, spec.math,
                    spec.memory >= 0 && spec.memory < m_memories.size() ? &m_memories[spec.memory] : nullptr,
                    &spec.mathPipeline);
                cached[ti] = true;
            }
            const double target = m_searchTarget ? m_searchTarget->value() : 0.0;
            const int i = searchIndex(cache[ti], mode, from, target);
            if (i >= 0 && i < data.size())
                m.freqHz = data[i].freqHz;
        }
    }
    for (int group = 0; group < 4; ++group) {
        int reference = -1;
        for (int i = 0; i < m_markers.size(); ++i) {
            if (m_markers[i].enabled && m_markers[i].group == group && m_markers[i].tracking >= 0) {
                reference = i;
                break;
            }
        }
        if (reference >= 0) {
            propagateMarkerGroup(reference);
            continue;
        }
        if (m_activeMarker >= 0 && m_activeMarker < m_markers.size()
            && m_markers[m_activeMarker].enabled && m_markers[m_activeMarker].group == group)
            reference = m_activeMarker;
        else {
            for (int i = 0; i < m_markers.size(); ++i) {
                if (m_markers[i].enabled && m_markers[i].group == group) {
                    reference = i;
                    break;
                }
            }
        }
        if (reference >= 0)
            propagateMarkerGroup(reference);
    }
    updateMarkerTable(data);
    syncMarkerLines(data);
    syncMarkerControls();
}

void MainWindow::syncMarkerLines()
{
    syncMarkerLines(m_data);
}

void MainWindow::syncMarkerLines(const QVector<SweepPoint> &data)
{
    QVector<MarkerMark> marks;
    int activeNumber = 0;
    if (!data.isEmpty()) {
        for (int i = 0; i < m_markers.size(); ++i) {
            if (!m_markers[i].enabled)
                continue;
            MarkerMark mm;
            mm.number = i + 1;
            mm.index = nearestIndex(data, m_markers[i].freqHz);
            mm.tdrSeconds = m_markers[i].tdrSeconds;
            mm.delta = (i == m_deltaRef);
            marks << mm;
        }
        if (m_activeMarker >= 0 && m_activeMarker < m_markers.size() && m_markers[m_activeMarker].enabled)
            activeNumber = m_activeMarker + 1;
    }
    for (ChartPane *p : m_panes)
        p->setMarkers(marks, activeNumber);
}

void MainWindow::updateMarkerDetail(const QVector<SweepPoint> &data)
{
    if (!m_markerDetailTable || !m_markerDetailChannel || !m_markerDetailTitle
        || !m_markerDetailDelta || !m_markerDetailToggle)
        return;

    const bool valid = !data.isEmpty() && m_activeMarker >= 0
                       && m_activeMarker < m_markers.size() && m_markers[m_activeMarker].enabled;
    if (!valid) {
        m_markerDetailTable->setRowCount(0);
        m_markerDetailTable->setVisible(false);
        m_markerDetailTitle->clear();
        m_markerDetailDelta->clear();
        m_markerDetailToggle->setEnabled(false);
        m_markerDetailChannel->setEnabled(false);
        m_markerDetailChannel->setVisible(true);
        return;
    }

    const MarkerState &marker = m_markers[m_activeMarker];
    const int markerChannel = (marker.trace >= 0 && marker.trace < m_traces.size())
                                  ? m_traces[marker.trace].channel : 0;
    if (m_markerDetailMarker != m_activeMarker || m_markerDetailTrace != marker.trace)
        m_markerDetailManualChannel = false;
    m_markerDetailMarker = m_activeMarker;
    m_markerDetailTrace = marker.trace;
    int channel = m_markerDetailManualChannel ? m_markerDetailChannel->currentData().toInt()
                                              : markerChannel;
    channel = qBound(0, channel, 3);
    // A missing reverse measurement is not a zero-valued S-parameter. Never present
    // S12/S22 derived impedance or SWR when this sweep did not acquire those channels.
    const auto channelAvailable = [this](int c) {
        return c == 0 || (c == 1 && m_dataHasTransmission) || (c >= 2 && m_dataHasReverse);
    };
    if (!channelAvailable(channel)) {
        channel = channelAvailable(markerChannel) ? markerChannel : 0;
        m_markerDetailManualChannel = false;
    }
    {
        const QSignalBlocker b(m_markerDetailChannel);
        for (int c = 1; c <= 3; ++c) {
            const int pos = m_markerDetailChannel->findData(c);
            if (pos >= 0)
                m_markerDetailChannel->setItemData(pos, channelAvailable(c) ? QVariant(Qt::ItemIsSelectable | Qt::ItemIsEnabled) : QVariant(0), Qt::UserRole - 1);
        }
        const int ci = m_markerDetailChannel->findData(channel);
        if (ci >= 0)
            m_markerDetailChannel->setCurrentIndex(ci);
    }

    const TdrMarkerFrame tdr = tdrMarkersActive()
        ? makeTdrMarkerFrame(data, currentTdrOptions()) : TdrMarkerFrame();
    const bool useTdr = tdr.valid;
    m_markerDetailChannel->setVisible(!useTdr);
    m_markerDetailChannel->setEnabled(!useTdr);
    m_markerDetailToggle->setEnabled(true);

    const int idx = nearestIndex(data, marker.freqHz);
    if (idx < 0 || idx >= data.size())
        return;

    const bool refEnabled = m_deltaRef >= 0 && m_deltaRef < m_markers.size()
                            && m_markers[m_deltaRef].enabled;
    const bool deltaOn = refEnabled;
    const bool isRef = deltaOn && m_deltaRef == m_activeMarker;
    const int refIdx = (deltaOn && !isRef)
                           ? nearestIndex(data, m_markers[m_deltaRef].freqHz) : idx;

    QString titleValue;
    if (useTdr) {
        const int pidx = tdr.pointForData(idx, marker.tdrSeconds);
        if (pidx >= 0 && pidx < tdr.points.size()) {
            const TdrPoint &tp = tdr.points.at(pidx);
            titleValue = tdr.options.xAxis == 0 ? si(tp.t, QStringLiteral("s"))
                                                : si(tp.dist, QStringLiteral("m"));
        }
    } else {
        titleValue = fmtHz(data[idx].freqHz);
    }
    m_markerDetailTitle->setText(QStringLiteral("M%1 · %2").arg(m_activeMarker + 1).arg(titleValue));
    m_markerDetailDelta->setText(deltaOn ? QStringLiteral("Δ vs M%1").arg(m_deltaRef + 1)
                                         : QString());
    m_markerDetailTable->setHorizontalHeaderLabels(
        {trx(QStringLiteral("Quantity")), trx(QStringLiteral("Value")),
         deltaOn ? QStringLiteral("Δ vs M%1").arg(m_deltaRef + 1) : QString()});
    m_markerDetailTable->setColumnHidden(2, !deltaOn);

    struct Row {
        bool section = false;
        QString label;
        QString value;
        QString delta;
    };
    QVector<Row> rows;
    const QString refText = trx(QStringLiteral("Ref"));
    const auto addSection = [&](const QString &label) {
        rows.push_back({true, trx(label), QString(), QString()});
    };
    const auto addText = [&](const QString &label, const QString &value, const QString &delta) {
        rows.push_back({false, label, value, delta});
    };
    const auto deltaFor = [&](double v, double rv, Format fmt) -> QString {
        if (!deltaOn)
            return QString();
        if (isRef)
            return refText;
        if (!std::isfinite(v) || !std::isfinite(rv))
            return QStringLiteral("—");
        return markerValueText(fmt, v - rv);
    };
    const auto deltaNumber = [&](double v, double rv, const QString &unit) -> QString {
        if (!deltaOn)
            return QString();
        if (isRef)
            return refText;
        if (!std::isfinite(v) || !std::isfinite(rv))
            return QStringLiteral("—");
        return si(v - rv, unit);
    };

    if (useTdr) {
        addSection(QStringLiteral("TDR"));
        const int pidx = tdr.pointForData(idx, marker.tdrSeconds);
        const int rpidx = deltaOn ? tdr.pointForData(refIdx, m_markers[m_deltaRef].tdrSeconds) : pidx;
        if (pidx < 0 || pidx >= tdr.points.size() || rpidx < 0 || rpidx >= tdr.points.size()) {
            addText(trx(QStringLiteral("Response")), QStringLiteral("—"),
                    deltaOn ? (isRef ? refText : QStringLiteral("—")) : QString());
        } else {
            const TdrPoint &ap = tdr.points.at(pidx);
            const TdrPoint &rp = tdr.points.at(rpidx);
            addText(trx(QStringLiteral("Distance")), si(ap.dist, QStringLiteral("m")),
                    deltaNumber(ap.dist, rp.dist, QStringLiteral("m")));
            addText(trx(QStringLiteral("Time")), si(ap.t, QStringLiteral("s")),
                    deltaNumber(ap.t, rp.t, QStringLiteral("s")));
            const double av = tdrDisplayValue(ap, tdr.options);
            const double rv = tdrDisplayValue(rp, tdr.options);
            Format responseFormat = Format::Linear;
            QString responseLabel;
            switch (tdr.options.yAxis) {
            case 1:
                responseFormat = Format::LogMag;
                responseLabel = trx(QStringLiteral("Response (dB)"));
                break;
            case 2:
                responseFormat = Format::AbsZ;
                responseLabel = trx(QStringLiteral("Response (Ω)"));
                break;
            default:
                responseFormat = Format::Linear;
                responseLabel = trx(QStringLiteral("Response (ρ)"));
                break;
            }
            addText(responseLabel, markerValueText(responseFormat, av),
                    deltaFor(av, rv, responseFormat));
        }
    } else {
        int smoothing = 1;
        if (marker.trace >= 0 && marker.trace < m_traces.size()
            && m_traces[marker.trace].channel == channel) {
            smoothing = m_traces[marker.trace].smoothing;
        } else {
            for (int ti = 0; ti < m_traces.size(); ++ti) {
                if (m_traces[ti].chart >= 0 && m_traces[ti].channel == channel) {
                    smoothing = m_traces[ti].smoothing;
                    break;
                }
            }
        }
        const QVector<SweepPoint> detailData = smoothSweep(data, smoothing);
        const SweepPoint &pointA = detailData.at(idx);
        const SweepPoint &pointR = detailData.at(refIdx);
        const bool reflection = (channel == 0 || channel == 3);
        const Complex sa = channelValue(pointA, channel);
        const Complex sr = channelValue(pointR, channel);
        const double fa = pointA.freqHz;
        const double fr = pointR.freqHz;
        const QString chan = channelLabel(channel);
        const QVector<double> delays = traceValues(detailData, channel, Format::Delay);
        const double delayA = delays.value(idx, std::numeric_limits<double>::quiet_NaN());
        const double delayR = delays.value(refIdx, std::numeric_limits<double>::quiet_NaN());
        const auto addFmt = [&](const QString &label, Format fmt) {
            const double v = formatValue(fmt, sa, fa, reflection);
            const double rv = formatValue(fmt, sr, fr, reflection);
            addText(trx(label), markerValueText(fmt, v), deltaFor(v, rv, fmt));
        };
        const auto addLC = [&](const QString &label, bool parallel) {
            Format xf, lf, cf;
            if (reflection) {
                if (parallel) { xf = Format::Xp; lf = Format::Lp; cf = Format::Cp; }
                else { xf = Format::X; lf = Format::L; cf = Format::C; }
            } else {
                if (parallel) { xf = Format::TxShuntX; lf = Format::TxShuntL; cf = Format::TxShuntC; }
                else { xf = Format::TxSeriesX; lf = Format::TxSeriesL; cf = Format::TxSeriesC; }
            }
            const double xa = formatValue(xf, sa, fa, reflection);
            const double xr = formatValue(xf, sr, fr, reflection);
            QString value = QStringLiteral("—");
            if (std::isfinite(xa)) {
                const bool inductive = xa >= 0;
                value = markerValueText(inductive ? lf : cf,
                                        formatValue(inductive ? lf : cf, sa, fa, reflection));
            }
            QString delta;
            if (deltaOn) {
                if (isRef) {
                    delta = refText;
                } else if (std::isfinite(xa) && std::isfinite(xr) && ((xa >= 0) == (xr >= 0))) {
                    const Format useFmt = (xa >= 0) ? lf : cf;
                    const double v = formatValue(useFmt, sa, fa, reflection);
                    const double rv = formatValue(useFmt, sr, fr, reflection);
                    delta = deltaFor(v, rv, useFmt);
                } else {
                    delta = QStringLiteral("—");
                }
            }
            addText(trx(label), value, delta);
        };

        addSection(QStringLiteral("General"));
        addText(trx(QStringLiteral("Frequency")), fmtHz(fa), deltaNumber(fa, fr, QStringLiteral("Hz")));
        const double lambdaA = fa > 0 ? 299792458.0 / fa
                                      : std::numeric_limits<double>::quiet_NaN();
        const double lambdaR = fr > 0 ? 299792458.0 / fr
                                      : std::numeric_limits<double>::quiet_NaN();
        addText(trx(QStringLiteral("Wavelength")), si(lambdaA, QStringLiteral("m")),
                deltaNumber(lambdaA, lambdaR, QStringLiteral("m")));

        if (reflection) {
            addSection(QStringLiteral("Reflection"));
            addFmt(QStringLiteral("|%1|").arg(chan), Format::Linear);
            addFmt(QStringLiteral("Return loss"), Format::ReturnLoss);
            addFmt(QStringLiteral("VSWR"), Format::Swr);
            addFmt(QStringLiteral("Mismatch loss"), Format::MismatchLoss);
            addFmt(QStringLiteral("Phase"), Format::Phase);
            addText(trx(QStringLiteral("Group delay")), markerValueText(Format::Delay, delayA),
                    deltaFor(delayA, delayR, Format::Delay));
            addSection(QStringLiteral("Impedance"));
            addFmt(QStringLiteral("R"), Format::R);
            addFmt(QStringLiteral("X"), Format::X);
            addFmt(QStringLiteral("|Z|"), Format::AbsZ);
            addFmt(QStringLiteral("Z angle"), Format::ZPhase);
            addFmt(QStringLiteral("Q"), Format::Q);
            addLC(QStringLiteral("Series L/C"), false);
            addSection(QStringLiteral("Parallel equivalent"));
            addFmt(QStringLiteral("Parallel R"), Format::Rp);
            addFmt(QStringLiteral("Parallel X"), Format::Xp);
            addLC(QStringLiteral("Parallel L/C"), true);
            addSection(QStringLiteral("Admittance"));
            addFmt(QStringLiteral("G"), Format::G);
            addFmt(QStringLiteral("B"), Format::B);
            addFmt(QStringLiteral("|Y|"), Format::AbsY);
        } else {
            addSection(QStringLiteral("Transmission"));
            addFmt(QStringLiteral("Gain"), Format::S21Gain);
            addFmt(QStringLiteral("|%1|").arg(chan), Format::Linear);
            addFmt(QStringLiteral("Phase"), Format::Phase);
            addText(trx(QStringLiteral("Group delay")), markerValueText(Format::Delay, delayA),
                    deltaFor(delayA, delayR, Format::Delay));
            addSection(QStringLiteral("Series impedance"));
            addFmt(QStringLiteral("Series R"), Format::TxSeriesR);
            addFmt(QStringLiteral("Series X"), Format::TxSeriesX);
            addFmt(QStringLiteral("Series |Z|"), Format::TxSeriesAbsZ);
            addLC(QStringLiteral("Series L/C"), false);
            addSection(QStringLiteral("Shunt impedance"));
            addFmt(QStringLiteral("Shunt R"), Format::TxShuntR);
            addFmt(QStringLiteral("Shunt X"), Format::TxShuntX);
            addFmt(QStringLiteral("Shunt |Z|"), Format::TxShuntAbsZ);
            addLC(QStringLiteral("Shunt L/C"), true);
        }
    }

    m_markerDetailTable->setRowCount(rows.size());
    for (int r = 0; r < rows.size(); ++r) {
        const Row &row = rows.at(r);
        auto *label = new QTableWidgetItem(row.label);
        if (row.section) {
            QFont f = label->font();
            f.setBold(true);
            label->setFont(f);
        }
        m_markerDetailTable->setItem(r, 0, label);
        m_markerDetailTable->setItem(r, 1, new QTableWidgetItem(row.value));
        m_markerDetailTable->setItem(r, 2, new QTableWidgetItem(row.delta));
    }
    m_markerDetailTable->resizeRowsToContents();
    int height = m_markerDetailTable->horizontalHeader()->height()
                 + 2 * m_markerDetailTable->frameWidth() + 4;
    for (int r = 0; r < rows.size(); ++r)
        height += m_markerDetailTable->rowHeight(r);
    m_markerDetailTable->setFixedHeight(std::clamp(height, 80, 560));
    m_markerDetailTable->setVisible(m_markerDetailExpanded);
}

void MainWindow::updateMarkerTable()
{
    updateMarkerTable(displayData());
}

void MainWindow::updateMarkerTable(const QVector<SweepPoint> &data)
{
    m_rowToMarker.clear();
    if (!m_markerTable)
        return;
    if (m_markerDeltaLabel) {
        const bool deltaRef = m_deltaRef >= 0 && m_deltaRef < m_markers.size() && m_markers[m_deltaRef].enabled;
        QString title = trx(QStringLiteral("Markers"));
        if (deltaRef)
            title += QStringLiteral(" · Δ M%1").arg(m_deltaRef + 1);
        if (deltaRef)
            m_markerDeltaLabel->setText(title);
        if (m_markerPanel)
            m_markerPanel->setTitle(title);
    }

    const TdrMarkerFrame tdr = tdrMarkersActive()
        ? makeTdrMarkerFrame(data, currentTdrOptions()) : TdrMarkerFrame();
    const bool tdrColumns = tdr.valid;

    // One value column per trace that is assigned to a chart (WebVNA MarkerTable).
    QVector<int> cols;
    for (int ti = 0; !tdrColumns && ti < m_traces.size(); ++ti)
        if (m_traces[ti].chart >= 0)
            cols << ti;
    QStringList headers;
    headers << QStringLiteral("#")
            << trx(tdrColumns ? (tdr.options.xAxis == 0 ? QStringLiteral("Time") : QStringLiteral("Distance"))
                              : QStringLiteral("Frequency"));
    for (int ti : cols)
        headers << QStringLiteral("TR%1 %2").arg(ti + 1).arg(channelLabel(m_traces[ti].channel));
    if (tdrColumns)
        headers << QStringLiteral("TDR %1").arg(channelLabel(tdr.options.channel));
    const bool columnsChanged = m_markerTable->columnCount() != headers.size();
    if (columnsChanged)
        m_markerTable->setColumnCount(headers.size());
    // Resize modes and header labels are only touched when they actually differ: re-applying them
    // every frame re-laid the header out and could move the viewport.
    bool headersChanged = columnsChanged;
    for (int c = 0; !headersChanged && c < headers.size(); ++c) {
        const QTableWidgetItem *h = m_markerTable->horizontalHeaderItem(c);
        if (!h || h->text() != headers[c])
            headersChanged = true;
    }
    if (columnsChanged) {
        for (int c = 0; c < headers.size(); ++c)
            m_markerTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    }
    if (headersChanged)
        m_markerTable->setHorizontalHeaderLabels(headers);
    // Column headings in the trace colour (WebVNA MarkerTable: style={{ color: t.color }}).
    QHash<int, QColor> headerColors;
    for (int c = 0; c < cols.size(); ++c) {
        if (QTableWidgetItem *h = m_markerTable->horizontalHeaderItem(c + 2))
            h->setToolTip(QStringLiteral("TR%1 %2 %3").arg(cols[c] + 1).arg(channelLabel(m_traces[cols[c]].channel)).arg(formatDef(m_traces[cols[c]].fmt).label));
        headerColors.insert(c + 2, onSurface(m_traces[cols[c]].color));
    }
    static_cast<TraceHeader *>(m_markerTable->horizontalHeader())->setSectionColors(headerColors);

    // The table is updated in place. Clearing it (`setRowCount(0)`) and refilling every frame threw
    // the viewport back to the top, so a table scrolled down snapped back on the next sweep.
    int enabledMarkers = 0;
    for (int i = 0; i < m_markers.size(); ++i)
        enabledMarkers += m_markers[i].enabled ? 1 : 0;
    if (data.isEmpty())
        enabledMarkers = 0;
    if (m_markerTable->rowCount() != enabledMarkers)
        m_markerTable->setRowCount(enabledMarkers);
    if (data.isEmpty()) {
        if (m_markerSummary)
            m_markerSummary->clear();
        updateMarkerDetail(data);
        return;
    }

    // Value arrays per column, plus whether the format is a Smith/polar readout.
    QVector<QVector<double>> values(cols.size());
    QVector<bool> circular(cols.size(), false);
    for (int c = 0; c < cols.size(); ++c) {
        const TraceSpec &t = m_traces[cols[c]];
        circular[c] = formatDef(t.fmt).circular;
        if (!circular[c])
            values[c] = processedTraceValues(data, t.channel, t.fmt, t.smoothing, t.math,
                t.memory >= 0 && t.memory < m_memories.size() ? &m_memories[t.memory] : nullptr,
                &t.mathPipeline);
    }

    const int refIdx = (m_deltaRef >= 0 && m_deltaRef < m_markers.size() && m_markers[m_deltaRef].enabled)
                           ? nearestIndex(data, m_markers[m_deltaRef].freqHz)
                           : -1;

    int row = -1;
    for (int i = 0; i < m_markers.size(); ++i) {
        if (!m_markers[i].enabled)
            continue;
        ++row;
        const int idx = nearestIndex(data, m_markers[i].freqHz);
        const bool isRef = (i == m_deltaRef);
        const bool delta = (refIdx >= 0 && !isRef);

        QString freqText;
        QString response = QStringLiteral("—");
        const int point = tdrColumns ? tdr.pointForData(idx, m_markers[i].tdrSeconds) : -1;
        const int reference = tdrColumns && delta ? tdr.pointForData(refIdx, m_markers[m_deltaRef].tdrSeconds) : point;
        if (tdrColumns && point >= 0 && reference >= 0) {
            const QString unit = tdr.options.xAxis == 0 ? QStringLiteral("s") : QStringLiteral("m");
            const auto tdrXAt = [&](int fftIndex) {
                const TdrPoint &p = tdr.points.at(fftIndex);
                return tdr.options.xAxis == 0 ? p.t : p.dist;
            };
            freqText = delta
                ? QStringLiteral("Δ %1").arg(si(tdrXAt(point) - tdrXAt(reference), unit, 7))
                : si(tdrXAt(point), unit, 7);
            double value = tdrDisplayValue(tdr.points[point], tdr.options);
            if (delta) value -= tdrDisplayValue(tdr.points[reference], tdr.options);
            const auto format = tdr.options.yAxis == 1 ? Format::LogMag
                : tdr.options.yAxis == 2 ? Format::AbsZ : Format::Linear;
            response = (delta ? QStringLiteral("Δ ") : QString{}) + markerValueText(format, value);
        } else if (tdrColumns) {
            freqText = QStringLiteral("—");
        } else {
            freqText = delta
                ? QStringLiteral("Δ %1").arg(si(data[idx].freqHz - data[refIdx].freqHz, QStringLiteral("Hz")))
                : fmtHz(data[idx].freqHz);
        }

        QString id = QStringLiteral("M%1").arg(i + 1);
        if (isRef)
            id = QStringLiteral("Δref");
        if (m_markers[i].tracking >= 0)
            id += QStringLiteral(" ℃");
        const auto put = [this, row](int column, const QString &text, const QColor &foreground,
                                     const QColor &background) {
            QTableWidgetItem *item = m_markerTable->item(row, column);
            if (!item) {
                item = new QTableWidgetItem;
                m_markerTable->setItem(row, column, item);
            }
            item->setText(text);
            item->setForeground(foreground);
            item->setBackground(background);
        };
        // Readout in the colour of the curve it comes from, like the chart legend and the marker
        // triangles. On the highlighted row the light theme uses a pale accent tint, so the
        // (darkened) trace colours stay legible; the dark theme keeps the solid accent and gets the
        // bright trace colours instead.
        const bool selected = (i == m_activeMarker);
        const bool dark = darkThemeActive();
        const QColor rowBg = selected ? (dark ? QColor(0x2f, 0x6b, 0xff) : QColor(0xd8, 0xe4, 0xff))
                                      : QColor(Qt::transparent);
        const QColor textColor = darkThemeActive() ? themeColors().textBright : themeColors().text;
        put(0, id, textColor, rowBg);
        put(1, freqText, textColor, rowBg);
        if (tdrColumns)
            put(2, response, textColor, rowBg);
        for (int c = 0; c < cols.size(); ++c) {
            QString text;
            if (circular[c]) {
                // SMITH columns follow the Smith-chart readout format, POLAR ones read |Γ|∠φ.
                const SmithReadout mode = (m_traces[cols[c]].fmt == Format::Smith)
                                              ? m_smithReadout : SmithReadout::Lin;
                text = markerZText(data[idx], m_traces[cols[c]].channel, mode);
            } else if (delta) {
                text = QStringLiteral("Δ %1")
                           .arg(markerValueText(m_traces[cols[c]].fmt, values[c].value(idx, qQNaN()) - values[c].value(refIdx, qQNaN())));
            } else {
                text = markerValueText(m_traces[cols[c]].fmt, values[c].value(idx, qQNaN()));
            }
            const QColor traceColor = m_traces[cols[c]].color;
            put(c + 2, text, selected && dark ? traceColor : onSurface(traceColor), rowBg);
        }
        m_rowToMarker << i;
    }

    // Column widths follow the new text right away, so the scroll bars appear as soon as the
    // content no longer fits instead of one frame later. The panel height is left to its splitter:
    // forcing a minimum height here kept it from shrinking and hid the scroll bars altogether.
    m_markerTable->resizeColumnsToContents();

    // Panel readout: "M1  455.000000 MHz" on the first line, then one line per trace in that
    // trace's colour (the values themselves come from the table, so delta mode etc. stay in step).
    if (m_markerSummary) {
        const int activeRow = m_rowToMarker.indexOf(m_activeMarker);
        if (activeRow < 0) {
            m_markerSummary->clear();
        } else {
            const auto cellText = [&](int c) {
                QTableWidgetItem *it = m_markerTable->item(activeRow, c);
                return it ? it->text().toHtmlEscaped() : QString();
            };
            QString html = QStringLiteral("<span style=\"font-weight:600\">%1</span>&nbsp;&nbsp;%2")
                               .arg(cellText(0), cellText(1));
            for (int c = 2; c < m_markerTable->columnCount(); ++c) {
                QString head;
                if (QTableWidgetItem *h = m_markerTable->horizontalHeaderItem(c))
                    head = h->text().toHtmlEscaped();
                QString colour = QStringLiteral("#888888");
                if (c - 2 < cols.size()) {
                    const QColor trace = m_traces[cols[c - 2]].color;
                    colour = (darkThemeActive() ? trace : onSurface(trace)).name();
                }
                html += QStringLiteral("<br><span style=\"color:%1\">%2&nbsp; %3</span>")
                            .arg(colour, head, cellText(c));
            }
            m_markerSummary->setText(html);
        }
    }
    updateMarkerDetail(data);
}
