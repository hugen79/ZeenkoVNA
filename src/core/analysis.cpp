#include "analysis.h"
#include "measurement.h"
#include "units.h"
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr double kPi = 3.14159265358979323846;

double effectiveReferenceZ(double z0)
{
    return z0 > 0.0 ? z0 : referenceImpedance();
}
}

int searchIndex(const QVector<double> &values, SearchMode mode, int from, double target)
{
    const int n = values.size();
    if (!n)
        return 0;
    if (mode == SearchMode::PeakNext) {
        const int cur = std::clamp(from, 0, n - 1);
        const double current = values[cur];
        int best = -1;
        for (int i = 1; i + 1 < n; ++i) {
            if (values[i] > values[i - 1] && values[i] >= values[i + 1]
                && values[i] < current - 1e-12
                && (best < 0 || values[i] > values[best]))
                best = i;
        }
        return best >= 0 ? best : cur;
    }
    if (mode == SearchMode::TargetLeft || mode == SearchMode::TargetRight) {
        const int cur = std::clamp(from, 0, n - 1);
        if (!std::isfinite(target) || n < 2)
            return cur;
        const int dir = (mode == SearchMode::TargetRight) ? 1 : -1;
        for (int i = cur; i + dir >= 0 && i + dir < n; i += dir) {
            const double a = values[i], b = values[i + dir];
            if (!std::isfinite(a) || !std::isfinite(b))
                continue;
            if (a == target)
                return i;
            if (b == target)
                return i + dir;
            if ((a - target) * (b - target) < 0.0)
                return std::abs(a - target) < std::abs(b - target) ? i : i + dir;
        }
        return cur;
    }
    if (mode == SearchMode::Max || mode == SearchMode::Min) {
        int best = 0;
        for (int i = 1; i < n; ++i)
            if (mode == SearchMode::Max ? values[i] > values[best] : values[i] < values[best])
                best = i;
        return best;
    }
    const bool peak = (mode == SearchMode::PeakLeft || mode == SearchMode::PeakRight);
    const int dir = (mode == SearchMode::PeakLeft || mode == SearchMode::ValleyLeft) ? -1 : 1;
    auto better = [&](double a, double b) { return peak ? a > b : a < b; };
    for (int i = from + dir; i > 0 && i < n - 1; i += dir)
        if (better(values[i], values[i - 1]) && better(values[i], values[i + 1]))
            return i;
    return from;
}

int nearestIndex(const QVector<SweepPoint> &data, double freqHz)
{
    const int n = data.size();
    if (!n)
        return 0;
    if (freqHz <= data.first().freqHz)
        return 0;
    if (freqHz >= data.last().freqHz)
        return n - 1;
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        const int m = (lo + hi) >> 1;
        if (data[m].freqHz <= freqHz)
            lo = m;
        else
            hi = m;
    }
    return std::abs(data[lo].freqHz - freqHz) <= std::abs(data[hi].freqHz - freqHz) ? lo : hi;
}

QString markerValueText(Format fmt, double v)
{
    if (std::isnan(v) || (!std::isfinite(v) && fmt != Format::Swr))
        return QStringLiteral("—");
    switch (fmt) {
    case Format::LogMag:
    case Format::S21Gain:
    case Format::ReturnLoss:
    case Format::MismatchLoss:
        return QStringLiteral("%1 dB").arg(v, 0, 'f', 2);
    case Format::Phase:
    case Format::UPhase:
    case Format::ZPhase:
        return QStringLiteral("%1°").arg(v, 0, 'f', 2);
    case Format::Swr:
        return std::isfinite(v) ? QString::number(v, 'f', 3) : QStringLiteral("∞ (|Γ| ≥ 1)");
    case Format::Linear:
    case Format::Real:
    case Format::Imag:
        return QString::number(v, 'f', 4);
    case Format::Q:
        return QString::number(v, 'f', 2);
    default:
        return si(v, formatDef(fmt).unit);
    }
}

// Reactance -> L (for x >= 0) or C (for x < 0) at frequency f (WebVNA lib/analysis.ts
// reactanceComponent()).
static QString reactanceText(double x, double f)
{
    const double w = 2.0 * kPi * f;
    if (std::abs(x) < 1e-9 || w <= 0)
        return QStringLiteral("—");
    return x >= 0 ? si(x / w, QStringLiteral("H"), 3) : si(-1.0 / (w * x), QStringLiteral("F"), 3);
}

const QVector<SmithReadoutDef> &smithReadouts()
{
    static const QVector<SmithReadoutDef> list = {
        {SmithReadout::Rlc,  QStringLiteral("R + L/C")},
        {SmithReadout::Rx,   QStringLiteral("R + jX")},
        {SmithReadout::Gb,   QStringLiteral("G + jB")},
        {SmithReadout::RpXp, QStringLiteral("Rp + jXp")},
        {SmithReadout::RpLc, QStringLiteral("Rp + L/C")},
        {SmithReadout::Lin,  QStringLiteral("Lin ∠")},
        {SmithReadout::Log,  QStringLiteral("Log ∠")},
        {SmithReadout::ReIm, QStringLiteral("Re + Im")},
    };
    return list;
}

QString markerZText(const SweepPoint &p, bool isS11, SmithReadout mode)
{
    return markerZText(p, isS11 ? 0 : 1, mode);
}

