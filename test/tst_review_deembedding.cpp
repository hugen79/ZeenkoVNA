#include "core/deembedding.h"

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <complex>

namespace {

using Complex = std::complex<double>;

constexpr double kPi = 3.14159265358979323846;
constexpr double kZ0 = 50.0;

struct Abcd {
    Complex a{1, 0};
    Complex b{0, 0};
    Complex c{0, 0};
    Complex d{1, 0};
};

Abcd mul(const Abcd &x, const Abcd &y)
{
    return Abcd{x.a * y.a + x.b * y.c, x.a * y.b + x.b * y.d,
                x.c * y.a + x.d * y.c, x.c * y.b + x.d * y.d};
}

Abcd series(Complex z)
{
    return Abcd{1.0, z, 0.0, 1.0};
}

Abcd shunt(Complex y)
{
    return Abcd{1.0, 0.0, y, 1.0};
}

Abcd line(double zc, Complex gammaLength)
{
    const Complex ch(std::cosh(gammaLength.real()) * std::cos(gammaLength.imag()),
                     std::sinh(gammaLength.real()) * std::sin(gammaLength.imag()));
    // Keep the test on the real-valued <cmath> overloads: some Windows runtimes (and Wine)
    // do not export the complex std::sinh entry point.
    const Complex sh(std::sinh(gammaLength.real()) * std::cos(gammaLength.imag()),
                     std::cosh(gammaLength.real()) * std::sin(gammaLength.imag()));
    return Abcd{ch, zc * sh, sh / zc, ch};
}

SweepPoint fromAbcd(double frequency, const Abcd &m, double z0 = kZ0)
{
    SweepPoint p;
    p.freqHz = frequency;
    const Complex denominator = m.a + m.b / z0 + m.c * z0 + m.d;
    const Complex determinant = m.a * m.d - m.b * m.c;
    p.s11 = (m.a + m.b / z0 - m.c * z0 - m.d) / denominator;
    p.s21 = 2.0 / denominator;
    p.s12 = 2.0 * determinant / denominator;
    p.s22 = (-m.a + m.b / z0 - m.c * z0 + m.d) / denominator;
    return p;
}

Abcd dutAbcd(double frequency)
{
    const double omega = 2.0 * kPi * frequency;
    return mul(series(Complex(12.0, omega * 15e-9)),
               shunt(Complex(0.015, omega * 2e-12)));
}

Abcd fixtureHalf(double frequency)
{
    const double omega = 2.0 * kPi * frequency;
    return series(Complex(4.0, omega * 12e-9));
}

bool near(Complex actual, Complex expected, double tolerance = 1e-10)
{
    return std::abs(actual - expected)
           <= tolerance * std::max({1.0, std::abs(actual), std::abs(expected)});
}

bool nearPoint(const SweepPoint &actual, const SweepPoint &expected, double tolerance = 1e-9)
{
    return near(actual.s11, expected.s11, tolerance) && near(actual.s21, expected.s21, tolerance)
           && near(actual.s12, expected.s12, tolerance)
           && near(actual.s22, expected.s22, tolerance);
}

QVector<double> testFrequencies()
{
    return {1e6, 5e6, 10e6};
}

void buildTwoThruSweep(const QVector<double> &frequencies, QVector<SweepPoint> *fixture,
                       QVector<SweepPoint> *dut)
{
    fixture->clear();
    dut->clear();
    for (double f : frequencies) {
        const Abcd half = fixtureHalf(f);
        const Abcd full = mul(half, half);
        fixture->append(fromAbcd(f, full));
        dut->append(fromAbcd(f, dutAbcd(f)));
    }
}

} // namespace

class DeembeddingTest : public QObject {
    Q_OBJECT
private slots:
    void twoThruDeembeds();
    void twoThruPortOrder();
    void twoThruInterpolates();
    void twoThruPhaseContinuity();
    void twoThruQuarterWaveSingularity();
    void twoThruInterpolatesAcrossBranches();
    void twoThruRejectsAmbiguousFixture();
    void twoThruRepairsLargeGrid();
    void twoThruRejectsInvalid();
    void fixtureNetworksCascade();
    void fixtureNetworksTransmissionZero();
    void fixtureNetworksInterpolate();
    void fixtureNetworksRejectInvalid();
    void matchingEmbedsAndDeembeds();
    void matchingOnePort();
    void matchingTransmissionZeros();
    void matchingChannelSelection();
    void matchingRejectsInvalid();
    void renormalizeMatchesReferenceImpedance();
    void renormalizeMatchedLoads();
    void renormalizePreservesThrough();
    void renormalizeRejectsInvalid();
    void throughNormalization();
    void throughInterpolation();
    void throughForwardOnly();
    void throughRejectsInvalid();
};

void DeembeddingTest::twoThruDeembeds()
{
    const QVector<double> frequencies = testFrequencies();
    QVector<SweepPoint> fixture;
    QVector<SweepPoint> dut;
    buildTwoThruSweep(frequencies, &fixture, &dut);

    QVector<SweepPoint> measured;
    for (int i = 0; i < frequencies.size(); ++i) {
        const double f = frequencies.at(i);
        const Abcd half = fixtureHalf(f);
        const Abcd full = mul(half, half);
        const Abcd embedded = mul(mul(half, dutAbcd(f)), half);
        fixture[i] = fromAbcd(f, full);
        measured.append(fromAbcd(f, embedded));
    }

    const DeembeddingResult result = applyTwoThru(measured, fixture);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.data.size(), dut.size());
    for (int i = 0; i < dut.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), dut.at(i), 1e-9),
                 qPrintable(QStringLiteral("two-thru de-embed mismatch at point %1").arg(i)));
    }
}

void DeembeddingTest::twoThruPortOrder()
{
    const QVector<double> frequencies = testFrequencies();
    QVector<SweepPoint> fixture;
    QVector<SweepPoint> dut;
    buildTwoThruSweep(frequencies, &fixture, &dut);

    QVector<SweepPoint> measured;
    for (int i = 0; i < frequencies.size(); ++i) {
        const double f = frequencies.at(i);
        const Abcd half = fixtureHalf(f);
        const Abcd embedded = mul(mul(half, dutAbcd(f)), half);
        measured.append(fromAbcd(f, embedded));
    }

    // A symmetric fixture must produce the same physical S parameters regardless of which
    // measurement port is labelled port 1.
    const DeembeddingResult result = applyTwoThru(measured, fixture, 2, 1);
    QVERIFY2(result.ok, qPrintable(result.error));
    for (int i = 0; i < dut.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), dut.at(i), 1e-9),
                 qPrintable(QStringLiteral("port-order mismatch at point %1").arg(i)));
    }
}

