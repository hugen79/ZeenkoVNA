#pragma once
// Peak Table: local maxima of a trace, independent of the UI.
#include "sweep.h"
#include <QVector>

struct Peak {
    double freqHz = 0;
    double value = 0;
    int index = -1;
};

// Find local maxima of `values` paired with the sweep points in `data`.
//
// A sample is a peak when it is strictly higher than the previous valid sample
// and strictly higher than the next valid sample. A flat top counts as one
// peak, represented by the middle sample of the plateau. The first and last
// valid samples are never reported: an increasing or decreasing endpoint has
// no two-sided neighbourhood and is not a local maximum. Samples whose value
// or frequency is not finite are ignored, and the finite samples on either
// side become adjacent for the comparison (the original indices/frequencies
// are still used for the reported peaks).
//
// Only peaks with value >= threshold are returned. The result is ordered by
// value descending (equal values by index ascending) and truncated to
// maxCount entries; a maxCount <= 0 returns no peaks. If the two arrays differ
// in length, only their common prefix is examined.
QVector<Peak> findPeaks(const QVector<double> &values, const QVector<SweepPoint> &data,
                        double threshold, int maxCount = 64);
