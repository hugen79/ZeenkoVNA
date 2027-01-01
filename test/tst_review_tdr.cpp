// Standalone: c++ -std=c++17 -fPIC test/tst_review_tdr.cpp src/core/tdr.cpp
// src/core/fft.cpp src/core/formats.cpp $(pkg-config --cflags --libs Qt6Core) -o /tmp/tst_review_tdr
#include "../src/core/tdr.h"
#include "../src/core/fft.h"
#include <cmath>
#include <iostream>
#include <limits>

int main()
{
    int failures = 0;
    auto check = [&](bool condition, const char *message) {
        if (!condition) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
    };
    constexpr double pi = 3.14159265358979323846;
    QVector<SweepPoint> data;
    for (int i = 0; i < 1001; ++i) {
        SweepPoint p;
        p.freqHz = 1e6 + i * 1e6;
        // Source-plane connector plus a genuine, resolvable near-end echo.
        const double delay = 12e-9;
        p.s11 = Complex(0.25, 0) + std::polar(0.7, -2 * pi * p.freqHz * delay);
        data << p;
    }
    for (int mode = 0; mode <= 2; ++mode) {
        for (int window = 0; window <= 6; ++window) {
            for (int pad : {1, 4}) {
                TdrOptions o; o.mode = mode; o.window = window; o.padFactor = pad;
                auto r = computeTdrResult(data, o);
                check(r.status == TdrStatus::Ok && r.largestIndex >= 0, "valid transform and echo");
                check(std::abs(r.largestTime - 12e-9) < 2e-9, "near-end echo time");
            }
        }
    }
    for (auto &p : data) p.s11 = Complex(1, 0);
    TdrOptions band; band.mode = 2; band.window = 1; band.padFactor = 4;
    auto connector = computeTdrResult(data, band);
    check(connector.largestIndex < 0 || connector.largestTime < 1e-6 - 4e-9,
           "connector wrap excluded");
    // A source-plane-only reflection has window sidelobes. A finite-bandwidth
    // transform cannot identify them as faults: any reported value is only a
    // local peak candidate, and the end guard must be visible to the caller.
    for (int window = 0; window <= 6; ++window) {
        band.window = window;
        connector = computeTdrResult(data, band);
        check(connector.status == TdrStatus::Ok && connector.peakSearchExcludesEnd
                  && connector.peakSearchEndTime > 0 && connector.peakSearchEndTime < 1e-6,
              "band-pass reports its excluded periodic boundary");
        if (connector.largestIndex >= 0)
            check(connector.largestTime < connector.peakSearchEndTime,
                  "connector sidelobe remains an explicitly unverified candidate");
    }
    // A small echo is not silently removed by a fixed magnitude cutoff. It can
    // still lose to another local peak; users must inspect the complete curve.
    for (auto &p : data)
        p.s11 = std::polar(1e-7, -2 * pi * p.freqHz * 50e-9);
    band.window = 1;
    const auto weak = computeTdrResult(data, band);
    check(weak.largestIndex >= 0 && std::abs(weak.largestTime - 50e-9) < 2e-9
              && weak.largestMagnitude > 5e-8, "weak echo remains a candidate");
    // An echo in the reported blind zone stays on the transformed curve. It
    // must not be misrepresented as an inspected part of the candidate search.
    for (auto &p : data)
        p.s11 = std::polar(0.7, -2 * pi * p.freqHz * (1e-6 - 1e-9));
    const auto blind = computeTdrResult(data, band);
    check(blind.peakSearchExcludesEnd && blind.peakSearchEndTime < 1e-6 - 1e-9
              && !blind.points.isEmpty() && blind.points.last().impulse > 0.1,
          "boundary echo retained in plot but excluded from candidate search");
    for (auto &p : data)
        p.s11 = Complex(0.2, 0) + std::polar(0.7, -2 * pi * p.freqHz * 700e-9);
    auto distant = computeTdrResult(data, band);
    check(distant.largestIndex >= 0 && std::abs(distant.largestTime - 700e-9) < 2e-9,
          "echo after half period remains detectable");

    // Regression: rounding a 0.49-bin start to DC moved the peak and reduced
    // the measured response at 375 ns from ~0.699 to ~0.282. Check the signed
    // impulse at that exact time, not just the largest magnitude nearby.
    QVector<SweepPoint> shifted(512);
    const double delay = 375e-9;
    TdrOptions low;
    low.padFactor = 4;
    low.window = 1;
    low.extrapolateDC = false;
    for (double start : {0.0, 490e3, 510e3, 1e6}) {
        for (int i = 0; i < shifted.size(); ++i) {
            auto &p = shifted[i];
            p.freqHz = start + i * 1e6;
            p.s11 = std::polar(0.7, -2 * pi * p.freqHz * delay);
        }
        for (int mode : {0, 1}) {
            low.mode = mode;
            const auto r = computeTdrResult(shifted, low);
            check(r.status == TdrStatus::Ok && r.largestIndex >= 0
                      && std::abs(r.largestTime - delay) < 1e-14
                      && std::abs(r.largestMagnitude - 0.7) < 0.01,
                  "harmonic resampling preserves time and magnitude of delayed echo");
            if (r.points.isEmpty()) continue;
            if (mode == 0) {
                const int index = r.zeroIndex + 3 * int(r.points.size()) / 8;
                check(std::abs(r.points[index].value - 0.7) < 0.01,
                      "signed reflection at the known delay is preserved");
            } else {
                check(std::abs(r.points.last().value - (start == 0 ? 0.7 : 0.0)) < 1e-10,
                      "disabled extrapolation uses measured DC or zero, never a shifted sample");
            }
            check(r.bandwidth == (start == 1e6 ? 512e6 : 511e6),
                  "resolution uses the highest covered harmonic only");
        }
    }
    // A small non-harmonic start and extrapolated DC are used by normal sweeps.
    low.extrapolateDC = true;
    for (int i = 0; i < shifted.size(); ++i) {
        shifted[i].freqHz = 100e3 + i * 1e6;
        shifted[i].s11 = Complex(0.5 + 1e-10 * shifted[i].freqHz, 0);
    }
    const auto step = computeTdrResult(shifted, low);
    check(!step.points.isEmpty() && std::abs(step.points.last().value - 0.5) < 1e-10,
          "DC extrapolation accounts for actual fractional start");
    shifted[42].freqHz += 0.5e6;
    check(computeTdrResult(shifted, low).status == TdrStatus::UnsupportedGrid,
          "low-pass rejects nonuniform sampling");
    for (int i = 0; i < shifted.size(); ++i)
        shifted[i].freqHz = 2e6 + i * 1e6;
    for (int mode : {0, 1}) {
        low.mode = mode;
        const auto missingBand = computeTdrResult(shifted, low);
        check(missingBand.status == TdrStatus::UnsupportedGrid && missingBand.points.isEmpty(),
              "low-pass does not synthesize missing low harmonics");
    }
    check(computeTdrResult(shifted, band).status == TdrStatus::Ok,
          "band-pass remains available for a high start");

    QVector<SweepPoint> tiny(4);
    for (int i = 0; i < 4; ++i) tiny[i].freqHz = 1e12 + i;
    auto tooLarge = computeTdrResult(tiny, TdrOptions{});
    check(tooLarge.status == TdrStatus::ResourceLimit && tooLarge.points.isEmpty(), "resource limit reported");
    tiny[1].freqHz = tiny[0].freqHz;
    check(computeTdrResult(tiny, TdrOptions{}).status == TdrStatus::InvalidInput, "invalid grid reported");
    check(nextPowerOfTwo(std::numeric_limits<int>::max()) == 0, "FFT size overflow");
    if (!failures) std::cout << "TDR review tests passed\n";
    return failures ? 1 : 0;
}
