#include "formats.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
double g_referenceImpedance = 50.0;
}
constexpr double kPi = 3.14159265358979323846;

double referenceImpedance() { return g_referenceImpedance; }
void setReferenceImpedance(double z0)
{
    if (std::isfinite(z0) && z0 > 0.0)
        g_referenceImpedance = z0;
}

static const QVector<FormatDef> kFormats = {
    {Format::LogMag,       QStringLiteral("LOGMAG"),         QStringLiteral("dB"), false},
    {Format::Phase,        QStringLiteral("PHASE"),          QStringLiteral("°"),  false},
    {Format::UPhase,       QStringLiteral("UNWRAPPED PHASE"), QStringLiteral("°"), false},
    {Format::Delay,        QStringLiteral("DELAY"),          QStringLiteral("s"),  false},
    {Format::Smith,        QStringLiteral("SMITH"),          QString(),           true},
    {Format::Polar,        QStringLiteral("POLAR"),          QString(),           true},
    {Format::Swr,          QStringLiteral("SWR"),            QString(),           false},
    {Format::Linear,       QStringLiteral("LINEAR"),         QString(),           false},
    {Format::Real,         QStringLiteral("REAL"),           QString(),           false},
    {Format::Imag,         QStringLiteral("IMAG"),           QString(),           false},
    {Format::R,            QStringLiteral("RESISTANCE"),     QStringLiteral("Ω"), false},
    {Format::X,            QStringLiteral("REACTANCE"),      QStringLiteral("Ω"), false},
    {Format::AbsZ,         QStringLiteral("|Z|"),            QStringLiteral("Ω"), false},
    {Format::ZPhase,       QStringLiteral("Z PHASE"),        QStringLiteral("°"), false},
    {Format::Q,            QStringLiteral("Q FACTOR"),       QString(),           false},
    {Format::L,            QStringLiteral("SERIES L"),       QStringLiteral("H"), false},
    {Format::C,            QStringLiteral("SERIES C"),       QStringLiteral("F"), false},
    {Format::Rp,           QStringLiteral("PARALLEL R"),     QStringLiteral("Ω"), false},
    {Format::Xp,           QStringLiteral("PARALLEL X"),     QStringLiteral("Ω"), false},
    {Format::Lp,           QStringLiteral("PARALLEL L"),     QStringLiteral("H"), false},
    {Format::Cp,           QStringLiteral("PARALLEL C"),     QStringLiteral("F"), false},
    {Format::G,            QStringLiteral("CONDUCTANCE"),    QStringLiteral("S"), false},
    {Format::B,            QStringLiteral("SUSCEPTANCE"),    QStringLiteral("S"), false},
    {Format::AbsY,         QStringLiteral("|Y|"),            QStringLiteral("S"), false},
    {Format::ReturnLoss,   QStringLiteral("RETURN LOSS"),    QStringLiteral("dB"), false},
    {Format::MismatchLoss, QStringLiteral("MISMATCH LOSS"),  QStringLiteral("dB"), false},
    {Format::S21Gain,      QStringLiteral("GAIN"),           QStringLiteral("dB"), false},
    {Format::TxSeriesR,    QStringLiteral("TX SERIES R"),    QStringLiteral("Ω"), false},
    {Format::TxSeriesX,    QStringLiteral("TX SERIES X"),    QStringLiteral("Ω"), false},
    {Format::TxSeriesAbsZ, QStringLiteral("TX SERIES |Z|"),  QStringLiteral("Ω"), false},
    {Format::TxSeriesL,    QStringLiteral("TX SERIES L"),    QStringLiteral("H"), false},
    {Format::TxSeriesC,    QStringLiteral("TX SERIES C"),    QStringLiteral("F"), false},
    {Format::TxShuntR,     QStringLiteral("TX SHUNT R"),     QStringLiteral("Ω"), false},
    {Format::TxShuntX,     QStringLiteral("TX SHUNT X"),     QStringLiteral("Ω"), false},
    {Format::TxShuntAbsZ,  QStringLiteral("TX SHUNT |Z|"),   QStringLiteral("Ω"), false},
    {Format::TxShuntL,     QStringLiteral("TX SHUNT L"),     QStringLiteral("H"), false},
    {Format::TxShuntC,     QStringLiteral("TX SHUNT C"),     QStringLiteral("F"), false},
};

const QVector<FormatDef> &formats() { return kFormats; }

const FormatDef &formatDef(Format f)
{
    for (const auto &d : kFormats)
        if (d.id == f) return d;
    return kFormats.front();
}

Complex impedance(const Complex &s, bool isS11, double z0)
{
    if (!(z0 > 0.0))
        z0 = referenceImpedance();
    const Complex one(1, 0);
    if (isS11)
        return (one + s) / (one - s) * z0;
    return (one - s) / s * (2.0 * z0);
}

double swr(const Complex &g)
{
    const double m = std::abs(g);
    return m >= 1.0 ? std::numeric_limits<double>::infinity() : (1.0 + m) / (1.0 - m);
}