QString markerZText(const SweepPoint &p, int channel, SmithReadout mode)
{
    const Complex g = channelValue(p, channel);
    const QString signG = g.imag() >= 0 ? QStringLiteral("+") : QStringLiteral("−");
    switch (mode) {
    case SmithReadout::Lin: {
        const double deg = std::atan2(g.imag(), g.real()) * 180.0 / kPi;
        return QStringLiteral("%1 ∠ %2°").arg(std::abs(g), 0, 'f', 4).arg(deg, 0, 'f', 2);
    }
    case SmithReadout::Log: {
        const double deg = std::atan2(g.imag(), g.real()) * 180.0 / kPi;
        const double db = 20.0 * std::log10(std::max(std::abs(g), 1e-12));
        return QStringLiteral("%1 dB ∠ %2°").arg(db, 0, 'f', 2).arg(deg, 0, 'f', 2);
    }
    case SmithReadout::ReIm:
        return QStringLiteral("%1 %2 j%3")
            .arg(g.real(), 0, 'f', 4)
            .arg(signG)
            .arg(std::abs(g.imag()), 0, 'f', 4);
    default:
        break;
    }

    const Complex z = impedance(g, channel == 0 || channel == 3);
    const Complex y = 1.0 / z;
    const QString signZ = z.imag() >= 0 ? QStringLiteral("+") : QStringLiteral("−");
    switch (mode) {
    case SmithReadout::Rx:
        return QStringLiteral("%1 %2 j%3 Ω")
            .arg(z.real(), 0, 'f', 2)
            .arg(signZ)
            .arg(std::abs(z.imag()), 0, 'f', 2);
    case SmithReadout::Gb: {
        const QString signY = y.imag() >= 0 ? QStringLiteral("+") : QStringLiteral("−");
        return QStringLiteral("%1 %2 j%3")
            .arg(si(y.real(), QStringLiteral("S"), 3))
            .arg(signY)
            .arg(si(std::abs(y.imag()), QStringLiteral("S"), 3));
    }
    case SmithReadout::RpXp:
    case SmithReadout::RpLc: {
        const double rp = 1.0 / (y.real() != 0.0 ? y.real() : 1e-30);
        const double xp = -1.0 / (y.imag() != 0.0 ? y.imag() : 1e-30);
        if (mode == SmithReadout::RpXp) {
            return QStringLiteral("%1 ∥ %2j%3 Ω")
                .arg(rp, 0, 'f', 2)
                .arg(xp >= 0 ? QStringLiteral("+") : QStringLiteral("−"))
                .arg(std::abs(xp), 0, 'f', 2);
        }
        return QStringLiteral("%1 Ω ∥ %2").arg(rp, 0, 'f', 2).arg(reactanceText(xp, p.freqHz));
    }
    default:
        break;
    }

    // R + L/C (the WebVNA default): "R ± jX Ω (L/C at the marker frequency)".
    return QStringLiteral("%1 %2 j%3 Ω (%4)")
        .arg(z.real(), 0, 'f', 2)
        .arg(signZ)
        .arg(std::abs(z.imag()), 0, 'f', 2)
        .arg(reactanceText(z.imag(), p.freqHz));
}

PortExtension portExtensionMeasure(const QVector<Complex> &reflection, const QVector<double> &freqs)
{
    PortExtension r;
    if (reflection.size() < 3 || freqs.size() != reflection.size())
        return r;

    // Fit unwrapped phase against the actual frequency grid (which need not be uniform).
    double phaseSum = 0, freqSum = 0, freq2Sum = 0, freqPhaseSum = 0;
    double last = std::atan2(reflection[0].imag(), reflection[0].real());
    double unwrapped = last;
    for (int i = 0; i < reflection.size(); ++i) {
        if (!std::isfinite(freqs[i]) || freqs[i] < 0 || (i && freqs[i] <= freqs[i-1])
            || !std::isfinite(reflection[i].real()) || !std::isfinite(reflection[i].imag())
            || !(std::abs(reflection[i]) > 0))
            return r;
        const double phase = std::atan2(reflection[i].imag(), reflection[i].real());
        double d = phase - last;
        last = phase;
        if (d > kPi) d -= 2.0 * kPi;
        else if (d <= -kPi) d += 2.0 * kPi;
        unwrapped += d;
        const double f = freqs[i] - freqs[0];
        phaseSum += unwrapped; freqSum += f; freq2Sum += f * f; freqPhaseSum += f * unwrapped;
    }
    const double count = double(reflection.size());
    const double denom = freq2Sum - freqSum * freqSum / count;
    if (!(denom > 0) || !std::isfinite(denom) || !(freqs.last() > 0))
        return r;
    r.delay = -(freqPhaseSum - freqSum * phaseSum / count) / (denom * 2.0 * kPi);

    // 2) Loss: y = 20·log10(|S11|) (round-trip, dB) regressed against x = √(f/fmax).
    const double fMax = freqs.last();
    QVector<double> xs, ys;
    double ax = 0, ay = 0;
    for (int i = 0; i < reflection.size(); ++i) {
        const double xi = std::sqrt(freqs[i] / fMax);
        const double yi = 20.0 * std::log10(std::max(std::hypot(reflection[i].real(), reflection[i].imag()), 1e-12));
        xs << xi; ys << yi; ax += xi; ay += yi;
    }
    ax /= double(reflection.size());
    ay /= double(reflection.size());
    double st = 0, sb = 0;
    for (int i = 0; i < xs.size(); ++i) {
        st += (xs[i] - ax) * (ys[i] - ay);
        sb += (xs[i] - ax) * (xs[i] - ax);
    }
    const double beta = sb != 0 ? st / sb : 0;
    const double alpha = ay - beta * ax;
    r.dcLossDb = -alpha / 2.0;
    r.lossDb = -beta / 2.0;
    r.lossFreq = fMax;
    r.ok = std::isfinite(r.delay) && std::isfinite(r.dcLossDb) && std::isfinite(r.lossDb);
    return r;
}

