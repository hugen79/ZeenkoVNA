#pragma once
// Marker search and readout formatting (ported from WebVNA's analysis.ts and
// display.ts). Pure math/formatting, no Qt Widgets.
#include "formats.h"
#include "sweep.h"
#include <limits>

enum class SearchMode {
    Max, Min, PeakLeft, PeakRight, ValleyLeft, ValleyRight,
    BandwidthLower, BandwidthUpper, Resonance, PeakNext, TargetLeft, TargetRight
};

// Index search on a value array: global max/min, the nearest peak/valley to the
// left or right of `from`, the next lower peak, or a crossing of `target`.
int searchIndex(const QVector<double> &values, SearchMode mode, int from = 0,
                double target = std::numeric_limits<double>::quiet_NaN());

// Nearest sample index to a frequency (binary search on sorted data).
int nearestIndex(const QVector<SweepPoint> &data, double freqHz);

// Scalar marker readout: "-12.34 dB", "45.67°", "1.234", "12.3 nH", ...
QString markerValueText(Format fmt, double v);

// Smith-chart marker readout formats (WebVNA display.ts SMITH_READOUTS). The Smith chart lets the
// user pick which representation the marker readout uses.
enum class SmithReadout { Rlc, Rx, Gb, RpXp, RpLc, Lin, Log, ReIm };

struct SmithReadoutDef {
    SmithReadout id;
    QString label;   // English source text (i18n key), e.g. "R + L/C"
};

const QVector<SmithReadoutDef> &smithReadouts();

// Smith-chart marker readout in the chosen format:
//   Rlc  "12.34 − j56.78 Ω (2.3 pF)"    Rx   "12.34 − j56.78 Ω"
//   Gb   "8.1 mS + j3.2 mS"             RpXp "40.2 ∥ −j120.5 Ω"
//   RpLc "40.2 Ω ∥ 1.4 pF"              Lin  "0.4321 ∠ −71.20°"
//   Log  "−7.29 dB ∠ −71.20°"           ReIm "0.3214 − j0.4091"
QString markerZText(const SweepPoint &p, bool isS11, SmithReadout mode = SmithReadout::Rlc);
QString markerZText(const SweepPoint &p, int channel, SmithReadout mode = SmithReadout::Rlc);

// Port extension measured from an ideal open/short reflection (LibreVNA algorithm):
// round-trip delay from the unwrapped phase slope, plus the loss from |S11| vs √(f/fmax).
struct PortExtension {
    bool ok = false;      // false when the sweep cannot support the fit
    double delay = 0;     // round-trip delay (s)
    double dcLossDb = 0;  // one-way DC loss (dB)
    double lossDb = 0;    // one-way frequency-dependent loss (dB) at lossFreq
    double lossFreq = 0;  // reference frequency (Hz)
};
PortExtension portExtensionMeasure(const QVector<Complex> &reflection, const QVector<double> &freqs);

// Parse Touchstone .s1p/.s2p rows (RI/MA/DB, Hz/kHz/MHz/GHz) into sweep points.
// reverseAvailable reports whether every parsed row contains both S12 and S22.
// hasTransmission reports whether every parsed row contains S21.
bool parseTouchstone(const QString &text, QVector<SweepPoint> *out, QString *error,
                     bool *reverseAvailable = nullptr, bool *hasTransmission = nullptr);

// Bandwidth analysis: contiguous band around the best match where SWR(S11) < threshold.
struct SwrBand {
    bool ok = false;        // false = the best SWR is already above the threshold
    int best = 0;           // index of the best (lowest) SWR sample
    double bestSwr = 0;
    double low = 0, high = 0;  // band edges, interpolated between samples (Hz)
    double bw = 0;             // high - low (Hz)
    double pct = 0;            // 100 * bw / f(best)
};
SwrBand swrBand(const QVector<SweepPoint> &data, double threshold = 2.0);

// Series/parallel resonance: S11 reactance crossing zero, linearly interpolated.
struct Resonance {
    double f = 0;
    double r = 0;         // resistance at the crossing (Ω)
    bool series = true;   // reactance rising through zero; false = falling (parallel)
};
QVector<Resonance> resonances(const QVector<SweepPoint> &data, int maxCount = 0, int channel = 0);

// Crossing frequencies of a (usually dB) trace at `dropDb` below its peak / above its notch.
struct BandwidthCrossings {
    bool ok = false;
    double lowerHz = 0, upperHz = 0;
};
BandwidthCrossings bandwidthCrossings(const QVector<double> &values, const QVector<SweepPoint> &data,
                                      bool searchMinimum = false, double dropDb = 3.0);

// Nearest reactance-zero (series/parallel resonance) frequency on a trace, or 0 if none.
double resonanceFrequency(const QVector<SweepPoint> &data, int channel, double nearHz = 0.0);

// Where a tracked-marker search starts: one step past the marker for the left/right
// modes, so a marker already sitting on a peak or valley does not jump away.
int trackingStartIndex(const QVector<SweepPoint> &data, double markerHz, SearchMode mode);

// ---- Measure tab analyses (WebVNA src/lib/analysis.ts). "Unknown" fields are NaN. ----

// Filter analysis on S21 (NanoVNA-Saver style): insertion loss, -3/-6/-60 dB edges,
// centre, Q and shape factor.
enum class FilterType { Bandpass, Bandstop, Lowpass, Highpass, Auto };

