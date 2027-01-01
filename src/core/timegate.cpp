#include "timegate.h"
#include "fft.h"
#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;
// Bound the FFT allocation (spectrum, inverse transform and forward transform copies).
constexpr int kMaxTimeGateFftSize = 1 << 20;
constexpr int kMaxPadFactor = 64;

Complex channelValue(const SweepPoint &point, int channel)
{
    switch (channel) {
    case 0: return point.s11;
    case 1: return point.s21;
    case 2: return point.s12;
    case 3: return point.s22;
    default: return Complex(0.0, 0.0);
    }
}

void setChannelValue(SweepPoint &point, int channel, const Complex &value)
{
    switch (channel) {
    case 0: point.s11 = value; break;
    case 1: point.s21 = value; break;
    case 2: point.s12 = value; break;
    case 3: point.s22 = value; break;
    default: break;
    }
}

bool isFinite(const Complex &value)
{
    return std::isfinite(value.real()) && std::isfinite(value.imag());
}

// Window evaluated at x in [0, 1] across the gate span.
double gateWindow(int window, double x)
{
    x = std::clamp(x, 0.0, 1.0);
    switch (window) {
    case 1: return 0.5 - 0.5 * std::cos(2.0 * kPi * x);
    case 2: return 0.54 - 0.46 * std::cos(2.0 * kPi * x);
    default: return 1.0;
    }
}

struct GateGrid {
    double df = 0;
    int transformSize = 0;
    bool uniform = true;
};

QString prepareGrid(const QVector<SweepPoint> &data, const TimeGateOptions &options, GateGrid &grid)
{
    if (data.size() < 2)
        return QStringLiteral("time gate requires at least two sweep points");
    if (options.channel < 0 || options.channel > 3)
        return QStringLiteral("time gate channel must be 0 (S11), 1 (S21), 2 (S12) or 3 (S22)");
    if (options.padFactor < 1 || options.padFactor > kMaxPadFactor)
        return QStringLiteral("time gate padFactor must be between 1 and 64");
    if (data.size() > kMaxTimeGateFftSize / options.padFactor)
        return QStringLiteral("time gate transform exceeds the supported FFT size");
    const int count = int(data.size());
    grid.transformSize = nextPowerOfTwo(count * options.padFactor);

    const double f0 = data.first().freqHz;
    const double f1 = data.last().freqHz;
    if (!std::isfinite(f0) || !std::isfinite(f1) || !(f1 > f0))
        return QStringLiteral("time gate frequency grid must be finite and increasing");
    const double df = (f1 - f0) / double(count - 1);
    if (!std::isfinite(df) || !(df > 0.0) || !std::isfinite(1.0 / df))
        return QStringLiteral("time gate frequency step is invalid");
    grid.df = df;

    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(data[i].freqHz)
            || (i > 0 && !(data[i].freqHz > data[i - 1].freqHz)))
            return QStringLiteral("time gate frequency grid must be finite and increasing");
        if (!isFinite(channelValue(data[i], options.channel)))
            return QStringLiteral("time gate selected channel contains a non-finite value");
        // Limit displacement, not just local spacing: even a slow change in
        // density can put multiple measured points into the same FFT bin.
        const double offset = std::abs(data[i].freqHz - (f0 + double(i) * df));
        if (offset > 0.25 * df)
            return QStringLiteral("time gate requires an evenly spaced sweep without frequency gaps (maximum deviation: 1/4 step)");
        if (offset > 1e-9 * df)
            grid.uniform = false;
    }
    return {};
}

QVector<Complex> gateSpectrum(const QVector<SweepPoint> &data, int channel, const GateGrid &grid)
{
    // The displacement bound guarantees that the adjacent sample brackets
    // each target frequency. The measured endpoints are already on the grid.
    const int count = int(data.size());
    const double f0 = data.first().freqHz;
    QVector<Complex> spectrum(grid.transformSize, Complex(0.0, 0.0));
    for (int i = 0; i < count; ++i) {
        const Complex measured = channelValue(data[i], channel);
        spectrum[i] = measured;
        if (!grid.uniform && i > 0 && i + 1 < count) {
            const double delta = (f0 + double(i) * grid.df) - data[i].freqHz;
            const int neighbour = i + (delta < 0 ? -1 : 1);
            const double t = delta / (data[neighbour].freqHz - data[i].freqHz);
            spectrum[i] += (channelValue(data[neighbour], channel) - measured) * t;
        }
    }
    return spectrum;
}

} // namespace

