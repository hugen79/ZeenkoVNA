#pragma once
// Robust sweep averaging: average several measured passes and optionally discard the
// samples farthest from the mean at each frequency (outlier rejection).
#include "sweep.h"
#include <QVector>

// `passes` are complete sweeps on the same frequency grid. `discard` samples per point
// (0..passes.size()-1) are removed before the remaining complex samples are averaged.
QVector<SweepPoint> averageSweeps(const QVector<QVector<SweepPoint>> &passes, int discard);
