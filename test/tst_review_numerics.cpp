// Standalone numerical and electronic-calibration regressions linked against vna_core.
#include "analysis.h"
#include "calibration.h"
#include "ecalcapture.h"
#include "simulator.h"
#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;
static void check(bool b, const char *name) { std::printf("%s %s\n", b ? "ok" : "FAIL", name); failures += !b; }

static void testForwardResponse()
{
    CalData cal;
    cal.freqs = {1e9};
    cal.kit = idealKit();
    cal.kit.thru.delayPs = 250;
    cal.open = {1.0}; cal.shrt = {-2.0 / 3.0}; cal.load = {0.0};
    cal.thru11 = {-2.0 / 13.0}; cal.thru = {Complex(0, -25.0 / 26.0)};
    const Complex thru(0, -1);
    for (bool enhanced : {false, true}) {
        cal.enhancedResponse = enhanced;
        const auto terms = computeErrorTerms(cal);
        const auto corrected = applyCalibration({{1e9, cal.thru11[0], cal.thru[0]}}, terms);
        check(terms.valid && terms.enhancedResponse == enhanced && std::abs(corrected[0].s21 - thru) < 1e-12,
              enhanced ? "enhanced response recovers -j" : "ordinary response recovers -j");
        check(enhanced ? (terms.e22.size() == 1 && std::abs(terms.e22[0] - 0.2) < 1e-12)
                       : terms.e22.isEmpty(), "load match is at the far end only in enhanced mode");
    }

    // Independent forward error box: nonzero leakage and directivity, complex source
    // and load match. The DUT is unilateral and output-matched, so its input is known.
    const Complex directivity(0.01, -0.02), source(0.12, 0.09), load(-0.08, 0.05);
    const Complex reflection(0.78, -0.06), tracking(0.82, 0.19), isolation(-0.002, 0.001);
    const auto reflect = [&](Complex g) { return directivity + reflection * g / (1.0 - source * g); };
    const Complex line(0.63, -0.52), gamma(0.28, 0.31), gain(0.49, -0.39);
    cal.open = {reflect(1.0)}; cal.shrt = {reflect(-1.0)}; cal.load = {directivity};
    cal.isolation = {isolation}; cal.stdThru = {line};
    cal.thru11 = {reflect(load * line * line)};
    cal.thru = {isolation + tracking * line / (1.0 - source * load * line * line)};
    const SweepPoint dut{1e9, reflect(gamma), isolation + tracking * gain / (1.0 - source * gamma)};
    const auto enhanced = computeErrorTerms(cal);
    const auto corrected = applyCalibration({dut}, enhanced).first();
    check(enhanced.valid && std::abs(enhanced.tr[0] - tracking) < 1e-12
              && std::abs(corrected.s21 - gain) < 1e-12 && std::abs(corrected.s11 - gamma) < 1e-12,
          "enhanced response removes source mismatch and isolation on an independent DUT");
    cal.enhancedResponse = false;
    const auto ordinary = computeErrorTerms(cal);
    const Complex expected = line * (dut.s21 - isolation) / (cal.thru[0] - isolation);
    check(ordinary.valid && std::abs(applyCalibration({dut}, ordinary)[0].s21 - expected) < 1e-12,
          "ordinary response is the measured ratio after isolation subtraction");
    cal.enhancedResponse = true;
    cal.thru11.clear();
    check(!computeErrorTerms(cal).enhancedResponse, "no thru reflection means no source-match correction");
    cal.isolation[0] = std::numeric_limits<double>::infinity();
    check(!computeErrorTerms(cal).valid, "non-finite isolation invalidates calibration");
}

enum class Fault { None, Slow, Stuck, Disconnect, BadLoad, BadCoefficient, ChangedModule, MissingThru, OneWay };

