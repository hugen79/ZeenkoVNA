#pragma once

#include "sweep.h"
#include <QStringList>
#include <optional>

namespace calibration12 {

struct StandardGammas {
    QVector<Complex> open, shrt, load;
};

struct TwelveTermInput {
    // Supply every standard in the same frequency order as openP1. The
    // calibration frequencies in openP1 must be increasing for interpolation.
    // Measure SOL on each driven port with the opposite port terminated.
    QVector<SweepPoint> openP1, shortP1, loadP1;
    QVector<SweepPoint> openP2, shortP2, loadP2;
    QVector<SweepPoint> thru;
    std::optional<QVector<SweepPoint>> isolation;  // Both ports terminated.
    StandardGammas gammas;
    std::optional<StandardGammas> gammasP2;       // Defaults to gammas.
    std::optional<QVector<SweepPoint>> thruTrue; // Defaults to a matched, unity thru.
};

struct Direction {
    QVector<Complex> directivity;
    QVector<Complex> sourceMatch;
    QVector<Complex> reflectionTracking;
    QVector<Complex> loadMatch;  // Match at the opposite port.
    QVector<Complex> transmissionTracking;
    QVector<Complex> isolation;
};

struct SolveError {
    enum class Code {
        None,
        EmptyInput,
        MissingStandard,
        Degenerate,
        // A standard measurement or gamma is NaN/Inf (a glitched or empty capture).
        // Solving it would leave every error term NaN.
        NonFinite,
        // The THROUGH was measured on another frequency grid than the reflection
        // standards, so it would calibrate at the wrong frequency.
        ThroughGrid,
        // The solved one-port terms have |directivity| or |source match| above 1:
        // normally a swapped OPEN/SHORT or a standard on the wrong port.
        ImplausibleStandards,
        // The THROUGH has (almost) no transmission: an unplugged or dead through
        // would otherwise be "calibrated" into a near-zero correction.
        UnusableThrough,
    };
    Code code = Code::None;
    const char *standard = nullptr;  // For MissingStandard.
    qsizetype index = -1;             // For Degenerate and the checks above.
};

// English source sentence for a failed solve, with {0} for the standard name or the
// 1-based point number. Feed it to trArgs() to translate; do not build the text in
// the UI, or the diagnostics drift between the Calibrate page and the e-cal dialog.
struct SolveErrorText {
    QString text;
    QStringList args;
};
SolveErrorText describe(const SolveError &error);

struct TwelveTerm {
    Direction forward, reverse;
    QVector<double> freqs;

    // An empty or size-mismatched calibration, missing measurement, or
    // degenerate standard set yields no solution.
    static std::optional<TwelveTerm> solve(const TwelveTermInput &input, SolveError *error = nullptr);

    // Use terms by index on the calibration grid. Otherwise interpolate each
    // term at the measured frequency and clamp beyond the calibrated range.
    QVector<SweepPoint> apply(const QVector<SweepPoint> &measured) const;
};

} // namespace calibration12