QVector<double> unwrap(const QVector<double> &phase)
{
    QVector<double> out = phase;
    for (int i = 1; i < out.size(); ++i) {
        double d = out[i] - out[i - 1];
        while (d > kPi) d -= 2.0 * kPi;
        while (d < -kPi) d += 2.0 * kPi;
        out[i] = out[i - 1] + d;
    }
    return out;
}

static QVector<double> groupDelayForChannel(const QVector<SweepPoint> &data, int channel)
{
    QVector<double> ph;
    ph.reserve(data.size());
    for (const auto &p : data)
        ph.append(std::arg(channelValue(p, channel)));
    ph = unwrap(ph);
    QVector<double> out(data.size());
    for (int i = 0; i < data.size(); ++i) {
        const int a = std::max(0, i - 1);
        const int b = std::min(int(data.size()) - 1, i + 1);
        const double df = data[b].freqHz - data[a].freqHz;
        out[i] = -(ph[b] - ph[a]) / (2.0 * kPi * (df != 0 ? df : 1.0));
    }
    return out;
}

QVector<double> groupDelay(const QVector<SweepPoint> &data, bool isS11)
{
    return groupDelayForChannel(data, isS11 ? 0 : 1);
}

double formatValue(Format fmt, const Complex &s, double fHz, bool isS11)
{
    const double w = 2.0 * kPi * fHz;
    const double mag = std::abs(s);
    switch (fmt) {
    case Format::LogMag:
    case Format::S21Gain: return 20.0 * std::log10(std::max(mag, 1e-12));
    case Format::ReturnLoss: return -20.0 * std::log10(std::max(mag, 1e-12));
    case Format::MismatchLoss: return -10.0 * std::log10(std::max(1.0 - std::pow(std::min(mag, 0.999999), 2.0), 1e-12));
    case Format::Phase: return std::arg(s) * 180.0 / kPi;
    case Format::Swr: return swr(s);
    case Format::Linear: return mag;
    case Format::Real: return s.real();
    case Format::Imag: return s.imag();
    default: break;
    }
    if (fmt == Format::TxSeriesR || fmt == Format::TxSeriesX || fmt == Format::TxSeriesAbsZ
        || fmt == Format::TxSeriesL || fmt == Format::TxSeriesC
        || fmt == Format::TxShuntR || fmt == Format::TxShuntX || fmt == Format::TxShuntAbsZ
        || fmt == Format::TxShuntL || fmt == Format::TxShuntC) {
        // The S21/S12 transmission measurement models a series impedance Z = 2*Z0*(1-S)/S
        // or a shunt impedance Z = 0.5*Z0*S/(1-S). These are the companion values used
        // when characterizing a component in a through fixture.
        const bool shunt = fmt == Format::TxShuntR || fmt == Format::TxShuntX
                           || fmt == Format::TxShuntAbsZ || fmt == Format::TxShuntL
                           || fmt == Format::TxShuntC;
        const double z0 = referenceImpedance();
        const Complex tz = shunt ? Complex(0.5 * z0, 0.0) * s / (Complex(1, 0) - s)
                                 : Complex(2.0 * z0, 0.0) * (Complex(1, 0) - s) / s;
        switch (fmt) {
        case Format::TxSeriesR:
        case Format::TxShuntR: return tz.real();
        case Format::TxSeriesX:
        case Format::TxShuntX: return tz.imag();
        case Format::TxSeriesAbsZ:
        case Format::TxShuntAbsZ: return std::abs(tz);
        case Format::TxSeriesL:
        case Format::TxShuntL: return tz.imag() / w;
        case Format::TxSeriesC:
        case Format::TxShuntC: return -1.0 / (w * (tz.imag() != 0 ? tz.imag() : 1e-30));
        default: break;
        }
    }
    const Complex z = impedance(s, isS11);
    const Complex y = Complex(1, 0) / z;
    switch (fmt) {
    case Format::R: return z.real();
    case Format::X: return z.imag();
    case Format::AbsZ: return std::abs(z);
    case Format::ZPhase: return std::arg(z) * 180.0 / kPi;
    case Format::Q: return std::abs(z.imag()) / std::max(std::abs(z.real()), 1e-12);
    case Format::L: return z.imag() / w;
    case Format::C: return -1.0 / (w * (z.imag() != 0 ? z.imag() : 1e-30));
    case Format::Rp: return 1.0 / (y.real() != 0 ? y.real() : 1e-30);
    case Format::Xp: return -1.0 / (y.imag() != 0 ? y.imag() : 1e-30);
    case Format::Lp: return -1.0 / (w * (y.imag() != 0 ? y.imag() : 1e-30));
    case Format::Cp: return y.imag() / w;
    case Format::G: return y.real();
    case Format::B: return y.imag();
    case Format::AbsY: return std::abs(y);
    default: return std::numeric_limits<double>::quiet_NaN();
    }
}

Complex channelValue(const SweepPoint &p, int channel)
{
    switch (channel) {
    case 0: return p.s11;
    case 1: return p.s21;
    case 2: return p.s12;
    case 3: return p.s22;
    default: return Complex(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN());
    }
}