bool parseTouchstone(const QString &text, QVector<SweepPoint> *out, QString *error,
                     bool *reverseAvailable, bool *hasTransmission)
{
    out->clear();
    if (reverseAvailable)
        *reverseAvailable = false;
    if (hasTransmission)
        *hasTransmission = false;

    // Touchstone's omitted option fields default to GHz, S, MA, and R 50.
    double unit = 1e9;
    double reference = 50.0;
    enum Fmt { RI, MA, DB } fmt = MA;
    QString parameter = QStringLiteral("S");
    auto toComplex = [&](const QStringList &tokens, int i, bool *valid = nullptr) -> Complex {
        bool firstOk = false, secondOk = false;
        const double a = tokens[i].toDouble(&firstOk);
        const double b = tokens[i + 1].toDouble(&secondOk);
        if (valid && (!firstOk || !secondOk || !std::isfinite(a) || !std::isfinite(b)
                      || (fmt == MA && a < 0))) {
            *valid = false;
            return {};
        }
        Complex value(a, b);
        if (fmt != RI) {
            const double magnitude = fmt == MA ? a : std::pow(10.0, a / 20.0);
            value = std::polar(magnitude, b * kPi / 180.0);
        }
        if (valid)
            *valid = std::isfinite(value.real()) && std::isfinite(value.imag());
        return value;
    };
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    static const QRegularExpression separators(QStringLiteral("[\\s,]+"));
    bool allRowsHaveReverse = true;
    bool reverseExplicitlyUnavailable = false;
    bool ordered = true;
    bool optionSeen = false;
    int expectedDataCount = -1;
    for (const QString &raw : text.split(QLatin1Char('\n'))) {
        const auto comment = raw.indexOf(QLatin1Char('!'));
        if (comment >= 0) {
            const QString note = raw.mid(comment + 1).trimmed();
            if (note.compare(QStringLiteral("ZeenkoVNA-reverse-measured: false"), Qt::CaseInsensitive) == 0
                || note.compare(QStringLiteral("S12 and S22 were not measured: S12 is copied from S21; S22 is set to zero."), Qt::CaseInsensitive) == 0)
                reverseExplicitlyUnavailable = true;
        }
        const QString line = (comment < 0 ? raw : raw.left(comment)).trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1Char('#'))) {
            const QStringList tok = line.mid(1).split(whitespace, Qt::SkipEmptyParts);
            if (optionSeen || !out->isEmpty()) {
                if (error) *error = QStringLiteral("Touchstone option line must appear once before data.");
                out->clear();
                return false;
            }
            optionSeen = true;
            bool unitSeen = false, formatSeen = false, parameterSeen = false, referenceSeen = false;
            for (int i = 0; i < tok.size(); ++i) {
                const QString u = tok[i].toUpper();
                if (u == QLatin1String("HZ") || u == QLatin1String("KHZ")
                    || u == QLatin1String("MHZ") || u == QLatin1String("GHZ")) {
                    if (unitSeen) {
                        if (error) *error = QStringLiteral("Duplicate Touchstone frequency unit.");
                        return false;
                    }
                    unitSeen = true;
                    unit = u == QLatin1String("HZ") ? 1.0 : u == QLatin1String("KHZ") ? 1e3
                           : u == QLatin1String("MHZ") ? 1e6 : 1e9;
                } else if (u == QLatin1String("RI") || u == QLatin1String("MA") || u == QLatin1String("DB")) {
                    if (formatSeen) {
                        if (error) *error = QStringLiteral("Duplicate Touchstone data format.");
                        return false;
                    }
                    formatSeen = true;
                    fmt = u == QLatin1String("RI") ? RI : u == QLatin1String("MA") ? MA : DB;
                } else if (u == QLatin1String("S") || u == QLatin1String("Y")
                           || u == QLatin1String("Z") || u == QLatin1String("G") || u == QLatin1String("H")) {
                    if (parameterSeen) {
                        if (error) *error = QStringLiteral("Duplicate Touchstone parameter type.");
                        return false;
                    }
                    parameterSeen = true;
                    parameter = u;
                } else if (u == QLatin1String("R")) {
                    bool ok = false;
                    const double value = ++i < tok.size() ? tok[i].toDouble(&ok) : 0.0;
                    if (referenceSeen || !ok || !std::isfinite(value) || !(value > 0.0)) {
                        if (error) *error = QStringLiteral("Touchstone reference impedance must be finite and positive.");
                        return false;
                    }
                    referenceSeen = true;
                    reference = value;
                } else {
                    if (error) *error = QStringLiteral("Unknown Touchstone option: %1").arg(tok[i]);
                    return false;
                }
            }
            continue;
        }
        const QStringList tok = line.split(separators, Qt::SkipEmptyParts);
        if (tok.size() < 3 || ((tok.size() - 1) & 1) != 0) {
            if (error)
                *error = QStringLiteral("Touchstone data row is not frequency plus complex pairs.");
            out->clear();
            return false;
        }
        const int dataCount = tok.size() - 1;
        if (dataCount != 2 && dataCount != 4 && dataCount != 8) {
            if (error)
                *error = QStringLiteral("Touchstone supports S1P or S2P data only.");
            out->clear();
            return false;
        }
        if (expectedDataCount < 0)
            expectedDataCount = dataCount;
        else if (dataCount != expectedDataCount) {
            if (error)
                *error = QStringLiteral("Touchstone rows have inconsistent numbers of S-parameters.");
            out->clear();
            return false;
        }
        bool ok = false;
        const double f = tok[0].toDouble(&ok) * unit;
        if (!ok || !std::isfinite(f) || f < 0) {
            if (error)
                *error = QStringLiteral("Touchstone frequencies must be finite and nonnegative.");
            out->clear();
            return false;
        }
        if (!out->isEmpty() && f < out->last().freqHz)
            ordered = false;
        SweepPoint p;
        p.freqHz = f;
        bool s11Ok = false, s21Ok = false, s12Ok = false, s22Ok = false;
        p.s11 = toComplex(tok, 1, &s11Ok);
        p.s21 = dataCount >= 4 ? toComplex(tok, 3, &s21Ok) : Complex(0.0, 0.0);
        if (dataCount >= 8) {
            p.s12 = toComplex(tok, 5, &s12Ok);
            p.s22 = toComplex(tok, 7, &s22Ok);
        } else {
            p.s12 = Complex(0.0, 0.0);
            p.s22 = Complex(0.0, 0.0);
        }
        if (!s11Ok || (dataCount >= 4 && !s21Ok) || (dataCount >= 8 && (!s12Ok || !s22Ok))) {
            if (error)
                *error = QStringLiteral("Touchstone data row contains an invalid S-parameter value.");
            out->clear();
            return false;
        }
        allRowsHaveReverse = allRowsHaveReverse && dataCount >= 8 && s12Ok && s22Ok;
        out->append(p);
    }
    if (out->isEmpty()) {
        if (error)
            *error = QStringLiteral("No data lines found.");
        return false;
    }
    if (parameter != QStringLiteral("S")) {
        if (error)
            *error = QStringLiteral("Only Touchstone S-parameter files are supported.");
        out->clear();
        return false;
    }
    if (!ordered)
        std::sort(out->begin(), out->end(),
                  [](const SweepPoint &a, const SweepPoint &b) { return a.freqHz < b.freqHz; });
    const MeasuredChannels measured{expectedDataCount >= 4, allRowsHaveReverse && !reverseExplicitlyUnavailable};
    if (reference != 50.0) {
        const DeembeddingResult converted = changeReference(*out, measured, 50.0, reference);
        if (!converted.ok) {
            if (error)
                *error = converted.error.isEmpty()
                    ? QStringLiteral("Could not renormalize the Touchstone data to 50 ohm.")
                    : converted.error;
            out->clear();
            return false;
        }
        *out = converted.data;
    }
    // ZeenkoVNA also exports CW captures, where every sample has the same frequency.
    bool duplicate = false;
    for (int i = 1; i < out->size(); ++i)
        if (out->at(i).freqHz == out->at(i - 1).freqHz)
            duplicate = true;
    if (duplicate && out->first().freqHz != out->last().freqHz) {
        if (error)
            *error = QStringLiteral("Touchstone sweep contains duplicate frequency points.");
        out->clear();
        return false;
    }
    if (reverseAvailable)
        *reverseAvailable = measured.reverse;
    if (hasTransmission)
        *hasTransmission = measured.transmission;
    return true;
}

