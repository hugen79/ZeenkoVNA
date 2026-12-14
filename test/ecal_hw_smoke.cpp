// Hardware test: run a real two-port electronic calibration on a LibreVNA + LibreCAL pair, then
// check the corrected measurement against what the module actually connects.
//
//   tst_ecal_hw [serial] [COM port] [set]
//
// The calibration path is the one the ECal dialog uses (core/ecalcapture.cpp), so a pass here
// exercises relay handling, coefficient reading, the 12-term solve and the correction maths.
#include "core/ecalcapture.h"
#include "core/librevna/device.h"
#include "core/librecal.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr double kStartHz = 10e6;
constexpr double kStopHz = 100e6;
constexpr int kPoints = 21;

int g_failures = 0;

void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  :" : "FAIL:", what);
    if (!ok)
        ++g_failures;
}

QString db(double value)
{
    return QString::number(20.0 * std::log10(std::max(value, 1e-9)), 'f', 1) + QStringLiteral(" dB");
}

// Connect the requested standards and take one settled sweep. The module occasionally ignores a
// relay command, so the sweep is repeated until the trace actually differs from the previous
// standard (the calibration itself guards the same way).
QVector<SweepPoint> measure(LibreCal &module, LibreVnaDevice &vna, const QString &standard1,
                            const QString &standard2, QString *error)
{
    static QVector<SweepPoint> previous;
    QVector<SweepPoint> trace;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (standard1 == QLatin1String("THROUGH")) {
            if (!module.setPort(1, standard1, 2, error))
                return {};
        } else {
            if (!module.setPort(1, standard1, 0, error) || !module.setPort(2, standard2, 0, error))
                return {};
        }
        QThread::msleep(400);
        trace = vna.sweep(kStartHz, kStopHz, kPoints, error);
        if (trace.size() != kPoints)
            return {};
        if (previous.isEmpty() || ecal::sweepsDiffer(previous, trace, 2e-2))
            break;
        std::printf("  (relay did not move yet, retrying the standard)\n");
    }
    previous = trace;
    return trace;
}

struct Worst
{
    double s11 = 0, s22 = 0;
};

