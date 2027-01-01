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
// A peak is strictly higher than both immediate neighbours. A flat top counts
// as one peak, represented by the middle sample of the plateau. A non-finite
// value or frequency breaks the trace: endpoints of each continuous run and
// plateaus touching them have no two-sided neighbourhood and are not peaks.
//
// Only peaks with value >= threshold are returned. The result is ordered by
// value descending (equal values by index ascending) and truncated to
// maxCount entries; a maxCount <= 0 returns no peaks. If the two arrays differ
// in length, only their common prefix is examined.
QVector<Peak> findPeaks(const QVector<double> &values, const QVector<SweepPoint> &data,
                        double threshold, int maxCount = 64, const QVector<SweepSegment> &segments = {});