// Linear interpolated crossing frequency between samples i and i+1 of `v` at `level`.
static double crossingFreq(const QVector<SweepPoint> &data, const QVector<double> &v, int i, double level)
{
    const double dv = v[i + 1] - v[i];
    const double t = (level - v[i]) / (std::abs(dv) > 1e-30 ? dv : 1e-30);
    return data[i].freqHz + t * (data[i + 1].freqHz - data[i].freqHz);
}

SwrBand swrBand(const QVector<SweepPoint> &data, double threshold)
{
    SwrBand r;
    if (data.size() < 2)
        return r;
    QVector<double> v;
    v.reserve(data.size());
    int best = 0;
    for (const SweepPoint &p : data) {
        const double g = std::abs(p.s11);
        const double swr = g < 1.0 ? (1.0 + g) / (1.0 - g) : 1e9;
        if (!v.isEmpty() && swr < v[best])
            best = int(v.size());
        v.append(swr);
    }
    r.best = best;
    r.bestSwr = v[best];
    if (!(v[best] < threshold))
        return r;
    int a = best, b = best;
    while (a > 0 && v[a - 1] < threshold)
        --a;
    while (b + 1 < v.size() && v[b + 1] < threshold)
        ++b;
    r.low = a > 0 ? crossingFreq(data, v, a - 1, threshold) : data[0].freqHz;
    r.high = b + 1 < v.size() ? crossingFreq(data, v, b, threshold) : data.last().freqHz;
    r.bw = r.high - r.low;
    r.pct = data[best].freqHz > 0 ? 100.0 * r.bw / data[best].freqHz : 0.0;
    r.ok = true;
    return r;
}

QVector<Resonance> resonances(const QVector<SweepPoint> &data, int maxCount, int channel)
{
    QVector<Resonance> out;
    if (data.size() < 2)
        return out;
    QVector<Complex> z;
    z.reserve(data.size());
    const bool reflection = (channel == 0 || channel == 3);
    for (const SweepPoint &p : data)
        z << impedance(channelValue(p, channel), reflection);
    for (int i = 0; i + 1 < z.size(); ++i) {
        if (maxCount > 0 && out.size() >= maxCount)
            break;
        const double x0 = z[i].imag(), x1 = z[i + 1].imag();
        const bool cross = (x0 < 0 && x1 >= 0) || (x0 > 0 && x1 <= 0);
        if (!cross)
            continue;
        const double dx = x1 - x0;
        const double t = -x0 / (std::abs(dx) > 1e-30 ? dx : 1e-30);
        Resonance res;
        res.f = data[i].freqHz + t * (data[i + 1].freqHz - data[i].freqHz);
        res.r = z[i].real() + t * (z[i + 1].real() - z[i].real());
        res.series = x0 < 0;
        out << res;
    }
    return out;
}

int trackingStartIndex(const QVector<SweepPoint> &data, double markerHz, SearchMode mode)
{
    const int cur = nearestIndex(data, markerHz);
    // The left modes scan towards lower frequencies, so starting one step above the
    // current point keeps a marker that already sits on the extreme in place.
    if (mode == SearchMode::PeakLeft || mode == SearchMode::ValleyLeft)
        return std::min(int(data.size()) - 1, cur + 1);
    if (mode == SearchMode::PeakRight || mode == SearchMode::ValleyRight)
        return std::max(0, cur - 1);
    return cur;
}

BandwidthCrossings bandwidthCrossings(const QVector<double> &values, const QVector<SweepPoint> &data,
                                      bool searchMinimum, double dropDb)
{
    BandwidthCrossings out;
    const int n = std::min(values.size(), data.size());
    if (n < 3)
        return out;
    int extreme = 0;
    bool found = false;
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(values[i]))
            continue;
        if (!found || (searchMinimum ? values[i] < values[extreme] : values[i] > values[extreme])) {
            extreme = i;
            found = true;
        }
    }
    if (!found)
        return out;
    const double level = searchMinimum ? values[extreme] + dropDb : values[extreme] - dropDb;
    auto crossing = [&](int from, int dir) -> double {
        for (int i = from; i + dir >= 0 && i + dir < n; i += dir) {
            const int j = i + dir;
            const double a = values[i], b = values[j];
            if (!std::isfinite(a) || !std::isfinite(b))
                continue;
            if (a == level)
                return data[i].freqHz;
            if ((a - level) * (b - level) < 0.0) {
                const double t = (level - a) / (b - a);
                return data[i].freqHz + t * (data[j].freqHz - data[i].freqHz);
            }
        }
        return std::numeric_limits<double>::quiet_NaN();
    };
    const double lo = crossing(extreme, -1);
    const double hi = crossing(extreme, 1);
    if (std::isfinite(lo) && std::isfinite(hi) && hi > lo) {
        out.ok = true;
        out.lowerHz = lo;
        out.upperHz = hi;
    }
    return out;
}

