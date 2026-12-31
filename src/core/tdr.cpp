#include "tdr.h"
#include "formats.h"
#include "fft.h"
#include <algorithm>
#include <cmath>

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

// Linear extrapolation of the first few real samples back to DC, forced real. Used only
// for low-pass transforms whose sweep does not start at 0 Hz.
Complex extrapolatedDC(const QVector<Complex> &values)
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
    const double dc = intercept - slope;   // one sample interval below the first point
    return Complex(std::clamp(dc, -1.0, 1.0), 0.0);
}

int positiveStart(const TdrOptions &opts, int tdrCount)
{
    return (opts.mode == 0 || opts.mode == 1) ? tdrCount / 2 : 0;
}
} // namespace

TdrResult computeTdrResult(const QVector<SweepPoint> &data, const TdrOptions &opts)
{
    TdrResult result;
    const int n = data.size();
    if (n < 4)
        return result;
    const double f0 = data.first().freqHz;
    const double f1 = data.last().freqHz;
    const double df = (f1 - f0) / (n - 1);
    if (!(df > 0) || !(f1 > f0))
        return result;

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

    const int pad = std::clamp(opts.padFactor, 1, 16);
    const bool lowpass = (opts.mode == 0 || opts.mode == 1);
    const double v = kC * std::clamp(opts.vf, 0.0, 1.0);

    if (lowpass) {
        // Build a one-sided harmonic grid 0, df, 2df ... so the spectrum can be made
        // conjugate-symmetric and the impulse response comes out real. If the sweep starts
        // above DC, fill the missing low band from an extrapolated DC point (or zero).
        const int k0 = std::max(0, int(std::llround(f0 / df)));
        const int harmonicCount = k0 + n;
        QVector<Complex> oneSided(harmonicCount, Complex(0.0, 0.0));
        if (k0 > 0) {
            const Complex dc = opts.extrapolateDC ? extrapolatedDC(g) : Complex(0.0, 0.0);
            oneSided[0] = dc;
            for (int k = 1; k < k0; ++k) {
                const double t = double(k) / double(k0);
                oneSided[k] = dc * (1.0 - t) + g[0] * t;
            }
        }
        for (int i = 0; i < n; ++i)
            oneSided[k0 + i] = g[i];
        if (k0 == 0)
            oneSided[0] = Complex(oneSided[0].real(), 0.0);   // DC must be real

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

        const int size = nextPowerOfTwo(harmonicCount * 2 * pad);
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
        result.bandwidth = f1;
    } else {
        const QVector<double> win = windowCoefficients(opts.window, n, true);
        double windowSum = 0.0;
        for (int i = 0; i < n; ++i) {
            g[i] *= win[i];
            windowSum += win[i];
        }
        const double coherentGain = (n > 0 && windowSum > 0.0) ? windowSum / double(n) : 1.0;
        const int size = nextPowerOfTwo(n * 2 * pad);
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

    // Largest discontinuity, ignoring the first few bins after t=0 (they are the connector
    // and source/reference-plane reflection rather than a cable fault).
    const int start = positiveStart(opts, result.points.size()) + 3;
    for (int i = start; i < result.points.size(); ++i) {
        const double magnitude = std::abs(result.points[i].impulse);
        if (result.largestIndex < 0 || magnitude > result.largestMagnitude) {
            result.largestIndex = i;
            result.largestMagnitude = magnitude;
            result.largestDistance = result.points[i].dist;
            result.largestTime = result.points[i].t;
        }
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
        return 50.0 * (1.0 + r) / (1.0 - r);
    }
    return p.value;
}

int tdrZeroIndex(const TdrOptions &opts, int tdrCount)
{
    return (opts.mode == 0 || opts.mode == 1) ? tdrCount / 2 : 0;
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
