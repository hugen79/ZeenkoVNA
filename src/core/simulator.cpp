#include "simulator.h"
#include <utility>
#include "nanovna.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

constexpr double kZ0 = 50.0;
constexpr double kPi = 3.14159265358979323846;

Complex gammaOf(const Complex &z)
{
    return (z - kZ0) / (z + kZ0);
}

struct SP { Complex s11, s21, s12, s22; };

// True S11/S21 of the simulated device under test (ported from WebVNA mock.ts).
SP dutS(Dut dut, double f)
{
    const double w = 2.0 * kPi * f;
    switch (dut) {
    case Dut::Open:  return {Complex(1.0, 0.0), Complex(0.0, 0.0)};
    case Dut::Short: return {Complex(-1.0, 0.0), Complex(0.0, 0.0)};
    case Dut::Load:
    case Dut::Isolation: return {Complex(0.0, 0.0), Complex(0.0, 0.0)};
    case Dut::Thru:  return {Complex(0.0, 0.0), Complex(1.0, 0.0)};
    case Dut::Filter: {
        // 3rd-order-ish bandpass, 145 MHz centre, ~12 MHz bandwidth, 1.5 dB loss.
        const double f0 = 145e6, bw = 12e6;
        const double x = (f / f0 - f0 / f) * (f0 / bw);
        const Complex h = Complex(0.84, 0.0) / Complex(1.0 - 2.0 * x * x, 2.0 * x - x * x * x);
        const Complex s11 = 0.97 * std::sqrt(Complex(1.0, 0.0) - h * h);
        return {s11, h * std::exp(Complex(0.0, -w * 6e-9))};
    }
    case Dut::Crystal: {
        // Series crystal in a 50 Ω through fixture: Rm 20 Ω, Lm 10 mH, fs ≈10 MHz, Cp 4 pF.
        const double Rm = 20.0, Lm = 0.01;
        const double Cm = 1.0 / (std::pow(2.0 * kPi * 10e6, 2.0) * Lm);
        const double Cp = 4e-12;
        const Complex zm(Rm, w * Lm - 1.0 / (w * Cm));
        const Complex zp(0.0, -1.0 / (w * Cp));
        const Complex z = zm * zp / (zm + zp);
        return {z / (z + Complex(2.0 * kZ0, 0.0)), Complex(2.0 * kZ0, 0.0) / (z + Complex(2.0 * kZ0, 0.0))};
    }
    case Dut::Cable: {
        // 3 m of RG-58 (VF 0.66), open at the far end, ~0.1 dB/m/−100 MHz).
        const double len = 3.0, vf = 0.66;
        const double loss = 0.0115 * std::sqrt(f / 100e6) * len;
        const double t = (2.0 * w * len) / (3e8 * vf);
        return {std::polar(std::pow(10.0, (-2.0 * loss) / 20.0), -t),
                std::polar(std::pow(10.0, -loss / 20.0), -t / 2.0)};
    }
    case Dut::Rlc: {
        // 33 Ω + 120 nH + 47 pF series to ground.
        const Complex z(33.0, w * 120e-9 - 1.0 / (w * 47e-12));
        return {gammaOf(z), Complex(0.0, 0.0)};
    }
    default: { // antenna
        const double f0 = 435e6, R = 38.0, Q = 14.0;
        const double x = R * Q * (f / f0 - f0 / f);
        return {gammaOf(Complex(R, x)), Complex(0.0, 0.0)};
    }
    }
}

// Synthetic fixture terms keep the two-port demo suitable for a full SOLT run.
SP twoPortDemo(Dut dut, double hz)
{
    SP truth;
    switch (dut) {
    case Dut::Open: truth.s11 = 1.0; break;
    case Dut::Short: truth.s11 = -1.0; break;
    case Dut::Open2: truth.s22 = 1.0; break;
    case Dut::Short2: truth.s22 = -1.0; break;
    case Dut::Load:
    case Dut::Load2:
    case Dut::Isolation: break;
    case Dut::Thru: truth.s21 = truth.s12 = 1.0; break;
    default: {
        const auto sigmoid = [](double x) { return 1.0 / (1.0 + std::exp(-x)); };
        const double pass = sigmoid((hz - 1.75e9) / 60e6) * sigmoid((2.65e9 - hz) / 60e6);
        const double phase = -2 * kPi * hz * 1.55e-9;
        truth.s21 = std::polar(0.006 + 0.94 * pass, phase);
        truth.s12 = truth.s21 * Complex(0.985, -0.04);
        truth.s11 = std::polar(0.86 - 0.72 * pass, -phase / 3);
        truth.s22 = truth.s11 * std::polar(0.92, 0.35);
        break;
    }
    }
    const auto measure = [](Complex reflection, Complex farReflection, Complex transmission,
                            Complex reverseTransmission, Complex directivity, Complex sourceMatch,
                            Complex reflectionTracking, Complex loadMatch, Complex tracking, Complex isolation) {
        const Complex one{1.0, 0.0};
        const Complex coupled = transmission * reverseTransmission;
        const Complex effective = reflection + loadMatch * coupled / (one - loadMatch * farReflection);
        const Complex denominator = (one - sourceMatch * reflection) * (one - loadMatch * farReflection)
            - sourceMatch * loadMatch * coupled;
        return std::pair{directivity + reflectionTracking * effective / (one - sourceMatch * effective),
                         isolation + tracking * transmission / denominator};
    };
    const auto [s11, s21] = measure(truth.s11, truth.s22, truth.s21, truth.s12, {0.02, 0.012},
                                    {0.035, -0.045}, {0.92, 0.20}, {0.030, -0.020}, {0.975, -0.08}, {0.0007, 0.0004});
    const auto [s22, s12] = measure(truth.s22, truth.s11, truth.s12, truth.s21, {0.016, -0.01},
                                    {0.040, -0.030}, {0.90, 0.24}, {0.028, -0.018}, {0.968, -0.10}, {0.0006, -0.0005});
    return {s11, s21, s12, s22};
}

