#include "sweepavere.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
Complex trimmedAverage(const QVector<QVector<SweepPoint>> &passes, int index, int disc,
                       Complex SweepPoint::*member)
{
    const int count = passes.size();
    QVector<Complex> v;
    v.reserve(count);
    Complex mean(0.0, 0.0);
    for (const auto &pass : passes) {
        const Complex c = pass.at(index).*member;
        if (!std::isfinite(c.real()) || !std::isfinite(c.imag())) {
            const double missing = std::numeric_limits<double>::quiet_NaN();
            return {missing, missing}; // missing data must not become a fabricated value
        }
        v.append(c);
        mean += c;
    }
    mean /= double(count);
    const int remove = std::clamp(disc, 0, count - 1);
    if (remove == 0)
        return mean;
    std::sort(v.begin(), v.end(), [mean](const Complex &a, const Complex &b) {
        return std::abs(a - mean) < std::abs(b - mean);
    });
    const int keep = count - remove;
    Complex sum(0.0, 0.0);
    for (int i = 0; i < keep; ++i)
        sum += v[i];
    return sum / double(keep);
}
} // namespace

QVector<SweepPoint> averageSweeps(const QVector<QVector<SweepPoint>> &passes, int discard)
{
    if (passes.isEmpty())
        return {};
    int n = passes.first().size();
    for (const auto &pass : passes)
        n = std::min(n, int(pass.size()));
    if (n <= 0)
        return {};
    QVector<SweepPoint> out = passes.first();
    out.resize(n);
    for (int i = 0; i < n; ++i) {
        out[i].freqHz = passes.first().at(i).freqHz;
        out[i].s11 = trimmedAverage(passes, i, discard, &SweepPoint::s11);
        out[i].s21 = trimmedAverage(passes, i, discard, &SweepPoint::s21);
        out[i].s12 = trimmedAverage(passes, i, discard, &SweepPoint::s12);
        out[i].s22 = trimmedAverage(passes, i, discard, &SweepPoint::s22);
    }
    return out;
}
