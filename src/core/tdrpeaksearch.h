#pragma once
#include "tdr.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <set>

// Return original FFT indices, strongest first. Threshold is absolute dB (|rho| = 1
// is 0 dB); separation is in seconds or metres according to the selected X axis.
inline QVector<int> findTdrPeaks(const TdrResult &result, const TdrOptions &options,
                                 double thresholdDb, double separation, int maxCount)
{
    const auto &points = result.points;
    if (result.status != TdrStatus::Ok || result.zeroIndex < 0 || result.zeroIndex >= points.size()
        || maxCount <= 0 || std::isnan(thresholdDb) || !std::isfinite(separation) || separation < 0)
        return {};

    const bool distance = options.xAxis == 1;
    const auto valid = [&](int i) {
        const auto &p = points[i];
        return std::isfinite(p.t) && std::isfinite(p.dist) && std::isfinite(p.impulse)
            && p.impulse >= 0 && (!result.peakSearchExcludesEnd || p.t < result.peakSearchEndTime);
    };
    QVector<int> candidates;
    for (int i = result.zeroIndex + 1; i + 1 < points.size(); ++i) {
        const auto &p = points[i];
        if (!valid(i) || p.t <= 0 || !valid(i - 1) || p.impulse <= points[i - 1].impulse
            || (distance && options.maxDist > 0 && p.dist > options.maxDist))
            continue;
        // Keep the first sample of a flat maximum, like computeTdrResult. Require
        // a real falling edge inside the search interval, not a gap or wraparound.
        int right = i + 1;
        while (right < points.size() && valid(right) && points[right].impulse == p.impulse)
            ++right;
        if (right < points.size() && valid(right) && p.impulse > points[right].impulse
            && 20.0 * std::log10(p.impulse) >= thresholdDb)
            candidates.append(i);
        i = right - 1;
    }
    std::sort(candidates.begin(), candidates.end(), [&](int a, int b) {
        if (points[a].impulse != points[b].impulse)
            return points[a].impulse > points[b].impulse;
        return a < b;
    });

    // Suppress weaker neighbours in physical units, independent of zero padding.
    std::set<double> accepted;
    QVector<int> peaks;
    for (int i : candidates) {
        if (separation > 0) {
            const double x = distance ? points[i].dist : points[i].t;
            const auto tooClose = [&](double y) {
                const double tolerance = 4 * std::numeric_limits<double>::epsilon()
                                       * std::max(std::abs(x), std::abs(y));
                return std::abs(x - y) + tolerance < separation;
            };
            const auto it = accepted.lower_bound(x);
            if ((it != accepted.end() && tooClose(*it)) || (it != accepted.begin() && tooClose(*std::prev(it))))
                continue;
            accepted.insert(it, x);
        }
        peaks.append(i);
        if (peaks.size() == maxCount)
            break;
    }
    return peaks;
}