SP fileS(const QVector<SweepPoint> &d, double f)
{
    if (d.isEmpty())
        return {Complex(0, 0), Complex(0, 0)};
    if (f <= d.first().freqHz)
        return {d.first().s11, d.first().s21, d.first().s12, d.first().s22};
    if (f >= d.last().freqHz)
        return {d.last().s11, d.last().s21, d.last().s12, d.last().s22};
    int lo = 0, hi = d.size() - 1;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (d[mid].freqHz <= f) lo = mid; else hi = mid;
    }
    const double den = d[hi].freqHz - d[lo].freqHz;
    const double t = (den != 0) ? (f - d[lo].freqHz) / den : 0.0;
    const auto mix = [t](Complex a, Complex b) { return a + (b - a) * t; };
    return {mix(d[lo].s11, d[hi].s11), mix(d[lo].s21, d[hi].s21),
            mix(d[lo].s12, d[hi].s12), mix(d[lo].s22, d[hi].s22)};
}

} // namespace

const QVector<DutDef> &dutDefs()
{
    static const QVector<DutDef> defs = {
        {Dut::Antenna, QStringLiteral("Antenna")},
        {Dut::Filter, QStringLiteral("Filter")},
        {Dut::Crystal, QStringLiteral("Crystal")},
        {Dut::Cable, QStringLiteral("Cable")},
        {Dut::Rlc, QStringLiteral("RLC")},
        {Dut::Open, QStringLiteral("Open")},
        {Dut::Short, QStringLiteral("Short")},
        {Dut::Load, QStringLiteral("Load")},
        {Dut::Thru, QStringLiteral("Thru")},
        {Dut::Isolation, QStringLiteral("Isolation")},
        {Dut::File, QStringLiteral("Imported file")},
    };
    return defs;
}

SimulatorVna::SimulatorVna(bool twoPort)
    : m_twoPort(twoPort)
{
    m_kind = VnaKind::Simulator;
    m_info.model = m_twoPort ? QStringLiteral("LibreVNA demo") : QStringLiteral("Simulator");
    m_info.fwMajor = 2;
    m_info.fwMinor = 2;
    m_info.maxPoints = 1001;
    m_info.minHz = 10e3;
    m_info.maxHz = 6.3e9;
    m_info.binary = true;
}

void SimulatorVna::setDut(Dut d)
{
    m_dut = d;
    updateMaxPoints();
}

void SimulatorVna::setFileData(const QVector<SweepPoint> &data, bool reverseAvailable)
{
    m_fileData = data;
    m_fileHasReverse = reverseAvailable;
    updateMaxPoints();
}

// A Touchstone replay can carry more than the simulator's default 1001 points. Let the imported
// file keep its native sample count (up to the UI-wide 65535-point ceiling) so >1001-point files
// are not silently interpolated to 1001 points.
void SimulatorVna::updateMaxPoints()
{
    int maxPoints = 1001;
    if (m_dut == Dut::File && m_fileData.size() > maxPoints)
        maxPoints = std::min<int>(65535, int(m_fileData.size()));
    m_info.maxPoints = maxPoints;
}

bool SimulatorVna::open(const QString &, QString *error)
{
    Q_UNUSED(error);
    m_open = true;
    m_dropped = false;
    m_sweepCount = 0;
    // ZEENKOVNA_SIM_DROP_AFTER=N: pretend the cable is pulled after N sweeps (tests the disconnect path).
    m_dropAfter = qEnvironmentVariableIsSet("ZEENKOVNA_SIM_DROP_AFTER") ? qEnvironmentVariableIntValue("ZEENKOVNA_SIM_DROP_AFTER")
                                                                  : -1;
    // ZEENKOVNA_SIM_ROUND_HZ=1 makes the simulator round start/step to whole Hz like the LiteVNA
    // driver, so segmented join/rounding regressions can be exercised without that hardware.
    m_roundHz = qEnvironmentVariableIsSet("ZEENKOVNA_SIM_ROUND_HZ");
    return true;
}