double resonanceFrequency(const QVector<SweepPoint> &data, int channel, double nearHz)
{
    const QVector<Resonance> rs = resonances(data, 0, channel);
    if (rs.isEmpty())
        return 0.0;
    if (nearHz <= 0.0)
        return rs.first().f;
    double best = rs.first().f;
    for (const Resonance &r : rs)
        if (std::abs(r.f - nearHz) < std::abs(best - nearHz))
            best = r.f;
    return best;
}

const QVector<CableType> &commonCables()
{
    static const QVector<CableType> cables = {
        {QStringLiteral("RG-58 C/U"), 0.66, 50, 16.0},
        {QStringLiteral("RG-58 (foam)"), 0.79, 50, 13.5},
        {QStringLiteral("RG-59"), 0.66, 75, 11.5},
        {QStringLiteral("RG-6"), 0.83, 75, 6.6},
        {QStringLiteral("RG-8X"), 0.82, 50, 10.5},
        {QStringLiteral("RG-213"), 0.66, 50, 7.0},
        {QStringLiteral("RG-316"), 0.695, 50, 26.0},
        {QStringLiteral("RG-174"), 0.66, 50, 30.0},
        {QStringLiteral("LMR-240"), 0.84, 50, 8.5},
        {QStringLiteral("LMR-400"), 0.85, 50, 3.9},
        {QStringLiteral("LMR-600"), 0.87, 50, 2.5},
        {QStringLiteral("Belden 9913"), 0.84, 50, 4.0},
        {QStringLiteral("Hardline 1/2\""), 0.88, 50, 2.2},
        {QStringLiteral("Semi-rigid 0.141\""), 0.695, 50, 13.0},
        {QStringLiteral("Ladder line 450 Ω"), 0.91, 450, 1.5},
        {QStringLiteral("Vacuum / air line"), 1.0, 50, 0.5},
    };
    return cables;
}

double cableLossEstimate(const CableType &cable, double lengthMetres, double frequencyHz)
{
    if (!(lengthMetres > 0) || !(frequencyHz > 0))
        return 0.0;
    const double scale = std::sqrt(frequencyHz / 100e6);
    return cable.lossPer100mAt100MHz * scale * lengthMetres / 100.0;
}

double cableVelocityFactor(double physicalLengthMetres, double roundTripDelaySeconds)
{
    if (!(physicalLengthMetres > 0) || !(roundTripDelaySeconds > 0))
        return 0.0;
    return 2.0 * physicalLengthMetres / (roundTripDelaySeconds * SPEED_OF_LIGHT);
}

AntennaResult antennaAnalysis(const QVector<SweepPoint> &data, double swrThreshold, double z0)
{
    AntennaResult a;
    if (data.size() < 3)
        return a;
    z0 = effectiveReferenceZ(z0);
    QVector<double> swrValues;
    swrValues.reserve(data.size());
    int minIndex = 0;
    for (int i = 0; i < data.size(); ++i) {
        const double s = swr(data[i].s11);
        swrValues << s;
        if (s < swrValues[minIndex])
            minIndex = i;
    }
    a.ok = true;
    a.minSwr = swrValues[minIndex];
    a.minSwrHz = data[minIndex].freqHz;
    a.zAtMinSwr = impedance(data[minIndex].s11, true, z0);
    a.returnLossAtMin = -20.0 * std::log10(std::max(std::abs(data[minIndex].s11), 1e-12));
    const QVector<Resonance> rs = resonances(data, 0, 0);
    if (!rs.isEmpty()) {
        Resonance closest = rs.first();
        for (const Resonance &r : rs)
            if (std::abs(r.f - a.minSwrHz) < std::abs(closest.f - a.minSwrHz))
                closest = r;
        a.resonanceHz = closest.f;
        // resonances() interpolates the resistance at the X=0 crossing.
        a.zAtResonance = Complex(closest.r, 0.0);
    } else {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        a.zAtResonance = Complex(nan, nan);
    }
    const SwrBand band = swrBand(data, swrThreshold);
    if (band.ok) {
        a.bandLow = band.low;
        a.bandHigh = band.high;
        a.bandwidth = band.bw;
        a.q = (band.low + band.high) > 0 && band.bw > 0 ? ((band.low + band.high) / 2.0) / band.bw : 0;
    }
    return a;
}

