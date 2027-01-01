// Standalone UI regression test. Link against the application objects (except src/main.cpp).
// Run with QT_QPA_PLATFORM=offscreen; no device or hardware is opened.
#include <QtWidgets>
#include <QtCore>
#include <memory>
#include <optional>
#include <complex>
#include "ui/mainwindow.h"
#include "ui/firmwaredialog.h"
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
    QComboBox *format = window.m_traceFmtCombos.at(0);
    const int smith = format->findData(int(Format::Smith));
    check(smith >= 0, "Smith format is available");
    if (smith >= 0) {
        format->setCurrentIndex(smith);
        app.processEvents();
        check(window.m_traces[0].math == 0, "switching to Smith clears unsupported trace math");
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
    window.disconnectDevice();
    window.connectDemo(true);
    wait.restart();
    while (!window.m_linkUp && wait.elapsed() < 5000)
        app.processEvents(QEventLoop::AllEvents, 20);
    check(window.m_linkUp && !window.m_simReplay && window.m_activeCalIdentity == QStringLiteral("sim/2"),
          "reconnect from file mode opens a normal two-port demo");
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
    setReferenceImpedance(50.0);
    return failures ? 1 : 0;
}
};

int main(int argc, char **argv) { return MainWindowReviewTest::run(argc, argv); }