// One attenuation level relative to the passband reference. A side is NaN when it has
// no such crossing (e.g. a low-pass has no lower-window edge).
struct FilterCutoff {
    double db = 0;
    double lowHz = std::numeric_limits<double>::quiet_NaN();
    double highHz = std::numeric_limits<double>::quiet_NaN();
};
struct FilterResult {
    bool ok = false;
    FilterType type = FilterType::Bandpass;
    double peakHz = 0, peakDb = 0, insertionLoss = 0;
    double centerHz = 0;                    // √(low3·high3); notch frequency for band-stop
    double low3 = 0, high3 = 0, bw3 = 0;
    double bw6 = 0, bw60 = 0;
    double q = 0, shapeFactor = 0;          // bw60 / bw6
    double passbandRipple = 0;              // peak-to-valley inside the -3 dB band
    double stopbandRejection = 0;           // dB from peak to the worst outside that band
    double notchHz = std::numeric_limits<double>::quiet_NaN();
    double notchDb = std::numeric_limits<double>::quiet_NaN();
    QVector<FilterCutoff> cutoffs;          // -3, -6, -10, -20, -60 dB
    double rolloffLowOctave = std::numeric_limits<double>::quiet_NaN();
    double rolloffLowDecade = std::numeric_limits<double>::quiet_NaN();
    double rolloffHighOctave = std::numeric_limits<double>::quiet_NaN();
    double rolloffHighDecade = std::numeric_limits<double>::quiet_NaN();
};
FilterResult filterAnalysis(const QVector<SweepPoint> &data,
                            FilterType requested = FilterType::Auto);

// Series crystal in a through fixture (S21): motional parameters.
struct CrystalResult {
    bool ok = false;
    double fs = 0, fp = 0, rm = 0, lm = 0, cm = 0, cp = 0, q = 0;
};
CrystalResult crystalAnalysis(const QVector<SweepPoint> &data, double z0 = 50.0);

// Cable from S11 of an open/shorted line: group delay -> length, |S11| -> loss.
struct CableResult {
    bool ok = false;
    double electricalLength = 0, physicalLength = 0, delay = 0, lossDb = 0, lossPer100m = 0;
};
CableResult cableAnalysis(const QVector<SweepPoint> &data, double vf);

// Series LC in the through path (S21 peak) or series LC shunted to ground (S21 notch).
struct LcResonatorResult {
    bool ok = false;
    double f0 = 0, r = 0, l = 0, c = 0, q = 0, bw = 0;
};
LcResonatorResult lcResonator(const QVector<SweepPoint> &data, bool shunt, double z0 = 50.0);

// One L-network solution, already formatted ("L 12.4 nH", "C 3.2 pF", or "—").
struct LcSolution {
    QString topology;
    QString source;
    QString series;
    QString load;
    double loadedQ = 0;
    double fractionalBandwidth = 0;
    double residualSwr = 1.0;
};
// Up to four L-network solutions over the two topologies (WebVNA analysis.ts lcMatch()).
QVector<LcSolution> lcMatchSolutions(const Complex &zLoad, double fHz, double z0 = 50.0);
double quarterWaveImpedance(const Complex &load, double z0 = 50.0);  // NaN if not near-real

// Common coaxial cables (name, velocity factor, nominal impedance, matched loss at 100 MHz).
struct CableType {
    QString name;
    double velocityFactor = 0.66;
    double impedance = 50.0;
    double lossPer100mAt100MHz = 10.0;
};
const QVector<CableType> &commonCables();
double cableLossEstimate(const CableType &cable, double lengthMetres, double frequencyHz);
double cableVelocityFactor(double physicalLengthMetres, double roundTripDelaySeconds);

// Antenna summary: resonance, minimum SWR, usable bandwidth and loaded Q.
struct AntennaResult {
    bool ok = false;
    double resonanceHz = std::numeric_limits<double>::quiet_NaN(); // unknown if no crossing
    Complex zAtResonance;
    double minSwr = 0, minSwrHz = 0;
    Complex zAtMinSwr;
    double returnLossAtMin = 0;
    double bandLow = 0, bandHigh = 0, bandwidth = 0, q = 0;
};
AntennaResult antennaAnalysis(const QVector<SweepPoint> &data, double swrThreshold = 2.0, double z0 = 50.0);

// ---- Limit test (WebVNA display.ts limitAt()/evalLimit(), E5071C-style pass/fail) ----

// A point on a limit line: stimulus in Hz, response in the tested trace's format units.
struct LimitPoint {
    double f = 0;
    double value = 0;
};
// Value of a piecewise-linear limit line at f; NaN when f is outside the line's range.
double limitAt(const QVector<LimitPoint> &points, double f);
struct LimitOutcome {
    bool pass = false;  // true only when tested > 0, failed == 0 and invalid == 0
    int tested = 0;     // samples compared against at least one limit
    int invalid = 0;    // covered NaN values, nonfinite frequencies, and unmatched entries
    int failed = 0;    // samples outside the limits
    double worst = 0;  // largest violation (trace units); 0 when the trace passes
    double worstMargin = std::numeric_limits<double>::infinity();  // smallest signed margin; see tested
};
// Any sample above the upper line or below the lower line fails the trace.
LimitOutcome evalLimit(const QVector<double> &values, const QVector<double> &freqs,
                       const QVector<LimitPoint> &upper, const QVector<LimitPoint> &lower);

// Two-element L-network that matches a load impedance to z0 at fHz (low-pass:
// series L + shunt C, with the series element also cancelling the load reactance).
struct MatchResult {
    bool ok = false;
    double seriesL = 0;  // H (series inductor, if positive)
    double seriesC = 0;  // F (series capacitor, if the net reactance is capacitive)
    double shuntC = 0;   // F
    double shuntL = 0;   // H (alternative high-pass element)
};
MatchResult matchLc(const Complex &zLoad, double fHz, double z0 = 50.0);
