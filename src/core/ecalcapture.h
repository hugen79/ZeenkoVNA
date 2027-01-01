#pragma once
// Electronic-calibration capture: drives a LibreCAL module through the standards while a VNA
// measures them, then solves the calibration. Shared by the ECal dialog and the hardware tests,
// so the verified path is exactly the path the UI uses.
#include "calibration.h"
#include "calibration12.h"
#include "librecal.h"
#include "sweep.h"
#include <functional>
#include <optional>

namespace ecal {

// One blocking sweep of the VNA under calibration. Returns the measured trace or an empty vector
// with `error` set. Called on the caller's thread; a DeviceService moves it to its worker itself.
using SweepFn = std::function<QVector<SweepPoint>(double startHz, double stopHz, int points, QString *error)>;
// One progress line. `text` is the English source with {0}/{1} placeholders so the UI can translate
// it with trArgs(); `args` carries the port or standard name (OPEN, SHORT, ...). Splitting it this
// way keeps the dialog from showing raw English step names during a calibration.
struct StepText {
    QString text;
    QStringList args;
};
// Step text plus overall percentage, for the dialog's status line and progress bar.
using ProgressFn = std::function<void(const StepText &step, int percent)>;

struct Settings {
    QString set;              // module coefficient set, e.g. "FACTORY"
    int port1 = 1;            // LibreCAL port wired to VNA port 1
    int port2 = 2;            // LibreCAL port wired to VNA port 2
    double startHz = 10e6;
    double stopHz = 100e6;
    int points = 21;
    bool twoPort = false;     // false = reflection-only calibration of port 1
};

struct Result {
    bool ok = false;
    QString error;
    // Set when a failed 12-term solve has an actionable diagnostic: `error` holds the English
    // sentence for logs and the hardware test, this holds the template + args so the dialog can
    // translate it with trArgs() instead of showing raw English.
    calibration12::SolveErrorText solveError;
    CalData cal;
    // Set when a full 12-term solution was required. The caller applies this one; the single-port
    // terms in `cal` are still filled so the slot can be shown and edited.
    std::optional<calibration12::TwelveTerm> full;
};

// False when the settings or the module cannot support this capture, with `error` explaining why.
bool validate(const Settings &settings, QString *error = nullptr);

// Validate before reporting completion and again before replacing an active calibration.
// twoPort is the requested mode, not inferred from a possibly missing solution.
bool validateCandidate(const CalData &cal, const std::optional<calibration12::TwelveTerm> &full,
                       bool twoPort, QString *error = nullptr);

Result capture(LibreCal &module, const Settings &settings, const SweepFn &sweep,
               const ProgressFn &progress = {});

// Transport boundary for hardware-independent capture tests. identity() is empty when disconnected.
struct ModuleIO {
    std::function<QString()> identity;
    std::function<bool(int, const QString &, int, QString *)> setPort;
    std::function<bool(const QString &, const QString &, LibreCalCoefficients *, QString *)> getCoefficients;
    std::function<void(int)> waitMs;
};
Result capture(const ModuleIO &module, const Settings &settings, const SweepFn &sweep,
               const ProgressFn &progress = {});

// Median absolute difference between two traces over all four parameters; used to confirm that a
// relay really moved before trusting a standard.
double sweepDifference(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b);
bool sweepsDiffer(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b, double threshold);

// Complex linear interpolation on a frequency grid, clamped at both ends.
Complex interpComplex(const QVector<double> &freqs, const QVector<Complex> &values, double hz);

} // namespace ecal
