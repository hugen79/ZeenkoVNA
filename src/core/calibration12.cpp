/*
 * 12-term error model, ported from the MIT-licensed reference implementation.
 * Copyright (c) 2026 zeenko
 * Copyright (c) 2023-2026 Vladimir Kopitsa (WebVNA: interface, calibration and measurement code)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Zeenko reserves all rights to the trademarks and patents mentioned in this software.
 * Zeenko 对上述软件中提及的商标和专利保留专用权。
 */
#include "calibration12.h"
#include "calibration.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace calibration12 {
namespace {

constexpr Complex one{1.0, 0.0};
using Triplet = std::array<Complex, 3>;

struct OnePortTerms {
    Complex directivity, sourceMatch, tracking;
};

struct DirectionPoint {
    OnePortTerms reflection;
    Complex loadMatch, transmissionTracking, isolation;
};

bool isFinite(Complex value)
{
    return std::isfinite(value.real()) && std::isfinite(value.imag());
}

bool isFinite(const SweepPoint &point)
{
    return std::isfinite(point.freqHz) && isFinite(point.s11) && isFinite(point.s21)
        && isFinite(point.s12) && isFinite(point.s22);
}

// Gaussian elimination with partial pivoting. Compare each pivot with the
// scale of the original system to reject nearly singular standard sets.
std::optional<Triplet> solve3(std::array<Triplet, 3> a, Triplet b)
{
    double scale = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        scale = std::max(scale, std::abs(b[i]));
        for (const Complex value : a[i])
            scale = std::max(scale, std::abs(value));
    }
    if (scale == 0.0 || !std::isfinite(scale))
        return std::nullopt;

    for (std::size_t column = 0; column < a.size(); ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < a.size(); ++row) {
            if (std::abs(a[row][column]) > std::abs(a[pivot][column]))
                pivot = row;
        }
        if (!(std::abs(a[pivot][column]) > 1e-13 * scale))
            return std::nullopt;
        std::swap(a[column], a[pivot]);
        std::swap(b[column], b[pivot]);
        for (std::size_t row = column + 1; row < a.size(); ++row) {
            const Complex factor = a[row][column] / a[column][column];
            for (std::size_t j = column + 1; j < a.size(); ++j)
                a[row][j] -= factor * a[column][j];
            b[row] -= factor * b[column];
        }
    }
    for (std::size_t column = a.size(); column-- > 0;) {
        for (std::size_t j = column + 1; j < a.size(); ++j)
            b[column] -= a[column][j] * b[j];
        b[column] /= a[column][column];
    }
    return b;
}

std::optional<OnePortTerms> solveOnePort(const Triplet &gamma, const Triplet &measured)
{
    std::array<Triplet, 3> a;
    for (std::size_t i = 0; i < gamma.size(); ++i) {
        if (!isFinite(gamma[i]) || !isFinite(measured[i]))
            return std::nullopt;
        for (std::size_t j = 0; j < i; ++j) {
            if (std::abs(gamma[i] - gamma[j]) <= 1e-9)
                return std::nullopt;
        }
        // m = D + R*g/(1 - S*g) becomes D + S*g*m - (D*S - R)*g = m.
        a[i] = {one, gamma[i] * measured[i], -gamma[i]};
    }
    const auto solution = solve3(a, measured);
    if (!solution)
        return std::nullopt;
    const auto &[directivity, sourceMatch, de] = *solution;
    const Complex tracking = directivity * sourceMatch - de;
    for (std::size_t i = 0; i < gamma.size(); ++i) {
        const Complex predicted = directivity + tracking * gamma[i] / (one - sourceMatch * gamma[i]);
        if (!(std::abs(predicted - measured[i]) <= 1e-7 * std::max(1.0, std::abs(measured[i]))))
            return std::nullopt;
    }
    return OnePortTerms{directivity, sourceMatch, tracking};
}

Complex deembedReflection(Complex measured, const OnePortTerms &terms)
{
    return correctS11(measured, terms.directivity, terms.sourceMatch, terms.tracking);
}