static ecal::Result simulateCapture(bool twoPort, Fault fault)
{
    ecal::Settings settings;
    settings.set = QStringLiteral("FACTORY");
    settings.twoPort = twoPort;
    settings.port1 = 3;  // module port numbers need not match the VNA receiver numbers
    SimulatorVna simulator(twoPort);
    QString error;
    simulator.open({}, &error);
    QString identity = QStringLiteral("LibreCAL,1");
    Dut requested = Dut::Open;
    int attempts = 0, percent = 0;
    const ecal::ModuleIO module{
        [&] { return identity; },
        [&](int port, const QString &name, int, QString *) {
            attempts = 0;
            const bool first = port == settings.port1;
            if (name == "OPEN") requested = first ? Dut::Open : Dut::Open2;
            else if (name == "SHORT") requested = first ? Dut::Short : Dut::Short2;
            else if (name == "LOAD") requested = first ? Dut::Load : Dut::Load2;
            else requested = Dut::Thru;
            return true;
        },
        [&](const QString &, const QString &name, LibreCalCoefficients *out, QString *) {
            const bool thru = name.endsWith("THROUGH");
            if (thru && (fault == Fault::MissingThru || name != "P23_THROUGH")) return false;
            out->freqs = {settings.startHz, settings.stopHz};
            const double gamma = name.endsWith("OPEN") ? 1.0 : name.endsWith("SHORT") ? -1.0 : 0.0;
            out->s11 = {gamma, gamma};
            if (fault == Fault::BadCoefficient && name.endsWith("LOAD")) out->s11[0] = 1.0;
            if (thru) {
                out->s22 = {0.0, 0.0};
                out->s21 = out->s12 = {1.0, 1.0};
            }
            return true;
        },
        [](int) {}};
    const auto sweep = [&](double start, double stop, int n, QString *e) {
        const bool switching = requested == (twoPort ? Dut::Short2 : Dut::Short);
        ++attempts;
        if (switching && fault == Fault::Disconnect && attempts > 1) {
            *e = QStringLiteral("VNA disconnected");
            return QVector<SweepPoint>{};
        }
        if (switching && fault == Fault::ChangedModule) identity = QStringLiteral("LibreCAL,2");
        const bool stale = switching && (fault == Fault::Stuck || fault == Fault::Disconnect
                                          || (fault == Fault::Slow && attempts == 1));
        simulator.setDut(stale ? (twoPort ? Dut::Open2 : Dut::Open) : requested);
        auto trace = simulator.sweep(start, stop, n, e);
        for (auto &p : trace) {
            if (!twoPort) p.s21 = std::numeric_limits<double>::quiet_NaN();
            if (stale) (twoPort ? p.s11 : p.s21) = 1.0;  // unrelated channel moves
            if (requested == Dut::Thru && fault == Fault::OneWay) p.s12 = Complex(0.0006, -0.0005);
        }
        if (requested == Dut::Load && fault == Fault::BadLoad)
            trace[0].s11 = std::numeric_limits<double>::quiet_NaN();
        return trace;
    };
    const auto result = ecal::capture(module, settings, sweep, [&](const auto &, int n) { percent = n; });
    check(result.ok == (percent == 100) && result.ok == result.error.isEmpty(),
          "capture status, diagnostic and completion progress agree");
    return result;
}

static void testElectronicCapture()
{
    for (bool twoPort : {false, true}) {
        const auto good = simulateCapture(twoPort, Fault::None);
        check(good.ok && good.full.has_value() == twoPort, "simulator completes electronic calibration");
        check(simulateCapture(twoPort, Fault::Slow).ok, "delayed switch succeeds after a fresh sweep");
        check(simulateCapture(twoPort, Fault::Stuck).error.contains("relay"), "wrong receiver cannot confirm relay");
        check(simulateCapture(twoPort, Fault::Disconnect).error.contains("disconnected"),
              "disconnect after stale sweep is not a successful capture");
        check(!simulateCapture(twoPort, Fault::ChangedModule).ok, "reject changed module identity");
        check(!simulateCapture(twoPort, Fault::BadLoad).ok, "reject a single non-finite reflection");
        check(!simulateCapture(twoPort, Fault::BadCoefficient).ok, "reject indistinguishable standards");
        if (!good.ok) continue;
        CalData bad = good.cal;
        bad.load = bad.open;
        check(!ecal::validateCandidate(bad, good.full, twoPort), "non-adjacent duplicate fails before commit");
        check(!ecal::validateCandidate(good.cal, good.full, !twoPort), "reject mismatched capture mode");
        if (good.full) {
            auto broken = good.full;
            broken->reverse.sourceMatch[0] = std::numeric_limits<double>::infinity();
            check(!ecal::validateCandidate(good.cal, broken, true), "reject non-finite reverse solution");
        }
    }
    check(!simulateCapture(true, Fault::MissingThru).ok, "missing coefficients cannot become ideal THROUGH");
    check(simulateCapture(true, Fault::OneWay).error.contains("relay"), "THROUGH requires both transmission paths");
}