TimeGatePreview timeGatePreview(const QVector<SweepPoint> &data, const TimeGateOptions &options)
{
    TimeGatePreview preview;
    GateGrid grid;
    preview.error = prepareGrid(data, options, grid);
    if (!preview.error.isEmpty())
        return preview;
    const auto response = fft(gateSpectrum(data, options.channel, grid), true);
    if (response.size() != grid.transformSize) {
        preview.error = QStringLiteral("time gate inverse FFT failed");
        return preview;
    }
    preview.magnitude.reserve(grid.transformSize);
    for (const Complex &v : response) {
        const double magnitude = std::abs(v);
        if (!std::isfinite(magnitude)) {
            preview.magnitude.clear();
            preview.error = QStringLiteral("time gate produced a non-finite result");
            return preview;
        }
        preview.magnitude.append(magnitude);
    }
    preview.periodSeconds = 1.0 / grid.df;
    preview.resampled = !grid.uniform;
    return preview;
}

double timeGatePassWeight(double delaySeconds, double periodSeconds, const TimeGateOptions &options)
{
    const double span = options.stopSeconds - options.startSeconds;
    if (span >= periodSeconds * (1.0 - 1e-12))
        return 1.0;
    double u = std::fmod(delaySeconds - options.startSeconds, periodSeconds);
    if (u < 0.0)
        u += periodSeconds;
    return u < span ? gateWindow(options.window, u / span) : 0.0;
}

TimeGateResult applyTimeGate(const QVector<SweepPoint> &data, const TimeGateOptions &options)
{
    TimeGateResult result;
    if (!options.enabled) {
        result.ok = true;
        result.data = data;
        return result;
    }

    auto fail = [&result](const QString &message) {
        result.ok = false;
        result.data.clear();
        result.error = message;
        return result;
    };
    if (options.window < 0 || options.window > 2)
        return fail(QStringLiteral("time gate window must be 0 (rectangular), 1 (Hann) or 2 (Hamming)"));
    if (!std::isfinite(options.startSeconds) || !std::isfinite(options.stopSeconds))
        return fail(QStringLiteral("time gate start and stop must be finite"));
    if (!(options.stopSeconds > options.startSeconds))
        return fail(QStringLiteral("time gate stop must be greater than start"));
    const double span = options.stopSeconds - options.startSeconds;
    if (!std::isfinite(span))
        return fail(QStringLiteral("time gate span is not finite"));

    GateGrid grid;
    const QString error = prepareGrid(data, options, grid);
    if (!error.isEmpty())
        return fail(error);
    const auto [df, transformSize, uniform] = grid;
    const int count = int(data.size());
    const double f0 = data.first().freqHz;
    const double period = 1.0 / df;
    result.bandwidthHz = data.last().freqHz - f0;
    result.periodSeconds = period;
    if (span >= period * (1.0 - 1e-12)) {
        result.data = data;
        if (options.bandStop) {
            for (int i = 0; i < count; ++i)
                setChannelValue(result.data[i], options.channel, Complex(0.0, 0.0));
        }
        result.ok = true;
        return result;
    }

    result.resampled = !uniform;
    const QVector<Complex> spectrum = gateSpectrum(data, options.channel, grid);
    QVector<Complex> response = fft(spectrum, true);
    if (response.size() != transformSize)
        return fail(QStringLiteral("time gate inverse FFT failed"));

    for (int n = 0; n < transformSize; ++n) {
        const double t = double(n) * period / double(transformSize);
        response[n] *= timeGatePassWeight(t, period, options);
    }

    const QVector<Complex> gated = fft(response, false);
    if (gated.size() != transformSize)
        return fail(QStringLiteral("time gate forward FFT failed"));

    result.data = data;
    for (int i = 0; i < count; ++i) {
        const Complex measured = channelValue(data[i], options.channel);
        Complex pass = gated[i];
        if (!uniform && i > 0 && i + 1 < count) {
            const double offset = (data[i].freqHz - (f0 + double(i) * df)) / df;
            const int neighbour = i + (offset < 0 ? -1 : 1);
            pass += (gated[neighbour] - gated[i]) * std::abs(offset);
            const Complex restored = spectrum[i] + (spectrum[neighbour] - spectrum[i]) * std::abs(offset);
            result.maxInterpolationError = std::max(result.maxInterpolationError,
                                                     std::abs(restored - measured));
        }
        // Complement on the original grid, not on a twice-interpolated copy.
        const Complex value = options.bandStop ? measured - pass : pass;
        if (!isFinite(value))
            return fail(QStringLiteral("time gate produced a non-finite result"));
        setChannelValue(result.data[i], options.channel, value);
    }
    result.ok = true;
    return result;
}