// Supply the thru parameters in driven-port order. Swap the ports for the
// reverse direction, so the same equations apply to S22 and S12.
std::optional<DirectionPoint> solveThru(const OnePortTerms &reflection, Complex measuredReflection,
                                       Complex measuredTransmission, Complex isolation,
                                       Complex nearReflection, Complex transmission,
                                       Complex oppositeTransmission, Complex farReflection,
                                       SolveError::Code *reason)
{
    *reason = SolveError::Code::Degenerate;
    // After removing the SOL errors, the thru reflection is
    // nearReflection + loadMatch * (S21*S12) / (1 - loadMatch * farReflection).
    const Complex offset = deembedReflection(measuredReflection, reflection) - nearReflection;
    const Complex product = transmission * oppositeTransmission;
    const Complex farContribution = farReflection * offset;
    const double scale = std::abs(product) + std::abs(farContribution);
    const Complex divisor = product + farContribution;
    if (!(std::abs(transmission) > 1e-12)) {
        // A known THROUGH with no transmission at all: the correction cannot exist.
        *reason = SolveError::Code::UnusableThrough;
        return std::nullopt;
    }
    if (!(std::abs(divisor) > 1e-12 * std::max(scale, 1e-9)))
        return std::nullopt;
    const Complex loadMatch = offset / divisor;
    const Complex denominator = (one - reflection.sourceMatch * nearReflection)
        * (one - loadMatch * farReflection) - reflection.sourceMatch * loadMatch * product;
    const Complex tracking = (measuredTransmission - isolation) * denominator / transmission;
    if (!isFinite(loadMatch) || !isFinite(tracking) || tracking == Complex{})
        return std::nullopt;
    // Without a real through connection the tracking collapses and the corrected
    // transmission would be meaningless: an unplugged or dead through must not be
    // "calibrated" into a near-zero correction.
    if (std::abs(tracking) < 1e-3) {
        *reason = SolveError::Code::UnusableThrough;
        return std::nullopt;
    }
    return DirectionPoint{reflection, loadMatch, tracking, isolation};
}

void append(Direction &direction, const DirectionPoint &point)
{
    direction.directivity.append(point.reflection.directivity);
    direction.sourceMatch.append(point.reflection.sourceMatch);
    direction.reflectionTracking.append(point.reflection.tracking);
    direction.loadMatch.append(point.loadMatch);
    direction.transmissionTracking.append(point.transmissionTracking);
    direction.isolation.append(point.isolation);
}

Complex interpolate(const QVector<double> &freqs, const QVector<Complex> &values,
                    double frequency, Complex fallback)
{
    const qsizetype count = std::min(freqs.size(), values.size());
    if (count == 0)
        return fallback;
    if (count == 1 || frequency <= freqs.first())
        return values.first();
    if (frequency >= freqs[count - 1])
        return values[count - 1];

    qsizetype low = 0;
    qsizetype high = count - 1;
    while (high - low > 1) {
        const qsizetype mid = low + (high - low) / 2;
        if (freqs[mid] <= frequency)
            low = mid;
        else
            high = mid;
    }
    const double span = freqs[high] - freqs[low];
    if (span <= 0.0)
        return values[low];
    return values[low] + (values[high] - values[low]) * ((frequency - freqs[low]) / span);
}

SweepPoint correctPoint(const SweepPoint &measured, const DirectionPoint &forward,
                        const DirectionPoint &reverse)
{
    const Complex p = deembedReflection(measured.s11, forward.reflection);
    const Complex q = deembedReflection(measured.s22, reverse.reflection);
    const Complex x = (measured.s21 - forward.isolation) / forward.transmissionTracking;
    const Complex y = (measured.s12 - reverse.isolation) / reverse.transmissionTracking;
    const Complex a = one - forward.reflection.sourceMatch * p;
    const Complex b = one - reverse.reflection.sourceMatch * q;

    // The de-embedded reflections p and q still include the opposite port's
    // load match. Eliminate S21*S12 using the normalized transmissions x and y.
    const Complex coupling = x * y * a * b;
    const Complex correctionF = forward.loadMatch * coupling;
    const Complex correctionR = reverse.loadMatch * coupling;
    const Complex s11 = (p - correctionF) / (one - correctionF * reverse.loadMatch);
    const Complex s22 = (q - correctionR) / (one - correctionR * forward.loadMatch);
    const Complex s21 = x * (one - forward.loadMatch * s22) * a;
    const Complex s12 = y * (one - reverse.loadMatch * s11) * b;
    return {measured.freqHz, s11, s21, s12, s22};
}

} // namespace

