#pragma once
// Time-domain reflectometry / transform (TDR/DTF): windowed inverse FFT of a reflection
// parameter (normally S11, or S22 on a two-port), yielding a step or impulse response.
#include "sweep.h"
#include <QVector>

struct TdrOptions {
    bool enabled = false;
    int mode = 0;       // 0 = low-pass impulse, 1 = low-pass step, 2 = band-pass
    // 0 = minimum (rect), 1 = Kaiser 6, 2 = Kaiser 13, 3 = Hann, 4 = Hamming,
    // 5 = Blackman, 6 = Blackman-Harris
    int window = 1;
    int xAxis = 1;      // 0 = time, 1 = distance
    int yAxis = 0;      // 0 = linear ρ, 1 = dB, 2 = impedance (step)
    double maxDist = 0; // m; 0 = all
    double vf = 0.66;   // velocity factor
    int padFactor = 1;  // 1, 2, 4, 8, 16: FFT zero-padding / time-axis interpolation
    bool extrapolateDC = true;  // low-pass: extrapolate the missing DC point / low band
    int channel = 0;    // 0 = S11, 3 = S22; the UI restricts TDR to reflection parameters
};

struct TdrPoint {
    double t = 0;        // round-trip time (s)
    double dist = 0;     // distance (m)
    double value = 0;    // step/impulse response (band-pass: magnitude)
    double impulse = 0;  // impulse-response magnitude, for discontinuity readouts
};

struct TdrResult {
    QVector<TdrPoint> points;
    double df = 0;          // frequency step of the resampled sweep (Hz)
    double bandwidth = 0;   // Hz used for the spatial-resolution estimate
    double resolution = 0;  // m, approximate distance resolution
    double maxDistance = 0; // m, positive-time unambiguous range
    int zeroIndex = 0;      // index of t = 0 in points
    int largestIndex = -1;  // largest discontinuity after the connector bins (positive time)
    double largestDistance = 0;
    double largestTime = 0;
    double largestMagnitude = 0;
};

TdrResult computeTdrResult(const QVector<SweepPoint> &data, const TdrOptions &opts);
QVector<TdrPoint> computeTdr(const QVector<SweepPoint> &data, const TdrOptions &opts);

// Transform a TDR point to the value shown on the selected Y axis (linear rho, dB, impedance).
double tdrDisplayValue(const TdrPoint &p, const TdrOptions &opts);

// Map a measurement-point index to the corresponding time-domain sample, and back. The
// time-domain FFT has more samples than the sweep when zero padding is used (and may be
// power-of-two padded even at padFactor 1), so the old direct +offset mapping is no
// longer sufficient.
int tdrZeroIndex(const TdrOptions &opts, int tdrCount);
int tdrPointForDataIndex(const TdrOptions &opts, int dataIndex, int dataCount, int tdrCount);
int tdrDataIndexForPoint(const TdrOptions &opts, int pointIndex, int dataCount, int tdrCount);
