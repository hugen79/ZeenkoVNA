#pragma once
// Calibration ported from WebVNA: cal-kit models (offset loss), SOL (ideal and
// general), enhanced response, electronic-calibration direct standards,
// isolation/thru, port-extension correction (delay + loss), and LibreVNA
// .calkit import/export.
#include "sweep.h"
#include <QString>
#include <QVector>

constexpr double Z0 = 50.0;

struct CalStandard {
    double c0 = 0, c1 = 0, c2 = 0, c3 = 0;  // open: F, F/Hz, F/Hz², F/Hz³ (fF-scale)
    double l0 = 0, l1 = 0, l2 = 0, l3 = 0;  // short: H, H/Hz, H/Hz², H/Hz³ (pH-scale)
    double r = 50, lPh = 0, cParallel = 0;  // load: Ω, series L (pH), parallel C (pF)
    bool cFirst = true;
    double delayPs = 0, loss = 0;           // offset (GΩ/s)
};

struct CalKit {
    QString name;
    CalStandard open, shrt, load, thru;
};

const CalKit &idealKit();
const CalKit &smaKit();

enum class Std { Open = 0, Short = 1, Load = 2 };

// Raw measured standards + kit + options. Mirrors WebVNA's CalData.
struct CalData {
    QString name;
    QVector<double> freqs;
    CalKit kit;
    bool enhancedResponse = false;
    QVector<Complex> open, shrt, load, isolation, thru, thru11;
    // Direct per-frequency standards from electronic calibration (used instead of kitGamma).
    QVector<Complex> stdOpen, stdShort, stdLoad, stdThru;
};

struct ErrorTerms {
    QVector<double> freqs;
    QVector<Complex> e00, e11, T;       // reflection terms
    QVector<Complex> iso, tr, e22;      // e22: load match at the far end of a matched reciprocal thru
    QVector<Complex> thruTrue;
    bool valid = false;
    bool enhancedResponse = false;      // actual solve mode, not just the requested setting
};

// Port-extension / de-embedding correction (WebVNA Correction).
struct Correction {
    double s11Delay = 0;     // seconds, applied as e^{+jωτ}
    double s21Delay = 0;
    double s21OffsetDb = 0;
    double s12Delay = 0;     // reverse transmission (S12), independent of S21
    double s12OffsetDb = 0;
    double s11DcLossDb = 0;  // one-way DC loss (dB)
    double s11LossDb = 0;    // one-way frequency-dependent loss (dB) at s11LossFreq
    double s11LossFreq = 0;  // Hz; 0 = no √f loss term
    // Port 2 group (the reference implementation's S22 terms); only a two-port instrument produces a real S22.
    double s22Delay = 0;
    double s22DcLossDb = 0;
    double s22LossDb = 0;
    double s22LossFreq = 0;
};
const Correction &noCorrection();

Complex kitGamma(const CalKit &kit, Std std, double f);
Complex correctS11(const Complex &m, const Complex &e00, const Complex &e11, const Complex &T);

ErrorTerms computeErrorTerms(const CalData &cal);
// Worst residual reflection error of the measured LOAD standard after applying the solved
// calibration (how far the corrected load is from its ideal kit reflection). NaN when no load
// standard or usable error terms are available.
double residualDirectivityDb(const CalData &cal, const ErrorTerms &terms);
// Validate that per-frequency calibration vectors match the frequency grid and are usable.
bool calDataIsWellFormed(const CalData &cal, QString *error = nullptr);
// True when the sweep points do not coincide with the calibration grid, so the error terms are
// interpolated (an equal point count is not enough: the frequencies may differ).
bool calInterpolates(const QVector<SweepPoint> &raw, const ErrorTerms &terms);
// True when some sweep points lie outside the calibrated range (terms are extrapolated).
bool calOutOfRange(const QVector<SweepPoint> &raw, const ErrorTerms &terms);

QVector<SweepPoint> applyCalibration(const QVector<SweepPoint> &raw, const ErrorTerms &terms,
                                     const Correction &corr = noCorrection());

// LibreVNA .calkit (JSON). On success fills `kit` (or male/female when separate).
bool parseLibreVnaCalkit(const QString &text, CalKit *kit, CalKit *male, CalKit *female,
                         bool *separate, QString *error);
QString serializeLibreVnaCalkit(const CalKit &kit);
