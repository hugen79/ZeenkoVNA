#include "tdr.h"
#include "formats.h"
#include "fft.h"
#include <algorithm>
#include <cmath>
#include <new>
#include <stdexcept>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kC = 299792458.0;

// Zeroth-order modified Bessel function of the first kind (power series, enough for a window).
double besselI0(double x)
{
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 64; ++k) {
        term *= q / (double(k) * double(k));
        sum += term;
        if (term < 1e-16 * sum)
            break;
    }
    return sum;
}

// Window evaluated at x in [0, 1]. x = 0 is the centre of the window (or DC for a
// half-window), x = 1 is its edge. Ka6/Ka13 preserve the original "Normal"/"Maximum"
// choices; the additional windows match the common TDR spectra.
double windowAt(int type, double x)
{
    x = std::clamp(x, 0.0, 1.0);
    if (type == 0)
        return 1.0;
    if (type == 1)
        return besselI0(6.0 * std::sqrt(std::max(0.0, 1.0 - x * x))) / besselI0(6.0);
    if (type == 2)
        return besselI0(13.0 * std::sqrt(std::max(0.0, 1.0 - x * x))) / besselI0(13.0);
    const double a = kPi * (1.0 - x);
    switch (type) {
    case 3:  // Hann
        return 0.5 - 0.5 * std::cos(a);
    case 4:  // Hamming
        return 0.54 - 0.46 * std::cos(a);
    case 5:  // Blackman
        return 0.42 - 0.5 * std::cos(a) + 0.08 * std::cos(2.0 * a);
    case 6:  // Blackman-Harris
        return 0.35875 - 0.48829 * std::cos(a) + 0.14128 * std::cos(2.0 * a)
               - 0.01168 * std::cos(3.0 * a);
    default:
        return 1.0;
    }
}

QVector<double> windowCoefficients(int type, int count, bool centred)
{
    QVector<double> w(count, 1.0);
    if (count <= 1)
        return w;
    if (centred) {
        const double half = (count - 1) / 2.0;
        for (int i = 0; i < count; ++i)
            w[i] = windowAt(type, std::abs(i - half) / std::max(1e-12, half));
    } else {
        for (int i = 0; i < count; ++i)
            w[i] = windowAt(type, double(i) / double(count - 1));
    }
    return w;
}

// Linear extrapolation of the first few real samples back to DC, forced real.
Complex extrapolatedDC(const QVector<Complex> &values, double firstBin)
{
    if (values.isEmpty())
        return Complex(0.0, 0.0);
    const int take = std::min(5, int(values.size()));
    if (take < 2)
        return Complex(std::clamp(values.first().real(), -1.0, 1.0), 0.0);
    double sumX = 0, sumY = 0, sumXY = 0, sumXX = 0;
    for (int i = 0; i < take; ++i) {
        const double x = double(i), y = values[i].real();
        sumX += x; sumY += y; sumXY += x * y; sumXX += x * x;
    }
    const double n = double(take);
    const double denom = n * sumXX - sumX * sumX;
    if (std::abs(denom) < 1e-12)
        return Complex(std::clamp(values.first().real(), -1.0, 1.0), 0.0);
    const double slope = (n * sumXY - sumX * sumY) / denom;
    const double intercept = (sumY - slope * sumX) / n;
    const double dc = intercept - firstBin * slope;
    return Complex(std::clamp(dc, -1.0, 1.0), 0.0);
}

// Shift a uniformly sampled complex sweep from (i + offset)*df to i*df.
// In signed delay bins, remove the starting-frequency phase of each echo.
// Linear interpolation of the complex samples would strongly attenuate echoes
// near the half-period, even on an otherwise perfect sweep. Zero padding keeps
// the two measured band edges apart; use only harmonics in the measured band.
QVector<Complex> harmonicSamples(const QVector<Complex> &values, double offset)
{
    const int count = int(values.size());
    const int size = nextPowerOfTwo(2 * count);
    QVector<Complex> spectrum(size, Complex(0.0, 0.0));
    std::copy(values.cbegin(), values.cend(), spectrum.begin());
    QVector<Complex> delays = fft(spectrum, true);
    for (int i = 0; i < size; ++i) {
        const int bin = i < size / 2 ? i : i - size;
        delays[i] *= std::polar(1.0, 2.0 * kPi * offset * double(bin) / double(size));
    }
    auto shifted = fft(delays);
    shifted.resize(count);
    return shifted;
}

