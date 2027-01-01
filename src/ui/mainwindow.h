#pragma once
// VNA main window: NanoVNA-App style layout — a tiled chart area on the left and a
// grouped settings panel on the right, with a menu bar, toolbar and dark theme.
#include <QMainWindow>
#include <QVBoxLayout>
#include <memory>
#include <optional>
#include <QMap>
#include <QTimer>
#include "core/calibration.h"
#include "core/accumulator.h"
#include "core/calibration12.h"
#include "core/deembedding.h"
#include "core/measurement.h"
#include "core/referencefile.h"
#include "core/formats.h"
#include "core/deviceservice.h"
#include "core/settings.h"
#include "core/timegate.h"
#include "ui/chartpane.h"
#include "ui/theme.h"   // Theme: the light/dark select lives in the status bar

class VnaDevice;
class QComboBox;
class QTabWidget;
class QPushButton;
class QLabel;
class QDoubleSpinBox;
class QSpinBox;
class QCheckBox;
class QTimer;
class QGridLayout;
class QAction;
class QTableWidget;
class QShortcut;
class QToolButton;
class QLineEdit;
class QDialog;
class QTabWidget;
class QDockWidget;
class QPlainTextEdit;
class QProgressBar;
class QSizeGrip;
class QToolBar;
class PanelHost;
class FirmwareDialog;
class SerialFlashDialog;

struct MarkerState {
    bool enabled = false;
    double freqHz = 0;
    int trace = 0;     // trace (0-based index into m_traces) searched/tracked by this marker
    int tracking = -1; // SearchMode as int, -1 = no tracking
    int group = -1;    // linked marker group, -1 = unlinked
    double tdrSeconds = -1.0; // exact delay from a TDR search; independent of the coarse sweep index
};

