#include "tdr.h"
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

// Kaiser window of length N at index k; β = 6 is "normal", β = 13 is "maximum".
double kaiserWindow(int k, int N, double beta)
{
    if (N < 2)
        return 1.0;
    const double r = 2.0 * k / (N - 1) - 1.0;
    const double t = 1.0 - r * r;
    if (t <= 0.0)
        return 1.0 / besselI0(beta);
    return besselI0(beta * std::sqrt(t)) / besselI0(beta);
}
} // namespace

QVector<TdrPoint> computeTdr(const QVector<SweepPoint> &data, const TdrOptions &opts)
{
    QVector<TdrPoint> out;
    const int n = data.size();
    if (n < 4)
        return out;
    const double f0 = data.first().freqHz;
    const double f1 = data.last().freqHz;
    if (f1 <= f0)
        return out;

    const int N = n;
    const double df = (f1 - f0) / (N - 1);

    // Resample S11 onto a uniform frequency grid (handles log / non-uniform sweeps).
    QVector<Complex> g(N);
    for (int i = 0; i < N; ++i) {
        const double f = f0 + i * df;
        int lo = 0, hi = n - 1;
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            if (data[mid].freqHz <= f) lo = mid; else hi = mid;
        }
        const double fden = data[hi].freqHz - data[lo].freqHz;
        const double t = (fden != 0) ? (f - data[lo].freqHz) / fden : 0.0;
        g[i] = data[lo].s11 + (data[hi].s11 - data[lo].s11) * t;
    }

    // Window (WebVNA tdr.ts): minimum = rectangular, normal = Kaiser β=6, maximum = Kaiser β=13.
    QVector<double> w(N);
    for (int k = 0; k < N; ++k)
        w[k] = (opts.window == 1) ? kaiserWindow(k, N, 6.0)
             : (opts.window == 2) ? kaiserWindow(k, N, 13.0)
                                  : 1.0;

    // Low-pass modes (impulse / step) need a Hermitian-symmetric spectrum spanning
    // -fmax..+fmax, which yields a real response on a bidirectional time axis.
    const bool lowpass = (opts.mode == 0 || opts.mode == 1);
    const int M = lowpass ? 2 * N : N;

    QVector<Complex> H(M);
    for (int k = 0; k < N; ++k)
        H[k] = g[k] * w[k];
    if (lowpass)
        for (int k = 1; k < N; ++k)
            H[M - k] = std::conj(H[k]);

    out.reserve(M);
    double cum = 0;
    for (int m = 0; m < M; ++m) {
        Complex h(0, 0);
        for (int k = 0; k < M; ++k) {
            const double ang = 2.0 * kPi * k * m / M;
            h += H[k] * Complex(std::cos(ang), std::sin(ang));
        }
        h /= double(M);
        TdrPoint p;
        p.t = lowpass ? double(m - N) / (M * df) : double(m) / (M * df);
        p.dist = kC * opts.vf * p.t / 2.0;
        if (opts.mode == 1) {
            cum += h.real();  // low-pass step: integral of the impulse response
            p.value = cum;
        } else if (opts.mode == 2) {
            p.value = std::abs(h);  // band-pass: magnitude
        } else {
            p.value = h.real();  // low-pass impulse
        }
        out << p;
    }
    return out;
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
