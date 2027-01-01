// Standalone: c++ -std=c++17 -fPIC test/tst_review_peaks.cpp src/core/peaks.cpp
// $(pkg-config --cflags --libs Qt6Core) -o /tmp/tst_review_peaks
#include "../src/core/peaks.h"
#include <cmath>
#include <iostream>
#include <limits>

namespace {

int failures = 0;

void check(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

QVector<SweepPoint> makeSweep(int count)
{
    QVector<SweepPoint> data;
    data.reserve(count);
    for (int i = 0; i < count; ++i) {
        SweepPoint p;
        p.freqHz = 1e6 + i * 1e6;
        data.append(p);
    }
    return data;
}

bool samePeak(const Peak &peak, int index, double value)
{
    return peak.index == index && peak.value == value
           && peak.freqHz == 1e6 + index * 1e6;
}

} // namespace

int main()
{
    // Ordinary peaks, ordered by value descending; each carries its own
    // frequency and source index.
    {
        const QVector<double> values = {0, 1, 3, 2, 0, 4, 1, 0};
        const auto peaks = findPeaks(values, makeSweep(values.size()), 0.0);
        check(peaks.size() == 2, "two local maxima");
        check(peaks.size() == 2 && samePeak(peaks[0], 5, 4), "highest peak first");
        check(peaks.size() == 2 && samePeak(peaks[1], 2, 3), "second peak by value");
    }
    // Endpoints are not local maxima, and neither is a flat approach to an end.
    {
        const auto increasing = findPeaks({0, 1, 2, 3}, makeSweep(4), -1e300);
        check(increasing.isEmpty(), "rising endpoint is not a peak");
        const auto decreasing = findPeaks({3, 2, 1, 0}, makeSweep(4), -1e300);
        check(decreasing.isEmpty(), "falling endpoint is not a peak");
        const auto flatStart = findPeaks({5, 5, 1, 0}, makeSweep(4), -1e300);
        check(flatStart.isEmpty(), "plateau touching the first sample is not a peak");
        const auto flatEnd = findPeaks({0, 1, 5, 5}, makeSweep(4), -1e300);
        check(flatEnd.isEmpty(), "plateau touching the last sample is not a peak");
    }
    // A flat top is one peak, reported at its middle sample. Separate flat
    // tops with the same value are two peaks.
    {
        const QVector<double> values = {0, 2, 2, 2, 0};
        const auto peaks = findPeaks(values, makeSweep(values.size()), 0.0);
        check(peaks.size() == 1, "plateau counts once");
        check(peaks.size() == 1 && samePeak(peaks[0], 2, 2), "plateau midpoint");
        const QVector<double> two = {0, 5, 5, 1, 5, 5, 0};
        const auto both = findPeaks(two, makeSweep(two.size()), 0.0);
        check(both.size() == 2, "two separate plateaus are two peaks");
        check(both.size() == 2 && samePeak(both[0], 1, 5), "first plateau midpoint");
        check(both.size() == 2 && samePeak(both[1], 4, 5), "second plateau midpoint");
        const QVector<double> shoulder = {0, 2, 2, 3, 2, 0};
        const auto shoulderPeaks = findPeaks(shoulder, makeSweep(shoulder.size()), 0.0);
        check(shoulderPeaks.size() == 1 && samePeak(shoulderPeaks[0], 3, 3),
              "plateau on a rising shoulder is not a peak");
    }
    // The threshold is inclusive and applies to the peak value.
    {
        const QVector<double> values = {0, 1, 3, 1, 0, 2, 0, 2.5, 0};
        const auto data = makeSweep(values.size());
        const auto atTwo = findPeaks(values, data, 2.0);
        check(atTwo.size() == 3, "threshold includes a peak equal to it");
        check(atTwo.size() == 3 && atTwo[0].value == 3 && atTwo[1].value == 2.5
                  && atTwo[2].value == 2,
              "thresholded peaks stay sorted");
        const auto atThree = findPeaks(values, data, 3.0);
        check(atThree.size() == 1 && atThree[0].value == 3, "threshold 3 keeps only 3");
        const auto above = findPeaks(values, data, 3.0001);
        check(above.isEmpty(), "threshold above every peak");
        const auto low = findPeaks(values, data, -std::numeric_limits<double>::infinity());
        check(low.size() == 3, "negative infinity keeps all finite peaks");
        const auto nan = findPeaks(values, data, std::numeric_limits<double>::quiet_NaN());
        check(nan.isEmpty(), "NaN threshold matches nothing");
        const QVector<double> negative = {-5, -2, -3, -2, -5};
        const auto neg = findPeaks(negative, makeSweep(negative.size()), -2.0);
        check(neg.size() == 2, "negative peaks compared with the threshold");
    }
    // Gaps separate runs. Peaks with both neighbours intact retain their
    // original indices, but endpoints on either side of a gap are not peaks.
    {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const QVector<double> values = {0, 3, 0, nan, 0, 2, 0, inf, 0, 1, 0};
        const auto peaks = findPeaks(values, makeSweep(values.size()), 0.0);
        check(peaks.size() == 3, "only finite peaks are reported");
        check(peaks.size() == 3 && samePeak(peaks[0], 1, 3), "finite peak before NaN");
        check(peaks.size() == 3 && samePeak(peaks[1], 5, 2), "finite peak before infinity");
        check(peaks.size() == 3 && samePeak(peaks[2], 9, 1), "finite peak after infinity");
        for (const Peak &p : peaks)
            check(std::isfinite(p.value) && std::isfinite(p.freqHz), "peak values are finite");

        const QVector<double> gapped = {0, nan, 3, nan, 0};
        const auto aroundGap = findPeaks(gapped, makeSweep(gapped.size()), 0.0);
        check(aroundGap.isEmpty(), "isolated point between gaps is not a peak");
        for (double gap : {nan, inf, -inf}) {
            check(findPeaks({0, 1, gap, 0}, makeSweep(4), 0.0).isEmpty(),
                  "missing right neighbour is not skipped");
            check(findPeaks({0, gap, 1, 0}, makeSweep(4), 0.0).isEmpty(),
                  "missing left neighbour is not skipped");
            check(findPeaks({0, 1, 1, gap, 1, 1, 0}, makeSweep(7), 0.0).isEmpty(),
                  "no plateau across a gap");
        }
        const QVector<double> missing = {nan, nan, nan, nan};
        check(findPeaks(missing, makeSweep(missing.size()), -1e300).isEmpty(),
              "no peaks without finite samples");
        const QVector<double> onlyOne = {0, nan, 1, nan, nan};
        check(findPeaks(onlyOne, makeSweep(onlyOne.size()), -1e300).isEmpty(),
              "fewer than three finite samples cannot form a peak");
    }
    // A peak needs its frequency too; otherwise the table would contain an
    // unusable entry.
    {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        QVector<SweepPoint> data = makeSweep(3);
        data[1].freqHz = nan;
        const QVector<double> values = {0, 5, 0};
        const auto peaks = findPeaks(values, data, 0.0);
        check(peaks.isEmpty(), "peak with a non-finite frequency is ignored");
        data = makeSweep(8);
        data[2].freqHz = nan;
        const auto split = findPeaks({0, 4, 4, 4, 0, 1, 1, 0}, data, 0.0);
        check(split.size() == 1 && samePeak(split[0], 5, 1),
              "missing frequency breaks plateau without hiding a later valid peak");
    }
    check(findPeaks({0, 5, 0, 0}, makeSweep(4), 0, 64, {{1,2,2},{9,10,2}}).isEmpty(),
          "a peak cannot borrow a neighbour from another band");
    check(findPeaks({0, 5, 0}, makeSweep(3), 0, 64, {{1,2,2},{2,3,2}}).size() == 1,
          "a shared endpoint remains a valid peak");
    // maxCount truncates after sorting by value; zero/negative returns nothing.
    {
        const QVector<double> values = {0, 1, 5, 1, 0, 4, 0, 3, 0};
        const auto data = makeSweep(values.size());
        const auto topOne = findPeaks(values, data, 0.0, 1);
        check(topOne.size() == 1 && samePeak(topOne[0], 2, 5), "maxCount 1 keeps the maximum");
        const auto topTwo = findPeaks(values, data, 0.0, 2);
        check(topTwo.size() == 2 && topTwo[0].value == 5 && topTwo[1].value == 4,
              "maxCount 2 keeps the two highest");
        check(findPeaks(values, data, 0.0, 0).isEmpty(), "maxCount 0 returns nothing");
        check(findPeaks(values, data, 0.0, -1).isEmpty(), "negative maxCount returns nothing");
        check(findPeaks(values, data, 0.0, 100).size() == 3, "maxCount above the peak count");
    }
    // Equal-height peaks have a deterministic order (lower index first).
    {
        const QVector<double> values = {0, 2, 1, 0, 3, 0, 2, 1, 0};
        const auto peaks = findPeaks(values, makeSweep(values.size()), 0.0);
        check(peaks.size() == 3 && peaks[0].index == 4 && peaks[1].index == 1
                  && peaks[2].index == 6,
              "equal heights are ordered by index");
    }
    // Short inputs, empty inputs, and arrays of different length are safe.
    {
        check(findPeaks({}, makeSweep(0), 0.0).isEmpty(), "empty input");
        check(findPeaks({1, 2, 3}, makeSweep(0), 0.0).isEmpty(),
              "empty sweep data");
        check(findPeaks({1, 2}, makeSweep(2), -1e300).isEmpty(), "two samples cannot form a peak");
        const QVector<double> shortValues = {0, 3, 0};
        const auto peaks = findPeaks(shortValues, makeSweep(5), 0.0);
        check(peaks.size() == 1 && samePeak(peaks[0], 1, 3),
              "only the common prefix of the arrays is examined");
    }

    if (!failures)
        std::cout << "Peak Table review tests passed\n";
    return failures ? 1 : 0;
}