void DeembeddingTest::twoThruInterpolates()
{
    // A lossless line's ABCD entries interpolate as a common scale of the true half matrix,
    // so choosing data frequencies midway between fixture points makes this an exact test of
    // the interpolation path.
    const QVector<double> fixtureFrequencies = {1e6, 5e6, 10e6};
    const QVector<double> dataFrequencies = {3e6, 7.5e6};
    const double delay = 5e-9; // half-line delay, theta = 2*pi*f*delay

    QVector<SweepPoint> fixture;
    for (double f : fixtureFrequencies) {
        const Abcd half = line(50.0, Complex(0.0, 2.0 * kPi * f * delay));
        fixture.append(fromAbcd(f, mul(half, half)));
    }

    QVector<SweepPoint> measured;
    QVector<SweepPoint> expected;
    for (double f : dataFrequencies) {
        const Abcd half = line(50.0, Complex(0.0, 2.0 * kPi * f * delay));
        measured.append(fromAbcd(f, mul(mul(half, dutAbcd(f)), half)));
        expected.append(fromAbcd(f, dutAbcd(f)));
    }

    const DeembeddingResult result = applyTwoThru(measured, fixture);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.data.size(), expected.size());
    for (int i = 0; i < expected.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), expected.at(i), 1e-9),
                 qPrintable(QStringLiteral("interpolation mismatch at point %1").arg(i)));
    }
}

void DeembeddingTest::twoThruPhaseContinuity()
{
    // The half fixture rotates through 90 degrees (theta = 2*pi*f*1ns crosses 90, 180, 270,
    // 360 degrees over this sweep). The implementation must pick a continuous square-root
    // branch and must not lose the sign of the half network between points.
    const QVector<double> frequencies = {1e8, 2e8, 2.5e8, 3e8, 4e8, 6e8, 8e8, 1e9};
    const double delay = 1e-9;
    const double loss = 0.05;
    QVector<SweepPoint> fixture;
    QVector<SweepPoint> measured;
    QVector<SweepPoint> expected;
    for (double f : frequencies) {
        const Abcd half = line(50.0, Complex(loss, 2.0 * kPi * f * delay));
        fixture.append(fromAbcd(f, mul(half, half)));
        measured.append(fromAbcd(f, mul(mul(half, dutAbcd(f)), half)));
        expected.append(fromAbcd(f, dutAbcd(f)));
    }

    const DeembeddingResult result = applyTwoThru(measured, fixture);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.data.size(), expected.size());
    for (int i = 0; i < expected.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), expected.at(i), 1e-8),
                 qPrintable(QStringLiteral("phase-branch mismatch at point %1 (%2 Hz)")
                                .arg(i)
                                .arg(frequencies.at(i))));
    }
}

void DeembeddingTest::twoThruQuarterWaveSingularity()
{
    // A lossless quarter-wave half fixture has A = D = 0 and its square is -I, so M alone
    // cannot determine H at that exact frequency. The point must be recovered from the
    // surrounding fixture points instead of producing a NaN or a wrong branch.
    const QVector<double> frequencies = {166.6666666667e6, 222.2222222222e6, 250e6,
                                         277.7777777778e6, 333.3333333333e6};
    const double delay = 1e-9;
    QVector<SweepPoint> fixture;
    QVector<SweepPoint> measured;
    QVector<SweepPoint> expected;
    for (double f : frequencies) {
        const double theta = 2.0 * kPi * f * delay;
        const Abcd half = line(50.0, Complex(0.0, theta));
        fixture.append(fromAbcd(f, mul(half, half)));
        measured.append(fromAbcd(f, mul(mul(half, dutAbcd(f)), half)));
        expected.append(fromAbcd(f, dutAbcd(f)));
    }

    const DeembeddingResult result = applyTwoThru(measured, fixture);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.twoThru.interpolatedPoints, 1);
    QVERIFY(result.twoThru.maxCascadeError < 1e-9);
    QCOMPARE(result.data.size(), expected.size());
    for (int i = 0; i < expected.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), expected.at(i), 1e-9),
                 qPrintable(QStringLiteral("quarter-wave mismatch at point %1 (%2 Hz)")
                                .arg(i)
                                .arg(frequencies.at(i))));
    }
}

void DeembeddingTest::twoThruInterpolatesAcrossBranches()
{
    // 1 ns per half. At 500 MHz the ideal through must emerge with +1, not -1.
    for (double f : {250e6, 500e6}) {
        for (double z : {50.0, 75.0}) {
            QVector<SweepPoint> fixture;
            for (double sample : {f - 10e6, f + 10e6})
                fixture.append(fromAbcd(sample, line(z, {0, 4 * kPi * sample * 1e-9})));
            const Abcd h = line(z, {0, 2 * kPi * f * 1e-9});
            for (const Abcd &dut : {Abcd{}, dutAbcd(f)}) {
                const SweepPoint measured = fromAbcd(f, mul(mul(h, dut), h));
                for (int port : {1, 2}) {
                    const auto r = applyTwoThru({measured}, fixture, port, 3 - port);
                    QVERIFY2(r.ok, qPrintable(r.error));
                    QVERIFY(nearPoint(r.data.first(), fromAbcd(f, dut), 1e-10));
                    QVERIFY(r.twoThru.maxInterpolationError > 0.0);
                    QVERIFY(r.twoThru.maxInterpolationError < 0.05);
                    QCOMPARE(r.twoThru.maxStepHz, 20e6);
                    QCOMPARE(r.twoThru.minHz, f - 10e6);
                    QCOMPARE(r.twoThru.maxHz, f + 10e6);
                }
            }
        }
    }
}