// Bound all FFT-dependent allocations, including the output points and temporary FFT copy.
constexpr int kMaxTdrFftSize = 1 << 20;
} // namespace

TdrResult computeTdrResult(const QVector<SweepPoint> &data, const TdrOptions &opts)
{
    TdrResult result;
    if (data.size() < 4)
        return result;
    if (data.size() > kMaxTdrFftSize) {
        result.status = TdrStatus::ResourceLimit;
        return result;
    }
    const int n = int(data.size());
    const double f0 = data.first().freqHz;
    const double f1 = data.last().freqHz;
    const double df = (f1 - f0) / (n - 1);
    if (!std::isfinite(f0) || !std::isfinite(f1) || f0 < 0 || !std::isfinite(df)
        || !(df > 0) || !std::isfinite(1.0 / df) || !(f1 > f0) || !std::isfinite(opts.vf))
        return result;

    for (int i = 0; i < n; ++i) {
        const Complex value = channelValue(data[i], opts.channel);
        if (!std::isfinite(data[i].freqHz) || (i && data[i].freqHz <= data[i - 1].freqHz)
            || !std::isfinite(value.real()) || !std::isfinite(value.imag()))
            return result;
    }

    const int pad = std::clamp(opts.padFactor, 1, 16);
    const bool lowpass = (opts.mode == 0 || opts.mode == 1);
    const double firstBin = lowpass ? f0 / df : 0.0;
    // Before converting to an integer, enforce the allocation limit even for
    // high-start sweeps that would need many missing low-frequency bins.
    if (!std::isfinite(firstBin) || firstBin > kMaxTdrFftSize) {
        result.status = TdrStatus::ResourceLimit;
        return result;
    }
    constexpr double binTolerance = 1e-9;
    const int harmonicCount = n + int(std::floor(firstBin + binTolerance));
    const int required = harmonicCount * 2 * pad;
    if (required > kMaxTdrFftSize) {
        result.status = TdrStatus::ResourceLimit;
        return result;
    }
    if (lowpass) {
        // DC is the only bin we can estimate. Never invent the missing band
        // of a high-start sweep or apply a uniform delay shift to a sparse grid.
        if (firstBin > 1.0 + binTolerance) {
            result.status = TdrStatus::UnsupportedGrid;
            return result;
        }
        for (int i = 1; i + 1 < n; ++i) {
            if (std::abs(data[i].freqHz - (f0 + i * df)) > 1e-3 * df) {
                result.status = TdrStatus::UnsupportedGrid;
                return result;
            }
        }
    }
    const int size = nextPowerOfTwo(required);
    if (size <= 0 || size > kMaxTdrFftSize) {
        result.status = TdrStatus::ResourceLimit;
        return result;
    }

    try {

    // Resample the selected reflection parameter onto a uniform frequency grid (handles log / non-uniform sweeps).
    QVector<Complex> g(n);
    for (int i = 0; i < n; ++i) {
        const double f = f0 + i * df;
        int lo = 0, hi = n - 1;
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            if (data[mid].freqHz <= f) lo = mid; else hi = mid;
        }
        const double fden = data[hi].freqHz - data[lo].freqHz;
        const double t = (fden != 0) ? (f - data[lo].freqHz) / fden : 0.0;
        const Complex a = channelValue(data[lo], opts.channel);
        const Complex b = channelValue(data[hi], opts.channel);
        g[i] = a + (b - a) * t;
    }

    const double v = kC * std::clamp(opts.vf, 0.0, 1.0);

    if (lowpass) {
        // Keep only true harmonics up to the last measured frequency. The
        // fractional shift must not implicitly extrapolate the DC point.
        QVector<Complex> oneSided;
        if (f0 == 0.0) {
            oneSided = g;
            oneSided[0] = Complex(g.first().real(), 0.0);
        } else {
            const Complex dc = opts.extrapolateDC ? extrapolatedDC(g, firstBin) : Complex(0.0, 0.0);
            if (harmonicCount == n + 1) {
                oneSided = g;
                oneSided.prepend(dc);
            } else {
                oneSided = harmonicSamples(g, firstBin);
                oneSided[0] = dc;
            }
        }

        const QVector<double> win = windowCoefficients(opts.window, harmonicCount, false);
        double windowSum = 0.0;
        for (int k = 0; k < harmonicCount; ++k) {
            oneSided[k] *= win[k];
            windowSum += win[k];
        }
        // Apply the window's coherent gain to the impulse amplitude. The step response has
        // its own normalization below (the unscaled samples sum to DC), so only the impulse
        // peak and the discontinuity magnitude need this correction.
        const double coherentGain = (harmonicCount > 0 && windowSum > 0.0)
                                        ? windowSum / double(harmonicCount) : 1.0;

        QVector<Complex> spectrum(size, Complex(0.0, 0.0));
        spectrum[0] = Complex(oneSided[0].real(), 0.0);
        for (int k = 1; k < harmonicCount && k < size / 2; ++k) {
            spectrum[k] = oneSided[k];
            spectrum[size - k] = std::conj(oneSided[k]);
        }

        const QVector<Complex> td = fft(spectrum, true);
        const double dt = 1.0 / (double(size) * df);
        // The zero-padded FFT uses a longer inverse transform but the same frequency span.
        // Rescale to the original 2*harmonicCount DFT so the impulse amplitude is preserved.
        const double scale = double(size) / double(2 * harmonicCount);
        result.points.reserve(size);
        result.zeroIndex = size / 2;
        double cum = 0.0;
        for (int i = 0; i < size; ++i) {
            const int k = (i + size / 2) % size;
            const Complex raw = td[k];
            const Complex h = raw * scale / coherentGain;
            const double t = (double(i) - double(size / 2)) * dt;
            TdrPoint p;
            p.t = t;
            p.dist = v * t / 2.0;
            p.impulse = std::abs(h.real());
            if (opts.mode == 1) {
                // The step is the running sum of the impulse response. The unscaled IFFT
                // samples sum to the DC reflection; scaling them like the zero-padded
                // impulse peak would make the step settle at the wrong value.
                cum += raw.real();
                p.value = cum;
            } else {
                p.value = h.real();
            }
            result.points << p;
        }
        result.bandwidth = (harmonicCount - 1) * df;
    } else {
        const QVector<double> win = windowCoefficients(opts.window, n, true);
        double windowSum = 0.0;
        for (int i = 0; i < n; ++i) {
            g[i] *= win[i];
            windowSum += win[i];
        }
        const double coherentGain = (n > 0 && windowSum > 0.0) ? windowSum / double(n) : 1.0;
        QVector<Complex> spectrum(size, Complex(0.0, 0.0));
        for (int i = 0; i < n; ++i)
            spectrum[i] = g[i];
        const QVector<Complex> td = fft(spectrum, true);
        const double dt = 1.0 / (double(size) * df);
        const double gain = double(size) / double(n);
        result.points.reserve(size);
        result.zeroIndex = 0;
        for (int i = 0; i < size; ++i) {
            const Complex h = td[i] * gain / coherentGain;
            TdrPoint p;
            p.t = double(i) * dt;
            p.dist = v * p.t / 2.0;
            p.value = std::abs(h);
            p.impulse = p.value;
            result.points << p;
        }
        result.bandwidth = f1 - f0;
    }

    result.df = df;
    if (result.bandwidth > 0)
        result.resolution = v / (2.0 * result.bandwidth);
    if (!result.points.isEmpty())
        result.maxDistance = result.points.last().dist;

    // Band-pass displays a full period, so the source-plane peak also wraps into its
    // final main lobe. Exclude that ambiguous boundary region in physical time, not
    // a fixed number of bins (which changes with zero padding). Preserve the rest of
    // the full positive range, including echoes beyond the half-period.
    // This remains a candidate search, not fault identification: sidelobes of the
    // connector or other echoes can still be the strongest local maximum. Do not
    // apply an amplitude threshold, which could silently discard a weak real echo.
    const int start = result.zeroIndex + 1;
    const double guardTime = 4.0 / result.bandwidth;
    const double period = 1.0 / df;
    const double searchEndTime = lowpass ? period / 2.0 : std::max(0.0, period - guardTime);
    result.peakSearchExcludesEnd = !lowpass;
    result.peakSearchEndTime = searchEndTime;
    const int end = lowpass || searchEndTime >= period ? size
                    : std::clamp(int(std::ceil((searchEndTime * df) * size)), 0, size);
    for (int i = start; i + 1 < end; ++i) {
        const double magnitude = std::abs(result.points[i].impulse);
        if (!(magnitude > result.points[i - 1].impulse && magnitude >= result.points[i + 1].impulse))
            continue;
        if (result.largestIndex < 0 || magnitude > result.largestMagnitude) {
            result.largestIndex = i;
            result.largestMagnitude = magnitude;
            result.largestDistance = result.points[i].dist;
            result.largestTime = result.points[i].t;
        }
    }
    result.status = TdrStatus::Ok;
    } catch (const std::bad_alloc &) {
        result = TdrResult{};
        result.status = TdrStatus::AllocationFailure;
    } catch (const std::length_error &) {
        result = TdrResult{};
        result.status = TdrStatus::AllocationFailure;
    }
    return result;
}