FilterResult filterAnalysis(const QVector<SweepPoint> &data, FilterType requested)
{
    FilterResult r;
    const int n = data.size();
    if (n < 3)
        return r;
    QVector<double> db;
    db.reserve(n);
    for (const SweepPoint &p : data) {
        if (!std::isfinite(p.freqHz) || !std::isfinite(p.s21.real()) || !std::isfinite(p.s21.imag()))
            return r;
        db << 20.0 * std::log10(std::max(std::abs(p.s21), 1e-12));
    }
    const int pk = searchIndex(db, SearchMode::Max);
    const int mn = searchIndex(db, SearchMode::Min);
    const double peakDb = db[pk];
    const double minDb = db[mn];
    const double nan = std::numeric_limits<double>::quiet_NaN();

    // First crossing of `level` walking from `from` in direction `dir`.
    auto cross = [&](int from, int dir, double level) -> double {
        for (int i = from; i + dir >= 0 && i + dir < n; i += dir) {
            const double a = db[i], b = db[i + dir];
            if (!std::isfinite(a) || !std::isfinite(b))
                continue;
            if ((a - level) * (b - level) <= 0.0) {
                const double dv = b - a;
                const double t = std::abs(dv) > 1e-30 ? (level - a) / dv : 0.0;
                return data[i].freqHz + t * (data[i + dir].freqHz - data[i].freqHz);
            }
        }
        return nan;
    };
    // Band-stop edges: the region below `level` may be a single notch. Use the first and
    // last points below the level and interpolate the two boundaries.
    auto dipEdges = [&](double level) -> QPair<double, double> {
        int first = -1, last = -1;
        for (int i = 0; i < n; ++i) {
            if (std::isfinite(db[i]) && db[i] < level) {
                if (first < 0)
                    first = i;
                last = i;
            }
        }
        if (first < 0)
            return {nan, nan};
        const double lo = first > 0 ? crossingFreq(data, db, first - 1, level) : data[first].freqHz;
        const double hi = last + 1 < n ? crossingFreq(data, db, last, level) : data[last].freqHz;
        return {lo, hi};
    };

    FilterType type = requested;
    if (type == FilterType::Auto) {
        const double l3 = cross(pk, -1, peakDb - 3.0);
        const double h3 = cross(pk, 1, peakDb - 3.0);
        bool leftPass = false, rightPass = false;
        if (peakDb - minDb > 10.0 && mn > 0 && mn < n - 1) {
            for (int i = 0; i < mn; ++i)
                if (db[i] >= peakDb - 3.0) { leftPass = true; break; }
            for (int i = mn + 1; i < n; ++i)
                if (db[i] >= peakDb - 3.0) { rightPass = true; break; }
        }
        if (leftPass && rightPass)
            type = FilterType::Bandstop;
        else if (std::isnan(l3) && !std::isnan(h3))
            type = FilterType::Lowpass;
        else if (!std::isnan(l3) && std::isnan(h3))
            type = FilterType::Highpass;
        else
            type = FilterType::Bandpass;
    }

    r.type = type;
    r.peakHz = data[pk].freqHz;
    r.peakDb = peakDb;
    r.insertionLoss = -peakDb;
    if (type == FilterType::Bandstop) {
        r.notchHz = data[mn].freqHz;
        r.notchDb = minDb;
    }

    for (double att : {3.0, 6.0, 10.0, 20.0, 60.0}) {
        FilterCutoff c;
        c.db = att;
        const double level = peakDb - att;
        if (type == FilterType::Bandpass) {
            c.lowHz = cross(pk, -1, level);
            c.highHz = cross(pk, 1, level);
        } else if (type == FilterType::Lowpass) {
            c.lowHz = nan;
            c.highHz = cross(pk, 1, level);
        } else if (type == FilterType::Highpass) {
            c.lowHz = cross(pk, -1, level);
            c.highHz = nan;
        } else {
            const QPair<double, double> e = dipEdges(level);
            c.lowHz = e.first;
            c.highHz = e.second;
        }
        r.cutoffs << c;
    }

    const auto cutoff = [&](int i) -> FilterCutoff {
        return i >= 0 && i < r.cutoffs.size() ? r.cutoffs.at(i) : FilterCutoff{};
    };
    r.low3 = cutoff(0).lowHz;
    r.high3 = cutoff(0).highHz;
    const auto span = [&](int i) -> double {
        const FilterCutoff c = cutoff(i);
        return std::isfinite(c.lowHz) && std::isfinite(c.highHz) && c.highHz > c.lowHz
                   ? c.highHz - c.lowHz : 0.0;
    };
    r.bw3 = span(0);
    r.bw6 = span(1);
    r.bw60 = span(4);
    if (type == FilterType::Bandpass) {
        if (std::isfinite(r.low3) && std::isfinite(r.high3) && r.low3 > 0 && r.high3 > 0)
            r.centerHz = std::sqrt(r.low3 * r.high3);
        if (r.centerHz > 0 && r.bw3 > 0)
            r.q = r.centerHz / r.bw3;
    } else if (type == FilterType::Bandstop) {
        r.centerHz = r.notchHz;
        if (r.centerHz > 0 && r.bw3 > 0)
            r.q = r.centerHz / r.bw3;
    }
    if ((type == FilterType::Bandpass || type == FilterType::Bandstop) && r.bw6 > 0 && r.bw60 > 0)
        r.shapeFactor = r.bw60 / r.bw6;

    // Roll-off from the -10 dB and -20 dB points (a decade apart in attenuation).
    const auto rolloff = [&](double f10, double f20, double *octave, double *decade) {
        if (!(std::isfinite(f10) && std::isfinite(f20) && f10 > 0 && f20 > 0))
            return;
        const double ratio = (f10 > f20) ? f10 / f20 : f20 / f10;
        if (!(ratio > 0) || std::abs(std::log10(ratio)) < 1e-12)
            return;
        *decade = 10.0 / std::log10(ratio);
        *octave = *decade * std::log10(2.0);
    };
    rolloff(cutoff(2).lowHz, cutoff(3).lowHz, &r.rolloffLowOctave, &r.rolloffLowDecade);
    rolloff(cutoff(2).highHz, cutoff(3).highHz, &r.rolloffHighOctave, &r.rolloffHighDecade);

    // Pass-band ripple and stop-band rejection. The definitions follow the filter topology:
    // a band-pass is measured inside its -3 dB window, a low/high-pass on its pass side, and
    // a band-stop by the depth of its notch.
    if (type == FilterType::Bandstop) {
        if (std::isfinite(minDb))
            r.stopbandRejection = peakDb - minDb;
    } else {
        double inMax = -std::numeric_limits<double>::infinity();
        double inMin = std::numeric_limits<double>::infinity();
        double outMax = -std::numeric_limits<double>::infinity();
        for (int i = 0; i < n; ++i) {
            const double f = data[i].freqHz;
            bool pass = false;
            if (type == FilterType::Bandpass)
                pass = std::isfinite(r.low3) && std::isfinite(r.high3)
                       && f >= r.low3 && f <= r.high3;
            else if (type == FilterType::Lowpass)
                pass = std::isfinite(r.high3) && f <= r.high3;
            else if (type == FilterType::Highpass)
                pass = std::isfinite(r.low3) && f >= r.low3;
            if (pass) {
                inMax = std::max(inMax, db[i]);
                inMin = std::min(inMin, db[i]);
            } else {
                outMax = std::max(outMax, db[i]);
            }
        }
        if (std::isfinite(inMax) && std::isfinite(inMin))
            r.passbandRipple = inMax - inMin;
        if (std::isfinite(outMax))
            r.stopbandRejection = peakDb - outMax;
    }

    r.ok = true;
    return r;
}

