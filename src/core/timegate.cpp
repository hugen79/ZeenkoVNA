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

} // namespace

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

    const int count = int(data.size());
    if (count < 2)
        return fail(QStringLiteral("time gate requires at least two sweep points"));
    if (options.channel < 0 || options.channel > 3)
        return fail(QStringLiteral("time gate channel must be 0 (S11), 1 (S21), 2 (S12) or 3 (S22)"));
    if (options.window < 0 || options.window > 2)
        return fail(QStringLiteral("time gate window must be 0 (rectangular), 1 (Hann) or 2 (Hamming)"));
    if (options.padFactor < 1 || options.padFactor > kMaxPadFactor)
        return fail(QStringLiteral("time gate padFactor must be between 1 and 64"));
    if (!std::isfinite(options.startSeconds) || !std::isfinite(options.stopSeconds))
        return fail(QStringLiteral("time gate start and stop must be finite"));
    if (!(options.stopSeconds > options.startSeconds))
        return fail(QStringLiteral("time gate stop must be greater than start"));
    const double span = options.stopSeconds - options.startSeconds;
    if (!std::isfinite(span))
        return fail(QStringLiteral("time gate span is not finite"));

    const double f0 = data.first().freqHz;
    const double f1 = data.last().freqHz;
    if (!std::isfinite(f0) || !std::isfinite(f1) || !(f1 > f0))
        return fail(QStringLiteral("time gate frequency grid must be finite and increasing"));
    const double df = (f1 - f0) / double(count - 1);
    if (!std::isfinite(df) || !(df > 0.0) || !std::isfinite(1.0 / df))
        return fail(QStringLiteral("time gate frequency step is invalid"));

    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(data[i].freqHz)
            || (i > 0 && !(data[i].freqHz > data[i - 1].freqHz)))
            return fail(QStringLiteral("time gate frequency grid must be finite and increasing"));
        if (!isFinite(channelValue(data[i], options.channel)))
            return fail(QStringLiteral("time gate selected channel contains a non-finite value"));
    }

    const long long required = static_cast<long long>(count) * options.padFactor;
    if (required > kMaxTimeGateFftSize)
        return fail(QStringLiteral("time gate transform exceeds the supported FFT size"));
    const int transformSize = nextPowerOfTwo(int(required));
    if (transformSize <= 0 || transformSize > kMaxTimeGateFftSize)
        return fail(QStringLiteral("time gate transform exceeds the supported FFT size"));

    const double period = 1.0 / df;
    const bool fullGate = span >= period * (1.0 - 1e-12);
    if (fullGate) {
        result.data = data;
        if (options.bandStop) {
            for (int i = 0; i < count; ++i)
                setChannelValue(result.data[i], options.channel, Complex(0.0, 0.0));
        }
        result.ok = true;
        return result;
    }

    // A truly uniform sweep needs no resampling and keeps its exact sample values.
    const double tolerance = std::max(
        1e-9 * std::max(1.0, std::max(std::abs(f0), std::abs(f1))), 1e-12 * df);
    bool uniform = true;
    for (int i = 1; i + 1 < count; ++i) {
        const double expected = f0 + double(i) * df;
        if (!std::isfinite(expected) || std::abs(data[i].freqHz - expected) > tolerance) {
            uniform = false;
            break;
        }
    }

    QVector<Complex> samples(count);
    if (uniform) {
        for (int i = 0; i < count; ++i)
            samples[i] = channelValue(data[i], options.channel);
    } else {
        // Linear interpolation from the measured (non-uniform) grid onto f0 + i*df.
        int lower = 0;
        for (int i = 0; i < count; ++i) {
            const double f = f0 + double(i) * df;
            while (lower + 2 < count && data[lower + 1].freqHz < f)
                ++lower;
            const double fa = data[lower].freqHz;
            const double fb = data[lower + 1].freqHz;
            const double t = (fb > fa) ? std::clamp((f - fa) / (fb - fa), 0.0, 1.0) : 0.0;
            const Complex a = channelValue(data[lower], options.channel);
            const Complex b = channelValue(data[lower + 1], options.channel);
            samples[i] = a + (b - a) * t;
        }
    }

    // Zero-pad the baseband spectrum and move into the delay domain.
    QVector<Complex> spectrum(transformSize, Complex(0.0, 0.0));
    for (int i = 0; i < count; ++i)
        spectrum[i] = samples[i];
    QVector<Complex> response = fft(spectrum, true);
    if (response.size() != transformSize)
        return fail(QStringLiteral("time gate inverse FFT failed"));

    for (int n = 0; n < transformSize; ++n) {
        const double t = double(n) * period / double(transformSize);
        double u = std::fmod(t - options.startSeconds, period);
        if (u < 0.0)
            u += period;
        double pass = 0.0;
        if (u < span)
            pass = gateWindow(options.window, u / span);
        const double gain = options.bandStop ? (1.0 - pass) : pass;
        response[n] *= gain;
    }

    const QVector<Complex> gated = fft(response, false);
    if (gated.size() != transformSize)
        return fail(QStringLiteral("time gate forward FFT failed"));

    QVector<Complex> gatedUniform(count);
    for (int i = 0; i < count; ++i)
        gatedUniform[i] = gated[i];

    result.data = data;
    if (uniform) {
        for (int i = 0; i < count; ++i)
            setChannelValue(result.data[i], options.channel, gatedUniform[i]);
    } else {
        // Interpolate the gated uniform response back onto the original frequencies.
        int lower = 0;
        for (int i = 0; i < count; ++i) {
            const double f = data[i].freqHz;
            while (lower + 2 < count && (f0 + double(lower + 1) * df) < f)
                ++lower;
            const double fa = f0 + double(lower) * df;
            const double fb = f0 + double(lower + 1) * df;
            const double t = (fb > fa) ? std::clamp((f - fa) / (fb - fa), 0.0, 1.0) : 0.0;
            const Complex value = gatedUniform[lower]
                                  + (gatedUniform[lower + 1] - gatedUniform[lower]) * t;
            setChannelValue(result.data[i], options.channel, value);
        }
    }
    result.ok = true;
    return result;
}
