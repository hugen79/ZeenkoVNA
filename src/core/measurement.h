#pragma once

#include "deembedding.h"
#include <cmath>

// A zero is a valid S-parameter. Only the acquisition / file metadata tells us
// which entries are measurements, including on a perfectly isolated device.
struct MeasuredChannels {
    bool transmission = false;
    bool reverse = false;

    bool has(int channel) const {
        return channel == 0 || (channel == 1 && transmission)
            || ((channel == 2 || channel == 3) && reverse);
    }
    bool complete() const { return transmission && reverse; }
    bool valid(const SweepPoint &p) const {
        const auto finite = [](Complex z) { return std::isfinite(z.real()) && std::isfinite(z.imag()); };
        return std::isfinite(p.freqHz) && p.freqHz >= 0 && finite(p.s11)
            && (!transmission || finite(p.s21)) && (!reverse || (finite(p.s12) && finite(p.s22)));
    }
};

inline DeembeddingResult changeReference(const QVector<SweepPoint> &data, MeasuredChannels measured,
                                         double to, double from = 50.0)
{
    DeembeddingResult result;
    if (data.isEmpty() || !(to > 0 && from > 0) || !std::isfinite(to + from)) {
        result.error = QStringLiteral("Invalid sweep or reference impedance.");
        return result;
    }
    if (measured.complete())
        return renormalizeSweep(data, to, from);
    if (to != from && (measured.transmission || measured.reverse)) {
        result.error = QStringLiteral("Changing the reference requires S11 alone or all four measured S-parameters.");
        return result;
    }
    const double rho = (from - to) / (from + to);
    QVector<SweepPoint> out = data;
    for (SweepPoint &p : out) {
        const Complex denominator = 1.0 + rho * p.s11;
        if (!measured.valid(p) || std::abs(denominator) <= 1e-12) {
            result.error = QStringLiteral("Invalid reflection or singular reference conversion.");
            return result;
        }
        p.s11 = (p.s11 + rho) / denominator;
        if (!measured.valid(p)) {
            result.error = QStringLiteral("Reference conversion overflowed.");
            return result;
        }
    }
    result.ok = true;
    result.data = std::move(out);
    return result;
}