CrystalResult crystalAnalysis(const QVector<SweepPoint> &data, double z0)
{
    CrystalResult r;
    if (data.size() < 5)
        return r;
    z0 = effectiveReferenceZ(z0);
    QVector<double> mag;
    mag.reserve(data.size());
    for (const SweepPoint &p : data) {
        if (!std::isfinite(p.freqHz) || !std::isfinite(p.s21.real()) || !std::isfinite(p.s21.imag()))
            return r;
        mag << std::abs(p.s21);
    }
    const int pk = searchIndex(mag, SearchMode::Max);
    const double fs = data[pk].freqHz;
    const double smax = std::min(mag[pk], 0.999999);
    const double rm = 2.0 * z0 * (1.0 / smax - 1.0);
    const double lvl = smax / std::sqrt(2.0);
    int a = pk, b = pk;
    while (a > 0 && mag[a] > lvl)
        --a;
    while (b + 1 < mag.size() && mag[b] > lvl)
        ++b;
    if (a == 0 || b == mag.size() - 1)
        return r;  // the -3 dB points must be inside the sweep
    const double fl = crossingFreq(data, mag, a, lvl);
    const double fh = crossingFreq(data, mag, b - 1, lvl);
    const double bw = fh - fl;
    if (!(bw > 0))
        return r;
    const double lm = (rm + 2.0 * z0) / (2.0 * kPi * bw);
    const double cm = 1.0 / (std::pow(2.0 * kPi * fs, 2.0) * lm);
    int mn = pk;
    for (int i = pk + 1; i < mag.size(); ++i)
        if (mag[i] < mag[mn])
            mn = i;
    const double fp = (mn > pk && mn < mag.size() - 1) ? data[mn].freqHz : std::numeric_limits<double>::quiet_NaN();
    r.fs = fs;
    r.fp = fp;
    r.rm = rm;
    r.lm = lm;
    r.cm = cm;
    r.cp = std::isfinite(fp) ? cm / (std::pow(fp / fs, 2.0) - 1.0) : std::numeric_limits<double>::quiet_NaN();
    r.q = 2.0 * kPi * fs * lm / std::max(rm, 1e-6);
    r.ok = true;
    return r;
}

CableResult cableAnalysis(const QVector<SweepPoint> &data, double vf)
{
    CableResult r;
    if (data.size() < 3 || !(vf > 0))
        return r;
    const QVector<double> gd = groupDelay(data, true);
    QVector<double> sorted;
    sorted.reserve(gd.size());
    for (int i = 1; i + 1 < gd.size(); ++i)
        if (std::isfinite(gd[i]))
            sorted << gd[i];
    if (sorted.isEmpty())
        return r;
    std::sort(sorted.begin(), sorted.end());
    r.delay = sorted[sorted.size() / 2] / 2.0;  // one-way, median over the interior points
    r.electricalLength = r.delay * SPEED_OF_LIGHT;
    r.physicalLength = r.electricalLength * vf;
    const SweepPoint &mid = data[data.size() / 2];
    r.lossDb = -10.0 * std::log10(std::max(std::norm(mid.s11), 1e-12)) / 2.0;
    r.lossPer100m = r.physicalLength > 0 ? (r.lossDb / r.physicalLength) * 100.0 : 0.0;
    r.ok = true;
    return r;
}

LcResonatorResult lcResonator(const QVector<SweepPoint> &data, bool shunt, double z0)
{
    LcResonatorResult r;
    if (data.size() < 5)
        return r;
    z0 = effectiveReferenceZ(z0);
    QVector<double> mag;
    mag.reserve(data.size());
    for (const SweepPoint &p : data) {
        if (!std::isfinite(p.freqHz) || !std::isfinite(p.s21.real()) || !std::isfinite(p.s21.imag()))
            return r;
        mag << std::abs(p.s21);
    }
    const int i0 = searchIndex(mag, shunt ? SearchMode::Min : SearchMode::Max);
    const double f0 = data[i0].freqHz;
    const double s0 = std::min(std::max(mag[i0], 1e-6), 0.999999);
    const double res = shunt ? (z0 * s0) / (2.0 * (1.0 - s0)) : 2.0 * z0 * (1.0 / s0 - 1.0);
    // -3 dB points relative to the extreme (peak) or between notch and passband.
    const double lvl = shunt ? std::sqrt((s0 * s0 + 1.0) / 2.0) : s0 / std::sqrt(2.0);
    const auto inside = [&](double m) { return shunt ? m < lvl : m > lvl; };
    int a = i0, b = i0;
    while (a > 0 && inside(mag[a]))
        --a;
    while (b + 1 < mag.size() && inside(mag[b]))
        ++b;
    if (a == 0 || b == mag.size() - 1)
        return r;
    const double bw = data[b].freqHz - data[a].freqHz;
    if (!(bw > 0) || !(f0 > 0))
        return r;
    const double rl = shunt ? res + z0 / 2.0 : res + 2.0 * z0;
    r.f0 = f0;
    r.r = res;
    r.bw = bw;
    r.l = rl / (2.0 * kPi * bw);
    r.c = 1.0 / (std::pow(2.0 * kPi * f0, 2.0) * r.l);
    r.q = 2.0 * kPi * f0 * r.l / std::max(res, 1e-6);
    r.ok = true;
    return r;
}

namespace {
// Reactance -> "L 12.4 nH" / "C 3.2 pF" (x > 0 is inductive).
QString xPart(double x, double fHz)
{
    if (std::abs(x) < 1e-9 || !(fHz > 0))
        return QStringLiteral("—");
    const double w = 2.0 * kPi * fHz;
    if (x > 0)
        return QStringLiteral("L %1").arg(si(x / w, QStringLiteral("H"), 3));
    return QStringLiteral("C %1").arg(si(1.0 / (w * -x), QStringLiteral("F"), 3));
}
// Susceptance -> element across the line.
QString bPart(double b, double fHz)
{
    if (std::abs(b) < 1e-12 || !(fHz > 0))
        return QStringLiteral("—");
    return xPart(-1.0 / b, fHz);
}
} // namespace