class MainWindow : public QMainWindow {
    Q_OBJECT
    friend struct MainWindowReviewTest;
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void refreshPorts();
    void toggleConnect();
    void connectSimulator();    void connectDemo(bool twoPort);
    void autoConnect();   // ZEENKOVNA_AUTOCONNECT: open a device right after start-up
    void setSimDut(int idx);
    void sweepOnce();
    // Start a continuous sweep as soon as the link is up (used by --run, which fires before the
    // asynchronous open finished).
    void armContinuous();
    void toggleContinuous(bool on);
    void runSweep();
    void startSweep();   // queue one sweep on the worker (caller checked it may start)
    void measureOpen();
    void measureShort();
    void measureLoad();
    void measureThru();
    void measureIsolation();
    void clearCal();
    void toggleEnhanced(bool on);
    void resetIdealKit();
    void importKit();
    void exportKit();
    void openEcal();
    void measurePortExtension(int port, int which);  // port 1/2, which 0 open 1 short
    void resetPortExtension();
    void syncPortExtensionWidgets();  // m_correction -> spin boxes (loaded calibration)
    void saveS1P();
    void saveS2P();
    void saveCsv();
    void applyFormat();
    void applyLogX(bool on);
    void onSmithReadoutChanged(int mode);
    void onSmithAdmittanceChanged(bool on);
    void editTraceMathPipeline();
    // UI language + theme (WebVNA: the LangSelect and Theme selects; here in the header bar).
    void setUiLanguage(const QString &code);   // "auto" or a language code
    void setUiThemeChoice(Theme theme);
    void placeMarker(int idx);
    void searchMarker();
    void toggleDelta(bool on);
    void clearMarkers();
    void selectMarker(int index);
    void setMarkerEnabled(int index, bool on);   // double-click on M1..M8
    void toggleMarkerEnabled(int index);
    void syncMarkerControls();
    void applyMarkerFrequency();
    void stepMarker(int dir);
    void markerOperation(int kind);   // 0 start, 1 stop, 2 center, 3 span, 4 e-delay
    void onMarkerRow(int row, int column);
    void applyCalStaged();
    void discardCalStaged();
    void onMarkerDragged(int index);
    void onMarkerContextMenu(const QPoint &globalPos, int index, int markerNumber);
    void onMarkerTableContextMenu(const QPoint &pos);

private:
    QVector<SweepPoint> sweepRaw(QString *error);
    void setStimulusRange(double startMHz, double stopMHz);
    // Stimulus limits + widgets, all derived from the connected device (WebVNA StimulusPanel).
    double stimMinHz() const;
    double stimMaxHz() const;       // hand-entry limit (LiteVNA 9 GHz, nanoVNA 2 GHz)
    double stimSweepMaxHz() const;  // rated width used by "Full range"
    int stimMaxPoints() const;       // the instrument's per-pass limit
    int normalSweepPointLimit() const;  // normal mode may ask for more and splice passes
    void refreshStimulusLimits();
    void updateStimulusHints();
    bool segmentedSweepPlan(SweepSegmentPlan *plan, QString *error) const;
    FrequencySegment defaultSegment() const;
    void addSegment();
    void removeSegment(int index);
    void rebuildSegmentRows();
    void updateSegmentStatus();
    void syncStimulusModeUI();
    void enforceSegmentedDeviceCal();
    bool cancelSweepForPlanChange();
    void refreshGraphsNow();
    void stimulusPlanChanged(bool segmentedOff);
    void syncPointsPreset();
    void syncZeroSpanMode(double startMHz, double stopMHz);  // CW when start == stop
    void syncMemoryCombo();
    void installPartialSink();
    SweepRequest makeSweepRequest(QString *error = nullptr) const;
    void publishPartial(const QVector<SweepPoint> &pts);
    void onSweepFinished(const QVector<SweepPoint> &points, const QString &error);
    void onDeviceLost(const QString &reason, const QString &port, bool simulated);
    void handleDeviceLost(const QString &reason, const QString &port, bool simulated);
    void waitForDeviceReconnect(const QString &port, bool resumeContinuous);
    void onDeviceOpened(bool ok, const QString &port, const QString &error);
    void tryAutoReconnect();
    void disconnectDevice();
    void measureStandard(int which);
    void updateCal();
    void updateCalLabel();
    void syncCalApplyAvailability();   // "Apply calibration" is off while the device's own cal is used
    void notifySaved(const QString &path);
    QLabel *m_savedToast = nullptr;
    QTimer *m_savedToastTimer = nullptr;
    void onKitChanged();
    CalKit kitFromWidgets() const;
    void writeKitToWidgets();
    void applyPortExtensionFromWidgets();
    struct ProcessedFrame {
        QVector<SweepPoint> data;
        QString error;
        QStringList metadata;
        double reference = 50.0;
        MeasuredChannels channels;
    };
    ProcessedFrame processFrame(const QVector<SweepPoint> &raw, bool beforeGate = false) const;
    ProcessedFrame exportFrame() const;
    void reportProcessing(const QString &error);
    void changeDisplayReference(double z0);
    void captureReference(bool fixture);
    void buildReferenceTools(QVBoxLayout *layout);
    QString referenceFingerprint() const;
    QString referencePrecondition(refdata::Kind kind) const;
    void installReference(const refdata::Snapshot &snapshot);
    bool saveReferenceFile(const QString &path, QString *error) const;
    bool validateReferenceFile(const refdata::Snapshot &snapshot, QString *error) const;
    void loadReferenceFile();
    bool loadFixtureSide(int side, const QString &path, QString *error);
    void resetFixtureNetworks();
    void editTimeGate();
    void showTimePeaks();
    void placeTdrPeak(const TdrResult &result, int point);
    void discardStaleReferences();
    void changeDeviceCalSource();
    void claimMarkerTracking(int source);
    bool frameHasGaps() const;
    QVector<SweepPoint> displayData() const;
    QVector<SweepPoint> displayData(const QVector<SweepPoint> &raw, bool applyPortExtension = true) const;
    void buildMenus();
    void buildToolbar();
    QWidget *buildSidePanel();
    void rebuildCharts();
    void relayoutCharts();
    void alignSidePanel();   // right-hand tab column ends at the header's minimise button
    void updateWindowFrame(); // 1 px edge line of a floating (non-maximised) window
    void updateLayoutPicker();
    void setDisplayLayout(int layout);
    int m_lastDeviceProfile = 1;   // 0 nanoVNA, 1 LiteVNA/simulator, 2 LibreVNA (future)
    int m_activeDeviceProfile = 1;
    QString m_activeCalIdentity;
    QString calibrationIdentity() const;
    bool m_profileSwitchInProgress = false;
    void resetAllSettings();
    int deviceProfileKey() const;
    QString profileKey(int family) const;
    void saveCurrentProfile();
    bool saveCalibrationSlots(QString *error) const;
    void loadCalibrationSlots();
    // Save / recall section (the reference implementation): name field + Save, one row per slot with Recall and ×.
    void saveNamedCalSlot(const QString &name);
    void loadNamedCalSlot(const QString &name);
    void deleteCalSlot(const QString &name);
    void rebuildCalSlotList();
    void clearStandardState(int which);      // the pressed standard loses its ✓ before re-measuring
    void updateCalButtonsEnabled();          // nothing else may be pressed while a capture runs
    void loadProfile(int family);
    bool loadProfileSettings(int family, AppSettings *settings) const;
    void saveProfileSettings(int family, const AppSettings &settings) const;
    void saveActiveCalibration(int family) const;
    bool loadActiveCalibration(int family);
    void migrateLegacyProfiles();
    void switchDeviceProfile(int family);
    void toggleMaximizeChart(int slot);
    void enterFullscreenChart(ChartPane *pane);
    void exitFullscreenChart();
    ChartPane *paneForSlot(int slot) const;
    void onTraceScaleChanged(int traceNumber, bool autoOn, double perDiv, double ref);
    void updatePaneData();
    void applyActiveScale();
    void syncScaleWidgets();
    void applyTdr();
    TdrOptions currentTdrOptions() const;
    bool tdrMarkersActive() const;
    void updateTdrInfo(const QVector<SweepPoint> &data);
    QVector<SweepPoint> processDisplayAccumulation();
    quint64 displayTransformHash(bool planeOnly = false) const;
    void storeMemory(int slot);
    void clearMemory(int slot);
    void importReference();
    void openFirmwareDialog();          // shared non-modal DFU dialog (USB 0483:df11)
    void openSerialFlashDialog();       // LiteVNA that booted into its serial bootloader
    bool importSimulatorFile(const QString &path);   // replay a Touchstone file in the simulator
    void updateDeviceInfo();
    void applyDeviceProfileControls();
    void syncDeviceControls();
    // Full state (sweep, traces, markers, limit test, layout) is saved automatically and
    // restored on the next start; the session JSON doubles as the autosave snapshot.
    void saveSession();
    void sessionLog(const QString &line);
    // settings + geometry + layout, so the periodic autosave notices a moved window too
    QByteArray sessionSnapshot() const;
    void restoreSession();
    AppSettings captureSettings();
    void applySettings(const AppSettings &s);
    void rebuildRefList();
    void repopulateTraceCombos(int i);
    void repopulateChannelCombos();   // S12/S22 only on a device with reverse parameters
    void refreshTraceAssignments();
    // the reference implementation derives each chart's kind from the traces it holds, so the layout is the only
    // display choice: circular formats -> Smith, magnitude curves -> rectangular, both -> overlay.
    void syncSlotKinds(bool rebuild = true);
    // Continuous sweeping paints with aliased curves: it is several times cheaper and the
    // difference only shows once the trace stops moving.
    void applyFastPaint();
    void populateLanguageCombo(QComboBox *combo);   // "Auto" + the WebVNA language list
    void syncUiCombos();                            // language + theme selects follow the state
    void applyMarkerHeaderStyle();                  // themed marker table header (no text colour)
    void pushRefs();
    void updateMarkers();
    void updateMarkers(const QVector<SweepPoint> &data);
    void updateMarkerTable();
    void placeFilterMarkers();
    void autoElectricalDelay();
    void updateMarkerTable(const QVector<SweepPoint> &data);
    void updateMarkerDetail(const QVector<SweepPoint> &data);
    void syncMarkerLines();
    void syncMarkerLines(const QVector<SweepPoint> &data);
    void updateMeasurePanel();
    void updateMeasurePanel(QVector<SweepPoint> data);
    void setMeasureText(const QString &text);   // keeps the analysis box's scroll position
    void rebuildLimitEditors();
    void updateLimitTest();
    void updateLimitTest(const QVector<SweepPoint> &data);
    void pollPorts();
    QTimer *m_portTimer = nullptr;
    void dockFloatingPanels();
    void restoreWindowGeometry();
    // The maximised rectangle is not the size "restore" should bring back, so the restored
    // (non-maximised) client rectangle is kept separately and persisted instead of geometry().
    QRect windowNormalRect() const;
    void rememberNormalGeometry();
    void toggleWindowMaximized();
    QRect m_normalRect;                  // last restored (small) window rectangle
    bool m_normalCapturePending = false; // one deferred capture per resize burst
    bool m_startMaximized = false;       // saved maximised state, applied once the frame exists
    void showAbout();
    bool eventFilter(QObject *o, QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void moveEvent(QMoveEvent *e) override;
    // Any user move/resize/float queues a session write ~1.5 s later, so the position is
    // kept even when the app is killed instead of closed.
    void scheduleSessionSave();
    void showEvent(QShowEvent *e) override;
    void changeEvent(QEvent *e) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    QToolBar *m_headerBar = nullptr;
    bool m_framePrepared = false;
    QPoint m_dragOffset;
    bool m_headerDragging = false;
    void closeEvent(QCloseEvent *e) override;
    void appendLog(int level, const QString &text);
    Format currentFormat() const;
    void addMarkerAt(double freqHz);
    void deleteMarker(int number);

    // The driver lives in a worker thread (DeviceService); the UI only ever sees cached state.
    DeviceService *m_dev = nullptr;
    bool m_sweepPending = false;      // an asynchronous sweep is in flight
    quint64 m_activeSweepId = 0;
    bool m_connecting = false;        // a connect/auto-reconnect probe is running on the worker
    bool m_connectingAuto = false;    // that probe was an automatic reconnect (keep retrying)
    bool m_manualConnectRequested = false;  // user pressed Connect while an auto probe was running
    // UI-side truth for "a link is up". DeviceService::isOpen() flips to false as soon as the
    // driver notices a pull, which can be a moment before the deviceLost() slot runs; using that
    // raw flag for the Connect/Disconnect decision made a click in that window start a connect
    // attempt instead of a disconnect (the button then ended up in the wrong state).
    bool m_linkUp = false;
    bool m_openDiscard = false;       // a probe result that must be ignored (user disconnected)
    quint64 m_connectionRevision = 0;  // Invalidates deferred loss notifications.
    QString m_lastDevicePort;         // port of the device that vanished (for auto-reconnect)
    bool m_autoReconnect = false;     // arm automatic re-open when that port comes back
    bool m_resumeContinuousAfterReconnect = false;
    QVector<SweepPoint> m_data;       // raw sweep
    bool m_dataHasReverse = false;
    bool m_dataHasTransmission = false;
    bool m_frameDeviceCal = false;
    bool m_frameReplay = false;
    bool m_captureReady = false;
    QString m_acquisitionError;
    quint64 m_referencePlane = 0;
    QLabel *m_processingWarning = nullptr;
    QString m_processingError;
    // The replay file's channels are distinct from the simulator's usual capabilities.
    bool m_simFileHasTransmission = false;
    bool m_simReplay = false; // imported data has no implicit calibration or port correction
    QStringList m_dataMetadata;
    QVector<QPair<QPushButton *, QDialog *>> m_panelPanels;  // sidebar tabs (exclusive like WebVNA)

    CalData m_cal;
    std::optional<calibration12::TwelveTerm> m_fullCal;
    QMap<int, QVector<SweepPoint>> m_fullStandards;
    QVector<QPushButton *> m_port2CalButtons;
    QWidget *m_calPort2Wrap = nullptr;   // Port 2 standards, only on a two-port instrument
    CalKit m_kit;
    Correction m_correction;
    QMap<QString, QMap<QString, QJsonObject>> m_calSlotProfiles;
    QJsonObject m_legacyCalSlots;
    QProgressBar *m_calProgress = nullptr;       // busy bar while a standard capture is queued/running
    QLabel *m_calResidualLabel = nullptr;        // LOAD-standard residual directivity after calibration
    QLabel *m_limitMarginLabel = nullptr;        // signed worst-case limit margin
    QLineEdit *m_calSlotName = nullptr;          // Save / recall: slot name
    QWidget *m_calSlotList = nullptr;            // one row per stored slot
    QVBoxLayout *m_calSlotListLayout = nullptr;
    QString m_calSlotReadError;
    bool m_enhanced = false;
    ErrorTerms m_terms;
    bool m_calActive = false;
    bool m_calApply = true;            // "Apply calibration" switch
    bool m_deviceCal = false;          // use the device's own calibration (LiteVNA DATA_MODE 3)
    QString m_serial;                  // device serial number, read on connect
    QVector<MarkerState> m_markers;
    int m_activeMarker = 0;
    bool m_markerToggleBase = false;   // enabled state before the current press
    int m_deltaRef = -1;

    // device
    QComboBox *m_portCombo = nullptr;
    QPushButton *m_connectButton = nullptr;
    QCheckBox *m_startContinuousCheck = nullptr;   // Device panel: run after connecting
    QLabel *m_deviceLabel = nullptr;
    QLabel *m_simFileLabel = nullptr;   // name of the Touchstone file the simulator replays
    QPushButton *m_libreFlashButton = nullptr;
    QPushButton *m_dfuButton = nullptr; // Device panel: open the firmware update (DFU) dialog
    QAction *m_dfuMenuAction = nullptr; // Device menu: same entry, same visibility rule
    FirmwareDialog *m_fwDialog = nullptr;
    SerialFlashDialog *m_serialFlash = nullptr;  // LiteVNA serial bootloader
    QLabel *m_infoLabel = nullptr;
    QLabel *m_statsLabel = nullptr;
    QToolButton *m_logoBtn = nullptr;      // Zeenko.tech logo -> About
    QLabel *m_headerState = nullptr;       // header: device state
    QLabel *m_headerInfo = nullptr;        // header: model / firmware / points
    QPushButton *m_headerCal = nullptr;    // header: RAW / CAL badge (clickable -> Calibrate)
    QPushButton *m_tabCalibrate = nullptr; // the Calibrate tab button
    QPushButton *m_headerSweep = nullptr;
    QPushButton *m_headerConnect = nullptr;
    QPushButton *m_headerSim = nullptr;
    QAction *m_headerSimAction = nullptr;
    QAction *m_headerSweepAction = nullptr;   // toolbar visibility follows the link
    QAction *m_headerRunAction = nullptr;
    QPushButton *m_headerRun = nullptr;
    QToolButton *m_headerMenu = nullptr;   // ☰ opens the old menus
    // Header items that give way when the window is too narrow. The window controls (— ▢ ✕) are
    // never in this list: Qt's toolbar overflow drops its rightmost items first, which used to be
    // exactly those buttons.
    QAction *m_logoAction = nullptr;
    QAction *m_headerStateAction = nullptr;
    QAction *m_headerInfoAction = nullptr;
    QAction *m_headerCalAction = nullptr;
    QAction *m_headerConnectAction = nullptr;
    QAction *m_statusThemeAction = nullptr;
    QAction *m_statusLangAction = nullptr;
    QAction *m_headerMenuAction = nullptr;
    QVector<QPair<QWidget *, QAction *>> m_headerHideOrder;   // first entry gives way first
    bool m_headerFitPending = false;
    bool m_headerFitting = false;
    void scheduleHeaderFit();
    void fitHeaderItems();
    // Make the content's minimum the window's minimum: the frameless resize paths do not consult
    // the layout, so without this the tab column could be dragged into a clipped state.
    void updateWindowMinimumSize();
    bool m_minSizeUpdating = false;
    QToolButton *m_winMin = nullptr;
    QToolButton *m_winMax = nullptr;
    QToolButton *m_winClose = nullptr;
    QSizeGrip *m_sizeGrip = nullptr;
    QMenu *m_hamburger = nullptr;
    QWidget *m_chartColumn = nullptr;      // charts + panels column (left of the sidebar)
    QWidget *m_chartArea = nullptr;        // chart grid host inside the column splitter
    class QSplitter *m_chartSplit = nullptr;  // charts / readout row / log
    class QSplitter *m_readoutSplit = nullptr;  // markers | analysis, side by side under the charts
    QVBoxLayout *m_chartColumnLayout = nullptr;
    PanelHost *m_markerPanel = nullptr;    // marker table, below the charts
    PanelHost *m_measurePanel = nullptr;   // measurement readout, next to the marker table
    PanelHost *m_logPanel = nullptr;       // log dock, below the charts
    QPlainTextEdit *m_logView = nullptr;
    QCheckBox *m_showLogCheck = nullptr;
    QCheckBox *m_commsCheck = nullptr;
    QAction *m_actShowLog = nullptr;
    QPushButton *m_batteryBtn = nullptr;
    QPushButton *m_screenshotBtn = nullptr;  // Device panel: nanoVNA/LiteVNA only
    QPushButton *m_clockBtn = nullptr;       // Device panel: nanoVNA/LiteVNA only
    QLabel *m_batteryLabel = nullptr;
    QComboBox *m_ifAvgCombo = nullptr;
    QComboBox *m_ifBwCombo = nullptr;
    QComboBox *m_powerLfCombo = nullptr;
    QComboBox *m_powerHfCombo = nullptr;
    QComboBox *m_channelsCombo = nullptr;
    QComboBox *m_nanoPowerCombo = nullptr;   // nanoVNA: one power level (Auto / 0..3)
    QWidget *m_ifAvgRow = nullptr;           // rows, so a device only sees the controls it has
    QWidget *m_ifBwRow = nullptr;
    QWidget *m_nanoPowerRow = nullptr;
    QWidget *m_powerLfRow = nullptr;
    QWidget *m_powerHfRow = nullptr;
    QWidget *m_channelsRow = nullptr;
    QDoubleSpinBox *m_librePowerSpin = nullptr;
    QComboBox *m_libreIfBwCombo = nullptr;
    QWidget *m_librePowerRow = nullptr;
    QWidget *m_libreIfBwRow = nullptr;
    QPushButton *m_simButton = nullptr;
    QComboBox *m_dutCombo = nullptr;
    // Simulator-only controls (simulator button + DUT, the two-port demo and the Touchstone replay).
    // A real instrument has none of these, so the Device panel hides them while it is connected.
    QWidget *m_simRow = nullptr;
    QPushButton *m_twoPortDemoBtn = nullptr;
    QPushButton *m_simFileBtn = nullptr;
    // sweep
    QDoubleSpinBox *m_startSpin = nullptr;
    QDoubleSpinBox *m_stopSpin = nullptr;
    QSpinBox *m_pointsSpin = nullptr;
    QPushButton *m_sweepButton = nullptr;
    QPushButton *m_continuousButton = nullptr;
    QDoubleSpinBox *m_centerSpin = nullptr;
    QDoubleSpinBox *m_spanSpin = nullptr;
    QDoubleSpinBox *m_cwSpin = nullptr;
    QLabel *m_cwLabel = nullptr;
    QComboBox *m_pointsPreset = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QComboBox *m_averageCombo = nullptr;
    QSpinBox *m_averageDiscard = nullptr;
    QComboBox *m_accumMode = nullptr;
    QSpinBox *m_accumDepth = nullptr;
    QPushButton *m_accumResetBtn = nullptr;
    QVector<QSpinBox *> m_traceSmoothSpins;
    SweepAccumulator m_accumulator;
    QVector<SweepPoint> m_accumulatedData;
    quint64 m_accumDataSerial = quint64(-1);
    quint64 m_accumTransformHash = 0;
    bool m_accumDataValid = false;
    QLabel *m_stimHint = nullptr;    // "Type MHz values … Step … Range …"
    QLabel *m_spliceHint = nullptr;  // normal mode exceeds the device's per-pass point limit
    QLabel *m_logHint = nullptr;     // log-mode note
    // Segmented sweep (up to 9 bands, each with its own start/stop/points). The title-bar check
    // swaps the normal Frequency/Sweep controls for the segment editor while keeping the
    // continuous/Sweep buttons and the software averaging row.
    QCheckBox *m_segmentedCheck = nullptr;
    QWidget *m_stimFreqBox = nullptr;
    QWidget *m_segmentBox = nullptr;
    QGridLayout *m_segmentGrid = nullptr;
    QPushButton *m_addSegmentBtn = nullptr;
    QLabel *m_segmentInfo = nullptr;
    QLabel *m_segmentStatus = nullptr;
    QWidget *m_stimBandBox = nullptr;
    QVector<QWidget *> m_normalStimulusOnly;   // points/mode rows hidden in segmented mode
    QVector<QWidget *> m_segmentRowWidgets;    // row widgets removed when the list is rebuilt
    QVector<FrequencySegment> m_segments;
    bool m_segmentedSweep = false;
    // Band presets (WebVNA StimulusPanel BANDS); visibility follows the device's max frequency.
    struct StimBand {
        QPushButton *button = nullptr;
        double lo = 0.0;
        double hi = 0.0;
        bool exact = false;
    };
    QVector<StimBand> m_stimBands;
    bool m_updatingStim = false;
    bool m_rebuilding = false;
    // display
    QCheckBox *m_logCheck = nullptr;
    QCheckBox *m_smithAdmittanceCheck = nullptr;
    QCheckBox *m_smithConstantsCheck = nullptr;
    double m_lastSpanMHz = 890.0;   // last non-zero span, used when leaving zero span
    QWidget *m_sidePanel = nullptr;   // right-hand tab column (width follows the header buttons)
    QComboBox *m_statusLang = nullptr;    // language select, header right side (WebVNA LangSelect)
    QComboBox *m_statusTheme = nullptr;   // light/dark select, next to it (WebVNA Theme)
    QWidget *m_windowFrame = nullptr;     // edge line overlay (hidden when maximised)
    QString m_langChoice = QStringLiteral("auto");   // "auto" or a language code, as persisted
    // Smith chart options (WebVNA SmithChart.tsx): marker readout format + admittance grid.
    SmithReadout m_smithReadout = SmithReadout::Rlc;
    bool m_smithAdmittance = false;
    bool m_smithConstants = false;
    // marker
    QTableWidget *m_markerTable = nullptr;
    QLabel *m_markerSummary = nullptr;     // compact readout of the active marker (Markers panel)
    QTableWidget *m_markerDetailTable = nullptr;
    QToolButton *m_markerDetailToggle = nullptr;
    QLabel *m_markerDetailTitle = nullptr;
    QLabel *m_markerDetailDelta = nullptr;
    QComboBox *m_markerDetailChannel = nullptr;
    QComboBox *m_searchCombo = nullptr;
    QDoubleSpinBox *m_searchBwLevel = nullptr;
    QDoubleSpinBox *m_searchTarget = nullptr;
    QPushButton *m_deltaButton = nullptr;
    QVector<QToolButton *> m_markerButtons;
    QCheckBox *m_markerEnabled = nullptr;
    QLineEdit *m_markerFreqEdit = nullptr;
    QComboBox *m_markerTraceCombo = nullptr;
    QComboBox *m_trackingCombo = nullptr;
    QComboBox *m_markerGroupCombo = nullptr;
    QPushButton *m_peakTableBtn = nullptr;
    QLabel *m_markerDeltaLabel = nullptr;
    int m_markerDetailMarker = -1;
    int m_markerDetailTrace = -1;
    bool m_markerDetailManualChannel = false;
    bool m_markerDetailExpanded = true;
    QVector<int> m_rowToMarker;
    void propagateMarkerGroup(int sourceIndex);
    void showPeakTable();
    TimeGateOptions currentTimeGateOptions() const;
    MatchingNetworkOptions currentMatchingOptions() const;
    void captureTwoThruFixture();
    void clearTwoThruFixture();
    void captureThroughNormalization();
    void clearThroughNormalization();
    void addMatchingComponent();
    void clearMatchingNetwork();
    void updateAdvancedDeembeddingUi();
    // measure
    QComboBox *m_measureMode = nullptr;
    QComboBox *m_measureDirection = nullptr;
    QLabel *m_measureDirectionLabel = nullptr;
    QWidget *m_filterOptions = nullptr;
    QComboBox *m_filterType = nullptr;
    QCheckBox *m_filterAutoMarkers = nullptr;
    QPushButton *m_filterPlaceMarkers = nullptr;
    QDoubleSpinBox *m_measureVf = nullptr;
    QDoubleSpinBox *m_measureSwr = nullptr;
    QComboBox *m_measureCable = nullptr;
    QDoubleSpinBox *m_measureLength = nullptr;
    QPushButton *m_measureUseVfBtn = nullptr;
    QPlainTextEdit *m_measureView = nullptr;   // analysis readout under the charts
    // the reference implementation readout focus: one box can fill the readout area while the other is hidden.
    enum class ReadoutFocus { None, Markers, Analysis };
    ReadoutFocus m_readoutFocus = ReadoutFocus::None;
    void setReadoutFocus(ReadoutFocus want);
    // limit test (piecewise-linear upper/lower lines for one trace)
    bool m_limitEnabled = false;
    int m_limitTrace = 0;
    QVector<LimitPoint> m_limitUpper, m_limitLower;
    QCheckBox *m_limitEnable = nullptr;
    QComboBox *m_limitTraceCombo = nullptr;
    QWidget *m_limitUpperHost = nullptr;
    QWidget *m_limitLowerHost = nullptr;
    QVBoxLayout *m_limitUpperLayout = nullptr;
    QVBoxLayout *m_limitLowerLayout = nullptr;
    // calibration
    QPushButton *m_calOpenBtn = nullptr;
    QPushButton *m_calShortBtn = nullptr;
    QPushButton *m_calLoadBtn = nullptr;
    QPushButton *m_calIsoBtn = nullptr;
    QPushButton *m_calThruBtn = nullptr;
    QPushButton *m_calClearBtn = nullptr;
    QLabel *m_calLabel = nullptr;
    QPushButton *m_calDoneBtn = nullptr;
    QPushButton *m_calDiscardBtn = nullptr;
    bool m_calDirty = false;         // standards measured but not applied yet
    bool m_calSnapshotValid = false;
    CalData m_calSnapshot;           // m_cal before the first staged measurement
    struct PendingCapture {
        int standard;
        SweepRequest request;
    };
    std::optional<PendingCapture> m_pendingCapture;
    QVector<SweepPoint> m_captureBaseline;
    quint64 m_captureSweepId = 0;
    quint64 m_pendingCaptureId = 0;
    void applyPendingCapture(const QVector<SweepPoint> &points);
    void cancelPendingCapture(const QString &reason = QString());
    QCheckBox *m_enhancedCheck = nullptr;
    QCheckBox *m_calApplyCheck = nullptr;
    QCheckBox *m_deviceCalCheck = nullptr;
    QPushButton *m_ecalBtn = nullptr;
    QVector<QDoubleSpinBox *> m_kitSpins;   // 19 fields, built in a fixed order
    QCheckBox *m_kitCFirst = nullptr;
    QLabel *m_kitNameLabel = nullptr;
    QDoubleSpinBox *m_peS11Delay = nullptr;
    QDoubleSpinBox *m_peS22Delay = nullptr;
    QDoubleSpinBox *m_peS22Len = nullptr;
    QDoubleSpinBox *m_peS22DcLoss = nullptr;
    QDoubleSpinBox *m_peS22Loss = nullptr;
    QDoubleSpinBox *m_peS22LossFreq = nullptr;
    QWidget *m_pePort2Wrap = nullptr;   // the S22 group only exists on a two-port instrument
    QWidget *m_peS12Wrap = nullptr;     // the S12 reverse-transmission group
    QDoubleSpinBox *m_peS11Len = nullptr;
    QDoubleSpinBox *m_peVf = nullptr;
    QDoubleSpinBox *m_peS11DcLoss = nullptr;
    QDoubleSpinBox *m_peS11Loss = nullptr;
    QDoubleSpinBox *m_peS11LossFreq = nullptr;
    QDoubleSpinBox *m_peS21Delay = nullptr;
    QDoubleSpinBox *m_peS21Offset = nullptr;
    QDoubleSpinBox *m_peS12Delay = nullptr;
    QDoubleSpinBox *m_peS12Offset = nullptr;
    QPushButton *m_portExtensionBtn = nullptr;
    QDialog *m_portExtensionDialog = nullptr;
    QTabWidget *m_processingTabs = nullptr;
    QWidget *m_deembeddingPage = nullptr;
    QWidget *m_twoThruSection = nullptr;
    QWidget *m_throughSection = nullptr;
    QWidget *m_fixtureTools = nullptr;
    QWidget *m_peS21Wrap = nullptr;
    bool m_updatingPe = false;
    bool m_updatingKit = false;
    // advanced de-embedding / time-domain processing (after calibration)
    QDoubleSpinBox *m_displayZ0Spin = nullptr;
    double m_referenceZ0 = 50.0;
    QCheckBox *m_twoThruCheck = nullptr;
    QPushButton *m_twoThruCaptureBtn = nullptr;
    QPushButton *m_twoThruClearBtn = nullptr;
    QLabel *m_twoThruLabel = nullptr;
    QVector<SweepPoint> m_twoThruData;
    QCheckBox *m_throughNormCheck = nullptr;
    QPushButton *m_throughNormCaptureBtn = nullptr;
    QPushButton *m_throughNormClearBtn = nullptr;
    QLabel *m_throughNormLabel = nullptr;
    QVector<SweepPoint> m_throughNormData;
    QComboBox *m_throughDirection = nullptr;
    bool m_forwardThrough = false;
    QString m_referenceCapturedUtc;
    QPushButton *m_saveReference = nullptr;
    struct FixtureSide {
        QVector<SweepPoint> points;
        QString name;
        QLabel *label = nullptr;
        QCheckBox *flip = nullptr;
    };
    FixtureSide m_fixture[2];
    QCheckBox *m_networkEnabled = nullptr;
    QComboBox *m_networkOperation = nullptr;
    quint64 m_networkRevision = 0;
    QCheckBox *m_matchingCheck = nullptr;
    QComboBox *m_matchingOperation = nullptr;
    QComboBox *m_matchingPort = nullptr;
    QComboBox *m_matchingComponentType = nullptr;
    QDoubleSpinBox *m_matchingComponentValue = nullptr;
    QPushButton *m_matchingAddBtn = nullptr;
    QPushButton *m_matchingClearBtn = nullptr;
    QLabel *m_matchingLabel = nullptr;
    QVector<MatchingComponent> m_matchingComponents;
    QCheckBox *m_timeGateCheck = nullptr;
    QComboBox *m_timeGateChannel = nullptr;
    QComboBox *m_timeGateType = nullptr;
    QDoubleSpinBox *m_timeGateStart = nullptr;
    QDoubleSpinBox *m_timeGateStop = nullptr;
    QComboBox *m_timeGateWindow = nullptr;
    // export
    QPushButton *m_saveS1P = nullptr;
    QPushButton *m_saveS2P = nullptr;
    QPushButton *m_saveCsv = nullptr;
    QComboBox *m_tsFormat = nullptr;     // Touchstone data format RI / MA / DB
    QComboBox *m_langCombo = nullptr;    // UI language
    QLineEdit *m_filePrefix = nullptr;   // default file name prefix
    QCheckBox *m_autoSaveCheck = nullptr;
    QLabel *m_autoSaveLabel = nullptr;
    bool m_autoSave = false;             // write every sweep to m_autoSaveDir
    QString m_autoSaveDir;
    int m_autoSaveCount = 0;
    void autoSaveSweep();
    // chart area
    QGridLayout *m_chartGrid = nullptr;
    QVector<ChartPane *> m_panes;
    int m_maximizedSlot = -1;          // slot shown full-area, -1 = normal grid
    int m_displayLayout = 1;           // 0 single, 1 two-LR, 2 two-TB, 3-6 three-chart, 7 quad
    QComboBox *m_layoutCombo = nullptr;
    int m_layout2 = 0;                 // 2 charts: 0 = left/right, 1 = top/bottom
    int m_layout3 = 0;                 // 3 charts: 0 = top2, 1 = top1, 2 = left2, 3 = left1
    ChartPane *m_fullscreenPane = nullptr;
    QShortcut *m_fsShortcut = nullptr;
    QAction *m_actLogX = nullptr;
    QAction *m_tbContinuous = nullptr;
    int m_slotKind[4] = {1, 2, 0, 0};   // derived from the traces: 1 rect, 2 Smith, 3 overlay
    QLabel *m_chartKindLabel = nullptr;  // Display panel: reports the derived chart kinds
    QCheckBox *m_scaleAuto = nullptr;
    QDoubleSpinBox *m_scalePerDiv = nullptr;
    QDoubleSpinBox *m_scaleRef = nullptr;
    QDoubleSpinBox *m_scaleRefPos = nullptr;
    QWidget *m_scaleBox = nullptr;          // whole "Scale — TRn" section (hidden for Smith/polar)
    QLabel *m_scaleTitle = nullptr;
    QLabel *m_scalePerDivLabel = nullptr;
    QLabel *m_scaleRefLabel = nullptr;
    QComboBox *m_memShowCombo = nullptr;    // "TRn shows" memory overlay
    QComboBox *m_memMathCombo = nullptr;    // trace math
    QPushButton *m_mathPipelineBtn = nullptr; // ordered per-trace math chain
    QLabel *m_memShowLabel = nullptr;       // "TRn shows" caption
    QCheckBox *m_tdrEnable = nullptr;
    QComboBox *m_tdrMode = nullptr;
    QComboBox *m_tdrChannel = nullptr;
    QLabel *m_tdrChannelLabel = nullptr;
    QComboBox *m_tdrWindow = nullptr;
    QComboBox *m_tdrXAxis = nullptr;
    QComboBox *m_tdrYAxis = nullptr;
    QDoubleSpinBox *m_tdrMaxDist = nullptr;
    QDoubleSpinBox *m_tdrVf = nullptr;
    QComboBox *m_tdrPad = nullptr;
    QComboBox *m_tdrCable = nullptr;
    QCheckBox *m_tdrDc = nullptr;
    QLabel *m_tdrInfo = nullptr;
    QVector<QString> m_refNames;
    QVector<bool> m_refVisible;
    QVector<int> m_refMode;
    QVector<QComboBox *> m_traceFmtCombos;
    QVector<QComboBox *> m_traceChannelCombos;
    QVector<QPushButton *> m_traceButtons;
    QVector<QComboBox *> m_traceChartCombos;
    QVector<QPushButton *> m_traceColorButtons;   // colour swatches of the Display panel
    QVector<QString> m_memNames;
    QWidget *m_refListHost = nullptr;
    QVBoxLayout *m_refListLayout = nullptr;
    QVector<TraceSpec> m_traces;
    QVector<QVector<SweepPoint>> m_memories;
    struct MemoryFrame {
        QVector<SweepPoint> original;
        MeasuredChannels channels;
        double reference = 50.0;
    };
    MemoryFrame m_memoryFrames[4];
    QVector<QVector<SweepPoint>> m_refFiles;
    QVector<MeasuredChannels> m_refChannels;
    QVector<QColor> m_refColors;
    int m_activeTrace = 0;
    QTimer *m_timer = nullptr;
    QTimer *m_sweepWatchdog = nullptr;
    QTimer *m_sessionTimer = nullptr;   // periodic autosave
    QTimer *m_sessionSaveTimer = nullptr;   // debounced save after a move/resize
    bool m_sessionReady = false;
    QByteArray m_lastSessionJson;       // settings JSON last written
    QByteArray m_lastSnapshot;          // settings + geometry + layout last written
    bool m_continuous = false;
    bool m_startContinuous = false;      // profile setting: start continuous as soon as the link is up
    bool m_channelsShowReverse = true;   // channel lists currently offer S12/S22
    quint64 m_dataSerial = 0;        // bumped whenever m_data is replaced by a finished sweep
    quint64 m_paintedSerial = 0;     // serial the charts last painted
    bool m_pendingContinuous = false;   // --run fired before the link came up
    QVector<SweepPoint> m_prevSweep;       // last complete sweep: fills the not-yet-received part
    QVector<SweepSegment> m_dataSegments;  // segment plan that produced m_data (empty for normal sweeps)
    SweepRequest m_activeRequest;          // request producing the in-flight sweep
    qint64 m_lastPanelUpdateMs = 0;  // throttles the side-panel refresh during continuous sweeps
    qint64 m_lastChartUpdateMs = 0;  // throttles the chart repaint during continuous sweeps
    qint64 m_lastStatLogMs = 0;      // periodic "sweep took X ms" log while continuous
};
