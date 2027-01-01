// Standalone test for the frequency-domain time gate.
//   g++ -std=c++17 -fPIC test/tst_review_timegate.cpp src/core/timegate.cpp
//       src/core/fft.cpp $(pkg-config --cflags --libs Qt6Core) -o /tmp/tst_review_timegate
#include "../src/core/timegate.h"
#include "../src/core/fft.h"
#include <cstdint>
#include <cmath>
#include <iostream>
#include <limits>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kPoints = 512;
// Power-of-two frequencies make the aligned delays below exact binary fractions, so
// gate boundaries fall exactly on transform samples and can be checked to 1e-12.
constexpr double kDf = double(1 << 20);
constexpr double kF0 = kDf;
constexpr double kDt = 1.0 / (double(kPoints) * kDf); // delay sample spacing at pad 1

Complex channel(const SweepPoint &p, int ch)
{
    switch (ch) {
    case 0: return p.s11;
    case 1: return p.s21;
    case 2: return p.s12;
    default: return p.s22;
    }
}

void setChannel(SweepPoint &p, int ch, const Complex &v)
{
    switch (ch) {
    case 0: p.s11 = v; break;
    case 1: p.s21 = v; break;
    case 2: p.s12 = v; break;
    default: p.s22 = v; break;
    }
}

QVector<SweepPoint> makeSweep(int n, double f0 = kF0, double df = kDf)
{
    QVector<SweepPoint> data(n);
    for (int i = 0; i < n; ++i)
        data[i].freqHz = f0 + double(i) * df;
    return data;
}

Complex delayed(double f, double tau, double amplitude = 1.0)
{
    return std::polar(amplitude, -2.0 * kPi * f * tau);
}

// Projection onto the unit-magnitude DFT basis exp(-j 2 pi f tau). When tau is an
// integer number of delay samples the bases are orthogonal, so this is the exact
// amplitude of a path at that delay in the returned sweep.
Complex project(const QVector<SweepPoint> &data, double tau, int ch)
{
    Complex sum(0.0, 0.0);
    for (const SweepPoint &p : data) {
        const Complex basis = std::polar(1.0, -2.0 * kPi * p.freqHz * tau);
        sum += channel(p, ch) * std::conj(basis);
    }
    return sum / double(data.size());
}

bool near(const Complex &a, const Complex &b, double tolerance)
{
    return std::abs(a - b) <= tolerance;
}

} // namespace

