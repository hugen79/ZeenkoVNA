#pragma once
// SI-prefix formatting for frequencies and component values.
#include <QString>
#include <QVector>

QString si(double v, const QString &unit = QString(), int digits = 4);
QString fmtHz(double f, int digits = 6);
QString fmtHzShort(double f);
double parseHz(const QString &s, bool *ok = nullptr);
double parseSI(const QString &s, bool *ok = nullptr);
double niceStep(double raw);
// Next value of the 1-2-5 sequence above (dir > 0) or below (dir < 0) v — the on-chart
// scale tools step scale/div with this (WebVNA src/scale.ts stepScale()).
double stepScale(double v, int dir);

// Chart auto scale (WebVNA src/display.ts autoScale()): a 1-2-5 scale/div with the bottom
// snapped down to a multiple of it, so every grid line is a round value.
struct AutoScale {
    double perDiv = 1.0;
    double ref = 0.0;   // value at the bottom of the chart
};
AutoScale autoScaleFor(double lo, double hi, int divisions = 12);
// Same, from a value array (non-finite samples are ignored). clampLo/clampHi are applied
// first when non-zero: SWR uses floor 1 and a cap of 30.
AutoScale autoScaleValues(const QVector<double> &values, int divisions = 12, double clampLo = 0.0, double clampHi = 0.0);

constexpr double SPEED_OF_LIGHT = 299792458.0;