void DeembeddingTest::twoThruRejectsAmbiguousFixture()
{
    auto sample = [](double f) { return fromAbcd(f, line(50.0, {0, 4 * kPi * f * 1e-9})); };
    // Diametrically opposite transmissions: both phase arcs fit the endpoints.
    auto r = applyTwoThru({sample(500e6)}, {sample(375e6), sample(625e6)});
    QVERIFY(!r.ok && r.data.isEmpty());
    QVERIFY(r.error.contains("phase"));
    // Shorter arc but the off-grid H² is still far from the S-parameter chord.
    r = applyTwoThru({sample(500e6)}, {sample(450e6), sample(550e6)});
    QVERIFY(!r.ok && r.error.contains("re-cascade"));
    // -I with no bracketing samples or with neighbours inconsistent with -I.
    QVERIFY(!applyTwoThru({sample(250e6)}, {sample(250e6), sample(260e6)}).ok);
    r = applyTwoThru({sample(250e6)}, {sample(160e6), sample(250e6), sample(340e6)});
    QVERIFY(!r.ok && r.error.contains("phase"));
    const QVector<SweepPoint> badGap{fromAbcd(240e6, {}), sample(250e6), fromAbcd(260e6, {})};
    r = applyTwoThru({sample(250e6)}, badGap);
    QVERIFY(!r.ok && r.error.contains("re-cascade"));

    SweepPoint fixture = fromAbcd(1e6, {});
    fixture.s11 = 0.1;
    QVERIFY(!applyTwoThru({fixture}, {fixture}).ok);
    fixture.s11 = 0.01;
    fixture.s21 = 0.85;
    QVERIFY(!applyTwoThru({fixture}, {fixture}).ok);
    fixture.s21 = 0.98;
    r = applyTwoThru({fixture}, {fixture});
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.twoThru.maxSymmetryError, 0.01);
    QVERIFY(near(r.twoThru.maxReciprocityError, 0.02));
    QVERIFY(r.twoThru.maxCascadeError < 1e-9);
}

void DeembeddingTest::twoThruRepairsLargeGrid()
{
    // Alternating exact -I samples and closely spaced samples on either side of -I.
    // All gaps have independent bracketing neighbours, even at maximum sweep length.
    QVector<SweepPoint> fixture;
    fixture.reserve(kMaxSweepPoints);
    for (int i = 0; i < kMaxSweepPoints; ++i) {
        SweepPoint p;
        p.freqHz = 1e6 + i;
        p.s12 = p.s21 = i % 2 ? Complex(-1.0) : std::polar(1.0, kPi + (i % 4 ? 0.01 : -0.01));
        fixture.append(p);
    }
    const auto result = applyTwoThru({fixture.at(1)}, fixture);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.twoThru.interpolatedPoints, kMaxSweepPoints / 2);
    QVERIFY(result.twoThru.maxCascadeError < 1e-9);
    QVERIFY(nearPoint(result.data.first(), fromAbcd(fixture.at(1).freqHz, {})));
}

void DeembeddingTest::twoThruRejectsInvalid()
{
    QVector<SweepPoint> fixture;
    QVector<SweepPoint> dut;
    buildTwoThruSweep(testFrequencies(), &fixture, &dut);

    // Empty inputs.
    QVERIFY(!applyTwoThru({}, fixture).ok);
    QVERIFY(!applyTwoThru(dut, {}).ok);
    QVERIFY(!applyTwoThru({}, {}).ok);

    // Bad port selections.
    QVERIFY(!applyTwoThru(dut, fixture, 1, 1).ok);
    QVERIFY(!applyTwoThru(dut, fixture, 1, 3).ok);
    QVERIFY(!applyTwoThru(dut, fixture, 0, 2).ok);

    // Degenerate fixture transmission (S21 and S12 are each checked).
    QVector<SweepPoint> brokenFixture = fixture;
    brokenFixture[1].s21 = 0.0;
    QVERIFY(!applyTwoThru(dut, brokenFixture).ok);
    brokenFixture = fixture;
    brokenFixture[1].s12 = 0.0;
    QVERIFY(!applyTwoThru(dut, brokenFixture).ok);

    // Data that cannot be converted to ABCD.
    QVector<SweepPoint> brokenData = dut;
    brokenData[0].s21 = 0.0;
    QVERIFY(!applyTwoThru(brokenData, fixture).ok);

    // Data outside the fixture range and a non-increasing fixture grid.
    QVector<SweepPoint> outside = dut;
    outside[0].freqHz = 0.5e6;
    QVERIFY(!applyTwoThru(outside, fixture).ok);
    QVector<SweepPoint> unsorted = fixture;
    unsorted[2].freqHz = unsorted[1].freqHz;
    QVERIFY(!applyTwoThru(dut, unsorted).ok);

    // The error string is populated on failure.
    const DeembeddingResult failed = applyTwoThru(dut, {});
    QVERIFY(!failed.ok);
    QVERIFY(!failed.error.isEmpty());
    QVERIFY(failed.data.isEmpty());
}

void DeembeddingTest::fixtureNetworksCascade()
{
    // Independent chain-matrix reference: unequal diagonals and non-unit determinants
    // make both port swaps and a mistaken reciprocity assumption observable.
    const Abcd l{1.2, {15, 4}, {0.005, -0.002}, 0.85};
    const Abcd r{0.9, {26, -6}, {0.009, 0.004}, 1.25};
    const auto reverse = [](const Abcd &m) {
        const Complex det = m.a * m.d - m.b * m.c;
        return Abcd{m.d / det, m.b / det, m.c / det, m.a / det};
    };
    for (int sides : {1, 2, 3}) {
        for (bool flipLeft : {false, true}) {
            for (bool flipRight : {false, true}) {
                QVector<SweepPoint> left, right, dut, measured;
                for (double f : testFrequencies()) {
                    Abcd d = dutAbcd(f);
                    d.d += Complex(0.15, 0.1);
                    dut.append(fromAbcd(f, d));
                    if (sides & 1) {
                        left.append(fromAbcd(f, l));
                        d = mul(flipLeft ? reverse(l) : l, d);
                    }
                    if (sides & 2) {
                        right.append(fromAbcd(f, r));
                        d = mul(d, flipRight ? reverse(r) : r);
                    }
                    measured.append(fromAbcd(f, d));
                }
                const auto added = applyFixtureNetworks(dut, left, right, flipLeft, flipRight, false);
                const auto removed = applyFixtureNetworks(measured, left, right, flipLeft, flipRight);
                QVERIFY2(added.ok, qPrintable(added.error));
                QVERIFY2(removed.ok, qPrintable(removed.error));
                QCOMPARE(added.data.size(), dut.size());
                QCOMPARE(removed.data.size(), dut.size());
                for (int i = 0; i < dut.size(); ++i) {
                    QCOMPARE(added.data.at(i).freqHz, dut.at(i).freqHz);
                    QVERIFY(nearPoint(added.data.at(i), measured.at(i), 1e-12));
                    QVERIFY(nearPoint(removed.data.at(i), dut.at(i), 1e-12));
                }
            }
        }
    }
}