int main()
{
    int failures = 0;
    auto check = [&](bool condition, const char *message) {
        if (!condition) {
            std::cerr << "FAIL: " << message << '\n';
            ++failures;
        }
    };
    auto checkError = [&](const TimeGateResult &r, const char *message) {
        check(!r.ok && r.data.isEmpty() && !r.error.isEmpty(), message);
    };

    const double period = 1.0 / kDf;
    const double nearTau = 64.0 * kDt;
    const double farTau = 320.0 * kDt;
    const double gateStart = 24.0 * kDt;
    const double gateStop = 128.0 * kDt;
    const double frameTau = 192.0 * kDt;

    // --- disabled: the input is returned untouched, including invalid options. ---
    {
        QVector<SweepPoint> data = makeSweep(64);
        for (int i = 0; i < data.size(); ++i) {
            data[i].s11 = delayed(data[i].freqHz, nearTau, 0.3);
            data[i].s21 = delayed(data[i].freqHz, farTau, 0.5);
            data[i].s12 = Complex(0.1 * i, -0.2 * i);
            data[i].s22 = Complex(-0.4, 0.7);
        }
        TimeGateOptions options;
        options.enabled = false;
        options.channel = 99;
        options.window = 99;
        options.padFactor = 0;
        options.startSeconds = 1.0;
        options.stopSeconds = 0.0;
        const TimeGateResult r = applyTimeGate(data, options);
        check(r.ok && r.error.isEmpty() && r.data.size() == data.size(), "disabled returns success");
        bool exact = true;
        for (int i = 0; i < data.size(); ++i) {
            exact = exact && r.data[i].freqHz == data[i].freqHz
                    && r.data[i].s11 == data[i].s11 && r.data[i].s21 == data[i].s21
                    && r.data[i].s12 == data[i].s12 && r.data[i].s22 == data[i].s22;
        }
        check(exact, "disabled preserves data exactly");
        const TimeGateResult empty = applyTimeGate({}, options);
        check(empty.ok && empty.data.isEmpty(), "disabled bypasses validation");
    }

    // --- full-open bandpass is an exact round trip; full bandstop clears only S11. ---
    {
        QVector<SweepPoint> data = makeSweep(kPoints);
        for (int i = 0; i < data.size(); ++i) {
            const double f = data[i].freqHz;
            data[i].s11 = 0.2 + delayed(f, nearTau, 0.5) + delayed(f, farTau, 0.3);
            data[i].s21 = delayed(f, frameTau, 0.7);
            data[i].s12 = Complex(0.01 * i, 0.02);
            data[i].s22 = delayed(f, farTau, 0.2);
        }
        for (int window = 0; window <= 2; ++window) {
            TimeGateOptions options;
            options.enabled = true;
            options.channel = 0;
            options.window = window;
            options.startSeconds = 0.0;
            options.stopSeconds = period;
            const TimeGateResult r = applyTimeGate(data, options);
            bool exact = r.ok && r.data.size() == data.size();
            for (int i = 0; exact && i < data.size(); ++i) {
                exact = r.data[i].freqHz == data[i].freqHz && r.data[i].s11 == data[i].s11
                        && r.data[i].s21 == data[i].s21 && r.data[i].s12 == data[i].s12
                        && r.data[i].s22 == data[i].s22;
            }
            check(exact, "full-open bandpass round trip");
        }
        TimeGateOptions options;
        options.enabled = true;
        options.channel = 0;
        options.bandStop = true;
        options.startSeconds = -0.5 * period;
        options.stopSeconds = 0.5 * period;
        const TimeGateResult r = applyTimeGate(data, options);
        check(r.ok && r.data.size() == data.size(), "full bandstop succeeds");
        bool cleared = r.ok;
        for (int i = 0; cleared && i < data.size(); ++i) {
            cleared = r.data[i].s11 == Complex(0.0, 0.0)
                      && r.data[i].freqHz == data[i].freqHz
                      && r.data[i].s21 == data[i].s21 && r.data[i].s12 == data[i].s12
                      && r.data[i].s22 == data[i].s22;
        }
        check(cleared, "full bandstop clears only the selected channel");
    }

    // --- bandpass isolates the near path and rejects the far path; bandstop does the
    //     reverse. The gate spans several delay samples and uses the default padding. ---
    {
        QVector<SweepPoint> data = makeSweep(kPoints);
        for (int i = 0; i < data.size(); ++i) {
            const double f = data[i].freqHz;
            data[i].s11 = delayed(f, nearTau, 0.5) + delayed(f, farTau, 1.0);
        }
        for (int window = 0; window <= 2; ++window) {
            TimeGateOptions pass;
            pass.enabled = true;
            pass.channel = 0;
            pass.window = window;
            pass.padFactor = 4;
            pass.startSeconds = gateStart;
            pass.stopSeconds = gateStop;
            const TimeGateResult bandpass = applyTimeGate(data, pass);
            check(bandpass.ok && bandpass.data.size() == data.size(), "bandpass succeeds");
            const Complex nearPass = project(bandpass.data, nearTau, 0);
            const Complex farPass = project(bandpass.data, farTau, 0);
            check(std::abs(nearPass - 0.5) < 0.1, "bandpass retains the near path");
            check(std::abs(farPass) < 0.1, "bandpass rejects the far path");

            pass.bandStop = true;
            const TimeGateResult bandstop = applyTimeGate(data, pass);
            check(bandstop.ok && bandstop.data.size() == data.size(), "bandstop succeeds");
            const Complex nearStop = project(bandstop.data, nearTau, 0);
            const Complex farStop = project(bandstop.data, farTau, 0);
            check(std::abs(nearStop) < 0.1, "bandstop rejects the near path");
            check(std::abs(farStop - 1.0) < 0.1, "bandstop retains the far path");

            // The two complementary gates must reconstruct the input exactly. This
            // also exercises the forward/inverse FFT pair at the default padding.
            bool complements = true;
            for (int i = 0; i < data.size(); ++i) {
                const Complex sum = channel(bandpass.data[i], 0)
                                    + channel(bandstop.data[i], 0);
                complements = complements && near(sum, channel(data[i], 0), 1e-9);
            }
            check(complements, "bandpass and bandstop are complementary");
        }
    }

    // --- only the selected channel changes; frequencies stay bit-identical. ---
    {
        QVector<SweepPoint> data = makeSweep(kPoints);
        for (int i = 0; i < data.size(); ++i) {
            const double f = data[i].freqHz;
            for (int ch = 0; ch < 4; ++ch) {
                setChannel(data[i], ch,
                           delayed(f, (int64_t(64) + int64_t(ch) * 40) * kDt,
                                   0.2 + 0.1 * ch));
            }
        }
        for (int selected = 0; selected < 4; ++selected) {
            TimeGateOptions options;
            options.enabled = true;
            options.channel = selected;
            options.window = 0;
            options.padFactor = 4;
            options.startSeconds = 0.0;
            options.stopSeconds = 8.0 * kDt; // excludes every path in the data
            const TimeGateResult r = applyTimeGate(data, options);
            check(r.ok && r.data.size() == data.size(), "channel isolation succeeds");
            bool othersExact = r.ok;
            bool selectedChanged = false;
            for (int i = 0; r.ok && i < data.size(); ++i) {
                othersExact = othersExact && r.data[i].freqHz == data[i].freqHz;
                for (int ch = 0; ch < 4; ++ch) {
                    if (ch == selected) {
                        if (std::abs(channel(r.data[i], ch) - channel(data[i], ch)) > 1e-12)
                            selectedChanged = true;
                    } else {
                        othersExact = othersExact && channel(r.data[i], ch) == channel(data[i], ch);
                    }
                }
            }
            check(othersExact, "unselected S-parameters and frequencies are preserved");
            check(selectedChanged, "selected S-parameter is modified");
        }
    }

    // --- window shapes and exact gate boundaries at padFactor 1: an aligned single path
    //     becomes a single delay sample, so the gate weight is directly observable. ---
    {
        QVector<SweepPoint> data = makeSweep(kPoints);
        for (int i = 0; i < data.size(); ++i)
            data[i].s11 = delayed(data[i].freqHz, nearTau, 1.0);
        const double expectedGain[3] = {1.0, 0.0, 0.08};

        for (int window = 0; window <= 2; ++window) {
            TimeGateOptions options;
            options.enabled = true;
            options.channel = 0;
            options.window = window;
            options.padFactor = 1;

            // Path exactly at start: rectangular 1, Hann 0, Hamming 0.08.
            options.startSeconds = nearTau;
            options.stopSeconds = nearTau + 100.0 * kDt;
            TimeGateResult r = applyTimeGate(data, options);
            check(r.ok, "start-boundary gate succeeds");
            bool matches = r.ok;
            for (int i = 0; matches && i < data.size(); ++i)
                matches = near(channel(r.data[i], 0),
                                expectedGain[window] * channel(data[i], 0), 1e-11);
            check(matches, "window weight at the start boundary");

            // Path exactly at stop is excluded: all windows give zero.
            options.startSeconds = nearTau - 100.0 * kDt;
            options.stopSeconds = nearTau;
            r = applyTimeGate(data, options);
            check(r.ok, "stop-boundary gate succeeds");
            bool zero = r.ok;
            for (int i = 0; zero && i < data.size(); ++i)
                zero = std::abs(channel(r.data[i], 0)) < 1e-11;
            check(zero, "stop boundary is exclusive");

            // Path at the center: every window is 1.
            options.startSeconds = nearTau - 50.0 * kDt;
            options.stopSeconds = nearTau + 50.0 * kDt;
            r = applyTimeGate(data, options);
            bool centered = r.ok;
            for (int i = 0; centered && i < data.size(); ++i)
                centered = near(channel(r.data[i], 0), channel(data[i], 0), 1e-11);
            check(centered, "window center preserves the path");

            // Complement: at the start boundary bandstop gain is 1 - gain.
            options.bandStop = true;
            options.startSeconds = nearTau;
            options.stopSeconds = nearTau + 100.0 * kDt;
            r = applyTimeGate(data, options);
            bool complement = r.ok;
            for (int i = 0; complement && i < data.size(); ++i)
                complement = near(channel(r.data[i], 0),
                                  (1.0 - expectedGain[window]) * channel(data[i], 0), 1e-11);
            check(complement, "bandstop weight at the start boundary");
        }

        // Gate intervals are periodic on the delay axis: an interval shifted by -T
        // selects the same path as the equivalent positive interval.
        TimeGateOptions options;
        options.enabled = true;
        options.channel = 0;
        options.window = 0;
        options.padFactor = 1;
        options.startSeconds = nearTau - period;
        options.stopSeconds = nearTau + 100.0 * kDt - period;
        const TimeGateResult wrapped = applyTimeGate(data, options);
        bool same = wrapped.ok;
        for (int i = 0; same && i < data.size(); ++i)
            same = near(channel(wrapped.data[i], 0), channel(data[i], 0), 1e-11);
        check(same, "negative gate interval wraps modulo the delay period");
    }

    // --- non-uniform grids keep their original values; a full-open gate is exact. ---
    {
        QVector<SweepPoint> data = makeSweep(128);
        for (int i = 1; i + 1 < data.size(); ++i)
            data[i].freqHz = kF0 + double(i) * kDf
                             + 0.2 * kDf * std::sin(0.3 * double(i));
        for (int i = 0; i < data.size(); ++i) {
            data[i].s11 = delayed(data[i].freqHz, nearTau, 0.4);
            data[i].s21 = Complex(0.1, 0.2);
        }
        bool increasing = true;
        for (int i = 1; i < data.size(); ++i)
            increasing = increasing && data[i].freqHz > data[i - 1].freqHz;
        check(increasing, "non-uniform test grid is strictly increasing");

        TimeGateOptions options;
        options.enabled = true;
        options.channel = 0;
        options.window = 0;
        options.startSeconds = 0.0;
        options.stopSeconds = period;
        TimeGateResult full = applyTimeGate(data, options);
        bool exact = full.ok;
        for (int i = 0; exact && i < data.size(); ++i)
            exact = full.data[i].freqHz == data[i].freqHz
                    && full.data[i].s11 == data[i].s11 && full.data[i].s21 == data[i].s21;
        check(exact && !full.resampled, "non-uniform full-open gate preserves the grid exactly");

        options.startSeconds = 0.0;
        options.stopSeconds = 64.0 * kDt;
        TimeGateResult partial = applyTimeGate(data, options);
        bool gridPreserved = partial.ok && partial.data.size() == data.size();
        for (int i = 0; gridPreserved && i < data.size(); ++i)
            gridPreserved = partial.data[i].freqHz == data[i].freqHz
                            && partial.data[i].s21 == data[i].s21;
        check(gridPreserved, "non-uniform partial gate preserves the original grid");
        check(partial.resampled && partial.periodSeconds == period
                  && partial.bandwidthHz == (data.size() - 1) * kDf
                  && partial.maxInterpolationError > 0.0 && partial.maxInterpolationError < 0.1,
              "partial gate reports resampling, span, period and round-trip discrepancy");
        options.bandStop = true;
        const auto stop = applyTimeGate(data, options);
        bool complementary = gridPreserved && stop.ok && stop.data.size() == data.size();
        for (int i = 0; complementary && i < data.size(); ++i)
            complementary = near(partial.data[i].s11 + stop.data[i].s11, data[i].s11, 1e-12);
        check(complementary, "partial pass and stop reconstruct the measured jittered grid");
    }

    // A peak 1/4 step late becomes 0.8 on the FFT grid and 0.6 after a
    // round trip, independently of the chosen time window.
    {
        auto data = makeSweep(3);
        data[1].freqHz += 0.25 * kDf;
        data[1].s11 = Complex(0, 1);
        TimeGateOptions options;
        options.enabled = true;
        options.stopSeconds = period / 2;
        const auto r = applyTimeGate(data, options);
        check(r.ok && r.resampled && std::abs(r.maxInterpolationError - 0.4) < 1e-12,
              "interpolation diagnostic reports actual complex round-trip difference");
        data[1].freqHz += 1.0;
        checkError(applyTimeGate(data, options), "jitter beyond a quarter step rejected");
    }

    // The nominal grid [1,11,21,31] MHz would miss the 2 MHz peak entirely.
    {
        auto data = makeSweep(4, 1e6, 1e6);
        data[3].freqHz = 31e6;
        data[1].s11 = Complex(1, 0);
        TimeGateOptions options;
        options.enabled = true;
        options.window = 0;
        options.padFactor = 4;
        for (bool stop : {false, true}) {
            options.bandStop = stop;
            options.stopSeconds = 40e-9;
            checkError(applyTimeGate(data, options), "gapped partial gate rejected");
            options.stopSeconds = 100e-9;
            checkError(applyTimeGate(data, options), "full period cannot bypass gap check");
        }
        // A high carrier must not inflate a frequency-step-relative tolerance.
        data = makeSweep(5, 1e10, 1.0);
        data[2].freqHz += 0.5;
        checkError(applyTimeGate(data, options), "grid tolerance is relative to df, not carrier");
    }

    // --- invalid input is reported instead of producing a silently empty result. ---
    {
        TimeGateOptions options;
        options.enabled = true;
        options.window = 0;
        options.startSeconds = 0.0;
        options.stopSeconds = 10.0 * kDt;

        QVector<SweepPoint> one = makeSweep(1);
        checkError(applyTimeGate({}, options), "empty sweep rejected");
        checkError(applyTimeGate(one, options), "single-point sweep rejected");

        QVector<SweepPoint> duplicate = makeSweep(16);
        duplicate[5].freqHz = duplicate[4].freqHz;
        checkError(applyTimeGate(duplicate, options), "duplicate frequency rejected");

        QVector<SweepPoint> decreasing = makeSweep(16);
        decreasing[5].freqHz = decreasing[3].freqHz;
        checkError(applyTimeGate(decreasing, options), "non-increasing frequency rejected");

        QVector<SweepPoint> badFreq = makeSweep(16);
        badFreq[3].freqHz = std::numeric_limits<double>::quiet_NaN();
        checkError(applyTimeGate(badFreq, options), "non-finite frequency rejected");

        QVector<SweepPoint> badValue = makeSweep(16);
        badValue[3].s11 = Complex(std::numeric_limits<double>::infinity(), 0.0);
        checkError(applyTimeGate(badValue, options), "non-finite selected value rejected");

        // A non-finite unselected channel is not consumed by the selected transform.
        QVector<SweepPoint> badOther = makeSweep(16);
        badOther[3].s21 = Complex(std::numeric_limits<double>::quiet_NaN(), 0.0);
        for (int i = 0; i < badOther.size(); ++i)
            badOther[i].s11 = Complex(0.1, 0.2);
        check(applyTimeGate(badOther, options).ok, "unselected channel is not validated");

        TimeGateOptions bad = options;
        bad.channel = -1;
        checkError(applyTimeGate(makeSweep(16), bad), "negative channel rejected");
        bad.channel = 4;
        checkError(applyTimeGate(makeSweep(16), bad), "out-of-range channel rejected");

        bad = options;
        bad.window = -1;
        checkError(applyTimeGate(makeSweep(16), bad), "negative window rejected");
        bad.window = 3;
        checkError(applyTimeGate(makeSweep(16), bad), "out-of-range window rejected");

        bad = options;
        bad.padFactor = 0;
        checkError(applyTimeGate(makeSweep(16), bad), "zero padding factor rejected");
        bad.padFactor = -4;
        checkError(applyTimeGate(makeSweep(16), bad), "negative padding factor rejected");
        bad.padFactor = 65;
        checkError(applyTimeGate(makeSweep(16), bad), "excessive padding factor rejected");

        bad = options;
        bad.startSeconds = 5.0 * kDt;
        bad.stopSeconds = 5.0 * kDt;
        checkError(applyTimeGate(makeSweep(16), bad), "zero-width gate rejected");
        bad.startSeconds = 6.0 * kDt;
        checkError(applyTimeGate(makeSweep(16), bad), "reversed gate interval rejected");
        bad = options;
        bad.startSeconds = std::numeric_limits<double>::quiet_NaN();
        checkError(applyTimeGate(makeSweep(16), bad), "non-finite start rejected");
        bad = options;
        bad.stopSeconds = std::numeric_limits<double>::infinity();
        checkError(applyTimeGate(makeSweep(16), bad), "non-finite stop rejected");

        TimeGateOptions huge = options;
        huge.padFactor = 64;
        checkError(applyTimeGate(makeSweep(20000), huge), "oversized transform rejected");
    }

    if (!failures)
        std::cout << "TimeGate review tests passed\n";
    return failures ? 1 : 0;
}
