#pragma once
// Application settings snapshot: the JSON document used by the Export tab's
// "Export settings" / "Import settings" so a full setup can be saved/restored.
#include "analysis.h"
#include "tracepipeline.h"
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QMap>
#include <QPair>
#include <QByteArray>

struct TraceSetting {
    int channel = 0;   // 0 = S11, 1 = S21, 2 = S12, 3 = S22
    int fmt = 0;       // Format enum value
    int chart = -1;    // -1 = off, 0..3 = chart slot
    QString color;
    int smoothing = 1;   // boxcar width in sweep points; 1 = off
    double perDiv = 10.0;
    double ref = 0.0;
    double refPos = 11.0;
    bool autoScale = true;
    QVector<TraceMathOperation> mathPipeline;
};

// One band of a segmented sweep. Frequencies are stored in MHz like the normal start/stop fields;
// every added segment starts with 101 points. A sweep may contain at most nine segments.
struct FrequencySegment {
    double startMHz = 0.0;
    double stopMHz = 0.0;
    int points = 101;
};

struct AppSettings {
    double startMHz = 0.1;
    double stopMHz = 100.0;
    int points = 101;
    int mode = 0;   // 0 = linear, 1 = log, 2 = CW
    int avg = 1;
    int avgDiscard = 0;                            // samples farthest from the mean to discard
    int accumMode = 0;   // display accumulation: 0 off, 1 average, 2 exponential, 3 min, 4 max
    int accumDepth = 8;
    double cwMHz = 100.0;
    int nanoPower = 255;
    int nanoIfBandwidthHz = 0;
    int litePowerLf = 1;
    int litePowerHf = 3;
    int liteChannels = 0;
    int liteIfAverage = 1;
    double librePowerDbm = -10.0;
    int libreIfBandwidthHz = 1000;
    int slotKind[4] = {1, 2, 0, 0};   // 0 = off, 1 = rect, 2 = Smith, 3 = overlay
    int displayLayout = 1;           // Single, two/three/quad layout index (0..7)
    // Smith chart: marker readout format (SmithReadout enum) and the admittance ("Y") grid.
    int smithReadout = 0;
    bool smithAdmittance = false;
    bool smithConstants = false;
    TraceSetting traces[8];
    bool logX = false;
    double markerHz[8] = {};
    bool markerOn[8] = {};
    int markerTrace[8] = {};                       // trace index each marker searches/tracks
    int markerTracking[8] = {-1, -1, -1, -1, -1, -1, -1, -1};  // SearchMode, -1 = none
    int markerGroup[8] = {-1, -1, -1, -1, -1, -1, -1, -1};     // linked marker group, -1 = none
    int deltaRef = -1;                             // Δ reference marker index, -1 = none
    double searchBwLevel = 3.0;                    // dB below the peak for the bandwidth search
    double searchTarget = 0.0;                     // target level in the Search on trace's units
    int measureMode = 0;                           // Measure tab analysis (0 = off)
    bool measureReverse = false;                   // analyse S22/S12 instead of S11/S21
    double measureVf = 0.66;                       // cable velocity factor
    double measureSwrLimit = 2.0;                  // antenna / SWR-band threshold
    int measureCable = -1;                         // commonCables() index, -1 = custom
    double measureLength = 0.0;                    // known cable length (m); 0 = unknown
    int filterType = 4;                            // FilterType::Auto (0 BP, 1 BS, 2 LP, 3 HP)
    bool filterAutoMarkers = false;                // move M1–M3 to the filter centre/cutoffs
    int tsFormat = 0;                              // Touchstone export: 0 RI, 1 MA, 2 DB
    QString filePrefix = QStringLiteral("ZeenkoVNA");
    // Limit test: piecewise-linear upper/lower lines for one trace (E5071C pass/fail).
    bool limitEnabled = false;
    int limitTrace = 0;
    QVector<LimitPoint> limitUpper, limitLower;
    bool autoSave = false;                         // write every sweep as Touchstone
    QString autoSaveDir;
    bool calApply = true;
    bool enhancedResponse = false;
    bool deviceCal = false;
    // Start the continuous sweep as soon as a device connects. It is a per-family profile setting:
    // nanoVNA and LiteVNA default off, LibreVNA defaults on.
    bool startContinuous = false;
    // Segmented sweep: a custom list of bands replaced the single start/stop range while enabled.
    bool segmentedSweep = false;
    QVector<FrequencySegment> segments;
    QString langCode = QStringLiteral("auto");     // "auto" = follow the system locale
    double displayZ0 = 50.0;                       // reference impedance for display/analysis
    bool timeGateEnabled = false;
    int timeGateChannel = 0;
    bool timeGateBandStop = false;
    double timeGateStartNs = 0.0;
    double timeGateStopNs = 100.0;
    int timeGateWindow = 1;
    bool twoThruEnabled = false;
    bool matchingEnabled = false;
    bool matchingDeembed = false;
    int matchingPort = 1;
    QVector<QPair<int, double>> matchingComponents; // MatchingComponentType, value in R/L/C base units
    bool throughNormalizationEnabled = false;
};

struct DeviceSettingsProfiles {
    int version = 2;
    int active = 1; // nanoVNA=0, LiteVNA/Simulator=1, LibreVNA=2
    QMap<int, AppSettings> profiles;

    static DeviceSettingsProfiles fresh();
    static DeviceSettingsProfiles load(const QByteArray &bytes, const AppSettings &legacyFallback);
    QByteArray toJson() const;
    AppSettings current(const AppSettings &general) const;
    AppSettings forProfile(int family, const AppSettings &general) const;
    void store(int family, const AppSettings &settings);
    void reset(int family, const AppSettings &general);
};

// The state a fresh window starts in. Both the constructor and "Reset all settings" use it,
// so the reset button can never drift away from the real defaults (it used to carry its own
// copy, which had gone stale).
AppSettings defaultAppSettings();
AppSettings defaultAppSettingsForProfile(int family);

// Trace colour palette (WebVNA store.ts TRACE_COLORS), index 0..7 = TR1..TR8. Lives here so a fresh
// profile carries real colours and the UI never has to invent one: an empty colour used to end up
// as an invalid QColor, which painted every trace black.
QStringList traceColorNames();

// Older builds stored other default trace sets (a LibreVNA variant with TR7 = S12 on chart 1 and
// TR8 = S22 on chart 2, and one build that gave every family the common set). A profile that still
// holds exactly one of those untouched default sets is moved to its family's current defaults.
// Returns true when `s` was changed; a customised trace setup is left alone.
bool migrateTraceDefaults(AppSettings *s, int family);

QJsonObject settingsToJson(const AppSettings &s);
bool settingsFromJson(const QJsonObject &o, AppSettings *s, QString *error);