void DeembeddingTest::fixtureNetworksTransmissionZero()
{
    // With no forward path the two reflection loops decouple. Check S12 independently
    // rather than relying on a round-trip to catch cancellation or lost directionality.
    const SweepPoint l{1e6, 0.1, 0.7, 0.5, -0.2};
    const SweepPoint r{1e6, 0.2, 0.6, 0.8, -0.1};
    const SweepPoint d{1e6, 0.3, 0.0, {0.2, 0.3}, -0.4};
    const Complex a = 1.0 - l.s22 * d.s11, b = 1.0 - r.s11 * d.s22;
    const SweepPoint expected{1e6, l.s11 + l.s21 * l.s12 * d.s11 / a, 0.0,
                              l.s12 * d.s12 * r.s12 / (a * b), r.s22 + r.s12 * r.s21 * d.s22 / b};
    const auto added = applyFixtureNetworks({d}, {l}, {r}, false, false, false);
    QVERIFY2(added.ok, qPrintable(added.error));
    QVERIFY(nearPoint(added.data.first(), expected, 1e-13));
    const auto removed = applyFixtureNetworks(added.data, {l}, {r});
    QVERIFY2(removed.ok, qPrintable(removed.error));
    QVERIFY(nearPoint(removed.data.first(), d, 1e-13));
    // A 100-ohm series resistor has a pole as a standalone inverse in S coordinates.
    const auto n = fromAbcd(1e6, series(100.0));
    const auto loaded = applyFixtureNetworks({d}, {n}, {n}, false, false, false);
    QVERIFY2(loaded.ok, qPrintable(loaded.error));
    const auto restored = applyFixtureNetworks(loaded.data, {n}, {n});
    QVERIFY2(restored.ok, qPrintable(restored.error));
    QVERIFY(nearPoint(restored.data.first(), d, 1e-13));

    // DUT * right alone would be a singular -100-ohm series. Undoing the right side
    // first retraces the valid left * DUT intermediate, without ever forming that pole.
    const auto active = fromAbcd(1e6, series(-150.0));
    const auto right = fromAbcd(1e6, series(50.0));
    const auto recovered = applyFixtureNetworks({fromAbcd(1e6, {})}, {n}, {right});
    QVERIFY2(recovered.ok, qPrintable(recovered.error));
    QVERIFY(nearPoint(recovered.data.first(), active, 1e-13));
}

void DeembeddingTest::fixtureNetworksInterpolate()
{
    // Opposite phase slopes across the branch cut; different file grids, non-midpoint.
    const auto fixture = [](double f) {
        const double x = (f - 3e6) / 1e6;
        return SweepPoint{f, {0.1, 0.01 * x}, std::polar(0.7 + 0.01 * x, kPi - 0.12 * x),
                          std::polar(0.6 - 0.02 * x, -kPi + 0.16 * x), {-0.02 * x, -0.1}};
    };
    const QVector<SweepPoint> left{fixture(1e6), fixture(5e6)};
    const QVector<SweepPoint> right{fixture(2e6), fixture(4e6), fixture(6e6)};
    for (double f : {2e6, 2.5e6, 3e6, 5e6}) {
        const auto thru = fromAbcd(f, {});
        const auto single = applyFixtureNetworks({thru}, left, {}, false, false, false);
        QVERIFY2(single.ok, qPrintable(single.error));
        QVERIFY(nearPoint(single.data.first(), fixture(f), 1e-12));
        const auto both = applyFixtureNetworks({thru}, left, right, false, false, false);
        QVERIFY2(both.ok, qPrintable(both.error));
        const auto restored = applyFixtureNetworks(both.data, {fixture(f)}, {fixture(f)});
        QVERIFY2(restored.ok, qPrintable(restored.error));
        QVERIFY(nearPoint(restored.data.first(), thru, 1e-12));
    }
}

void DeembeddingTest::fixtureNetworksRejectInvalid()
{
    const auto a = fromAbcd(1e6, {}), b = fromAbcd(2e6, {}), c = fromAbcd(3e6, {});
    QVERIFY(!applyFixtureNetworks({}, {a}, {}).ok);
    QVERIFY(!applyFixtureNetworks({a}, {}, {}).ok);
    QVERIFY(!applyFixtureNetworks({a}, {a, a}, {}).ok);
    QVERIFY(!applyFixtureNetworks({b}, {}, {c, a}).ok);
    QVERIFY(!applyFixtureNetworks({a}, {b, c}, {}).ok);
    const auto outside = applyFixtureNetworks({a, b, c}, {a, c}, {a, b});
    QVERIFY(!outside.ok && outside.data.isEmpty() && outside.error.contains("right"));
    for (auto field : {&SweepPoint::s11, &SweepPoint::s21, &SweepPoint::s12, &SweepPoint::s22}) {
        SweepPoint bad = a;
        bad.*field = {0.0, std::nan("")};
        QVERIFY(!applyFixtureNetworks({bad}, {a}, {}).ok);
        QVERIFY(!applyFixtureNetworks({a}, {}, {bad}).ok);
    }
    for (auto field : {&SweepPoint::s21, &SweepPoint::s12}) {
        SweepPoint weak = a;
        weak.*field = 1e-9;
        QVERIFY(!applyFixtureNetworks({a}, {weak}, {}).ok);
        weak.*field = 0.0;
        QVERIFY(!applyFixtureNetworks({a}, {}, {weak}).ok);
        QVERIFY(applyFixtureNetworks({a}, {}, {weak}, false, false, false).ok);
        SweepPoint sparse = c;
        sparse.*field = Complex(0.0, 1.0);
        const auto off = applyFixtureNetworks({b}, {}, {a, sparse});
        QVERIFY(!off.ok && off.data.isEmpty() && off.error.contains("phase"));
        QVERIFY(applyFixtureNetworks({a, c}, {}, {a, sparse}).ok);
    }
    SweepPoint pole = a;
    pole.s11 = 1.0;
    const auto failed = applyFixtureNetworks({pole}, {pole}, {}, true, false, false);
    QVERIFY(!failed.ok && failed.data.isEmpty());
    QVERIFY(!applyFixtureNetworks({a}, {fromAbcd(1e6, series(100.0))}, {}).ok);
}

