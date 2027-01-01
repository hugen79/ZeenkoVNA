#pragma once
// Frequency-domain time gate.
//
// The selected S-parameter is treated as a one-sided complex baseband spectrum. With
// N samples on the uniformly spaced grid f_k = f0 + k*df, an inverse FFT produces the
// delay response, a gate weight is applied to it, and a forward FFT returns the same
// N frequency bins. The delay axis is periodic with T = 1/df; sample n of the
// M-point (M = nextPowerOfTwo(N*padFactor)) transform is at t = n*T/M. Delays outside
// [0, T) wrap modulo T, so negative delays appear near the end of the period. Using
// one complex baseband transform keeps the operation exactly reversible and lets the
// same path serve low-pass (sweep starting near DC) and band-pass (arbitrary start)
// data; it does not assume conjugate symmetry of the sweep.
//
// Gate weights:
//   - bandpass: 1 inside [startSeconds, stopSeconds), 0 outside.
//   - bandstop: the complement of the bandpass weight (bandpass + bandstop = 1).
//   - window:   0 = rectangular (1), 1 = Hann, 2 = Hamming. The window is evaluated
//               across the full gate span, x = (t - start) / (stop - start) in [0, 1].
//               Hann is 0 at both span edges, Hamming is 0.08 at both edges, and both
//               are 1 at the span center.
// The interval is half-open: a sample exactly at stopSeconds is outside the gate.
// If the interval span covers the full period T (or more), the gate is fully open
// for bandpass and fully closed for bandstop; the window taper is not applied.
//
// Other S-parameters and the original frequency values are preserved. Only mild
// jitter (each point within 1/4 bin of its nominal position) is resampled linearly
// onto the N-point uniform grid. The pass response is interpolated back onto the
// measured frequencies; stop is its complement relative to the measured values.
// Larger deviations are rejected, even for full-period gates. A caller with a
// segmented sweep plan must also reject known gaps not apparent from the samples.
//
// enabled=false returns the input unchanged. Invalid input returns ok=false, an empty
// data vector and a non-empty error; otherwise ok=true and error is empty. Input is
// invalid when it has fewer than two points, has non-finite or non-increasing
// frequencies, has a non-finite selected channel value, or when channel is not in
// [0,3], window is not in [0,2], padFactor is not in [1,64], startSeconds or
// stopSeconds is non-finite, stopSeconds <= startSeconds, or the transform would
// exceed the supported FFT size (2^20 points).
#include "sweep.h"
#include <QString>
#include <QVector>

struct TimeGateOptions {
    bool enabled = false;
    int channel = 0;          // 0 = S11, 1 = S21, 2 = S12, 3 = S22
    bool bandStop = false;    // false = pass the interval, true = reject the interval
    double startSeconds = 0;  // gate start on the baseband delay axis
    double stopSeconds = 0;   // gate stop on the baseband delay axis (exclusive)
    int window = 1;           // 0 = rectangular, 1 = Hann, 2 = Hamming
    int padFactor = 4;        // zero-padding factor, 1..64
};

struct TimeGateResult {
    bool ok = false;
    QVector<SweepPoint> data;
    QString error;
    bool resampled = false;
    double bandwidthHz = 0;  // end minus start frequency of the measured sweep
    double periodSeconds = 0; // delay period 1/df
    // Maximum absolute complex difference after interpolation to the FFT grid
    // and back, before applying the gate. A diagnostic, not an error bound.
    double maxInterpolationError = 0;
};

TimeGateResult applyTimeGate(const QVector<SweepPoint> &data, const TimeGateOptions &options);

// The same padded complex baseband IFFT as applyTimeGate, before weighting.
// Only channel and padFactor affect this cache; dragging the gate needs no FFT.
// A non-empty error means there is no usable response.
struct TimeGatePreview {
    QVector<double> magnitude;
    double periodSeconds = 0;
    bool resampled = false;
    QString error;
};

TimeGatePreview timeGatePreview(const QVector<SweepPoint> &data, const TimeGateOptions &options);

// Pass weight at a delay within [0,T), for valid gate options and T > 0.
// For a stop gate, display the complement (1 - pass) in the time domain.
double timeGatePassWeight(double delaySeconds, double periodSeconds, const TimeGateOptions &options);