Worst worstReflection(const QVector<SweepPoint> &data)
{
    Worst result;
    for (const SweepPoint &p : data) {
        result.s11 = std::max(result.s11, std::abs(p.s11));
        result.s22 = std::max(result.s22, std::abs(p.s22));
    }
    return result;
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);

    const QString serial = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    const QString port = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QStringLiteral("COM5");
    const QString set = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QStringLiteral("FACTORY");

    LibreVnaDevice vna;
    QString error;
    if (!vna.open(serial, &error)) {
        std::fprintf(stderr, "LibreVNA open failed: %s\n", error.toUtf8().constData());
        return 2;
    }
    LibreCal module;
    if (!module.open(port, &error)) {
        std::fprintf(stderr, "LibreCAL open failed: %s\n", error.toUtf8().constData());
        vna.close();
        return 3;
    }
    std::printf("LibreVNA %s (%s), module %s\n", vna.readSerial().toUtf8().constData(),
                vna.info().model.toUtf8().constData(), module.idn().toUtf8().constData());
    if (!module.reset(&error)) {
        std::fprintf(stderr, "LibreCAL reset failed: %s\n", error.toUtf8().constData());
        module.close();
        vna.close();
        return 3;
    }

    ecal::Settings settings;
    settings.set = set;
    settings.port1 = 1;
    settings.port2 = 2;
    settings.startHz = kStartHz;
    settings.stopHz = kStopHz;
    settings.points = kPoints;
    settings.twoPort = true;

    const auto sweep = [&](double a, double b, int n, QString *sweepError) {
        return vna.sweep(a, b, n, sweepError);
    };
    const auto progress = [](const ecal::StepText &step, int percent) {
        QString text = step.text;
        for (int i = 0; i < step.args.size(); ++i)
            text.replace(QStringLiteral("{%1}").arg(i), step.args[i]);
        std::printf("  [%3d%%] %s\n", percent, text.toUtf8().constData());
    };

    QElapsedTimer timer;
    timer.start();
    const ecal::Result captured = ecal::capture(module, settings, sweep, progress);
    const qint64 captureMs = timer.elapsed();
    if (!captured.ok || !captured.full) {
        std::fprintf(stderr, "Calibration failed after %lld ms: %s\n",
                     static_cast<long long>(captureMs), captured.error.toUtf8().constData());
        module.reset(&error);
        module.close();
        vna.close();
        return 4;
    }
    std::printf("Calibration solved in %lld ms: %lld points\n", static_cast<long long>(captureMs),
                static_cast<long long>(captured.cal.freqs.size()));
    check(captured.cal.freqs.size() == kPoints, "12-term calibration covers every requested point");
    check(captured.cal.stdOpen.size() == kPoints && captured.cal.stdThru.size() == kPoints,
          "module standard coefficients were read for both ports");

    const calibration12::TwelveTerm &terms = *captured.full;
    const qsizetype mid = terms.freqs.size() / 2;
    std::printf("terms @ %.1f MHz: Dir_f %s, Trk_f %s, Dir_r %s, Trk_r %s\n",
                terms.freqs[mid] / 1e6, db(std::abs(terms.forward.directivity[mid])).toUtf8().constData(),
                db(std::abs(terms.forward.transmissionTracking[mid])).toUtf8().constData(),
                db(std::abs(terms.reverse.directivity[mid])).toUtf8().constData(),
                db(std::abs(terms.reverse.transmissionTracking[mid])).toUtf8().constData());
    check(std::abs(terms.forward.directivity[mid]) < 0.2
              && std::abs(terms.reverse.directivity[mid]) < 0.2,
          "directivity terms are small, as a real coupler requires");
    check(std::abs(terms.forward.transmissionTracking[mid]) > 0.5
              && std::abs(terms.reverse.transmissionTracking[mid]) > 0.5,
          "transmission tracking is close to unity");

    // Verify against what the module actually presents; nothing else is attached to it.
    const QVector<SweepPoint> loadTrace = measure(module, vna, QStringLiteral("LOAD"),
                                                 QStringLiteral("LOAD"), &error);
    check(loadTrace.size() == kPoints, "swept the module on both loads");
    if (loadTrace.size() == kPoints) {
        const Worst worst = worstReflection(terms.apply(loadTrace));
        std::printf("corrected LOAD: worst |S11| %s, worst |S22| %s\n",
                    db(worst.s11).toUtf8().constData(), db(worst.s22).toUtf8().constData());
        check(worst.s11 < 0.15 && worst.s22 < 0.15,
              "a 50 ohm load reads as a match on both ports after calibration");
    }

    const QVector<SweepPoint> openTrace = measure(module, vna, QStringLiteral("OPEN"),
                                                 QStringLiteral("OPEN"), &error);
    check(openTrace.size() == kPoints, "swept the module on both opens");
    if (openTrace.size() == kPoints) {
        const Worst worst = worstReflection(terms.apply(openTrace));
        std::printf("corrected OPEN: worst |S11| %s, worst |S22| %s\n",
                    db(worst.s11).toUtf8().constData(), db(worst.s22).toUtf8().constData());
        check(worst.s11 > 0.9 && worst.s22 > 0.9,
              "an open reads close to total reflection on both ports after calibration");
    }

    const QVector<SweepPoint> thruTrace = measure(module, vna, QStringLiteral("THROUGH"), QString(),
                                                 &error);
    check(thruTrace.size() == kPoints, "swept the module through path");
    if (thruTrace.size() == kPoints) {
        const QVector<SweepPoint> corrected = terms.apply(thruTrace);
        double minS21 = 1e9, minS12 = 1e9;
        for (const SweepPoint &p : corrected) {
            minS21 = std::min(minS21, std::abs(p.s21));
            minS12 = std::min(minS12, std::abs(p.s12));
        }
        const Worst worst = worstReflection(corrected);
        std::printf("corrected THROUGH: worst |S21| %s, worst |S12| %s, worst |S11| %s, worst |S22| %s\n",
                    db(minS21).toUtf8().constData(), db(minS12).toUtf8().constData(),
                    db(worst.s11).toUtf8().constData(), db(worst.s22).toUtf8().constData());
        // The reference plane sits on the THROUGH, so the corrected through must reproduce the
        // module's own declared through response - not an ideal 0 dB line, because that path has
        // real loss and delay. Compare against the coefficients the solve was given.
        double worstDeviationDb = 0;
        double declaredMinDb = 0;
        qsizetype compared = 0;
        for (qsizetype i = 0; i < corrected.size() && i < captured.cal.stdThru.size(); ++i) {
            const double declared = std::abs(captured.cal.stdThru[i]);
            const double measured = std::abs(corrected[i].s21);
            if (declared <= 0 || measured <= 0)
                continue;
            worstDeviationDb = std::max(worstDeviationDb,
                                        std::abs(20.0 * std::log10(measured / declared)));
            declaredMinDb = std::min(declaredMinDb, 20.0 * std::log10(declared));
            ++compared;
        }
        std::printf("declared THROUGH loss at the worst point: %s; largest disagreement: %.2f dB\n",
                    db(std::pow(10.0, declaredMinDb / 20.0)).toUtf8().constData(), worstDeviationDb);
        check(compared == kPoints && worstDeviationDb < 1.0,
              "corrected through reproduces the module's declared through response");
        check(declaredMinDb > -6.0,
              "the module's declared through loss is plausible for a relay path");
        check(worst.s11 < 0.15 && worst.s22 < 0.15,
              "the same through reads as a match at both ports after calibration");
    }

    if (!module.reset(&error))
        std::fprintf(stderr, "warning: could not reset LibreCAL relays: %s\n", error.toUtf8().constData());
    module.close();
    vna.close();
    std::printf("%s (%d failed checks)\n",
                g_failures == 0 ? "=== ALL PASS ===" : "=== FAILURES ===", g_failures);
    return g_failures == 0 ? 0 : 5;
}