int main()
{
    testForwardResponse();
    testElectronicCapture();
    const double inf = std::numeric_limits<double>::infinity();
    auto empty = evalLimit({1}, {1}, {}, {});
    check(!empty.pass && empty.tested == 0, "limit untested");
    auto fail = evalLimit({inf}, {1}, {{1, 2}}, {});
    check(!fail.pass && fail.tested == 1 && fail.failed == 1 && std::isinf(fail.worst), "infinite violation");
    auto pass = evalLimit({-inf}, {1}, {{1, 2}}, {});
    check(pass.pass && pass.tested == 1 && std::isinf(pass.worstMargin), "infinite margin");
    auto partial = evalLimit({1, std::numeric_limits<double>::quiet_NaN()}, {1, 2}, {{1, 2}}, {});
    check(!partial.pass && partial.tested == 1 && partial.invalid == 1, "partially invalid is not pass");
    QVector<SweepPoint> sweep(3);
    for (int i = 0; i < 3; ++i) sweep[i].freqHz = i + 1;
    sweep[0].s11 = Complex(0.2, -0.1); sweep[1].s11 = Complex(0.1, -0.05); sweep[2].s11 = Complex(0.2, 0.1);
    auto antenna = antennaAnalysis(sweep);
    check(antenna.ok && antenna.resonanceHz > 2.0 && antenna.resonanceHz < 3.0, "nearest reactance crossing");
    QVector<SweepPoint> known(3);
    for (int i = 0; i < 3; ++i) {
        known[i].freqHz = (100 + i) * 1e6;
        const Complex z(50.0 + i * 50.0, -5.0 + i * 10.0);
        known[i].s11 = (z - 50.0) / (z + 50.0);
    }
    const AntennaResult knownResult = antennaAnalysis(known);
    check(std::abs(knownResult.resonanceHz - 100.5e6) < 1.0
              && std::abs(knownResult.zAtResonance.real() - 75.0) < 1e-8
              && std::abs(knownResult.zAtResonance.imag()) < 1e-8,
          "resonance impedance is interpolated at X=0");
    sweep[2].s11 = Complex(0.2, -0.1);
    antenna = antennaAnalysis(sweep);
    check(antenna.ok && std::isnan(antenna.resonanceHz) && std::isnan(antenna.zAtResonance.real()), "no resonance is unknown");
    QVector<SweepPoint> noTransmission(5);
    for (int i = 0; i < noTransmission.size(); ++i) {
        noTransmission[i].freqHz = (i + 1) * 1e6;
        noTransmission[i].s21 = Complex(std::numeric_limits<double>::quiet_NaN(), 0);
    }
    check(!filterAnalysis(noTransmission).ok && !crystalAnalysis(noTransmission).ok
              && !lcResonator(noTransmission, false).ok && !lcResonator(noTransmission, true).ok,
          "missing transmission cannot produce a valid analysis");
    QVector<double> f{1e6, 2e6, 4e6, 7e6}; QVector<Complex> reflection;
    for (double x : f) reflection << std::polar(0.8, -2 * 3.14159265358979323846 * x * 1e-8);
    auto ext = portExtensionMeasure(reflection, f);
    check(ext.ok && std::abs(ext.delay - 1e-8) < 1e-18, "nonuniform delay fit");
    check(!portExtensionMeasure(reflection, {1, 1, 2, 3}).ok, "duplicate frequency rejected");
    CalData c; c.freqs = {1e6}; c.kit = idealKit(); c.open = {1.0}; c.shrt = {-1.0}; c.load = {0.0};
    auto terms = computeErrorTerms(c);
    check(terms.valid && std::isfinite(residualDirectivityDb(c, terms)), "ideal SOL");
    c.open = {0.0}; c.shrt = {0.0};
    check(!computeErrorTerms(c).valid, "degenerate SOL rejected");
    CalData response; response.freqs = {1e6}; response.kit = idealKit();
    response.open = {0.0}; response.load = {0.0};
    check(!computeErrorTerms(response).valid, "zero response tracking rejected");
    response.open = {1.0}; response.load = {0.0}; response.thru = {0.0};
    check(!computeErrorTerms(response).valid, "zero thru tracking rejected");
    c.open = {1.0}; c.shrt = {-1.0}; c.stdOpen = {1.0}; c.stdShort = {-1.0}; c.stdLoad = {0.0};
    terms = computeErrorTerms(c);
    check(terms.valid && std::isfinite(residualDirectivityDb(c, terms)), "electronic SOL residual");
    c.load.clear();
    check(std::isnan(residualDirectivityDb(c, terms)), "no measured load is untested");
    return failures ? 1 : 0;
}
