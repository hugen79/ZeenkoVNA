// Standalone UI regression test. Link against the application objects (except src/main.cpp).
// Run with QT_QPA_PLATFORM=offscreen; no device or hardware is opened.
#include <QtWidgets>
#include <QtCore>
#include <memory>
#include <optional>
#include <complex>
#include "ui/mainwindow.h"
#include "ui/firmwaredialog.h"
#include "ui/gateeditor.h"
#include "ui/tdrpeaks.h"
#include "core/export.h"
#include "core/units.h"
#include "core/analysis.h"
#include "ui/i18n.h"
#include "ui/traceprocessing.h"
#include <cstdio>
#include <cmath>

static int failures;
static void check(bool ok, const char *message)
{
    std::printf("%s %s\n", ok ? "ok:" : "FAIL:", message);
    failures += !ok;
}

struct MainWindowReviewTest {
static int run(int argc, char **argv)
{
    QTemporaryDir temp;
    qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
    qputenv("XDG_DATA_HOME", temp.path().toUtf8());
    qputenv("APPDATA", temp.path().toUtf8());
    qputenv("LOCALAPPDATA", temp.path().toUtf8());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("ReviewProfilesTest");
    QCoreApplication::setApplicationName(QStringLiteral("ReviewProfilesTest-") + QFileInfo(temp.path()).fileName());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QSettings().clear();
    MainWindow window;
    check(window.m_portExtensionBtn && window.m_portExtensionDialog
              && window.m_portExtensionDialog->objectName() == QStringLiteral("portExtensionDialog")
              && window.m_peS11Delay && window.m_peS11Delay->window() == window.m_portExtensionDialog,
          "port extension is an independent Calibrate sub-dialog");
    window.m_portExtensionBtn->click();
    app.processEvents();
    check(window.m_portExtensionDialog->isVisible(), "Calibrate button opens the port-extension sub-dialog");
    window.m_portExtensionDialog->close();
    check(window.m_processingTabs && window.m_processingTabs->count() == 2
              && window.m_deembeddingPage && window.m_twoThruSection && window.m_throughSection
              && window.m_fixtureTools && window.m_peS21Wrap,
          "port extension and de-embedding share one Calibrate window with capability sections");
    {
        FirmwareDialog dialog;
        dialog.m_busy = true;
        dialog.show();
        app.processEvents();
        dialog.close();
        check(dialog.isVisible(), "DFU dialog refuses close during firmware operation");
        window.m_fwDialog = &dialog;
        QCloseEvent closeEvent;
        window.closeEvent(&closeEvent);
        check(!closeEvent.isAccepted(), "main window refuses close during DFU operation");
        window.m_fwDialog = nullptr;
        dialog.m_busy = false;
        dialog.close();
        check(!dialog.isVisible(), "DFU dialog closes when firmware operation ends");
    }
    const QString real = QStringLiteral("device/1/73657269616c2f41");
    const QString other = QStringLiteral("device/1/73657269616c2f42");
    const QString sim = QStringLiteral("sim/1");
    QSettings settings;
    settings.setValue(QStringLiteral("profiles/activeCalibration/1"), QByteArray("legacy"));
    window.m_activeCalIdentity = real;
    window.m_cal.freqs = {1e6, 2e6};
    window.m_cal.name = QStringLiteral("real");
    window.m_calActive = true;
    window.saveActiveCalibration(1);
    const QString realKey = QStringLiteral("profiles/activeCalibrationV2/") + real;
    const QByteArray realData = settings.value(realKey).toByteArray();
    check(!realData.isEmpty(), "real calibration persisted under serial identity");
    window.m_activeCalIdentity = sim;
    window.m_cal.name = QStringLiteral("simulator");
    window.saveActiveCalibration(1);
    check(settings.value(realKey).toByteArray() == realData, "simulator save leaves real calibration intact");
    window.m_calActive = false;
    window.saveActiveCalibration(1);
    check(settings.value(realKey).toByteArray() == realData, "simulator clear leaves real calibration intact");
    window.m_activeCalIdentity = other;
    window.m_peS21Offset->setValue(3.0);
    check(!window.loadActiveCalibration(1) && !window.m_calActive, "second serial does not inherit first or legacy calibration");
    check(window.m_peS21Offset->value() == 0.0, "missing calibration resets port extension controls");
    settings.setValue(QStringLiteral("profiles/activeCalibrationV2/") + other, QByteArray("invalid"));
    window.m_peS21Offset->setValue(4.0);
    check(!window.loadActiveCalibration(1) && window.m_peS21Offset->value() == 0.0,
          "invalid calibration resets port extension controls");
    window.m_activeCalIdentity.clear();
    window.m_calActive = false;
    window.saveActiveCalibration(1);
    check(settings.value(realKey).toByteArray() == realData, "unknown identity cannot clear real data");
    check(settings.value(QStringLiteral("profiles/activeCalibration/1")).toByteArray() == "legacy", "legacy active calibration preserved");

    window.m_calSlotProfiles[real].insert(QStringLiteral("same"), QJsonObject{{QStringLiteral("owner"), QStringLiteral("real")}});
    window.m_calSlotProfiles[sim].insert(QStringLiteral("same"), QJsonObject{{QStringLiteral("owner"), QStringLiteral("sim")}});
    window.m_legacyCalSlots = QJsonObject{{QStringLiteral("version"), 2}};
    QString error;
    check(window.saveCalibrationSlots(&error), "save isolated named slots");
    window.m_calSlotProfiles.clear();
    window.m_legacyCalSlots = {};
    window.loadCalibrationSlots();
    check(window.m_calSlotProfiles.value(real).value(QStringLiteral("same")).value(QStringLiteral("owner")) == QJsonValue(QStringLiteral("real")), "real named slot restored");
    check(window.m_calSlotProfiles.value(sim).value(QStringLiteral("same")).value(QStringLiteral("owner")) == QJsonValue(QStringLiteral("sim")), "simulator named slot restored separately");
    check(window.m_legacyCalSlots.value(QStringLiteral("version")) == 2, "legacy slots retained separately");

    // Reproduce the UI failures from the review with deterministic synthetic data.
    QVector<SweepPoint> data;
    for (int i = 0; i <= 8; ++i) {
        const double f = (100 + i) * 1e6;
        SweepPoint p;
        p.freqHz = f;
        constexpr double pi = 3.14159265358979323846;
        p.s11 = std::polar(0.5, -2 * pi * f * 10e-9);
        p.s22 = std::polar(0.4, -2 * pi * f * 20e-9);
        p.s21 = std::pow(10., -2. * std::abs(i - 4) / 20.);
        data << p;
    }
    window.m_data = data;
    window.m_channelsShowReverse = true;
    window.m_measureDirection->setCurrentIndex(window.m_measureDirection->findData(1));
    window.m_measureMode->setCurrentIndex(window.m_measureMode->findData(6));
    window.m_measureLength->setValue(1.0);
    window.m_measureUseVfBtn->click();
    check(std::abs(window.m_measureVf->value() - 0.3336) < 0.001, "reverse cable VF uses S22");

    window.m_activeMarker = 0;
    window.m_traces[0].channel = 1;
    window.m_traces[0].fmt = Format::LogMag;
    window.m_traces[0].math = 0;
    window.m_markers[0] = {true, 104e6, 0, -1};
    window.m_searchBwLevel->setValue(6.0);
    window.m_searchCombo->setCurrentIndex(window.m_searchCombo->findData(int(SearchMode::BandwidthLower)));
    window.searchMarker();
    check(std::abs(window.m_markers[0].freqHz - 101e6) < 1.0, "manual bandwidth search honors level");

    window.resetPortExtension();
    window.m_traces[0].channel = 3;
    window.m_markers[0] = {true, 104e6, 0, -1};
    window.markerOperation(4);
    const double expectedLength = window.m_peS22Delay->value() * 299792458.0 * window.m_peVf->value() / 2.0;
    check(std::abs(window.m_peS22Len->value() - expectedLength) < 1e-5, "S22 marker delay synchronizes length");

    window.m_measureDirection->setCurrentIndex(0);
    window.m_measureMode->setCurrentIndex(0);
    window.m_measureSwr->setValue(2.0);
    for (auto &p : data) p.s11 = Complex(0.5, 0.0);
    setLanguage(Lang::En);
    window.updateMeasurePanel(data);
    check(window.m_measureView->toPlainText().contains(QStringLiteral("No points")), "unmatched SWR is not reported as passing");

    window.m_dataHasReverse = false;
    window.m_markerDetailChannel->setCurrentIndex(window.m_markerDetailChannel->findData(3));
    window.m_markerDetailManualChannel = true;
    window.updateMarkerDetail(data);
    check(window.m_markerDetailChannel->currentData().toInt() < 2, "unmeasured S22 unavailable in detail card");

    window.m_traces[0].math = 1;
    window.m_traces[0].mathPipeline << TraceMathOperation{TraceMathType::MemoryDivide, 1, 3, QString()};
    QComboBox *format = window.m_traceFmtCombos.at(0);
    const int smith = format->findData(int(Format::Smith));
    check(smith >= 0, "Smith format is available");
    if (smith >= 0) {
        format->setCurrentIndex(smith);
        app.processEvents();
        check(window.m_traces[0].math == 0 && window.m_traces[0].mathPipeline.isEmpty(),
              "switching to Smith clears unsupported trace math");
    }

    window.m_data = data;
    window.m_dataHasTransmission = true;
    window.m_dataHasReverse = false;
    window.m_autoSaveDir = temp.path();
    window.m_autoSave = true;
    window.autoSaveSweep();
    window.autoSaveSweep();
    const QStringList saved = QDir(temp.path()).entryList({QStringLiteral("*.s2p")}, QDir::Files);
    check(saved.size() == 2, "autosave keeps every forward S21 sweep as S2P");
    if (!saved.isEmpty()) {
        QFile file(QDir(temp.path()).filePath(saved.first()));
        check(file.open(QIODevice::ReadOnly) && file.readAll().contains("not measured"),
              "synthetic reverse values are labeled in exported S2P");
    }

    // Exercise actual opened/disconnected events and replay switching without hardware.
    window.m_autoSave = false;
    window.m_startContinuous = false;
    window.connectDemo(false);
    QElapsedTimer wait;
    wait.start();
    while (!window.m_linkUp && wait.elapsed() < 5000)
        app.processEvents(QEventLoop::AllEvents, 20);
    check(window.m_linkUp && window.m_activeCalIdentity == QStringLiteral("sim/1"),
          "simulator opened with its own calibration identity");
    check(window.m_pePort2Wrap->isHidden() && window.m_peS12Wrap->isHidden()
              && window.m_twoThruSection->isHidden() && window.m_fixtureTools->isHidden()
              && !window.m_peS21Wrap->isHidden() && !window.m_throughSection->isHidden(),
          "one-port capability panel hides Port 2, S12, 2xThru and S2P fixtures");
    const QString replayPath = QDir(temp.path()).filePath(QStringLiteral("replay.s1p"));
    QFile replay(replayPath);
    check(replay.open(QIODevice::WriteOnly)
              && replay.write("# MHz S RI R 50\n100 .2 0\n101 .3 0\n102 .4 0\n") > 0,
          "write replay fixture");
    replay.close();
    window.m_correction.s11Delay = 5e-9;
    check(window.importSimulatorFile(replayPath), "import simulator replay");
    check(window.m_simReplay && window.m_activeCalIdentity.startsWith(QStringLiteral("replay/")),
          "replay enters an isolated identity");
    check(window.displayData(data).first().s11 == data.first().s11,
          "replay does not apply prior simulator calibration or port extension");
    const auto throughPath = temp.filePath("replay-through.s2p");
    QFile throughReplay(throughPath);
    check(throughReplay.open(QIODevice::WriteOnly) && throughReplay.write(
        "# MHz S RI R 50\n100 0 0 .8 0 .7 0 0 0\n101 0 0 .8 0 .7 0 0 0\n102 0 0 .8 0 .7 0 0 0\n") > 0,
        "write nonreciprocal S2P fixture");
    throughReplay.close();
    check(window.importSimulatorFile(throughPath), "switch from S1P to measured two-port file");
    wait.restart();
    while (window.m_sweepPending && wait.elapsed() < 5000)
        app.processEvents(QEventLoop::AllEvents, 20);
    check(window.m_frameReplay && window.m_dataHasReverse && window.m_dataHasTransmission
        && window.loadFixtureSide(0,throughPath,&error), "replay records the actual channels and loads a full fixture");
    window.m_networkEnabled->setChecked(true);
    const auto bare = window.exportFrame();
    check(bare.data.size() == 3 && std::abs(bare.data[0].s21 - 1.) < 1e-10
          && std::abs(bare.data[0].s12 - 1.) < 1e-10, "offline replay de-embeds its known nonreciprocal S2P");
    check(window.importSimulatorFile(replayPath) && !window.m_networkEnabled->isChecked()
          && window.m_fixture[0].points.isEmpty(), "loading a different DUT clears external fixtures");
    window.disconnectDevice();
    window.connectDemo(true);
    wait.restart();
    while (!window.m_linkUp && wait.elapsed() < 5000)
        app.processEvents(QEventLoop::AllEvents, 20);
    check(window.m_linkUp && !window.m_simReplay && window.m_activeCalIdentity == QStringLiteral("sim/2"),
          "reconnect from file mode opens a normal two-port demo");
    check(!window.m_pePort2Wrap->isHidden() && !window.m_peS12Wrap->isHidden()
              && !window.m_twoThruSection->isHidden() && !window.m_fixtureTools->isHidden(),
          "two-port capability panel exposes Port 2, S12, 2xThru and S2P fixtures");
    window.disconnectDevice();

    // A newer version may contain unknown data: do not overwrite even if a save is requested.
    const QString slotPath = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                                 .filePath(QStringLiteral("cal-slots.json"));
    const QByteArray future = R"({"version":4,"profiles":{},"extra":{"calibration":"keep"}})";
    QFile futureFile(slotPath);
    check(futureFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
              && futureFile.write(future) == future.size(), "write future calibration file fixture");
    futureFile.close();
    window.m_calSlotReadError.clear();
    window.loadCalibrationSlots();
    check(!window.m_calSlotReadError.isEmpty(), "unknown calibration version rejected");
    error.clear();
    check(!window.saveCalibrationSlots(&error) && !error.isEmpty(), "unknown calibration file blocks writes");
    check(futureFile.open(QIODevice::ReadOnly) && futureFile.readAll() == future,
          "future calibration file remains byte-for-byte unchanged");
    futureFile.close();

    const QByteArray unexpectedV3 = R"({"version":3,"profiles":{},"futureFeature":true})";
    check(futureFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
              && futureFile.write(unexpectedV3) == unexpectedV3.size(), "write unknown v3 field fixture");
    futureFile.close();
    window.m_calSlotReadError.clear();
    window.loadCalibrationSlots();
    check(!window.m_calSlotReadError.isEmpty() && !window.saveCalibrationSlots(&error),
          "unrecognized v3 field also blocks lossy overwrite");
    check(futureFile.open(QIODevice::ReadOnly) && futureFile.readAll() == unexpectedV3,
          "unrecognized v3 data remains unchanged");
    // Advanced de-embedding display options. The fixture/through captures are session data, but
    // the reference impedance and matching network must round-trip through AppSettings.
    window.m_referenceZ0 = 75.0;
    setReferenceImpedance(75.0);
    window.m_displayZ0Spin->setValue(75.0);
    window.m_calActive = false;
    window.m_accumDataValid = false;
    window.m_data.clear();
    SweepPoint matched;
    matched.freqHz = 100e6;
    window.m_data << matched;
    const QVector<SweepPoint> at75 = window.displayData();
    check(at75.size() == 1 && std::abs(at75[0].s11.real() + 0.2) < 1e-9,
          "75 ohm display renorms a 50 ohm matched load to -0.2");

    window.m_activeMarker = 0;
    window.m_markers[0] = {true, 100e6, 0, -1, 0};
    window.m_markers[1] = {true, 200e6, 0, -1, 0};
    window.propagateMarkerGroup(0);
    check(std::abs(window.m_markers[1].freqHz - 100e6) < 1e-9,
          "linked markers move to the same frequency");

    AppSettings advanced = window.captureSettings();
    advanced.displayZ0 = 75.0;
    advanced.timeGateEnabled = true;
    advanced.timeGateChannel = 3;
    advanced.timeGateStartNs = 5.0;
    advanced.timeGateStopNs = 25.0;
    advanced.matchingEnabled = true;
    advanced.matchingDeembed = true;
    advanced.matchingPort = 2;
    advanced.matchingComponents = {{int(MatchingComponentType::SeriesL), 10e-9}};
    window.applySettings(advanced);
    const AppSettings advancedOut = window.captureSettings();
    check(advancedOut.timeGateEnabled && advancedOut.timeGateChannel == 3
              && advancedOut.timeGateStartNs == 5.0 && advancedOut.timeGateStopNs == 25.0,
          "time gate settings round-trip");
    check(advancedOut.matchingEnabled && advancedOut.matchingDeembed && advancedOut.matchingPort == 2
              && advancedOut.matchingComponents.size() == 1,
          "matching network settings round-trip");
    check(!window.m_twoThruCheck->isChecked() && window.m_throughNormData.isEmpty(),
          "session-only fixture captures are cleared on settings import");
    window.applySettings(defaultAppSettings());
    window.m_continuous = false;
    window.m_deviceCal = window.m_frameDeviceCal = false;
    window.m_frameReplay = window.m_simReplay = false;
    window.m_calActive = false;
    window.m_correction = {};
    window.m_data.clear();
    for (int i = 0; i < 5; ++i)
        window.m_data.append({(100 + i) * 1e6, .1, .5, .5, .1});
    window.m_dataHasReverse = window.m_dataHasTransmission = true;
    window.m_activeTrace = window.m_limitTrace = 0;
    window.m_limitEnabled = true;
    window.m_limitUpper = {{1e8,-5}};
    window.m_limitLower.clear();
    window.show();
    app.processEvents();
    window.updatePaneData();
    auto *pane = window.m_panes.first();
    check(pane->m_limitPass && pane->m_limitTested == 5, "paused baseline is -20 dB under a -5 dB mask");
    window.m_memMathCombo->setCurrentIndex(window.m_memMathCombo->findData(5));
    check(!pane->m_limitPass && pane->m_limitFailed == 5, "Normalize peak invalidates old PASS immediately");
    window.m_memMathCombo->setCurrentIndex(0);
    window.storeMemory(0);
    window.m_refFiles = {window.m_data};
    window.m_refChannels = {{true,true}};
    window.pushRefs();
    window.m_displayZ0Spin->setValue(75);
    const auto converted = window.displayData();
    check(!converted.isEmpty() && !pane->m_memories[0].isEmpty() && !pane->m_refs.isEmpty()
              && pane->m_memories[0][0].s11 == converted[0].s11 && pane->m_refs[0][0].s11 == converted[0].s11,
          "reference and chart memory update from the original snapshot at 75 ohms");
    window.m_displayZ0Spin->setValue(50);
    window.m_timeGateStart->setValue(200);
    window.m_timeGateStop->setValue(100);
    window.m_timeGateCheck->setChecked(true);
    check(!window.m_processingError.isEmpty() && pane->m_data.isEmpty() && !pane->m_limitPass
              && pane->m_limitInvalid > 0 && window.exportFrame().data.isEmpty(), "invalid gate blocks PASS and export, clears stale plot");
    QTemporaryDir exports;
    window.m_autoSaveDir = exports.path();
    window.m_autoSave = true;
    window.autoSaveSweep();
    check(QDir(exports.path()).entryList(QDir::Files).isEmpty(), "invalid gate never reaches autosave");
    window.m_timeGateStart->setValue(0);
    window.m_dataSegments = {{100e6,101e6,2},{102e6,104e6,3}};
    check(window.exportFrame().data.isEmpty(), "an explicit segment gap cannot be interpolated by time gating");
    window.m_dataSegments.clear();
    window.m_timeGateCheck->setChecked(false);
    window.m_frameDeviceCal = true;
    check(window.exportFrame().data.isEmpty(), "a firmware-calibrated frame is never reinterpreted as raw");
    window.m_frameDeviceCal = false;
    const auto original = window.m_data;
    window.m_dataHasReverse = window.m_dataHasTransmission = false;
    for (auto &point : window.m_data) { point.s11 = 0.; point.s21 = {NAN,NAN}; }
    window.m_displayZ0Spin->setValue(75);
    window.autoSaveSweep();
    const auto files = QDir(exports.path()).entryList({"*.s1p"}, QDir::Files);
    QFile single(exports.filePath(files.value(0)));
    check(files.size() == 1 && single.open(QIODevice::ReadOnly) && single.readAll().contains("-2.000000000e-01"),
          "real single-port frame exports gamma -0.2 at 75 ohms");
    window.m_data = original;
    window.m_dataHasTransmission = true;
    window.autoSaveSweep();
    check(window.exportFrame().data.isEmpty() && QDir(exports.path()).entryList({"*.s2p"}, QDir::Files).isEmpty(),
          "forward-only data cannot be mislabeled as a 75 ohm two-port");
    window.m_autoSave = false;
    window.m_displayZ0Spin->setValue(50);
    window.m_dataHasReverse = true;
    window.m_linkUp = window.m_captureReady = true;
    window.m_sweepPending = window.m_calDirty = false;
    window.captureTwoThruFixture();
    check(!window.m_twoThruCheck->isChecked(), "uncalibrated fixture rejected");
    window.captureThroughNormalization();
    check(window.m_throughNormCheck->isChecked() && !window.displayData().isEmpty()
              && std::abs(window.displayData()[0].s21 - 1.) < 1e-12, "valid through applied");
    window.m_data.last().freqHz += 1e6;
    check(window.exportFrame().data.isEmpty(), "out-of-range through blocks the whole export");
    window.m_data = original;
    window.m_data[0].s21 = 0;
    window.captureThroughNormalization();
    check(!window.m_throughNormData.isEmpty() && window.m_throughNormData.first().s21 == Complex(.5),
          "rejected capture preserves previous reference");
    window.m_data = original;
    window.m_correction.s21Delay = 1e-9;
    window.updatePaneData();
    check(window.m_throughNormData.isEmpty() && window.displayData().isEmpty(), "changed plane requires explicit clear or recapture");
    window.clearThroughNormalization();
    window.m_activeDeviceProfile = 2;
    window.m_calActive = window.m_calApply = true;
    window.m_fullCal.emplace();
    auto &cal = *window.m_fullCal;
    for (const auto &point : original)
        cal.freqs << point.freqHz;
    for (auto *dir : {&cal.forward, &cal.reverse}) {
        dir->directivity.fill(0., original.size());
        dir->sourceMatch.fill(0., original.size());
        dir->reflectionTracking.fill(1., original.size());
        dir->loadMatch.fill(0., original.size());
        dir->transmissionTracking.fill(1., original.size());
        dir->isolation.fill(0., original.size());
    }
    window.m_correction.s12Delay = window.m_correction.s21Delay = 1e-9;
    window.m_activeCalIdentity = "sim/2";
    window.captureThroughNormalization();
    window.captureTwoThruFixture();
    const auto thru = window.exportFrame();
    check(window.m_twoThruCheck->isChecked() && !window.m_throughNormCheck->isChecked()
        && window.m_throughNormData.isEmpty() && thru.data.size() == original.size()
        && std::all_of(thru.data.cbegin(), thru.data.cend(), [](const SweepPoint &p) {
            return std::abs(p.s11) < 1e-9 && std::abs(p.s22) < 1e-9
                && std::abs(p.s21 - 1.) < 1e-9 && std::abs(p.s12 - 1.) < 1e-9;
        }), "2xThru uses the same extended plane as the DUT and excludes through normalization");
    const QString snapPath = temp.filePath("fixture.zref");
    refdata::Snapshot snap;
    check(window.saveReferenceFile(snapPath, &error) && refdata::load(snapPath, &snap, &error)
              && snap.kind == refdata::Kind::TwoThru && window.validateReferenceFile(snap, &error),
          "2xThru snapshot file validates against the same calibration and plane");
    window.clearTwoThruFixture();
    ++window.m_connectionRevision;
    check(window.validateReferenceFile(snap, &error), "same identified device can restore after reconnect");
    window.m_correction.s12Delay = 2e-9;
    check(!window.validateReferenceFile(snap, &error), "changed extension rejects saved reference");
    window.m_correction.s12Delay = 1e-9;
    window.m_fullCal->forward.directivity[0] = .001;
    check(!window.validateReferenceFile(snap, &error), "changed error box rejects saved reference");
    window.m_fullCal->forward.directivity[0] = 0.;
    window.installReference(snap);
    const auto restored = window.exportFrame();
    check(restored.data.size() == original.size() && std::abs(restored.data[0].s21 - 1.) < 1e-9,
          "restored reference uses its stored plane exactly once");
    window.clearTwoThruFixture();
    window.m_correction = {};
    const QString sidePath = temp.filePath("left.s2p");
    const QString missingPath = temp.filePath("incomplete.s2p");
    const auto writeSide = [&](const QString &path, bool complete) {
        QFile file(path);
        auto network = original;
        for (auto &p : network) {p.s11 = p.s22 = 0.; p.s21 = .8; p.s12 = .6;}
        return file.open(QIODevice::WriteOnly) && file.write(touchstoneS2P(network,50,TouchstoneFormat::RI,{},complete).toUtf8()) > 0;
    };
    check(writeSide(sidePath,true) && writeSide(missingPath,false)
          && window.loadFixtureSide(0,sidePath,&error) && window.loadFixtureSide(1,sidePath,&error)
          && !window.m_networkEnabled->isChecked(), "loading independent networks does not apply without consent");
    window.m_fixture[1].flip->setChecked(true);
    window.m_networkEnabled->setChecked(true);
    const auto recovered = window.exportFrame();
    check(recovered.data.size() == original.size() && std::abs(recovered.data[0].s21 - .5/.48) < 1e-9,
          "independently flipped left/right de-embedding reaches export");
    check(!window.loadFixtureSide(0,missingPath,&error) && window.m_networkEnabled->isChecked()
            && window.m_fixture[0].name == "left.s2p", "placeholder S12/S22 cannot replace live S2P network");
    window.m_calActive = false;
    check(window.displayData().isEmpty(), "live de-embedding requires full calibration");
    window.m_frameReplay = true;
    check(!window.displayData().isEmpty(), "finished S2P replay permits explicit fixture removal");
    window.m_frameReplay = false;
    window.resetFixtureNetworks();
    window.m_fullCal.reset();
    window.m_calActive = false;
    window.m_activeDeviceProfile = 1;
    window.m_activeCalIdentity = "sim/1";
    window.m_dataHasReverse = false;
    window.captureThroughNormalization();
    check(window.m_forwardThrough && window.m_throughNormCheck->isChecked()
            && !window.m_throughDirection->isEnabled() && window.saveReferenceFile(snapPath, &error)
            && refdata::load(snapPath, &snap, &error) && snap.kind == refdata::Kind::ForwardThrough,
          "automatic single-direction capture saves S11/S21 only");
    window.clearThroughNormalization();
    window.m_dataHasReverse = true;
    window.m_throughDirection->setCurrentIndex(1);
    window.captureThroughNormalization();
    const auto only = window.exportFrame();
    check(only.data.size() == original.size() && only.data[0].s21 == Complex(1.)
              && only.data[0].s12 == original[0].s12, "explicit S21 mode preserves measured S12");
    window.clearThroughNormalization();
    check(!window.m_throughDirection->currentData().toBool(), "clearing through restores Automatic direction");
    window.m_throughDirection->setCurrentIndex(0);
    window.m_linkUp = false;
    window.m_correction = {};
    window.m_markers[0] = {true,100e6,0,-1,0};
    window.m_markers[1] = {true,100e6,0,int(SearchMode::Max),0};
    window.m_activeMarker = 0;
    window.m_data[2].s11 = .6;
    window.updateMarkers();
    check(window.m_markers[0].freqHz == 102e6 && window.m_markers[1].freqHz == 102e6,
          "linked marker tracking does not depend on focus");
    window.m_cal = {};
    window.m_kit = idealKit();
    for (const auto &p : original) {
        window.m_cal.freqs << p.freqHz;
        window.m_cal.open << Complex(0,-1); window.m_cal.shrt << Complex(-1); window.m_cal.load << Complex(0);
    }
    window.m_cal.stdOpen = window.m_cal.open;
    window.m_cal.stdShort = window.m_cal.shrt;
    window.m_cal.stdLoad = window.m_cal.load;
    window.m_calApply = true;
    window.m_pendingCapture = MainWindow::PendingCapture{3,{}};
    window.applyPendingCapture(original);
    window.applyCalStaged();
    check(!window.m_cal.stdOpen.isEmpty() && window.m_terms.valid
          && std::abs(window.displayData(original,false).first().s11 - .1) < 1e-10,
          "adding a through preserves electronic reflection standards");
    window.m_linkUp = true;
    window.m_activeRequest = {};
    window.m_activeRequest.deviceCal = false;
    window.m_accumMode->setCurrentIndex(window.m_accumMode->findData(int(SweepAccumulator::Mode::Average)));
    window.onSweepFinished(original, {});
    check(window.m_accumDataValid && !window.exportFrame().data.isEmpty(), "valid sweep enters the accumulator");
    window.onSweepFinished({}, QStringLiteral("missing index"));
    check(!window.m_accumDataValid && window.exportFrame().data.isEmpty() && !pane->m_limitPass
              && !window.m_captureReady, "lost pass cannot reuse a prior PASS or accumulated data");
    window.onSweepFinished(original, {});
    check(window.m_processingError.isEmpty() && !window.displayData().isEmpty(), "fresh pass recovers after acquisition failure");
    window.m_dataHasReverse = true;
    window.m_dataHasTransmission = true;
    window.captureThroughNormalization();
    check(!window.m_throughNormData.isEmpty(), "through reference captured before transient failure");
    window.onSweepFinished({}, QStringLiteral("missing index"));
    check(!window.m_throughNormData.isEmpty(), "transient acquisition failure does not discard the captured reference");
    window.onSweepFinished(original, {});
    check(window.m_processingError.isEmpty() && std::abs(window.displayData()[0].s21 - 1.) < 1e-10,
          "reference remains usable after a transient acquisition failure");
    window.clearThroughNormalization();
    auto badChannel = original;
    badChannel[0].s21 = Complex(std::numeric_limits<double>::quiet_NaN(), 0);
    window.onSweepFinished(badChannel, {});
    check(!window.m_acquisitionError.isEmpty() && window.m_data.isEmpty() && window.exportFrame().data.isEmpty(),
          "an invalid measured channel is a failed sweep, not a silent single-port downgrade");
    window.onSweepFinished(original, {});
    check(window.m_acquisitionError.isEmpty() && !window.m_data.isEmpty(), "a valid sweep recovers after an invalid channel");
    window.m_accumMode->setCurrentIndex(window.m_accumMode->findData(int(SweepAccumulator::Mode::Off)));
    window.m_calActive = false;
    window.m_timeGateStart->setValue(200);
    window.m_timeGateStop->setValue(100);
    window.m_timeGateCheck->setChecked(true);
    QTimer::singleShot(0, &window, [&] {
        auto *dlg = qobject_cast<GateEditor *>(QApplication::activeModalWidget());
        check(dlg != nullptr, "gate dialog can repair an invalid existing gate");
        if (!dlg) { if (auto *box = qobject_cast<QDialog *>(QApplication::activeModalWidget())) box->reject(); return; }
        dlg->findChild<QDoubleSpinBox *>("gateStart")->setValue(20.);
        dlg->findChild<QDoubleSpinBox *>("gateStop")->setValue(300.);
        dlg->findChild<QComboBox *>("gateType")->setCurrentIndex(1);
        if (dlg->findChild<QPushButton *>("gateApply")->isEnabled()) dlg->accept(); else dlg->reject();
    });
    window.editTimeGate();
    check(window.m_timeGateStart->value() == 20. && window.m_timeGateStop->value() == 300.
          && window.currentTimeGateOptions().bandStop && !window.displayData().isEmpty(), "gate editor commits corrected settings together");
    window.m_timeGateCheck->setChecked(false);
    window.m_data.clear();
    for (int i = 0; i < 80; ++i) {
        const double f = 1e6 * (100+i);
        window.m_data.append({f, std::polar(.65, -2.0 * 3.141592653589793 * f * 123.046875e-9), .5, .5, .2});
    }
    window.m_tdrMode->setCurrentIndex(window.m_tdrMode->findData(2));
    window.m_tdrXAxis->setCurrentIndex(window.m_tdrXAxis->findData(0));
    window.m_tdrPad->setCurrentIndex(window.m_tdrPad->findData(4));
    window.m_markers[1].tracking = -1;
    window.m_activeMarker = 0;
    window.m_tdrEnable->setChecked(true);
    window.refreshGraphsNow();
    const auto opts = window.currentTdrOptions();
    const auto td = computeTdrResult(window.displayData(), opts);
    QTimer::singleShot(0, &window, [&] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            if (auto *peaks = qobject_cast<TdrPeaksDialog *>(dialog)) peaks->accept(); else dialog->reject();
        }
    });
    window.showPeakTable();
    check(td.largestIndex >= 0 && window.m_markers[0].tdrSeconds == td.points[td.largestIndex].t
        && window.m_markers[0].tdrSeconds == window.m_markers[1].tdrSeconds
        && !pane->m_marks.isEmpty() && pane->m_marks[0].tdrSeconds == window.m_markers[0].tdrSeconds
        && window.m_markerTable->item(0,1)->text() == si(td.largestTime, QStringLiteral("s"),7),
        "time peak table keeps the original zero-padded sample in marker, linked group, plot and readout");
    window.stepMarker(1);
    check(td.largestIndex >= 0 && td.largestIndex + 1 < td.points.size()
          && window.m_markers[0].tdrSeconds == td.points[td.largestIndex + 1].t,
          "TDR stepping advances one FFT sample rather than one coarse frequency bin");
    window.m_linkUp = false;
    return failures ? 1 : 0;
}
};

int main(int argc, char **argv) { return MainWindowReviewTest::run(argc, argv); }
