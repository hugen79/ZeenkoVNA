#include "settings.h"
#include "formats.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>

namespace {

QJsonArray mathPipelineToJson(const QVector<TraceMathOperation> &pipeline)
{
    QJsonArray out;
    for (const TraceMathOperation &op : pipeline) {
        if (out.size() >= kMaxTraceMathOps)
            break;
        QJsonObject o;
        o["type"] = int(op.type);
        o["value"] = std::isfinite(op.value) ? op.value : 1.0;
        o["width"] = std::clamp(op.width, 3, 51);
        o["expr"] = op.expression.left(kMaxTraceMathExpression);
        out.append(o);
    }
    return out;
}

QVector<TraceMathOperation> mathPipelineFromJson(const QJsonValue &value)
{
    QVector<TraceMathOperation> out;
    const QJsonArray arr = value.toArray();
    for (const QJsonValue &v : arr) {
        if (out.size() >= kMaxTraceMathOps)
            break;
        const QJsonObject o = v.toObject();
        const int type = o["type"].toInt(-1);
        if (type < 0 || type > int(TraceMathType::Expression))
            continue;
        TraceMathOperation op;
        op.type = TraceMathType(type);
        const double operand = o["value"].toDouble(1.0);
        op.value = std::isfinite(operand) ? operand : 1.0;
        int width = o["width"].toInt(3);
        if (width < 3) width = 3;
        if (width > 51) width = 51;
        if ((width & 1) == 0) ++width;
        if (width > 51) width = 51;
        op.width = width;
        op.expression = o["expr"].toString(QStringLiteral("x")).left(kMaxTraceMathExpression);
        out.append(op);
    }
    return out;
}

} // namespace