std::optional<TwelveTerm> TwelveTerm::solve(const TwelveTermInput &input, SolveError *error)
{
    using Code = SolveError::Code;
    const auto fail = [error](SolveError failure) -> std::optional<TwelveTerm> {
        if (error)
            *error = failure;
        return std::nullopt;
    };
    const qsizetype points = input.openP1.size();
    if (points == 0)
        return fail({Code::EmptyInput});
    const auto checkSize = [points](const QVector<SweepPoint> &sweep, const char *name) {
        if (sweep.isEmpty())
            return SolveError{Code::MissingStandard, name};
        if (sweep.size() != points)
            return SolveError{Code::EmptyInput};
        return SolveError{};
    };
    const SolveError measurements[] = {
        checkSize(input.shortP1, "shortP1"), checkSize(input.loadP1, "loadP1"),
        checkSize(input.openP2, "openP2"), checkSize(input.shortP2, "shortP2"),
        checkSize(input.loadP2, "loadP2"), checkSize(input.thru, "thru"),
        input.isolation ? checkSize(*input.isolation, "isolation") : SolveError{},
        input.thruTrue ? checkSize(*input.thruTrue, "thruTrue") : SolveError{},
    };
    for (const auto &measurement : measurements) {
        if (measurement.code != Code::None)
            return fail(measurement);
    }
    for (qsizetype i = 0; i < points; ++i) {
        const double hz = input.openP1[i].freqHz;
        if (!std::isfinite(hz) || hz <= 0 || (i > 0 && hz <= input.openP1[i - 1].freqHz))
            return fail({Code::Degenerate, nullptr, i});
        const auto sameFrequency = [i, hz](const QVector<SweepPoint> &sweep) {
            return std::abs(sweep[i].freqHz - hz) <= std::max(1.0, hz * 1e-9);
        };
        if (!sameFrequency(input.shortP1) || !sameFrequency(input.loadP1)
            || !sameFrequency(input.openP2) || !sameFrequency(input.shortP2)
            || !sameFrequency(input.loadP2)
            || (input.isolation && !sameFrequency(*input.isolation))
            || (input.thruTrue && !sameFrequency(*input.thruTrue)))
            return fail({Code::Degenerate, nullptr, i});
        // The reflection standards and the through must share the frequency grid: a
        // through captured on another sweep would silently calibrate at the wrong
        // frequency. Report it separately, because the fix is a different one.
        if (!sameFrequency(input.thru))
            return fail({Code::ThroughGrid, nullptr, i});
        // One NaN from a glitched capture would sail through every magnitude
        // comparison below and leave every error term NaN.
        for (const QVector<SweepPoint> *sweep : {&input.openP1, &input.shortP1, &input.loadP1,
                                                 &input.openP2, &input.shortP2, &input.loadP2,
                                                 &input.thru}) {
            if (!isFinite((*sweep)[i]))
                return fail({Code::NonFinite, nullptr, i});
        }
        if (input.isolation && !isFinite((*input.isolation)[i]))
            return fail({Code::NonFinite, nullptr, i});
        if (input.thruTrue && !isFinite((*input.thruTrue)[i]))
            return fail({Code::NonFinite, nullptr, i});
    }
    const auto gammasMatch = [points](const StandardGammas &gammas) {
        return gammas.open.size() == points && gammas.shrt.size() == points && gammas.load.size() == points;
    };
    const StandardGammas &gammasP2 = input.gammasP2 ? *input.gammasP2 : input.gammas;
    if (!gammasMatch(input.gammas) || !gammasMatch(gammasP2))
        return fail({Code::EmptyInput});
    for (qsizetype i = 0; i < points; ++i) {
        if (!isFinite(input.gammas.open[i]) || !isFinite(input.gammas.shrt[i])
            || !isFinite(input.gammas.load[i]) || !isFinite(gammasP2.open[i])
            || !isFinite(gammasP2.shrt[i]) || !isFinite(gammasP2.load[i]))
            return fail({Code::NonFinite, nullptr, i});
    }

    TwelveTerm solved;
    solved.freqs.reserve(points);
    for (qsizetype i = 0; i < points; ++i) {
        const auto forward = solveOnePort({input.gammas.open[i], input.gammas.shrt[i], input.gammas.load[i]},
                                          {input.openP1[i].s11, input.shortP1[i].s11, input.loadP1[i].s11});
        const auto reverse = solveOnePort({gammasP2.open[i], gammasP2.shrt[i], gammasP2.load[i]},
                                          {input.openP2[i].s22, input.shortP2[i].s22, input.loadP2[i].s22});
        if (!forward || !reverse)
            return fail({Code::Degenerate, nullptr, i});
        // Physically the directivity and source match of a reflectometer are small
        // fractions; values above 1 mean the standards do not match what was declared
        // (swapped OPEN/SHORT, wrong port) and the correction would be nonsense.
        if (std::abs(forward->directivity) > 1.0 || std::abs(forward->sourceMatch) > 1.0
            || std::abs(reverse->directivity) > 1.0 || std::abs(reverse->sourceMatch) > 1.0)
            return fail({Code::ImplausibleStandards, nullptr, i});

        const SweepPoint &thru = input.thru[i];
        const SweepPoint idealThru{thru.freqHz, {}, one, one, {}};
        const SweepPoint &truth = input.thruTrue ? (*input.thruTrue)[i] : idealThru;
        const Complex isolationF = input.isolation ? (*input.isolation)[i].s21 : Complex{};
        const Complex isolationR = input.isolation ? (*input.isolation)[i].s12 : Complex{};
        Code reason = Code::Degenerate;
        const auto termsF = solveThru(*forward, thru.s11, thru.s21, isolationF,
                                      truth.s11, truth.s21, truth.s12, truth.s22, &reason);
        if (!termsF)
            return fail({reason, nullptr, i});
        const auto termsR = solveThru(*reverse, thru.s22, thru.s12, isolationR,
                                      truth.s22, truth.s12, truth.s21, truth.s11, &reason);
        if (!termsR)
            return fail({reason, nullptr, i});
        solved.freqs.append(input.openP1[i].freqHz);
        append(solved.forward, *termsF);
        append(solved.reverse, *termsR);
    }
    if (error)
        *error = {};
    return solved;
}

