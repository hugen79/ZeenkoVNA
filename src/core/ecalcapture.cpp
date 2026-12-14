#include "ecalcapture.h"
#include "log.h"
#include <QThread>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace ecal {
namespace {

// The LibreCAL relay is mechanical: a sweep started right after `:PORT` can still see the previous
// standard. Sweep until the trace has actually changed, so a stuck relay becomes a warning instead
// of a calibration that silently used the same standard twice.
constexpr int kRelaySettleMs = 180;
constexpr int kRelayPollMs = 150;
constexpr int kRelayAttempts = 12;
constexpr double kRelayChanged = 2e-2;

QString standardName(int port, const QString &standard)
{
    return LibreCal::coefficientName(standard, port, 0);
}

} // namespace

double sweepDifference(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b)
{
    if (a.size() != b.size() || a.isEmpty())
        return std::numeric_limits<double>::infinity();
    QVector<double> diffs;
    diffs.reserve(a.size());
    for (qsizetype i = 0; i < a.size(); ++i) {
        const double d11 = std::abs(a[i].s11 - b[i].s11);
        const double d21 = std::abs(a[i].s21 - b[i].s21);
        const double d12 = std::abs(a[i].s12 - b[i].s12);
        const double d22 = std::abs(a[i].s22 - b[i].s22);
        diffs.append(std::max({d11, d21, d12, d22}));
    }
    std::sort(diffs.begin(), diffs.end());
    return diffs[diffs.size() / 2];
}

bool sweepsDiffer(const QVector<SweepPoint> &a, const QVector<SweepPoint> &b, double threshold)
{
    return sweepDifference(a, b) > threshold;
}

Complex interpComplex(const QVector<double> &freqs, const QVector<Complex> &values, double hz)
{
    const qsizetype n = freqs.size();
    if (n == 0 || values.size() != n)
        return {};
    if (n == 1 || hz <= freqs.first())
        return values.first();
    if (hz >= freqs.last())
        return values.last();
    qsizetype lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        const qsizetype mid = (lo + hi) / 2;
        if (freqs[mid] <= hz) lo = mid; else hi = mid;
    }
    const double span = freqs[hi] - freqs[lo];
    const double t = span != 0 ? (hz - freqs[lo]) / span : 0.0;
    return values[lo] + (values[hi] - values[lo]) * t;
}

bool validate(const Settings &settings, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (settings.set.trimmed().isEmpty())
        return fail(QStringLiteral("No LibreCAL coefficient set selected."));
    if (settings.port1 < 1 || settings.port1 > 4)
        return fail(QStringLiteral("LibreCAL port 1 must be in 1..4."));
    if (settings.twoPort && (settings.port2 < 1 || settings.port2 > 4 || settings.port2 == settings.port1))
        return fail(QStringLiteral("LibreCAL ports must be two distinct ports in 1..4."));
    if (!std::isfinite(settings.startHz) || !std::isfinite(settings.stopHz)
        || settings.startHz < 0 || settings.stopHz <= settings.startHz)
        return fail(QStringLiteral("The calibration sweep needs a finite, non-zero span."));
    if (settings.points < 2)
        return fail(QStringLiteral("The calibration needs at least two frequency points."));
    if (error)
        error->clear();
    return true;
}