double limitAt(const QVector<LimitPoint> &points, double f)
{
    if (points.isEmpty())
        return std::numeric_limits<double>::quiet_NaN();
    QVector<LimitPoint> pts = points;
    std::sort(pts.begin(), pts.end(), [](const LimitPoint &a, const LimitPoint &b) { return a.f < b.f; });
    if (pts.size() == 1)
        return pts[0].value;
    if (f < pts.first().f || f > pts.last().f)
        return std::numeric_limits<double>::quiet_NaN();
    for (int i = 1; i < pts.size(); ++i) {
        if (f <= pts[i].f) {
            const double df = pts[i].f - pts[i - 1].f;
            const double t = df != 0.0 ? (f - pts[i - 1].f) / df : 1.0;
            if (t <= 0.0) return pts[i - 1].value;
            if (t >= 1.0) return pts[i].value;
            if (pts[i - 1].value == pts[i].value) return pts[i].value;
            return pts[i - 1].value + t * (pts[i].value - pts[i - 1].value);
        }
    }
    return pts.last().value;
}

LimitOutcome evalLimit(const QVector<double> &values, const QVector<double> &freqs,
                       const QVector<LimitPoint> &upper, const QVector<LimitPoint> &lower)
{
    LimitOutcome out;
    const int n = std::min(values.size(), freqs.size());
    out.invalid = std::max(values.size(), freqs.size()) - n;
    for (int i = 0; i < n; ++i) {
        const double v = values[i];
        if (!std::isfinite(freqs[i])) {
            ++out.invalid;
            continue;
        }
        double violation = 0.0;
        double margin = std::numeric_limits<double>::infinity();
        const double u = limitAt(upper, freqs[i]);
        const double l = limitAt(lower, freqs[i]);
        if (std::isnan(u) && std::isnan(l))
            continue;
        if (std::isnan(v)) {
            ++out.invalid;
            continue;
        }
        ++out.tested;
        if (!std::isnan(u)) {
            const double m = v == u ? 0.0 : u - v;
            violation = std::max(violation, -m);
            margin = std::min(margin, m);
        }
        if (!std::isnan(l)) {
            const double m = v == l ? 0.0 : v - l;
            violation = std::max(violation, -m);
            margin = std::min(margin, m);
        }
        out.worstMargin = std::min(out.worstMargin, margin);
        if (violation > 0.0)
            ++out.failed;
        if (violation > out.worst)
            out.worst = violation;
    }
    out.pass = (out.tested > 0 && out.failed == 0 && out.invalid == 0);
    return out;
}

QVector<LcSolution> lcMatchSolutions(const Complex &zLoad, double fHz, double z0)
{
    QVector<LcSolution> out;
    z0 = effectiveReferenceZ(z0);
    const double R = zLoad.real(), X = zLoad.imag();
    if (!(R > 0) || !(fHz > 0) || !(z0 > 0))
        return out;
    const Complex y = Complex(1.0, 0.0) / zLoad;
    const double G = y.real(), B = y.imag();
    // Shunt element at the load, series element towards the source (needs G <= 1/Z0).
    if (G <= 1.0 / z0 + 1e-12) {
        const double bt = std::sqrt(std::max(0.0, G / z0 - G * G));
        for (double s : {bt, -bt}) {
            const double bShunt = s - B;
            const Complex zp = Complex(1.0, 0.0) / Complex(G, s);
            LcSolution sol{QStringLiteral("load ∥ shunt → series"), QStringLiteral("—"), xPart(-zp.imag(), fHz), bPart(bShunt, fHz)};
            sol.loadedQ = G > 0 ? bt / G : 0.0;
            sol.fractionalBandwidth = sol.loadedQ > 0 ? 1.0 / sol.loadedQ : 0.0;
            out << sol;
        }
    }
    // Series element at the load, shunt element at the source side (needs R <= Z0).
    if (R <= z0 + 1e-12) {
        const double xt = std::sqrt(std::max(0.0, R * z0 - R * R));
        for (double s : {xt, -xt}) {
            const double xSeries = s - X;
            const Complex yp = Complex(1.0, 0.0) / Complex(R, s);
            LcSolution sol{QStringLiteral("series → source shunt"), bPart(-yp.imag(), fHz), xPart(xSeries, fHz), QStringLiteral("—")};
            sol.loadedQ = R > 0 ? xt / R : 0.0;
            sol.fractionalBandwidth = sol.loadedQ > 0 ? 1.0 / sol.loadedQ : 0.0;
            out << sol;
        }
    }
    return out;
}

double quarterWaveImpedance(const Complex &load, double z0)
{
    z0 = effectiveReferenceZ(z0);
    if (!(load.real() > 0) || !(z0 > 0) || std::abs(load.imag()) >= load.real() * 0.05)
        return std::numeric_limits<double>::quiet_NaN();
    return std::sqrt(z0 * load.real());
}

MatchResult matchLc(const Complex &zLoad, double fHz, double z0)
{
    MatchResult r;
    z0 = effectiveReferenceZ(z0);
    if (fHz <= 0 || z0 <= 0)
        return r;
    const double R = zLoad.real();
    const double X = zLoad.imag();
    if (R <= 0)
        return r;
    const double w = 2.0 * kPi * fHz;
    double Xs = 0, Xp = 0;
    if (R >= z0) {
        const double Q = std::sqrt(R / z0 - 1.0);
        Xs = Q * z0;
        Xp = R / Q;
    } else {
        const double Q = std::sqrt(z0 / R - 1.0);
        Xs = Q * R;
        Xp = z0 / Q;
    }
    const double netSeries = Xs - X;  // cancel the load reactance
    if (netSeries >= 0)
        r.seriesL = netSeries / w;
    else
        r.seriesC = 1.0 / (w * (-netSeries));
    r.shuntC = 1.0 / (w * Xp);
    r.shuntL = Xp / w;
    r.ok = true;
    return r;
}