QJsonObject settingsToJson(const AppSettings &s)
{
    QJsonObject o;
    o["version"] = 1;
    o["startContinuous"] = s.startContinuous;
    QJsonObject segmented;
    segmented["on"] = s.segmentedSweep;
    QJsonArray segmentArr;
    for (const FrequencySegment &g : s.segments) {
        QJsonObject gs;
        gs["startMHz"] = g.startMHz;
        gs["stopMHz"] = g.stopMHz;
        gs["points"] = g.points;
        segmentArr.append(gs);
    }
    segmented["segments"] = segmentArr;
    o["segmentedSweep"] = segmented;

    QJsonObject st;
    st["startMHz"] = s.startMHz;
    st["stopMHz"] = s.stopMHz;
    st["points"] = s.points;
    st["mode"] = s.mode;
    st["avg"] = s.avg;
    st["avgDiscard"] = s.avgDiscard;
    st["accumMode"] = s.accumMode;
    st["accumDepth"] = s.accumDepth;
    st["cwMHz"] = s.cwMHz;
    st["nanoPower"] = s.nanoPower;
    st["nanoIfBandwidthHz"] = s.nanoIfBandwidthHz;
    st["litePowerLf"] = s.litePowerLf;
    st["litePowerHf"] = s.litePowerHf;
    st["liteChannels"] = s.liteChannels;
    st["liteIfAverage"] = s.liteIfAverage;
    st["librePowerDbm"] = s.librePowerDbm;
    st["libreIfBandwidthHz"] = s.libreIfBandwidthHz;
    o["stimulus"] = st;

    QJsonObject d;
    QJsonArray slotArr;
    for (int i = 0; i < 4; ++i)
        slotArr.append(s.slotKind[i]);
    d["slotArr"] = slotArr;
    d["layout"] = s.displayLayout;
    d["logX"] = s.logX;
    d["smithReadout"] = s.smithReadout;
    d["smithAdmittance"] = s.smithAdmittance;
    d["smithConstants"] = s.smithConstants;
    QJsonArray tr;
    for (int i = 0; i < 8; ++i) {
        const TraceSetting &t = s.traces[i];
        QJsonObject o2;
        o2["ch"] = t.channel;
        o2["fmt"] = t.fmt;
        o2["chart"] = t.chart;
        o2["color"] = t.color;
        o2["smoothing"] = t.smoothing;
        o2["perDiv"] = t.perDiv;
        o2["ref"] = t.ref;
        o2["refPos"] = t.refPos;
        o2["auto"] = t.autoScale;
        o2["mathPipeline"] = mathPipelineToJson(t.mathPipeline);
        tr.append(o2);
    }
    d["traces"] = tr;
    o["display"] = d;

    QJsonArray mk;
    for (int i = 0; i < 8; ++i) {
        QJsonObject m;
        m["hz"] = s.markerHz[i];
        m["on"] = s.markerOn[i];
        m["trace"] = s.markerTrace[i];
        m["tracking"] = s.markerTracking[i];
        m["group"] = s.markerGroup[i];
        mk.append(m);
    }
    o["markers"] = mk;
    o["deltaRef"] = s.deltaRef;
    o["searchBwLevel"] = s.searchBwLevel;
    o["searchTarget"] = s.searchTarget;
    QJsonObject advanced;
    advanced["displayZ0"] = s.displayZ0;
    QJsonObject gate;
    gate["enabled"] = s.timeGateEnabled;
    gate["channel"] = s.timeGateChannel;
    gate["bandStop"] = s.timeGateBandStop;
    gate["startNs"] = s.timeGateStartNs;
    gate["stopNs"] = s.timeGateStopNs;
    gate["window"] = s.timeGateWindow;
    advanced["timeGate"] = gate;
    advanced["twoThruEnabled"] = s.twoThruEnabled;
    QJsonObject matching;
    matching["enabled"] = s.matchingEnabled;
    matching["deembed"] = s.matchingDeembed;
    matching["port"] = s.matchingPort;
    QJsonArray components;
    for (const auto &c : s.matchingComponents) {
        QJsonObject co;
        co["type"] = c.first;
        co["value"] = c.second;
        components.append(co);
    }
    matching["components"] = components;
    advanced["matching"] = matching;
    advanced["throughNormalizationEnabled"] = s.throughNormalizationEnabled;
    o["advanced"] = advanced;
    QJsonObject meas;
    meas["mode"] = s.measureMode;
    meas["reverse"] = s.measureReverse;
    meas["vf"] = s.measureVf;
    meas["swrLimit"] = s.measureSwrLimit;
    meas["cable"] = s.measureCable;
    meas["length"] = s.measureLength;
    meas["filterType"] = s.filterType;
    meas["filterAutoMarkers"] = s.filterAutoMarkers;
    o["measure"] = meas;
    QJsonObject files;
    files["tsFormat"] = s.tsFormat;
    files["prefix"] = s.filePrefix;
    o["files"] = files;
    QJsonObject lim;
    lim["enabled"] = s.limitEnabled;
    lim["trace"] = s.limitTrace;
    auto pointsToJson = [](const QVector<LimitPoint> &pts) {
        QJsonArray arr;
        for (const LimitPoint &p : pts) {
            QJsonArray pt;
            pt.append(p.f);
            pt.append(p.value);
            arr.append(pt);
        }
        return arr;
    };
    lim["upper"] = pointsToJson(s.limitUpper);
    lim["lower"] = pointsToJson(s.limitLower);
    o["limit"] = lim;
    QJsonObject autoSave;
    autoSave["on"] = s.autoSave;
    autoSave["dir"] = s.autoSaveDir;
    o["autoSave"] = autoSave;
    QJsonObject calibration;
    calibration["apply"] = s.calApply;
    calibration["enhanced"] = s.enhancedResponse;
    calibration["device"] = s.deviceCal;
    o["calibration"] = calibration;
    o["lang"] = s.langCode;
    return o;
}