void DeembeddingTest::matchingEmbedsAndDeembeds()
{
    const QVector<double> frequencies = testFrequencies();
    QVector<SweepPoint> original;
    for (double f : frequencies)
        original.append(fromAbcd(f, dutAbcd(f)));

    QVector<MatchingComponent> components;
    components.append({MatchingComponentType::SeriesR, 5.0});
    components.append({MatchingComponentType::SeriesL, 10e-9});
    components.append({MatchingComponentType::ParallelC, 1e-12});

    for (int port = 1; port <= 2; ++port) {
        MatchingNetworkOptions options;
        options.enabled = true;
        options.deembed = false;
        options.port = port;
        options.components = components;

        const DeembeddingResult embedded = applyMatchingNetwork(original, options);
        QVERIFY2(embedded.ok, qPrintable(embedded.error));
        QCOMPARE(embedded.data.size(), original.size());

        // Expected: port 1 is N*D with N in list order; port 2 is D*N with N mirrored.
        for (int i = 0; i < frequencies.size(); ++i) {
            const double f = frequencies.at(i);
            Abcd expectedNetwork{1.0, 0.0, 0.0, 1.0};
            if (port == 1) {
                for (const MatchingComponent &c : components) {
                    if (c.type == MatchingComponentType::SeriesR)
                        expectedNetwork = mul(expectedNetwork, series(c.value));
                    else if (c.type == MatchingComponentType::SeriesL)
                        expectedNetwork = mul(expectedNetwork,
                                              series(Complex(0, 2 * kPi * f * c.value)));
                    else
                        expectedNetwork = mul(expectedNetwork,
                                              shunt(Complex(0, 2 * kPi * f * c.value)));
                }
            } else {
                for (int j = components.size() - 1; j >= 0; --j) {
                    const MatchingComponent &c = components.at(j);
                    if (c.type == MatchingComponentType::SeriesR)
                        expectedNetwork = mul(expectedNetwork, series(c.value));
                    else if (c.type == MatchingComponentType::SeriesL)
                        expectedNetwork = mul(expectedNetwork,
                                              series(Complex(0, 2 * kPi * f * c.value)));
                    else
                        expectedNetwork = mul(expectedNetwork,
                                              shunt(Complex(0, 2 * kPi * f * c.value)));
                }
            }
            const Abcd expected = port == 1 ? mul(expectedNetwork, dutAbcd(f))
                                            : mul(dutAbcd(f), expectedNetwork);
            const SweepPoint expectedS = fromAbcd(f, expected);
            QVERIFY2(nearPoint(embedded.data.at(i), expectedS, 1e-9),
                     qPrintable(QStringLiteral("embed mismatch port %1 point %2")
                                    .arg(port)
                                    .arg(i)));
        }

        options.deembed = true;
        const DeembeddingResult deembedded = applyMatchingNetwork(embedded.data, options);
        QVERIFY2(deembedded.ok, qPrintable(deembedded.error));
        for (int i = 0; i < original.size(); ++i) {
            QVERIFY2(nearPoint(deembedded.data.at(i), original.at(i), 1e-9),
                     qPrintable(QStringLiteral("round-trip mismatch port %1 point %2")
                                    .arg(port)
                                    .arg(i)));
        }

        // Disabling the network is a pure pass-through copy.
        options.enabled = false;
        const DeembeddingResult disabled = applyMatchingNetwork(original, options);
        QVERIFY(disabled.ok);
        QCOMPARE(disabled.data.size(), original.size());
        for (int i = 0; i < original.size(); ++i)
            QVERIFY(nearPoint(disabled.data.at(i), original.at(i), 1e-12));
    }
}

void DeembeddingTest::matchingOnePort()
{
    SweepPoint p;
    p.freqHz = 10e6;
    p.s11 = Complex(0.3, 0.0);
    const QVector<SweepPoint> data{p};

    MatchingNetworkOptions options;
    options.enabled = true;
    options.port = 1;
    options.components.append({MatchingComponentType::SeriesR, 10.0});

    const DeembeddingResult embedded = applyMatchingNetwork(data, options);
    QVERIFY2(embedded.ok, qPrintable(embedded.error));

    // Independent expectation via the impedance transformation.
    const Complex load = kZ0 * (1.0 + p.s11) / (1.0 - p.s11);
    const Complex input = load + 10.0;
    const Complex expectedGamma = (input - kZ0) / (input + kZ0);
    QVERIFY(near(embedded.data.at(0).s11, expectedGamma, 1e-12));
    QVERIFY(std::abs(embedded.data.at(0).s21) < 1e-15);
    QVERIFY(std::abs(embedded.data.at(0).s12) < 1e-15);
    QVERIFY(std::abs(embedded.data.at(0).s22) < 1e-15);

    options.deembed = true;
    const DeembeddingResult deembedded = applyMatchingNetwork(embedded.data, options);
    QVERIFY2(deembedded.ok, qPrintable(deembedded.error));
    QVERIFY(near(deembedded.data.at(0).s11, p.s11, 1e-12));

    // A single-port sweep has no port 2, so attaching a network there must be rejected.
    options.deembed = false;
    options.port = 2;
    const DeembeddingResult portTwo = applyMatchingNetwork(data, options);
    QVERIFY(!portTwo.ok);
    QVERIFY(!portTwo.error.isEmpty());

    // A two-port with zero transmission (uncoupled ports) is processed on the selected port.
    SweepPoint isolated;
    isolated.freqHz = 10e6;
    isolated.s22 = Complex(-0.2, 0.0);
    options.port = 2;
    const DeembeddingResult isolatedResult = applyMatchingNetwork({isolated}, options);
    QVERIFY2(isolatedResult.ok, qPrintable(isolatedResult.error));
    const Complex load2 = kZ0 * (1.0 + isolated.s22) / (1.0 - isolated.s22);
    const Complex input2 = load2 + 10.0;
    QVERIFY(near(isolatedResult.data.at(0).s22,
                 (input2 - kZ0) / (input2 + kZ0), 1e-12));
}