QVector<double> traceValues(const QVector<SweepPoint> &data, bool isS11, Format fmt)
{
    return traceValues(data, isS11 ? 0 : 1, fmt);
}

QVector<double> traceValues(const QVector<SweepPoint> &data, int channel, Format fmt)
{
    const bool reflection = channel == 0 || channel == 3;
    if (fmt == Format::Delay)
        return groupDelayForChannel(data, channel);
    QVector<double> out(data.size());
    if (fmt == Format::UPhase) {
        QVector<double> ph;
        ph.reserve(data.size());
        for (const auto &p : data) ph.append(std::arg(channelValue(p, channel)));
        ph = unwrap(ph);
        for (int i = 0; i < ph.size(); ++i) out[i] = ph[i] * 180.0 / kPi;
        return out;
    }
    for (int i = 0; i < data.size(); ++i)
        out[i] = formatValue(fmt, channelValue(data[i], channel), data[i].freqHz, reflection);
    return out;
}

int chartKindForSlot(const QVector<Format> &traceFormats, const QVector<int> &traceCharts, int slot)
{
    bool rect = false, circular = false;
    const qsizetype n = std::min(traceFormats.size(), traceCharts.size());
    for (qsizetype i = 0; i < n; ++i) {
        if (traceCharts[i] != slot)
            continue;
        if (formatDef(traceFormats[i]).circular)
            circular = true;
        else
            rect = true;
    }
    if (rect && circular)
        return 3;
    return circular ? 2 : 1;
}

FormatScaleDefaults scaleDefaultsForFormat(Format f)
{
    switch (f) {
    case Format::LogMag: return {10.0, 0.0, 11.0, false};
    case Format::Phase: return {45.0, 0.0, 6.0, false};
    case Format::UPhase: return {360.0, 0.0, 6.0, false};
    case Format::Delay: return {1e-9, 0.0, 6.0, true};
    case Format::Smith:
    case Format::Polar: return {1.0, 0.0, 0.0, true};
    case Format::Swr: return {0.5, 1.0, 0.0, false};
    case Format::Linear: return {0.125, 0.0, 0.0, true};
    case Format::Real:
    case Format::Imag: return {0.25, 0.0, 6.0, true};
    case Format::R:
    case Format::AbsZ: return {25.0, 0.0, 0.0, true};
    case Format::X: return {25.0, 0.0, 6.0, true};
    case Format::ZPhase: return {22.5, 0.0, 6.0, true};
    case Format::Q: return {5.0, 0.0, 0.0, true};
    case Format::L:
    case Format::Lp: return {1e-8, 0.0, 6.0, true};
    case Format::C:
    case Format::Cp: return {1e-11, 0.0, 6.0, true};
    case Format::Rp: return {50.0, 0.0, 0.0, true};
    case Format::Xp: return {50.0, 0.0, 6.0, true};
    case Format::G:
    case Format::AbsY: return {0.005, 0.0, 0.0, true};
    case Format::B: return {0.005, 0.0, 6.0, true};
    case Format::ReturnLoss: return {5.0, 0.0, 0.0, true};
    case Format::MismatchLoss: return {1.0, 0.0, 0.0, true};
    case Format::S21Gain: return {10.0, 0.0, 11.0, true};
    case Format::TxSeriesR:
    case Format::TxSeriesAbsZ: return {25.0, 0.0, 0.0, true};
    case Format::TxSeriesX: return {25.0, 0.0, 6.0, true};
    case Format::TxSeriesL: return {1e-8, 0.0, 6.0, true};
    case Format::TxSeriesC: return {1e-11, 0.0, 6.0, true};
    case Format::TxShuntR:
    case Format::TxShuntAbsZ: return {50.0, 0.0, 0.0, true};
    case Format::TxShuntX: return {50.0, 0.0, 6.0, true};
    case Format::TxShuntL: return {1e-8, 0.0, 6.0, true};
    case Format::TxShuntC: return {1e-11, 0.0, 6.0, true};
    }
    return {10.0, 0.0, 11.0, false};
}


QVector<SweepPoint> smoothSweep(const QVector<SweepPoint> &data, int width)
{
    width = std::clamp(width, 1, 51);
    if ((width & 1) == 0)
        --width;
    if (width <= 1 || data.size() < 2)
        return data;
    const int half = width / 2;
    QVector<SweepPoint> out = data;
    for (int i = 0; i < data.size(); ++i) {
        const int lo = std::max(0, i - half);
        const int hi = std::min(int(data.size()) - 1, i + half);
        const double count = double(hi - lo + 1);
        Complex s11(0, 0), s21(0, 0), s12(0, 0), s22(0, 0);
        for (int j = lo; j <= hi; ++j) {
            s11 += data[j].s11;
            s21 += data[j].s21;
            s12 += data[j].s12;
            s22 += data[j].s22;
        }
        out[i].s11 = s11 / count;
        out[i].s21 = s21 / count;
        out[i].s12 = s12 / count;
        out[i].s22 = s22 / count;
    }
    return out;
}