bool settingsFromJson(const QJsonObject &o, AppSettings *s, QString *error)
{
    if (!o.contains("stimulus") || !o.contains("display")) {
        if (error)
            *error = QStringLiteral("Not a ZeenkoVNA settings file.");
        return false;
    }
    // Older profiles/settings files have no key: keep the family default the caller pre-filled
    // (LibreVNA defaults to continuous after connect, nanoVNA/LiteVNA do not).
    if (o.contains("startContinuous"))
        s->startContinuous = o["startContinuous"].toBool(false);
    if (o.contains("segmentedSweep")) {
        const QJsonObject seg = o["segmentedSweep"].toObject();
        if (seg.contains("on"))
            s->segmentedSweep = seg["on"].toBool(false);
        if (seg.contains("segments")) {
            s->segments.clear();
            const QJsonArray arr = seg["segments"].toArray();
            for (const QJsonValue &v : arr) {
                if (s->segments.size() >= 9)
                    break;
                const QJsonObject g = v.toObject();
                FrequencySegment band;
                band.startMHz = g["startMHz"].toDouble(0.0);
                band.stopMHz = g["stopMHz"].toDouble(0.0);
                band.points = std::clamp(g["points"].toInt(101), 2, 65535);
                if (!std::isfinite(band.startMHz) || !std::isfinite(band.stopMHz))
                    continue;
                s->segments.append(band);
            }
        }
    }
    const QJsonObject st = o["stimulus"].toObject();
    s->startMHz = st["startMHz"].toDouble(0.1);
    s->stopMHz = st["stopMHz"].toDouble(100.0);
    s->points = st["points"].toInt(101);
    s->mode = st["mode"].toInt(0);
    s->avg = st["avg"].toInt(1);
    s->avgDiscard = std::clamp(st["avgDiscard"].toInt(0), 0, 31);
    s->accumMode = std::clamp(st["accumMode"].toInt(0), 0, 4);
    s->accumDepth = std::clamp(st["accumDepth"].toInt(8), 2, 256);
    s->cwMHz = st["cwMHz"].toDouble(100.0);
    const int nanoPower = st["nanoPower"].toInt(255);
    s->nanoPower = nanoPower >= 0 && nanoPower <= 3 ? nanoPower : 255;
    s->nanoIfBandwidthHz = std::max(0, st["nanoIfBandwidthHz"].toInt());
    s->litePowerLf = std::clamp(st["litePowerLf"].toInt(1), 0, 3);
    s->litePowerHf = std::clamp(st["litePowerHf"].toInt(3), 0, 3);
    s->liteChannels = std::clamp(st["liteChannels"].toInt(), 0, 2);
    s->liteIfAverage = std::clamp(st["liteIfAverage"].toInt(1), 1, 80);
    s->librePowerDbm = st["librePowerDbm"].toDouble(-10.0);
    s->libreIfBandwidthHz = st["libreIfBandwidthHz"].toInt(1000);

    const QJsonObject d = o["display"].toObject();
    const QJsonArray slotArr = d["slotArr"].toArray();
    for (int i = 0; i < 4 && i < slotArr.size(); ++i)
        s->slotKind[i] = slotArr[i].toInt(0);
    // New unified display layout; legacy slot-count/layout2/layout3 are migrated by MainWindow.
    if (d.contains("layout"))
        s->displayLayout = std::clamp(d["layout"].toInt(1), 0, 7);
    s->logX = d["logX"].toBool(false);
    s->smithReadout = d["smithReadout"].toInt(0);
    s->smithAdmittance = d["smithAdmittance"].toBool(false);
    s->smithConstants = d["smithConstants"].toBool(false);
    const QJsonArray tr = d["traces"].toArray();
    for (int i = 0; i < 8 && i < tr.size(); ++i) {
        const QJsonObject t = tr[i].toObject();
        s->traces[i].channel = std::clamp(t["ch"].toInt(0), 0, 3);
        s->traces[i].fmt = t["fmt"].toInt(0);
        s->traces[i].chart = t["chart"].toInt(-1);
        s->traces[i].color = t["color"].toString();
        s->traces[i].smoothing = std::clamp(t["smoothing"].toInt(1), 1, 51);
        s->traces[i].perDiv = t["perDiv"].toDouble(10.0);
        s->traces[i].ref = t["ref"].toDouble(0.0);
        s->traces[i].refPos = t["refPos"].toDouble(11.0);
        s->traces[i].autoScale = t["auto"].toBool(true);
        s->traces[i].mathPipeline = mathPipelineFromJson(t["mathPipeline"]);
    }
    const QJsonArray mk = o["markers"].toArray();
    for (int i = 0; i < 8 && i < mk.size(); ++i) {
        const QJsonObject m = mk[i].toObject();
        s->markerHz[i] = m["hz"].toDouble(0.0);
        s->markerOn[i] = m["on"].toBool(false);
        s->markerTrace[i] = m["trace"].toInt(0);
        s->markerTracking[i] = m["tracking"].toInt(-1);
        s->markerGroup[i] = m["group"].toInt(-1);
    }
    s->deltaRef = o["deltaRef"].toInt(-1);
    s->searchBwLevel = std::clamp(o["searchBwLevel"].toDouble(3.0), 0.1, 60.0);
    s->searchTarget = o["searchTarget"].toDouble(0.0);
    const QJsonObject advanced = o["advanced"].toObject();
    s->displayZ0 = advanced["displayZ0"].toDouble(50.0);
    if (!std::isfinite(s->displayZ0) || !(s->displayZ0 > 0.0))
        s->displayZ0 = 50.0;
    s->displayZ0 = std::clamp(s->displayZ0, 10.0, 1000.0);
    const QJsonObject gate = advanced["timeGate"].toObject();
    s->timeGateEnabled = gate["enabled"].toBool(false);
    s->timeGateChannel = gate["channel"].toInt(0);
    s->timeGateBandStop = gate["bandStop"].toBool(false);
    s->timeGateStartNs = std::max(0.0, gate["startNs"].toDouble(0.0));
    s->timeGateStopNs = std::max(0.0, gate["stopNs"].toDouble(100.0));
    s->timeGateWindow = gate["window"].toInt(1);
    s->twoThruEnabled = advanced["twoThruEnabled"].toBool(false);
    const QJsonObject matching = advanced["matching"].toObject();
    s->matchingEnabled = matching["enabled"].toBool(false);
    s->matchingDeembed = matching["deembed"].toBool(false);
    s->matchingPort = matching["port"].toInt(1);
    QVector<QPair<int, double>> components;
    for (const QJsonValue &value : matching["components"].toArray()) {
        const QJsonObject co = value.toObject();
        components.append({co["type"].toInt(0), co["value"].toDouble(0.0)});
    }
    s->matchingComponents = components;
    s->throughNormalizationEnabled = advanced["throughNormalizationEnabled"].toBool(false);
    const QJsonObject meas = o["measure"].toObject();
    s->measureMode = meas["mode"].toInt(0);
    s->measureReverse = meas["reverse"].toBool(false);
    s->measureVf = meas["vf"].toDouble(0.66);
    s->measureSwrLimit = std::clamp(meas["swrLimit"].toDouble(2.0), 1.05, 20.0);
    s->measureCable = meas["cable"].toInt(-1);
    s->measureLength = std::max(0.0, meas["length"].toDouble(0.0));
    s->filterType = std::clamp(meas["filterType"].toInt(4), 0, 4);
    s->filterAutoMarkers = meas["filterAutoMarkers"].toBool(false);
    const QJsonObject files = o["files"].toObject();
    s->tsFormat = files["tsFormat"].toInt(0);
    s->filePrefix = files["prefix"].toString(QStringLiteral("ZeenkoVNA"));
    const QJsonObject lim = o["limit"].toObject();
    s->limitEnabled = lim["enabled"].toBool(false);
    s->limitTrace = lim["trace"].toInt(0);
    auto pointsFromJson = [](const QJsonArray &arr) {
        QVector<LimitPoint> pts;
        for (const QJsonValue &v : arr) {
            const QJsonArray pt = v.toArray();
            if (pt.size() >= 2)
                pts << LimitPoint{pt[0].toDouble(), pt[1].toDouble()};
        }
        return pts;
    };
    s->limitUpper = pointsFromJson(lim["upper"].toArray());
    s->limitLower = pointsFromJson(lim["lower"].toArray());
    const QJsonObject autoSave = o["autoSave"].toObject();
    s->autoSave = autoSave["on"].toBool(false);
    s->autoSaveDir = autoSave["dir"].toString();
    const QJsonObject calibration = o["calibration"].toObject();
    s->calApply = calibration["apply"].toBool(true);
    s->enhancedResponse = calibration["enhanced"].toBool(false);
    s->deviceCal = calibration["device"].toBool(false);
    s->langCode = o["lang"].toString(QStringLiteral("en"));
    return true;
}