void DeembeddingTest::matchingTransmissionZeros()
{
    MatchingNetworkOptions options;
    options.enabled = true;
    options.components = {{MatchingComponentType::SeriesR, 50.0}};
    for (int port : {1, 2}) {
        options.port = port;
        for (double transmission : {0.0, 1e-15, 1e-12, 1e-10}) {
            SweepPoint p;
            p.freqHz = 1e6;
            p.s12 = 1.0;
            p.s21 = transmission;
            options.deembed = false;
            const auto embedded = applyMatchingNetwork({p}, options);
            QVERIFY2(embedded.ok, qPrintable(embedded.error));
            const auto &e = embedded.data.first();
            QVERIFY(near(e.s12, 2.0 / 3.0, 1e-14));
            QVERIFY(std::abs(e.s21 - 2.0 * transmission / 3.0) < 1e-24);
            QVERIFY(near(port == 1 ? e.s11 : e.s22, 1.0 / 3.0, 1e-14));
            QVERIFY(near(port == 1 ? e.s22 : e.s11, transmission / 3.0, 1e-14));
            options.deembed = true;
            const auto restored = applyMatchingNetwork(embedded.data, options);
            QVERIFY2(restored.ok, qPrintable(restored.error));
            QVERIFY(nearPoint(restored.data.first(), p, 1e-14));
        }
    }
    // Noncommuting components: from the port 2 connector the 50-ohm series R comes
    // first, followed by 50 ohms shunting the matched DUT. Zin=75, Gamma=0.2.
    options.channels = MatchingChannels::TwoPort;
    options.components.append({MatchingComponentType::ParallelR, 50.0});
    options.port = 2;
    options.deembed = false;
    SweepPoint isolated;
    isolated.freqHz = 1e6;
    const auto embedded = applyMatchingNetwork({isolated}, options);
    QVERIFY2(embedded.ok, qPrintable(embedded.error));
    QVERIFY(near(embedded.data.first().s22, 0.2));
    QVERIFY(near(embedded.data.first().s11, 0.0));
    options.deembed = true;
    const auto restored = applyMatchingNetwork(embedded.data, options);
    QVERIFY2(restored.ok, qPrintable(restored.error));
    QVERIFY(nearPoint(restored.data.first(), isolated));
}

void DeembeddingTest::matchingChannelSelection()
{
    MatchingNetworkOptions options;
    options.enabled = true;
    // 100 ohms makes the standalone inverse network's S parameters singular.
    options.components = {{MatchingComponentType::SeriesR, 100.0}};
    SweepPoint p;
    p.freqHz = 1e6;
    p.s21 = Complex(std::nan(""), std::nan(""));
    auto r = applyMatchingNetwork({p}, options);
    QVERIFY2(r.ok, qPrintable(r.error));
    QVERIFY(near(r.data.first().s11, 0.5));
    QVERIFY(std::isnan(r.data.first().s21.real()));
    options.channels = MatchingChannels::ReflectionOnly;
    p.s12 = p.s22 = p.s21;
    r = applyMatchingNetwork({p}, options);
    QVERIFY2(r.ok, qPrintable(r.error));
    QVERIFY(near(r.data.first().s11, 0.5));
    QVERIFY(std::isnan(r.data.first().s22.imag()));
    options.channels = MatchingChannels::Forward;
    QVERIFY(!applyMatchingNetwork({p}, options).ok);
    p.s21 = {0.2, 0.3};
    r = applyMatchingNetwork({p}, options);
    QVERIFY2(r.ok, qPrintable(r.error));
    QVERIFY(near(r.data.first().s11, 0.5));
    QVERIFY(near(r.data.first().s21, p.s21 * 0.5));
    QVERIFY(std::isnan(r.data.first().s12.real()));
    options.deembed = true;
    const auto restored = applyMatchingNetwork(r.data, options);
    QVERIFY2(restored.ok, qPrintable(restored.error));
    QVERIFY(near(restored.data.first().s11, p.s11));
    QVERIFY(near(restored.data.first().s21, p.s21));
    options.port = 2;
    QVERIFY(!applyMatchingNetwork({p}, options).ok);
    options.channels = MatchingChannels::TwoPort;
    QVERIFY(!applyMatchingNetwork({p}, options).ok);
    // A matched input with 100 ohms removed is -50 ohms (undefined Gamma), not a short.
    options.port = 1;
    p.s11 = p.s12 = p.s21 = p.s22 = 0.0;
    const auto pole = applyMatchingNetwork({p}, options);
    QVERIFY(!pole.ok && pole.data.isEmpty());
}

void DeembeddingTest::matchingRejectsInvalid()
{
    SweepPoint p = fromAbcd(10e6, dutAbcd(10e6));
    const QVector<SweepPoint> data{p};

    MatchingNetworkOptions options;
    options.enabled = true;
    options.port = 3;
    options.components.append({MatchingComponentType::SeriesR, 5.0});
    QVERIFY(!applyMatchingNetwork(data, options).ok);

    options.port = 1;
    options.components = {{MatchingComponentType::ParallelR, 0.0}};
    QVERIFY(!applyMatchingNetwork(data, options).ok);
    options.components = {{MatchingComponentType::SeriesC, -1e-12}};
    QVERIFY(!applyMatchingNetwork(data, options).ok);
    options.components = {{MatchingComponentType::SeriesL, 0.0}};
    QVERIFY(!applyMatchingNetwork(data, options).ok);

    // Reactive elements need a positive frequency.
    SweepPoint dc = p;
    dc.freqHz = 0.0;
    options.components = {{MatchingComponentType::SeriesC, 1e-12}};
    QVERIFY(!applyMatchingNetwork({dc}, options).ok);

    // Enabled with an empty sweep fails; disabled is a pass-through (even if empty).
    options.components.clear();
    QVERIFY(!applyMatchingNetwork({}, options).ok);
    options.enabled = false;
    QVERIFY(applyMatchingNetwork({}, options).ok);
}