void SimulatorVna::close() { m_open = false; }
bool SimulatorVna::isOpen() const { return m_open && !m_dropped; }
const DeviceInfo &SimulatorVna::info() const { return m_info; }

QVector<SweepPoint> SimulatorVna::sweep(double startHz, double stopHz, int points, QString *error)
{
    if (m_dropAfter >= 0 && ++m_sweepCount > m_dropAfter) {
        m_dropped = true;
        // Same shape as the LiteVNA driver on a pulled cable: no data, and an error saying so.
        if (error)
            *error = QStringLiteral("no data from the device (cable unplugged?)");
        return {};
    }
    Q_UNUSED(error);
    const bool fileMode = m_dut == Dut::File && !m_fileData.isEmpty();
    if (fileMode && points == m_fileData.size()
        && std::abs(startHz - m_fileData.first().freqHz) <= 1.0
        && std::abs(stopHz - m_fileData.last().freqHz) <= 1.0) {
        m_stats.records += m_fileData.size();
        m_stats.lastSweepMs = 1.0 + 0.02 * points;
        return m_fileData;
    }
    const int n = std::clamp(points, 2, m_info.maxPoints);
    QVector<SweepPoint> out;
    out.reserve(n);
    const double startF = m_roundHz ? double(std::llround(startHz)) : startHz;
    const double stopF = m_roundHz ? double(std::llround(stopHz)) : stopHz;
    const double step = (n > 1)
        ? (m_roundHz ? double(std::llround((stopF - startF) / (n - 1))) : (stopF - startF) / (n - 1))
        : 0.0;
    // Effective S-parameter noise, matching WebVNA's fwd/rev ratio noise model.
    const double noiseAmp = (30.0 / std::sqrt(double(std::max(1, m_average)))) / 2e5;
    for (int i = 0; i < n; ++i) {
        const double f = startF + i * step;
        const double ph = -2.0 * kPi * f * 1.2e-9;
        const SP d = fileMode ? fileS(m_fileData, f) : m_twoPort ? twoPortDemo(m_dut, f) : dutS(m_dut, f);
        if (fileMode || m_twoPort) {
            // An imported Touchstone file is already a finished measurement: play it back verbatim.
            // Running it through the uncalibrated fixture model (and its noise) made the simulated
            // trace differ from the reference overlay of the same file.
            out.append(SweepPoint{f, d.s11, d.s21, d.s12, d.s22});
            continue;
        }

        // Uncalibrated measurement: fixed directivity/match/tracking error model.
        const Complex e00 = std::polar(0.06, ph * 0.3 + 1.0);
        const Complex e11 = std::polar(0.08, ph * 0.5);
        const Complex T = std::polar(0.85, ph);
        const Complex m = e00 + T * d.s11 / (Complex(1.0, 0.0) - e11 * d.s11);
        const Complex thru = std::polar(0.7, ph * 1.4);
        const Complex leak = std::polar(0.001, ph);
        const Complex s21 = thru * d.s21 + leak;

        auto n = [&]() { return (double(std::rand()) / RAND_MAX - 0.5) * noiseAmp; };
        SweepPoint p;
        p.freqHz = f;
        p.s11 = Complex(m.real() + n(), m.imag() + n());
        p.s21 = Complex(s21.real() + n(), s21.imag() + n());
        out << p;
    }
    m_stats.records += out.size();
    m_stats.lastSweepMs = 1.0 + 0.02 * double(points);  // plausible link time for the stats readout
    return out;
}

QString SimulatorVna::readSerial()
{
    return QStringLiteral("5im00000-00000000-00000001");
}

void SimulatorVna::setAverage(int n) { m_average = std::max(1, n); }
QVector<int> SimulatorVna::ifBandwidthChoices() const
{
    QVector<int> out;
    for (const IfbwChoice &c : ifbwChoices(16000))
        out.append(c.hz);
    return out;
}
void SimulatorVna::pause() {}
void SimulatorVna::resume() {}
double SimulatorVna::readVbat() { return 4.012; }

bool SimulatorVna::screenshot(Screenshot *shot, QString *error)
{
    Q_UNUSED(error);
    const int w = 160, h = 120;
    shot->width = w;
    shot->height = h;
    shot->rgb.resize(w * h * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int i = (y * w + x) * 3;
            shot->rgb[i] = char(x * 255 / w);
            shot->rgb[i + 1] = char(y * 255 / h);
            shot->rgb[i + 2] = 120;
            if (x < 2 || y < 2 || x >= w - 2 || y >= h - 2)
                shot->rgb[i] = shot->rgb[i + 1] = shot->rgb[i + 2] = 0;
        }
    }
    return true;
}

bool SimulatorVna::setClock(qint64 unixSeconds, QString *error)
{
    Q_UNUSED(error);
    m_clock = unixSeconds;
    return true;
}