// The values the main window starts with: 10-900 MHz, 201 points, C1 rectangular + C2 Smith,
// TR1 S11 LOGMAG (C1), TR2 S11 SWR (off), TR3 S11 SMITH (C2), TR4 S21 LOGMAG (C1), TR5..TR8 off,
// marker M1 on at the sweep centre, no calibration, no memories.
DeviceSettingsProfiles DeviceSettingsProfiles::fresh()
{
    DeviceSettingsProfiles store;
    store.active = 1;
    store.profiles.insert(1, defaultAppSettingsForProfile(1));
    return store;
}

DeviceSettingsProfiles DeviceSettingsProfiles::load(const QByteArray &bytes, const AppSettings &legacyFallback)
{
    if (bytes.isEmpty())
        return fresh();
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    if (root.value(QStringLiteral("version")).toInt() >= 2
        && root.value(QStringLiteral("profiles")).isObject()) {
        DeviceSettingsProfiles store;
        store.version = 2;
        store.active = std::clamp(root.value(QStringLiteral("active")).toInt(1), 0, 2);
        const QJsonObject profiles = root.value(QStringLiteral("profiles")).toObject();
        for (auto it = profiles.begin(); it != profiles.end(); ++it) {
            bool ok = false;
            const int family = it.key().toInt(&ok);
            if (!ok || family < 0 || family > 2)
                continue;
            AppSettings settings = defaultAppSettingsForProfile(family);
            if (settingsFromJson(it.value().toObject(), &settings, nullptr))
                store.profiles.insert(family, settings);
        }
        if (store.profiles.isEmpty())
            return fresh();
        if (!store.profiles.contains(store.active))
            store.active = store.profiles.firstKey();
        return store;
    }
    // Legacy single-profile state maps to LiteVNA: that was the default supported device.
    DeviceSettingsProfiles migrated;
    migrated.active = 1;
    AppSettings settings = defaultAppSettingsForProfile(1);
    const QJsonObject legacy = root.isEmpty() ? QJsonObject() : root;
    if (settingsFromJson(legacy, &settings, nullptr))
        migrated.profiles.insert(1, settings);
    else if (legacyFallback.points > 0)
        migrated.profiles.insert(1, legacyFallback);
    else
        migrated.profiles.insert(1, defaultAppSettingsForProfile(1));
    return migrated;
}

