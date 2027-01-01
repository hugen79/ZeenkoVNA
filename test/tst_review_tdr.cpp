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
