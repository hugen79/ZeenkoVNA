#pragma once
// Time-domain reflectometry / transform (TDR/DTF): inverse DFT of S11 with
// optional windowing, yielding a step or impulse response vs time/distance.
#include "sweep.h"
#include <QVector>

struct TdrOptions {
    bool enabled = false;
    int mode = 0;       // 0 = low-pass impulse, 1 = low-pass step, 2 = band-pass
    int window = 1;     // 0 = minimum (rect), 1 = normal (Kaiser 6), 2 = maximum (Kaiser 13)
    int xAxis = 1;      // 0 = time, 1 = distance
    int yAxis = 0;      // 0 = linear ρ, 1 = dB, 2 = impedance (step)
    double maxDist = 0; // m; 0 = all
    double vf = 0.66;   // velocity factor
};

struct TdrPoint {
    double t = 0;       // round-trip time (s)
    double dist = 0;    // distance (m)
    double value = 0;   // step/impulse response
};

QVector<TdrPoint> computeTdr(const QVector<SweepPoint> &data, const TdrOptions &opts);

// Transform a TDR point to the value shown on the selected Y axis (linear rho, dB, impedance).
double tdrDisplayValue(const TdrPoint &p, const TdrOptions &opts);