void DeembeddingTest::renormalizeMatchesReferenceImpedance()
{
    const QVector<double> frequencies = testFrequencies();
    QVector<SweepPoint> at50;
    QVector<SweepPoint> at75;
    for (double f : frequencies) {
        at50.append(fromAbcd(f, dutAbcd(f), 50.0));
        at75.append(fromAbcd(f, dutAbcd(f), 75.0));
    }

    const DeembeddingResult to75 = renormalizeSweep(at50, 75.0, 50.0);
    QVERIFY2(to75.ok, qPrintable(to75.error));
    const DeembeddingResult to50 = renormalizeSweep(at75, 50.0, 75.0);
    QVERIFY2(to50.ok, qPrintable(to50.error));

    for (int i = 0; i < frequencies.size(); ++i) {
        QVERIFY2(nearPoint(to75.data.at(i), at75.at(i), 1e-9),
                 qPrintable(QStringLiteral("50->75 mismatch at point %1").arg(i)));
        QVERIFY2(nearPoint(to50.data.at(i), at50.at(i), 1e-9),
                 qPrintable(QStringLiteral("75->50 mismatch at point %1").arg(i)));
    }
}

void DeembeddingTest::renormalizeMatchedLoads()
{
    // A 75 ohm load seen in a 50 ohm system has Gamma = +0.2 and becomes matched at 75 ohm.
    SweepPoint load;
    load.freqHz = 10e6;
    load.s11 = Complex(0.2, 0.0);
    load.s22 = Complex(0.2, 0.0);
    const DeembeddingResult matched75 = renormalizeSweep({load}, 75.0, 50.0);
    QVERIFY2(matched75.ok, qPrintable(matched75.error));
    QVERIFY(near(matched75.data.at(0).s11, Complex(0.0, 0.0), 1e-12));
    QVERIFY(near(matched75.data.at(0).s22, Complex(0.0, 0.0), 1e-12));
    QVERIFY(near(matched75.data.at(0).s21, Complex(0.0, 0.0), 1e-12));
    QVERIFY(near(matched75.data.at(0).s12, Complex(0.0, 0.0), 1e-12));

    // A load matched at 75 ohm has Gamma = 0 there and Gamma = +0.2 when referred to 50 ohm.
    SweepPoint matched;
    matched.freqHz = 10e6;
    const DeembeddingResult matched50 = renormalizeSweep({matched}, 50.0, 75.0);
    QVERIFY2(matched50.ok, qPrintable(matched50.error));
    QVERIFY(near(matched50.data.at(0).s11, Complex(0.2, 0.0), 1e-12));
    QVERIFY(near(matched50.data.at(0).s22, Complex(0.2, 0.0), 1e-12));

    // A 50 ohm load in a 50 ohm system is Gamma = 0 and becomes -0.2 at 75 ohm.
    SweepPoint load50;
    load50.freqHz = 10e6;
    const DeembeddingResult to75 = renormalizeSweep({load50}, 75.0, 50.0);
    QVERIFY2(to75.ok, qPrintable(to75.error));
    QVERIFY(near(to75.data.at(0).s11, Complex(-0.2, 0.0), 1e-12));
}

void DeembeddingTest::renormalizePreservesThrough()
{
    // The ideal through has a singular Z matrix at every reference impedance; the direct
    // power-wave transformation must still leave it untouched.
    SweepPoint through;
    through.freqHz = 10e6;
    through.s21 = Complex(1.0, 0.0);
    through.s12 = Complex(1.0, 0.0);
    const DeembeddingResult result = renormalizeSweep({through}, 75.0, 50.0);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(near(result.data.at(0).s11, Complex(0.0, 0.0), 1e-12));
    QVERIFY(near(result.data.at(0).s22, Complex(0.0, 0.0), 1e-12));
    QVERIFY(near(result.data.at(0).s21, Complex(1.0, 0.0), 1e-12));
    QVERIFY(near(result.data.at(0).s12, Complex(1.0, 0.0), 1e-12));
}

void DeembeddingTest::renormalizeRejectsInvalid()
{
    SweepPoint p;
    p.freqHz = 10e6;
    const QVector<SweepPoint> data{p};

    QVERIFY(!renormalizeSweep(data, 0.0, 50.0).ok);
    QVERIFY(!renormalizeSweep(data, -75.0, 50.0).ok);
    QVERIFY(!renormalizeSweep(data, 75.0, 0.0).ok);
    QVERIFY(!renormalizeSweep(data, std::nan(""), 50.0).ok);
    QVERIFY(!renormalizeSweep({}, 75.0, 50.0).ok);

    // Same impedance is an exact copy.
    const DeembeddingResult same = renormalizeSweep(data, 50.0, 50.0);
    QVERIFY(same.ok);
    QCOMPARE(same.data.size(), 1);
    QVERIFY(nearPoint(same.data.at(0), p, 0.0));
}

void DeembeddingTest::throughNormalization()
{
    const QVector<double> frequencies = testFrequencies();
    QVector<SweepPoint> thru;
    QVector<SweepPoint> measured;
    QVector<SweepPoint> expected;
    for (double f : frequencies) {
        SweepPoint t;
        t.freqHz = f;
        t.s11 = Complex(0.05, 0.01);
        t.s22 = Complex(-0.04, 0.02);
        t.s21 = std::polar(0.8, 0.3 + 0.1 * f / 1e6);
        t.s12 = std::polar(0.7, -0.2 + 0.05 * f / 1e6);
        thru.append(t);

        SweepPoint d;
        d.freqHz = f;
        d.s11 = Complex(0.3, -0.1);
        d.s22 = Complex(-0.2, 0.15);
        d.s21 = Complex(0.2, -0.1);
        d.s12 = Complex(0.15, 0.05);

        SweepPoint m = d;
        m.s21 = t.s21 * d.s21;
        m.s12 = t.s12 * d.s12;
        measured.append(m);
        expected.append(d);
    }

    const DeembeddingResult result = normalizeThrough(measured, thru);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.data.size(), expected.size());
    for (int i = 0; i < expected.size(); ++i) {
        QVERIFY2(nearPoint(result.data.at(i), expected.at(i), 1e-12),
                 qPrintable(QStringLiteral("through normalization mismatch at point %1")
                                .arg(i)));
    }
}

