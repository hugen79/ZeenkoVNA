#pragma once
// Trace display formats: convert S-parameters to scalar values for plotting.
#include "sweep.h"
#include <QString>
#include <QVector>

enum class Format {
    LogMag, Phase, UPhase, Delay, Smith, Polar, Swr, Linear, Real, Imag,
    R, X, AbsZ, ZPhase, Q, L, C, Rp, Xp, Lp, Cp, G, B, AbsY,
    ReturnLoss, MismatchLoss, S21Gain,
    TxSeriesR, TxSeriesX, TxSeriesAbsZ, TxSeriesL, TxSeriesC,
    TxShuntR, TxShuntX, TxShuntAbsZ, TxShuntL, TxShuntC,
};

struct FormatDef {
    Format id;
    QString label;
    QString unit;
    bool circular = false;  // drawn on Smith/polar chart instead of rectangular grid
};

const QVector<FormatDef> &formats();
const FormatDef &formatDef(Format f);

// WebVNA lib/formats.ts FORMATS + store.ts scaleFor(): the scale a trace of this format starts
// with, and whether it starts with auto scale on (LOGMAG / PHASE / SWR start with a fixed scale,
// everything else auto scales). Shared by the factory defaults and the UI.
struct FormatScaleDefaults {
    double perDiv;
    double ref;
    double refPos;
    bool autoOn;
};
FormatScaleDefaults scaleDefaultsForFormat(Format f);

// Chart kind a slot needs for the traces placed in it (the reference `chart_kind`): 1 = rectangular,
// 2 = Smith/polar, 3 = both drawn as an overlay. `traceFormats[i]` / `traceCharts[i]` describe
// trace i; a chart without traces stays rectangular. The UI never asks the user for a chart type:
// dropping a Smith trace on a rectangular chart turns that chart into an overlay.
int chartKindForSlot(const QVector<Format> &traceFormats, const QVector<int> &traceCharts, int slot);

Complex impedance(const Complex &s, bool isS11, double z0 = 0.0);
// Reference impedance used by impedance/admittance display formats and analyses.
// Calibration remains based on the instrument's 50 ohm basis.
double referenceImpedance();
void setReferenceImpedance(double z0);
double swr(const Complex &g);               // Infinity when |g| >= 1
QVector<double> unwrap(const QVector<double> &phase);
QVector<double> groupDelay(const QVector<SweepPoint> &data, bool isS11);
double formatValue(Format fmt, const Complex &s, double fHz, bool isS11);
Complex channelValue(const SweepPoint &point, int channel);
QVector<double> traceValues(const QVector<SweepPoint> &data, int channel, Format fmt);
QVector<double> traceValues(const QVector<SweepPoint> &data, bool isS11, Format fmt);

// Boxcar smoothing of the complex sweep values (all four S-parameters). width is the number
// of points in the window; 1 (or an even value, rounded down) leaves the sweep untouched.
QVector<SweepPoint> smoothSweep(const QVector<SweepPoint> &data, int width);
