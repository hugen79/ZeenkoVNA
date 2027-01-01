#include "peaks.h"

#include <algorithm>
#include <cmath>

QVector<Peak> findPeaks(const QVector<double> &values, const QVector<SweepPoint> &data,
                        double threshold, int maxCount)
{
    QVector<Peak> peaks;
    const int count = std::min(values.size(), data.size());
    if (count < 3 || maxCount <= 0)
        return peaks;

    // Compact away non-finite samples so they neither form peaks nor hide a
    // local maximum next to them. Index and frequency stay those of the source.
    QVector<int> valid;
    valid.reserve(count);
    for (int i = 0; i < count; ++i) {
        if (std::isfinite(values[i]) && std::isfinite(data[i].freqHz))
            valid.append(i);
    }
    if (valid.size() < 3)
        return peaks;

    for (int i = 1; i + 1 < valid.size();) {
        const int here = valid[i];
        if (!(values[here] > values[valid[i - 1]])) {
            ++i;
            continue;
        }
        // The rising edge enters a plateau; extend over all equal neighbours.
        int end = i;
        while (end + 1 < valid.size()
               && values[valid[end + 1]] == values[here]) {
            ++end;
        }
        if (end + 1 < valid.size()
            && values[here] > values[valid[end + 1]]) {
            const int center = valid[(i + end) / 2];
            if (values[center] >= threshold)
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