QByteArray DeviceSettingsProfiles::toJson() const
{
    QJsonObject root;
    root["version"] = 2;
    root["active"] = std::clamp(active, 0, 2);
    QJsonObject values;
    for (auto it = profiles.cbegin(); it != profiles.cend(); ++it)
        values[QString::number(it.key())] = settingsToJson(it.value());
    root["profiles"] = values;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

AppSettings DeviceSettingsProfiles::current(const AppSettings &general) const
{
    return forProfile(active, general);
}

AppSettings DeviceSettingsProfiles::forProfile(int family, const AppSettings &general) const
{
    family = std::clamp(family, 0, 2);
    AppSettings out = profiles.value(family, defaultAppSettingsForProfile(family));
    out.langCode = general.langCode;
    out.filePrefix = general.filePrefix;
    out.autoSaveDir = general.autoSaveDir;
    return out;
}

void DeviceSettingsProfiles::store(int family, const AppSettings &settings)
{
    family = std::clamp(family, 0, 2);
    profiles.insert(family, settings);
    active = family;
}

void DeviceSettingsProfiles::reset(int family, const AppSettings &general)
{
    AppSettings fresh = defaultAppSettingsForProfile(family);
    fresh.langCode = general.langCode;
    fresh.filePrefix = general.filePrefix;
    fresh.autoSaveDir = general.autoSaveDir;
    store(family, fresh);
}

AppSettings defaultAppSettings()
{
    return defaultAppSettingsForProfile(1);
}

bool migrateTraceDefaults(AppSettings *s, int family)
{
    if (!s)
        return false;
    // Default sets a stored profile can hold: the common one, the LibreVNA one, and the variant an
    // older ZeenkoVNA build used for the LibreVNA profile (TR7 = S12 on chart 1, TR8 = S22 on
    // chart 2). A profile holding one of those untouched sets moves to its family's current
    // defaults; anything the user changed is left alone.
    struct Entry { int channel; int fmt; int chart; };
    static const Entry base[8] = {
        {0, int(Format::LogMag), 0}, {0, int(Format::Swr), -1}, {0, int(Format::Smith), 1},
        {1, int(Format::LogMag), 0}, {0, int(Format::Phase), -1}, {0, int(Format::Smith), -1},
        {1, int(Format::LogMag), -1}, {1, int(Format::Smith), -1}};
    static const Entry libre[8] = {
        {0, int(Format::LogMag), 0}, {1, int(Format::LogMag), 0}, {2, int(Format::LogMag), 0},
        {3, int(Format::LogMag), 0}, {0, int(Format::Smith), 1}, {3, int(Format::Smith), 1},
        {1, int(Format::LogMag), -1}, {1, int(Format::Smith), -1}};
    static const Entry legacyLibre[8] = {
        {0, int(Format::LogMag), 0}, {0, int(Format::Swr), -1}, {0, int(Format::Smith), 1},
        {1, int(Format::LogMag), 0}, {0, int(Format::Phase), -1}, {0, int(Format::Smith), -1},
        {2, int(Format::LogMag), 0}, {3, int(Format::Smith), 1}};
    const auto matches = [s](const Entry *table) {
        for (int i = 0; i < 8; ++i) {
            const TraceSetting &t = s->traces[i];
            if (t.channel != table[i].channel || t.fmt != table[i].fmt || t.chart != table[i].chart)
                return false;
        }
        return true;
    };
    const bool isBase = matches(base), isLibre = matches(libre), isLegacy = matches(legacyLibre);
    if (!isBase && !isLibre && !isLegacy)
        return false;   // customised: never rewritten
    const AppSettings fresh = defaultAppSettingsForProfile(family);
    bool same = true;
    for (int i = 0; i < 8; ++i) {
        const TraceSetting &a = s->traces[i];
        const TraceSetting &b = fresh.traces[i];
        if (a.channel != b.channel || a.fmt != b.fmt || a.chart != b.chart)
            same = false;
    }
    if (same)
        return false;   // already the current defaults of this family
    for (int i = 0; i < 8; ++i)
        s->traces[i] = fresh.traces[i];
    return true;
}

QStringList traceColorNames()
{
    static const QStringList names{
        QStringLiteral("#e8c547"), QStringLiteral("#3fb7e8"), QStringLiteral("#e8579b"),
        QStringLiteral("#6ae86a"), QStringLiteral("#c39bd3"), QStringLiteral("#f0a35e"),
        QStringLiteral("#48c9b0"), QStringLiteral("#d98880")};
    return names;
}

AppSettings defaultAppSettingsForProfile(int family)
{    AppSettings s;
    s.startMHz = family == 0 ? 0.1 : 10.0;
    s.stopMHz = family == 0 ? 900.0 : family == 2 ? 6000.0 : 6300.0;
    s.points = 201;
    s.mode = 0;
    s.avg = 1;
    s.avgDiscard = 0;
    s.accumMode = 0;
    s.accumDepth = 8;
    s.cwMHz = 435.0;   // the CW frequency the window starts with
    s.slotKind[0] = 1;  // C1 rectangular
    s.slotKind[1] = 2;  // C2 Smith
    s.slotKind[2] = 0;
    s.slotKind[3] = 0;
    s.displayLayout = 1;  // two charts, left / right
    s.smithReadout = 0;
    s.smithAdmittance = false;
    s.smithConstants = false;
    // the reference implementation's `default_traces()`: TR1 S11 LOGMAG and TR4 S21 LOGMAG on chart 1, TR3 S11 SMITH
    // on chart 2, the rest switched off.
    struct TraceDefault { int channel; Format fmt; int chart; };
    static const TraceDefault kTraces[8] = {
        {0, Format::LogMag, 0},    // TR1 S11 LOGMAG on C1
        {0, Format::Swr, -1},      // TR2 S11 SWR (off)
        {0, Format::Smith, 1},     // TR3 S11 SMITH on C2
        {1, Format::LogMag, 0},    // TR4 S21 LOGMAG on C1
        {0, Format::Phase, -1},    // TR5 S11 PHASE (off)
        {0, Format::Smith, -1},    // TR6 S11 SMITH (off)
        {1, Format::LogMag, -1},   // TR7 S21 LOGMAG (off)
        {1, Format::Smith, -1}};   // TR8 S21 SMITH (off)
    // the reference implementation's `libre_vna_traces()` for a full two-port VNA: the rectangular chart shows all four
    // parameters, the Smith chart both reflections.
    static const TraceDefault kLibreTraces[8] = {
        {0, Format::LogMag, 0},    // TR1 S11 LOGMAG on C1
        {1, Format::LogMag, 0},    // TR2 S21 LOGMAG on C1
        {2, Format::LogMag, 0},    // TR3 S12 LOGMAG on C1
        {3, Format::LogMag, 0},    // TR4 S22 LOGMAG on C1
        {0, Format::Smith, 1},     // TR5 S11 SMITH on C2
        {3, Format::Smith, 1},     // TR6 S22 SMITH on C2
        {1, Format::LogMag, -1},   // TR7 S21 LOGMAG (off)
        {1, Format::Smith, -1}};   // TR8 S21 SMITH (off)
    const TraceDefault *table = family == 2 ? kLibreTraces : kTraces;
    for (int i = 0; i < 8; ++i) {
        s.traces[i].channel = table[i].channel;
        s.traces[i].fmt = int(table[i].fmt);
        s.traces[i].chart = table[i].chart;
        s.traces[i].color = traceColorNames().value(i);
        // The scale (and whether auto scale starts on) is the format's WebVNA default: LOGMAG /
        // PHASE / SWR start with a fixed scale, everything else auto scales. Sharing the table with
        // the UI keeps a fresh window, "Reset all settings" and a format change in agreement.
        const FormatScaleDefaults sd = scaleDefaultsForFormat(Format(table[i].fmt));
        s.traces[i].perDiv = sd.perDiv;
        s.traces[i].ref = sd.ref;
        s.traces[i].refPos = sd.refPos;
        s.traces[i].autoScale = sd.autoOn;
    }
    s.logX = false;
    s.markerOn[0] = true;   // M1 enabled at the sweep centre
    s.markerHz[0] = 455e6;
    s.markerOn[1] = false;
    for (int i = 0; i < 8; ++i) {
        s.markerTrace[i] = 0;
        s.markerTracking[i] = -1;
        s.markerGroup[i] = -1;
    }
    s.deltaRef = -1;
    s.searchBwLevel = 3.0;
    s.searchTarget = 0.0;
    s.measureMode = 0;
    s.measureReverse = false;
    s.measureVf = 0.66;
    s.measureSwrLimit = 2.0;
    s.measureCable = -1;
    s.measureLength = 0.0;
    s.filterType = 4;
    s.filterAutoMarkers = false;
    s.displayZ0 = 50.0;
    s.timeGateEnabled = false;
    s.timeGateChannel = 0;
    s.timeGateBandStop = false;
    s.timeGateStartNs = 0.0;
    s.timeGateStopNs = 100.0;
    s.timeGateWindow = 1;
    s.twoThruEnabled = false;
    s.matchingEnabled = false;
    s.matchingDeembed = false;
    s.matchingPort = 1;
    s.matchingComponents.clear();
    s.throughNormalizationEnabled = false;
    s.tsFormat = 0;
    s.filePrefix = QStringLiteral("ZeenkoVNA");
    s.limitEnabled = false;
    s.limitTrace = 0;
    s.autoSave = false;
    s.calApply = true;
    s.enhancedResponse = false;
    s.deviceCal = false;
    s.startContinuous = family == 2;   // LibreVNA starts sweeping when connected; nanoVNA/LiteVNA do not
    s.segmentedSweep = false;
    s.segments.clear();
    s.langCode = QStringLiteral("auto");   // follow the system locale, like a fresh profile
    return s;
}