SolveErrorText describe(const SolveError &error)
{
    using Code = SolveError::Code;
    const QString point = QString::number(error.index + 1);
    switch (error.code) {
    case Code::MissingStandard:
        return {QStringLiteral("The {0} standard was not measured."),
                {QString::fromLatin1(error.standard ? error.standard : "?")}};
    case Code::Degenerate:
        return {QStringLiteral("The standards are degenerate at point {0}."), {point}};
    case Code::NonFinite:
        return {QStringLiteral("A standard measurement at point {0} is not a finite number - check the connection."),
                {point}};
    case Code::ThroughGrid:
        return {QStringLiteral("The THROUGH was measured on a different frequency grid (point {0}) - re-measure it in the same sweep."),
                {point}};
    case Code::ImplausibleStandards:
        return {QStringLiteral("The solved error terms are implausible at point {0} - check that OPEN, SHORT and LOAD are connected to the measured port."),
                {point}};
    case Code::UnusableThrough:
        return {QStringLiteral("The THROUGH has no usable transmission at point {0} - check the THROUGH connection."),
                {point}};
    case Code::EmptyInput:
    case Code::None:
        break;
    }
    return {QStringLiteral("The standards have no points or different lengths."), {}};
}

QVector<SweepPoint> TwelveTerm::apply(const QVector<SweepPoint> &measured) const
{
    if (freqs.isEmpty())
        return measured;
    const bool sameGrid = freqs.size() == measured.size()
        && std::equal(freqs.cbegin(), freqs.cend(), measured.cbegin(), [](double f, const SweepPoint &point) {
            const double tolerance = 1e-9 * std::max({1.0, std::abs(f), std::abs(point.freqHz)});
            return std::abs(f - point.freqHz) <= tolerance;
        });
    QVector<SweepPoint> corrected;
    corrected.reserve(measured.size());
    for (qsizetype i = 0; i < measured.size(); ++i) {
        const auto &point = measured[i];
        const auto term = [&](const QVector<Complex> &values, Complex fallback = {}) {
            return sameGrid ? values.value(i, fallback) : interpolate(freqs, values, point.freqHz, fallback);
        };
        const auto directionAt = [&](const Direction &direction) -> DirectionPoint {
            return {{term(direction.directivity), term(direction.sourceMatch), term(direction.reflectionTracking, one)},
                    term(direction.loadMatch), term(direction.transmissionTracking, one), term(direction.isolation)};
        };
        corrected.append(correctPoint(point, directionAt(forward), directionAt(reverse)));
    }
    return corrected;
}

} // namespace calibration12
