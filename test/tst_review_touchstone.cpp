#include "analysis.h"
#include "export.h"

#include <cmath>
#include <cstdio>

int main()
{
    int failures = 0;
    auto check = [&](bool condition, const char *name) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", name);
            ++failures;
        }
    };
    QVector<SweepPoint> points;
    QString error;
    bool reverse = false;
    auto parse = [&](const QString &s) { return parseTouchstone(s, &points, &error, &reverse); };
    auto reject = [&](const QString &s, const char *name) {
        points.append(SweepPoint{});
        reverse = true;
        error.clear();
        check(!parse(s) && points.isEmpty() && !reverse && !error.isEmpty(), name);
    };

    check(parse(QStringLiteral("#\n1 0.5 90\n")) && points.size() == 1
              && points[0].freqHz == 1e9 && std::abs(points[0].s11.real()) < 1e-12
              && std::abs(points[0].s11.imag() - 0.5) < 1e-12,
          "default GHz S MA R 50");
    check(parse(QStringLiteral("# mhz ri r 5e1 ! comment\n2 .25 -.5\n"))
              && points[0].freqHz == 2e6 && std::abs(points[0].s11.real() - .25) < 1e-12
              && std::abs(points[0].s11.imag() + .5) < 1e-12,
          "partial options and scientific reference");
    check(parse(QStringLiteral("# Hz S DB R 50\n100 -20 0 -6 90 -12 0 -3 180\n"))
              && points.size() == 1 && reverse && std::abs(points[0].s11.real() - .1) < 1e-12,
          "full 50 ohm S2P DB options");
    QVector<SweepPoint> forwardOnly(1);
    forwardOnly[0].freqHz = 100e6;
    forwardOnly[0].s11 = 0.2;
    forwardOnly[0].s21 = 0.6;
    check(parse(touchstoneS2P(forwardOnly, 50.0, TouchstoneFormat::RI, {}, false))
              && !reverse && std::abs(points[0].s21.real() - 0.6) < 1e-9,
          "forward-only export retains missing reverse metadata on import");
    check(parse(QStringLiteral("1 0.5 0\n")) && points[0].freqHz == 1e9,
          "no option line uses defaults");
    for (const QString &ref : {QStringLiteral("0"), QStringLiteral("-50"),
                               QStringLiteral("nan"), QStringLiteral("inf"), QStringLiteral("abc"), QString()})
        reject(QStringLiteral("# Hz S RI R ") + ref + QStringLiteral("\n1 0 0\n"), "invalid reference");
    check(parse(QStringLiteral("# Hz S RI R 75\n1 0 0\n"))
              && points.size() == 1 && std::abs(points[0].s11.real() - 0.2) < 1e-12
              && std::abs(points[0].s11.imag()) < 1e-12,
          "75 ohm Touchstone is renormalized to the internal 50 ohm basis");
    reject(QStringLiteral("# Hz S RI R 50 bogus\n1 0 0\n"), "unknown option");
    reject(QStringLiteral("# Hz Q RI R 50\n1 0 0\n"), "unknown parameter");
    reject(QStringLiteral("# Hz Z RI R 50\n1 0 0\n"), "unsupported parameter");
    reject(QStringLiteral("# Hz S RI R 50 R 50\n1 0 0\n"), "duplicate reference");
    reject(QStringLiteral("# Hz S RI R 50\n1 0 0\n# Hz S RI R 75\n"), "late option clears data");
    reject(QStringLiteral("# Hz S RI R 50\n# Hz S RI R 75\n1 0 0\n"), "multiple options");

    bool transmission = true;
    check(parseTouchstone(QStringLiteral("# Hz S RI R 50\n1 0 0\n"), &points, &error,
                          &reverse, &transmission) && !transmission && !reverse,
          "S1P has no transmission");
    check(parseTouchstone(QStringLiteral("# Hz S RI R 50\n1 0 0 0 0 0 0 0 0\n"),
                          &points, &error, &reverse, &transmission) && transmission && reverse,
          "S2P has transmission even when S21 is zero");
    check(parseTouchstone(QStringLiteral("# Hz S RI R 50\n1 0 0 0 0\n"),
                          &points, &error, &reverse, &transmission) && transmission && !reverse,
          "two-pair rows contain transmission without reverse data");
    transmission = true;
    check(!parseTouchstone(QStringLiteral("# Hz S RI R 0\n1 0 0\n"),
                           &points, &error, &reverse, &transmission) && !transmission,
          "failure resets transmission");
    return failures ? 1 : 0;
}