Result capture(LibreCal &module, const Settings &settings, const SweepFn &sweep, const ProgressFn &progress)
{
    Result result;
    QString error;
    if (!validate(settings, &error)) {
        result.error = error;
        return result;
    }
    if (!module.isOpen()) {
        result.error = QStringLiteral("LibreCAL is not connected.");
        return result;
    }
    if (!sweep) {
        result.error = QStringLiteral("No sweep source was supplied for the calibration.");
        return result;
    }
    const auto step = [&progress](const StepText &text, int percent) {
        if (progress)
            progress(text, percent);
    };

    const auto setPort = [&](int port, const QString &standard, int other = 0) {
        error.clear();
        if (module.setPort(port, standard, other, &error))
            return true;
        result.error = QStringLiteral("LibreCAL port %1 %2: %3").arg(port).arg(standard, error);
        logLine(LogLevel::Warn, result.error);
        return false;
    };

    // A sweep, retried a couple of times: the first sweep right after a relay change can come back
    // one record short, and retrying is cheaper than failing a whole calibration.
    const auto sweepOnce = [&](QVector<SweepPoint> &out) {
        for (int attempt = 0; attempt < 3; ++attempt) {
            QString e;
            QVector<SweepPoint> measured = sweep(settings.startHz, settings.stopHz, settings.points, &e);
            if (e.isEmpty() && measured.size() == settings.points) {
                bool matchingGrid = true;
                for (qsizetype i = 0; i < measured.size(); ++i) {
                    const double hz = measured[i].freqHz;
                    if (!std::isfinite(hz) || hz < 0 || (i > 0 && hz <= measured[i - 1].freqHz)
                        || (!result.cal.freqs.isEmpty() && std::abs(hz - result.cal.freqs[i]) > 1.0)) {
                        matchingGrid = false;
                        break;
                    }
                }
                if (matchingGrid) {
                    out = std::move(measured);
                    return true;
                }
                e = QStringLiteral("sweep frequency grid differs from the requested calibration grid");
            } else if (e.isEmpty()) {
                e = QStringLiteral("sweep returned %1 of %2 points").arg(measured.size()).arg(settings.points);
            }
            if (attempt == 2) {
                result.error = QStringLiteral("Sweep error: %1").arg(e);
                logLine(LogLevel::Warn, result.error);
                return false;
            }
            logLine(LogLevel::Info, QStringLiteral("ECal sweep retry %1 (%2)").arg(attempt + 1).arg(e));
        }
        return false;
    };

    QVector<SweepPoint> previous;
    const auto sweepAfterRelay = [&](QVector<SweepPoint> &out) {
        QVector<SweepPoint> lastSuccessful;
        QThread::msleep(kRelaySettleMs);
        for (int attempt = 0; attempt < kRelayAttempts; ++attempt) {
            if (!sweepOnce(out)) {
                // A failed attempt never replaces the last usable trace.
                if (lastSuccessful.isEmpty())
                    return false;
                break;
            }
            lastSuccessful = out;
            if (previous.isEmpty() || sweepsDiffer(previous, out, kRelayChanged)) {
                previous = out;
                return true;
            }
            if (attempt + 1 < kRelayAttempts)
                QThread::msleep(kRelayPollMs);
        }
        if (lastSuccessful.isEmpty()) {
            result.error = QStringLiteral("LibreCAL relay did not settle and no usable sweep was captured.");
            return false;
        }
        logLine(LogLevel::Warn, QStringLiteral("LibreCAL relay switch not confirmed; continuing with latest reading"));
        out = lastSuccessful;
        previous = lastSuccessful;
        return true;
    };

    // Read the module's own reflection coefficient for a standard and resample it onto the VNA grid.
    const auto readGamma = [&](int port, const QString &standard, QVector<Complex> &gamma) {
        LibreCalCoefficients coefficients;
        error.clear();
        if (!module.getCoefficients(settings.set, standardName(port, standard), &coefficients, &error)) {
            result.error = QStringLiteral("LibreCAL coefficients for %1: %2")
                               .arg(standardName(port, standard), error);
            logLine(LogLevel::Warn, result.error);
            return false;
        }
        const QVector<Complex> &source = coefficients.s11;
        if (source.size() != coefficients.freqs.size() || source.isEmpty()) {
            result.error = QStringLiteral("Incomplete LibreCAL coefficients for %1.")
                               .arg(standardName(port, standard));
            return false;
        }
        gamma.clear();
        gamma.reserve(result.cal.freqs.size());
        for (double hz : result.cal.freqs)
            gamma.append(interpComplex(coefficients.freqs, source, hz));
        return true;
    };

    const QString open = QStringLiteral("OPEN");
    const QString shrt = QStringLiteral("SHORT");
    const QString load = QStringLiteral("LOAD");
    const QString thru = QStringLiteral("THROUGH");
    const int p1 = settings.port1;

    if (!settings.twoPort) {
        const auto captureReflection = [&](const QString &standard, int percent, QVector<Complex> &measured,
                                           QVector<Complex> &gamma) {
            step({QStringLiteral("Reading {0}..."), {standard}}, percent);
            if (!setPort(p1, standard))
                return false;
            QVector<SweepPoint> trace;
            if (!sweepAfterRelay(trace))
                return false;
            if (result.cal.freqs.isEmpty())
                for (const SweepPoint &point : trace)
                    result.cal.freqs.append(point.freqHz);
            measured.clear();
            measured.reserve(trace.size());
            for (const SweepPoint &point : trace)
                measured.append(point.s11);
            return readGamma(p1, standard, gamma);
        };
        if (!captureReflection(open, 25, result.cal.open, result.cal.stdOpen)
            || !captureReflection(shrt, 50, result.cal.shrt, result.cal.stdShort)
            || !captureReflection(load, 75, result.cal.load, result.cal.stdLoad))
            return result;
        result.cal.name = QStringLiteral("ECAL %1 (1-port)").arg(settings.set);
        result.cal.kit = idealKit();
        step({QStringLiteral("Done"), {}}, 100);
        result.ok = true;
        return result;
    }

    using namespace calibration12;
    TwelveTermInput input;
    input.gammasP2.emplace();
    const int p2 = settings.port2;

    // Port 1 standards are measured with port 2 on its load, and vice versa.
    if (!setPort(p2, load))
        return result;

    const auto captureStandard = [&](int port, const QString &standard, int percent,
                                     QVector<SweepPoint> &measured, QVector<Complex> &gamma) {
        step({QStringLiteral("Reading P{0} {1}..."), {QString::number(port), standard}}, percent);
        if (!setPort(port, standard))
            return false;
        if (!sweepAfterRelay(measured))
            return false;
        if (result.cal.freqs.isEmpty())
            for (const SweepPoint &point : measured)
                result.cal.freqs.append(point.freqHz);
        return readGamma(port, standard, gamma);
    };

    if (!captureStandard(p1, open, 12, input.openP1, input.gammas.open)
        || !captureStandard(p1, shrt, 24, input.shortP1, input.gammas.shrt)
        || !captureStandard(p1, load, 36, input.loadP1, input.gammas.load)
        || !captureStandard(p2, open, 48, input.openP2, input.gammasP2->open)
        || !captureStandard(p2, shrt, 60, input.shortP2, input.gammasP2->shrt)
        || !captureStandard(p2, load, 72, input.loadP2, input.gammasP2->load))
        return result;

    step({QStringLiteral("Reading THROUGH..."), {}}, 84);
    if (!setPort(p1, thru, p2) || !sweepAfterRelay(input.thru))
        return result;

    // The module names a through by its own port order, so a VNA wired the other way round only
    // finds the swapped name. That set is mirrored before use.
    LibreCalCoefficients coefficients;
    const auto readThru = [&](int from, int to) {
        QString thruError;
        const QString name = LibreCal::coefficientName(thru, from, to);
        if (!module.getCoefficients(settings.set, name, &coefficients, &thruError))
            return false;
        return !coefficients.freqs.isEmpty()
            && coefficients.s11.size() == coefficients.freqs.size()
            && coefficients.s21.size() == coefficients.freqs.size()
            && coefficients.s12.size() == coefficients.freqs.size()
            && coefficients.s22.size() == coefficients.freqs.size();
    };
    bool haveThru = readThru(p1, p2);
    if (!haveThru && readThru(p2, p1)) {
        std::swap(coefficients.s11, coefficients.s22);
        std::swap(coefficients.s21, coefficients.s12);
        haveThru = true;
    }
    if (haveThru) {
        input.thruTrue.emplace();
        for (double hz : result.cal.freqs) {
            input.thruTrue->append(SweepPoint{hz,
                                              interpComplex(coefficients.freqs, coefficients.s11, hz),
                                              interpComplex(coefficients.freqs, coefficients.s21, hz),
                                              interpComplex(coefficients.freqs, coefficients.s12, hz),
                                              interpComplex(coefficients.freqs, coefficients.s22, hz)});
        }
    } else {
        logLine(LogLevel::Warn, QStringLiteral("LibreCAL THROUGH coefficients unavailable; using an ideal THROUGH"));
    }

    SolveError solveError;
    result.full = TwelveTerm::solve(input, &solveError);
    if (!result.full) {
        // Same diagnostics as the Calibrate page: say what to check, not just "failed".
        // Keep the template so the dialog can translate it.
        result.solveError = describe(solveError);
        result.error = result.solveError.text;
        for (int i = 0; i < result.solveError.args.size(); ++i)
            result.error.replace(QStringLiteral("{%1}").arg(i), result.solveError.args[i]);
        logLine(LogLevel::Warn, result.error);
        return result;
    }

    result.cal.name = QStringLiteral("ECAL %1 (2-port)").arg(settings.set);
    result.cal.kit = idealKit();
    for (qsizetype i = 0; i < result.cal.freqs.size(); ++i) {
        result.cal.open.append(input.openP1[i].s11);
        result.cal.shrt.append(input.shortP1[i].s11);
        result.cal.load.append(input.loadP1[i].s11);
        result.cal.thru.append(input.thru[i].s21);
        result.cal.thru11.append(input.thru[i].s11);
    }
    result.cal.stdOpen = input.gammas.open;
    result.cal.stdShort = input.gammas.shrt;
    result.cal.stdLoad = input.gammas.load;
    if (input.thruTrue)
        for (const SweepPoint &point : *input.thruTrue)
            result.cal.stdThru.append(point.s21);
    step({QStringLiteral("Done"), {}}, 100);
    result.ok = true;
    return result;
}

} // namespace ecal
