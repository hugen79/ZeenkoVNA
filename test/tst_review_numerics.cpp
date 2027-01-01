// Standalone regression executable; link analysis, calibration, formats, sweep and units.
#include "analysis.h"
#include "calibration.h"
#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;
static void check(bool b, const char *name) { std::printf("%s %s\n", b ? "ok" : "FAIL", name); failures += !b; }
int main()
{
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