void DeembeddingTest::throughInterpolation()
{
    const QVector<double> thruFrequencies = {1e6, 3e6, 5e6};
    QVector<SweepPoint> thru;
    for (int i = 0; i < thruFrequencies.size(); ++i) {
        SweepPoint t;
        t.freqHz = thruFrequencies.at(i);
        t.s21 = Complex(1.0, 0.2 * i);
        t.s12 = Complex(0.8, 0.1 * i);
        thru.append(t);
    }

    const QVector<double> dataFrequencies = {2e6, 4e6};
    const Complex dut21 = Complex(0.25, -0.05);
    const Complex dut12 = Complex(0.15, 0.04);
    QVector<SweepPoint> measured;
    for (double f : dataFrequencies) {
        // Linear interpolation between the bracketing through points.
        const double index = (f - 1e6) / 2e6;
        const int low = int(std::floor(index));
        const double alpha = index - low;
        const SweepPoint &a = thru.at(low);
        const SweepPoint &b = thru.at(low + 1);
        const Complex t21 = a.s21 + (b.s21 - a.s21) * alpha;
        const Complex t12 = a.s12 + (b.s12 - a.s12) * alpha;
        SweepPoint m;
        m.freqHz = f;
        m.s11 = Complex(0.4, 0.0);
        m.s22 = Complex(-0.3, 0.0);
        m.s21 = t21 * dut21;
        m.s12 = t12 * dut12;
        measured.append(m);
    }

    const DeembeddingResult result = normalizeThrough(measured, thru);
    QVERIFY2(result.ok, qPrintable(result.error));
    for (int i = 0; i < dataFrequencies.size(); ++i) {
        QVERIFY(near(result.data.at(i).s21, dut21, 1e-12));
        QVERIFY(near(result.data.at(i).s12, dut12, 1e-12));
        QVERIFY(near(result.data.at(i).s11, measured.at(i).s11, 1e-12));
        QVERIFY(near(result.data.at(i).s22, measured.at(i).s22, 1e-12));
    }
}

void DeembeddingTest::throughForwardOnly()
{
    const Complex missing(std::nan(""), std::nan(""));
    SweepPoint a{1e6, missing, {0.5, 0.1}, missing, missing};
    SweepPoint c{3e6, missing, {0.7, 0.3}, missing, missing};
    SweepPoint b{2e6, {0.3, -0.2}, {0.2, 0.1}, missing, missing};
    QVERIFY(!normalizeThrough({b}, {a, c}).ok);
    const auto result = normalizeThrough({a, b}, {a, c}, true);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(near(result.data.first().s21, 1.0));
    QVERIFY(std::isnan(result.data.first().s11.real()));
    const auto &p = result.data.last();
    QCOMPARE(p.freqHz, b.freqHz);
    QVERIFY(p.s11 == b.s11);
    QVERIFY(near(p.s21, b.s21 / Complex(0.6, 0.2), 1e-13));
    QVERIFY(std::isnan(p.s12.real()) && std::isnan(p.s22.imag()));
    QVERIFY(!normalizeThrough({b}, {a}, true).ok);
    a.s11 = c.s11 = a.s22 = c.s22 = 0.0;
    a.s12 = 1.0;
    c.s12 = -1.0;
    b.s12 = 0.25;
    b.s22 = -0.5;
    const auto forward = normalizeThrough({b}, {a, c}, true);
    QVERIFY2(forward.ok, qPrintable(forward.error));
    QVERIFY(forward.data.first().s12 == b.s12 && forward.data.first().s22 == b.s22);
    QVERIFY(!normalizeThrough({b}, {a, c}).ok); // ambiguous reverse phase
    c.s21 = -a.s21;
    QVERIFY(!normalizeThrough({b}, {a, c}, true).ok);
    c.s21 = 0.0;
    QVERIFY(!normalizeThrough({b}, {a, c}, true).ok);
    c.s21 = missing;
    QVERIFY(!normalizeThrough({b}, {a, c}, true).ok);
    QVERIFY(!normalizeThrough({c}, {fromAbcd(3e6, {})}, true).ok);
}

void DeembeddingTest::throughRejectsInvalid()
{
    SweepPoint t;
    t.freqHz = 1e6;
    t.s21 = Complex(0.8, 0.0);
    t.s12 = Complex(0.8, 0.0);
    SweepPoint d;
    d.freqHz = 1e6;
    d.s21 = Complex(0.4, 0.0);
    d.s12 = Complex(0.4, 0.0);

    QVERIFY(!normalizeThrough({d}, {}).ok);
    QVERIFY(!normalizeThrough({}, {t}).ok);

    SweepPoint zero21 = t;
    zero21.s21 = 0.0;
    QVERIFY(!normalizeThrough({d}, {zero21}).ok);
    SweepPoint zero12 = t;
    zero12.s12 = 0.0;
    QVERIFY(!normalizeThrough({d}, {zero12}).ok);

    // Data outside the through range.
    SweepPoint outside = d;
    outside.freqHz = 2e6;
    QVERIFY(!normalizeThrough({outside}, {t}).ok);
    outside.freqHz = 0.5e6;
    QVERIFY(!normalizeThrough({outside}, {t}).ok);

    // Through points must be strictly increasing in frequency.
    SweepPoint duplicate = t;
    QVERIFY(!normalizeThrough({d}, {t, duplicate}).ok);

    // Zero data transmission is legitimate (the divided result is simply zero).
    SweepPoint isolated = d;
    isolated.s21 = 0.0;
    isolated.s12 = 0.0;
    const DeembeddingResult zeroData = normalizeThrough({isolated}, {t});
    QVERIFY(zeroData.ok);
    QVERIFY(near(zeroData.data.at(0).s21, Complex(0.0, 0.0), 1e-15));
    QVERIFY(near(zeroData.data.at(0).s12, Complex(0.0, 0.0), 1e-15));
}

QTEST_APPLESS_MAIN(DeembeddingTest)
#include "tst_review_deembedding.moc"
