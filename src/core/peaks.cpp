#include "peaks.h"

#include <algorithm>
#include <cmath>

QVector<Peak> findPeaks(const QVector<double> &values, const QVector<SweepPoint> &data,
                        double threshold, int maxCount, const QVector<SweepSegment> &segments)
{
    QVector<Peak> peaks;
    const int count = std::min(values.size(), data.size());
    if (count < 3 || maxCount <= 0)
        return peaks;

    auto valid = [&](int i) {
        return std::isfinite(values[i]) && std::isfinite(data[i].freqHz);
    };
    // A non-shared segment boundary is a break even if both endpoints are finite.
    QVector<int> breaks;
    int offset = 0;
    for (int i = 0; i < segments.size(); ++i) {
        if (i && segments[i].startHz > segments[i - 1].stopHz)
            breaks << offset;
        else if (i)
            --offset;
        offset += segments[i].points;
    }
    auto linked = [&](int right) { return !breaks.contains(right); };
    for (int i = 1; i + 1 < count;) {
        if (!linked(i) || !valid(i - 1) || !valid(i) || values[i] <= values[i - 1]) {
            ++i;
            continue;
        }
        // A gap also terminates a plateau; never look past it for a falling edge.
        int end = i;
        while (end + 1 < count && linked(end + 1) && valid(end + 1) && values[end + 1] == values[i])
            ++end;
        if (end + 1 < count && linked(end + 1) && valid(end + 1) && values[i] > values[end + 1]
            && values[i] >= threshold) {
            const int center = i + (end - i) / 2;
            peaks.append(Peak{data[center].freqHz, values[center], center});
        }
        i = end + 1;
    }

    std::sort(peaks.begin(), peaks.end(), [](const Peak &a, const Peak &b) {
        if (a.value != b.value)
            return a.value > b.value;
        return a.index < b.index;
    });
    if (peaks.size() > maxCount)
        peaks.resize(maxCount);
    return peaks;
}