QVector<TdrPoint> computeTdr(const QVector<SweepPoint> &data, const TdrOptions &opts)
{
    return computeTdrResult(data, opts).points;
}

double tdrDisplayValue(const TdrPoint &p, const TdrOptions &opts)
{
    if (opts.yAxis == 1)
        return 20.0 * std::log10(std::abs(p.value) + 1e-12);
    if (opts.yAxis == 2) {
        double r = p.value;
        if (r < -0.999) r = -0.999;
        if (r > 0.999) r = 0.999;
        const double z0 = referenceImpedance();
        return z0 * (1.0 + r) / (1.0 - r);
    }
    return p.value;
}

int tdrZeroIndex(const TdrOptions &opts, int tdrCount)
{
    return (opts.mode == 0 || opts.mode == 1) ? tdrCount / 2 : 0;
}

int tdrIndexAtDelay(const TdrOptions &opts, double seconds, double df, int tdrCount)
{
    const double sample = seconds * df * tdrCount;
    const int zero = tdrZeroIndex(opts, tdrCount);
    if (!(df > 0) || !(sample >= 0) || sample >= tdrCount - zero - 0.5)
        return -1;
    return zero + int(std::llround(sample));
}

int tdrPointForDataIndex(const TdrOptions &opts, int dataIndex, int dataCount, int tdrCount)
{
    if (dataCount <= 0 || tdrCount <= 0)
        return 0;
    if (opts.mode == 0 || opts.mode == 1) {
        const int positive = tdrCount / 2;
        return std::clamp(tdrCount / 2 + int(std::llround(double(dataIndex) * positive / dataCount)),
                          0, tdrCount - 1);
    }
    return std::clamp(int(std::llround(double(dataIndex) * tdrCount / dataCount)), 0, tdrCount - 1);
}

int tdrDataIndexForPoint(const TdrOptions &opts, int pointIndex, int dataCount, int tdrCount)
{
    if (dataCount <= 0 || tdrCount <= 0)
        return 0;
    if (opts.mode == 0 || opts.mode == 1) {
        const int positive = std::max(1, tdrCount / 2);
        return std::clamp(int(std::llround(double(pointIndex - tdrCount / 2) * dataCount / positive)),
                          0, dataCount - 1);
    }
    return std::clamp(int(std::llround(double(pointIndex) * dataCount / tdrCount)), 0, dataCount - 1);
}
