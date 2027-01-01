#include "deembedding.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <utility>

namespace {

constexpr double kZ0 = 50.0;
// Below this |S21| the S->ABCD conversion is treated as singular. Real fixture
// measurements are many orders of magnitude above this; exactly zero is the case the
// callers must reject instead of dividing by it.
constexpr double kMinTransmission = 1e-12;
// Removing a matched attenuator amplifies reflection errors by 1/(S21*S12).
constexpr double kMinFixtureTransmission = 1e-6;
constexpr double kPi = 3.14159265358979323846;

struct SParams {
    Complex s11{0, 0};
    Complex s12{0, 0};
    Complex s21{0, 0};
    Complex s22{0, 0};
};

struct Mat2 {
    Complex a00{1, 0};
    Complex a01{0, 0};
    Complex a10{0, 0};
    Complex a11{1, 0};
};

bool finite(const Complex &z)
{
    return std::isfinite(z.real()) && std::isfinite(z.imag());
}

bool finite(const SParams &s)
{
    return finite(s.s11) && finite(s.s12) && finite(s.s21) && finite(s.s22);
}

bool finite(const Mat2 &m)
{
    return finite(m.a00) && finite(m.a01) && finite(m.a10) && finite(m.a11);
}

Mat2 identity()
{
    return Mat2{};
}

Mat2 negate(const Mat2 &m)
{
    return Mat2{-m.a00, -m.a01, -m.a10, -m.a11};
}

Mat2 mul(const Mat2 &x, const Mat2 &y)
{
    return Mat2{
        x.a00 * y.a00 + x.a01 * y.a10,
        x.a00 * y.a01 + x.a01 * y.a11,
        x.a10 * y.a00 + x.a11 * y.a10,
        x.a10 * y.a01 + x.a11 * y.a11,
    };
}

Complex det(const Mat2 &m)
{
    return m.a00 * m.a11 - m.a01 * m.a10;
}

double magnitudeScale(const Mat2 &m)
{
    return std::max({1.0, std::abs(m.a00), std::abs(m.a01), std::abs(m.a10),
                     std::abs(m.a11)});
}

bool inverse(const Mat2 &m, Mat2 *out)
{
    const Complex d = det(m);
    const double scale = magnitudeScale(m);
    if (!finite(d) || std::abs(d) <= 1e-12 * scale * scale)
        return false;
    *out = Mat2{m.a11 / d, -m.a01 / d, -m.a10 / d, m.a00 / d};
    return true;
}

// A reciprocal half network has det(ABCD) == 1. Linear interpolation of the matrix entries
// (and the ± sign of the square root) can drift that determinant by a common complex scale.
// Removing the drift restores the physical normalisation and makes interpolation of a
// dispersionless line exact at the interval midpoint.
bool normalizeDeterminant(Mat2 *m, QString *error)
{
    const Complex d = det(*m);
    const double scale = magnitudeScale(*m);
    if (!finite(d) || std::abs(d) <= 1e-12 * scale * scale) {
        *error = QStringLiteral("fixture half matrix is singular");
        return false;
    }
    const Complex root = std::sqrt(d);
    m->a00 /= root;
    m->a01 /= root;
    m->a10 /= root;
    m->a11 /= root;
    return true;
}

Mat2 lerp(const Mat2 &x, const Mat2 &y, double t)
{
    return Mat2{
        x.a00 + (y.a00 - x.a00) * t,
        x.a01 + (y.a01 - x.a01) * t,
        x.a10 + (y.a10 - x.a10) * t,
        x.a11 + (y.a11 - x.a11) * t,
    };
}

SParams lerp(const SParams &x, const SParams &y, double t)
{
    return SParams{
        x.s11 + (y.s11 - x.s11) * t,
        x.s12 + (y.s12 - x.s12) * t,
        x.s21 + (y.s21 - x.s21) * t,
        x.s22 + (y.s22 - x.s22) * t,
    };
}

SParams paramsOf(const SweepPoint &p)
{
    return SParams{p.s11, p.s12, p.s21, p.s22};
}

SParams reversed(const SParams &s)
{
    return {s.s22, s.s21, s.s12, s.s11};
}

void assign(SweepPoint *p, const SParams &s)
{
    p->s11 = s.s11;
    p->s12 = s.s12;
    p->s21 = s.s21;
    p->s22 = s.s22;
}

DeembeddingResult fail(const QString &message)
{
    DeembeddingResult result;
    result.ok = false;
    result.error = message;
    return result;
}

DeembeddingResult succeed(QVector<SweepPoint> points)
{
    DeembeddingResult result;
    result.ok = true;
    result.data = std::move(points);
    return result;
}

bool checkSweep(const QVector<SweepPoint> &points, QString *error, bool forwardOnly = false)
{
    if (points.isEmpty()) {
        *error = QStringLiteral("sweep is empty");
        return false;
    }
    for (int i = 0; i < points.size(); ++i) {
        const SweepPoint &p = points.at(i);
        if (!std::isfinite(p.freqHz) || p.freqHz < 0.0) {
            *error = QStringLiteral("invalid frequency at point %1").arg(i);
            return false;
        }
        if (forwardOnly ? !finite(p.s21) : !finite(paramsOf(p))) {
            *error = QStringLiteral("non-finite S parameter at point %1").arg(i);
            return false;
        }
    }
    return true;
}

bool checkIncreasingFrequency(const QVector<SweepPoint> &points, const QString &name,
                              QString *error, bool forwardOnly = false)
{
    if (!checkSweep(points, error, forwardOnly)) {
        *error = name + QStringLiteral(": ") + *error;
        return false;
    }
    for (int i = 1; i < points.size(); ++i) {
        if (!(points.at(i).freqHz > points.at(i - 1).freqHz)) {
            *error = QStringLiteral("%1 frequencies must be strictly increasing (point %2)")
                         .arg(name)
                         .arg(i);
            return false;
        }
    }
    return true;
}

enum class ReferenceKind { Fixture, Through, ForwardThrough };

bool interpolateTransmission(Complex a, Complex b, double t, ReferenceKind kind, Complex *out)
{
    // A perfectly isolated direction can be embedded, but has no phase to interpolate.
    if (a == Complex{} || b == Complex{}) {
        *out = {};
        return a == b;
    }
    const double phase = std::arg(a);
    const double step = std::remainder(std::arg(b) - phase, 2.0 * kPi);
    if (std::abs(step) >= kPi / 2.0 - 1e-12)
        return false;
    // Preserve constant loss and linear phase on lines; keep the established complex
    // linear interpolation for through normalization.
    *out = kind == ReferenceKind::Fixture
        ? std::polar((1.0 - t) * std::abs(a) + t * std::abs(b), phase + t * step)
        : a + (b - a) * t;
    return finite(*out);
}

// The caller has checked that the grid is finite, nonempty and strictly increasing.
bool referenceAt(const QVector<SweepPoint> &grid, int index, double f, ReferenceKind kind,
                 SParams *out, QString *error)
{
    if (index >= grid.size() || grid.at(index).freqHz != f) {
        const auto it = std::lower_bound(grid.cbegin(), grid.cend(), f,
            [](const SweepPoint &p, double frequency) { return p.freqHz < frequency; });
        index = int(it - grid.cbegin());
    }
    if (index < grid.size() && grid.at(index).freqHz == f) {
        *out = paramsOf(grid.at(index));
        return true;
    }
    if (index == 0 || index == grid.size()) {
        *error = QStringLiteral("data frequency is outside the reference range");
        return false;
    }
    const auto &a = grid.at(index - 1);
    const auto &b = grid.at(index);
    const double t = (f - a.freqHz) / (b.freqHz - a.freqHz);
    if (!interpolateTransmission(a.s21, b.s21, t, kind, &out->s21)
        || (kind != ReferenceKind::ForwardThrough
            && !interpolateTransmission(a.s12, b.s12, t, kind, &out->s12))) {
        *error = QStringLiteral("ambiguous transmission phase; use a denser reference grid");
        return false;
    }
    if (kind == ReferenceKind::Fixture) {
        out->s11 = a.s11 + (b.s11 - a.s11) * t;
        out->s22 = a.s22 + (b.s22 - a.s22) * t;
    }
    return true;
}

bool sToAbcd(const SParams &s, double z0, Mat2 *out, QString *error)
{
    if (!finite(s)) {
        *error = QStringLiteral("non-finite S parameter");
        return false;
    }
    if (std::abs(s.s21) <= kMinTransmission) {
        *error = QStringLiteral("S21 is zero or too small to convert to ABCD");
        return false;
    }
    const Complex denominator = 2.0 * s.s21;
    out->a00 = ((1.0 + s.s11) * (1.0 - s.s22) + s.s12 * s.s21) / denominator;
    out->a01 = z0 * ((1.0 + s.s11) * (1.0 + s.s22) - s.s12 * s.s21) / denominator;
    out->a10 = ((1.0 - s.s11) * (1.0 - s.s22) - s.s12 * s.s21) / (z0 * denominator);
    out->a11 = ((1.0 - s.s11) * (1.0 + s.s22) + s.s12 * s.s21) / denominator;
    if (!finite(*out)) {
        *error = QStringLiteral("S to ABCD conversion overflowed");
        return false;
    }
    return true;
}

bool abcdToS(const Mat2 &m, double z0, SParams *out, QString *error)
{
    if (!finite(m)) {
        *error = QStringLiteral("non-finite ABCD parameter");
        return false;
    }
    const Complex denominator = m.a00 + m.a01 / z0 + m.a10 * z0 + m.a11;
    const double scale =
        std::max({1.0, std::abs(m.a00), std::abs(m.a01) / z0, std::abs(m.a10) * z0,
                  std::abs(m.a11)});
    if (std::abs(denominator) <= 1e-12 * scale) {
        *error = QStringLiteral("ABCD to S conversion is singular");
        return false;
    }
    const Complex d = det(m);
    out->s11 = (m.a00 + m.a01 / z0 - m.a10 * z0 - m.a11) / denominator;
    out->s12 = 2.0 * d / denominator;
    out->s21 = 2.0 / denominator;
    out->s22 = (-m.a00 + m.a01 / z0 - m.a10 * z0 + m.a11) / denominator;
    if (!finite(*out)) {
        *error = QStringLiteral("ABCD to S conversion overflowed");
        return false;
    }
    return true;
}

// Store ABCD as [A B/Z0; C*Z0 D] throughout Two-Thru (i.e. convert with z0=1). Only
// dimensionless coordinates may be added when comparing roots or testing conditioning.
double overlap(const Mat2 &x, const Mat2 &y)
{
    return (std::conj(x.a00) * y.a00 + std::conj(x.a01) * y.a01
            + std::conj(x.a10) * y.a10 + std::conj(x.a11) * y.a11).real();
}

bool phaseAmbiguous(const Mat2 &x, const Mat2 &y, const SParams &a, const SParams &b)
{
    // Require <90 degrees of measured transmission phase between the bracketing
    // samples and reject equally plausible half-root signs, even near an endpoint.
    return (std::conj(a.s21) * b.s21).real() <= 0.0
           || overlap(x, y) <= 1e-6 * std::sqrt(overlap(x, x) * overlap(y, y));
}

SParams projected(const SweepPoint &p)
{
    const Complex r = (p.s11 + p.s22) / 2.0;
    const Complex t = (p.s12 + p.s21) / 2.0;
    return {r, t, t, r};
}

bool checkCascade(const Mat2 &half, const SParams &reference, double tolerance,
                  double *maximum, QString *error)
{
    SParams s;
    if (!abcdToS(mul(half, half), 1.0, &s, error))
        return false;
    const double residual = std::max({std::abs(s.s11 - reference.s11), std::abs(s.s12 - reference.s12),
                                      std::abs(s.s21 - reference.s21), std::abs(s.s22 - reference.s22)});
    *maximum = std::max(*maximum, residual);
    if (!std::isfinite(residual) || residual > tolerance) {
        *error = QStringLiteral("2x-thru re-cascade error %1 exceeds %2; use a denser fixture grid")
                     .arg(residual).arg(tolerance);
        return false;
    }
    return true;
}

// Recover the two identical fixture halves H from the measured 2x-thru M = H*H.
// The fixture is projected onto the symmetric reciprocal subspace first (S11=S22,
// S12=S21), which makes its ABCD matrix have A == D and det == 1. For such a matrix the
// square root is [[a, B/(2a)], [C/(2a), a]] with a^2 = (A+1)/2. The sign of a is a global
// sign of H. This reverses the sign of its transmission but cancels in H^-1*M*H^-1.
// Align adjacent roots before interpolation; otherwise a spurious half-turn can result.
// Points where a is numerically zero cannot be recovered from M alone (a quarter-wave
// lossless half has A = -1 and M = -I, which loses the characteristic impedance); those rare
// points are filled by linear interpolation from their neighbours.
bool buildFixtureHalf(const QVector<SweepPoint> &fixture, QVector<double> *frequencies,
                      QVector<Mat2> *halves, TwoThruDiagnostics *diag, QString *error)
{
    if (!checkIncreasingFrequency(fixture, QStringLiteral("2x-thru"), error))
        return false;

    const int n = fixture.size();
    frequencies->resize(n);
    halves->resize(n);
    QVector<int> valid;
    valid.reserve(n);
    diag->minHz = fixture.front().freqHz;
    diag->maxHz = fixture.back().freqHz;

    for (int i = 0; i < n; ++i) {
        const SweepPoint &p = fixture.at(i);
        const SParams s = paramsOf(p);
        (*frequencies)[i] = p.freqHz;
        if (i > 0)
            diag->maxStepHz = std::max(diag->maxStepHz, p.freqHz - fixture.at(i - 1).freqHz);
        if (std::abs(s.s21) <= kMinTransmission || std::abs(s.s12) <= kMinTransmission) {
            *error = QStringLiteral("2x-thru S21/S12 is zero or too small at %1 Hz")
                         .arg(p.freqHz);
            return false;
        }

        const double symmetry = std::abs(s.s11 - s.s22);
        const double reciprocity = std::abs(s.s21 - s.s12);
        diag->maxSymmetryError = std::max(diag->maxSymmetryError, symmetry);
        diag->maxReciprocityError = std::max(diag->maxReciprocityError, reciprocity);
        if (symmetry > 0.05 || reciprocity > 0.05 * std::max(std::abs(s.s21), std::abs(s.s12))) {
            *error = QStringLiteral("2x-thru is not symmetric/reciprocal at %1 Hz "
                                    "(|S11-S22|=%2, |S21-S12|=%3)")
                         .arg(p.freqHz).arg(symmetry).arg(reciprocity);
            return false;
        }

        Mat2 m;
        const SParams symmetric = projected(p);
        if (!sToAbcd(symmetric, 1.0, &m, error)) {
            *error = QStringLiteral("2x-thru at %1 Hz: %2").arg(p.freqHz).arg(*error);
            return false;
        }
        // sToAbcd of a reciprocal symmetric network already yields A == D; average to remove
        // the last floating-point difference before taking the square root.
        const Complex aDiag = (m.a00 + m.a11) / 2.0;
        const Complex a = std::sqrt((aDiag + 1.0) / 2.0);
        if (std::abs(a) < 1e-7)
            continue; // A+1 lost precision near -I; repair only with bracketing samples.
        Mat2 h{a, m.a01 / (2.0 * a), m.a10 / (2.0 * a), a};
        if (!normalizeDeterminant(&h, error)
            || !checkCascade(h, symmetric, 1e-7, &diag->maxCascadeError, error)) {
            *error = QStringLiteral("2x-thru at %1 Hz: %2").arg(p.freqHz).arg(*error);
            return false;
        }
        if (!valid.isEmpty() && overlap(halves->at(valid.last()), h) < 0.0)
            h = negate(h);
        (*halves)[i] = h;
        valid.append(i);
    }

    if (valid.isEmpty() || valid.first() != 0 || valid.last() != n - 1) {
        *error = QStringLiteral("singular 2x-thru at %1 Hz requires bracketing fixture points")
                     .arg(valid.isEmpty() || valid.first() != 0 ? diag->minHz : diag->maxHz);
        return false;
    }

    // Each gap has one pre-indexed pair of neighbours. Never sort the whole grid per
    // singular sample or feed a repaired point back into subsequent estimates.
    for (int j = 1; j < valid.size(); ++j) {
        const int left = valid.at(j - 1);
        const int right = valid.at(j);
        if (right == left + 1)
            continue;
        const Mat2 &x = halves->at(left);
        const Mat2 &y = halves->at(right);
        if (phaseAmbiguous(x, y, projected(fixture.at(left)), projected(fixture.at(right)))) {
            *error = QStringLiteral("ambiguous 2x-thru phase at %1 Hz; use a denser grid")
                         .arg(frequencies->at(left + 1));
            return false;
        }
        for (int i = left + 1; i < right; ++i) {
            const double t = (frequencies->at(i) - frequencies->at(left))
                             / (frequencies->at(right) - frequencies->at(left));
            Mat2 h = lerp(x, y, t);
            if (!normalizeDeterminant(&h, error)
                || !checkCascade(h, projected(fixture.at(i)), 1e-5, &diag->maxCascadeError, error)) {
                *error = QStringLiteral("2x-thru at %1 Hz: %2").arg(frequencies->at(i)).arg(*error);
                return false;
            }
            (*halves)[i] = h;
            ++diag->interpolatedPoints;
        }
    }
    return true;
}

bool interpolateHalf(const QVector<double> &frequencies, const QVector<Mat2> &halves,
                     const QVector<SweepPoint> &fixture, double f, Mat2 *out,
                     TwoThruDiagnostics *diag, QString *error)
{
    if (frequencies.isEmpty() || !std::isfinite(f) || f < frequencies.front()
        || f > frequencies.back()) {
        *error = QStringLiteral("data frequency is outside the 2x-thru measurement range");
        return false;
    }
    auto it = std::lower_bound(frequencies.begin(), frequencies.end(), f);
    const int index = int(it - frequencies.begin());
    if (index < frequencies.size() && frequencies.at(index) == f) {
        *out = halves.at(index);
        return true;
    }
    if (index <= 0 || index >= frequencies.size()) {
        *error = QStringLiteral("data frequency is outside the 2x-thru measurement range");
        return false;
    }
    const int lower = index - 1;
    const double denominator = frequencies.at(index) - frequencies.at(lower);
    if (!(denominator > 0.0)) {
        *error = QStringLiteral("2x-thru frequency grid is not strictly increasing");
        return false;
    }
    const double t = (f - frequencies.at(lower)) / denominator;
    const Mat2 &x = halves.at(lower);
    const Mat2 &y = halves.at(index);
    const SParams a = projected(fixture.at(lower));
    const SParams b = projected(fixture.at(index));
    if (phaseAmbiguous(x, y, a, b)) {
        *error = QStringLiteral("ambiguous 2x-thru phase; use a denser fixture grid");
        return false;
    }
    *out = lerp(x, y, t);
    return normalizeDeterminant(out, error)
           && checkCascade(*out, lerp(a, b, t), 0.05, &diag->maxInterpolationError, error);
}

bool componentAbcd(const MatchingComponent &component, double frequencyHz, Mat2 *out,
                   QString *error)
{
    const double value = component.value;
    if (!std::isfinite(value)) {
        *error = QStringLiteral("matching component value is not finite");
        return false;
    }
    const double omega = 2.0 * kPi * frequencyHz;
    switch (component.type) {
    case MatchingComponentType::SeriesR:
        if (value < 0.0) {
            *error = QStringLiteral("series R must not be negative");
            return false;
        }
        *out = Mat2{1.0, value, 0.0, 1.0};
        return true;
    case MatchingComponentType::SeriesL:
        if (!(value > 0.0)) {
            *error = QStringLiteral("series L must be positive");
            return false;
        }
        *out = Mat2{1.0, Complex(0.0, omega * value), 0.0, 1.0};
        return true;
    case MatchingComponentType::SeriesC:
        if (!(value > 0.0)) {
            *error = QStringLiteral("series C must be positive");
            return false;
        }
        if (!(omega > 0.0)) {
            *error = QStringLiteral("series C requires a positive frequency");
            return false;
        }
        *out = Mat2{1.0, Complex(0.0, -1.0 / (omega * value)), 0.0, 1.0};
        return true;
    case MatchingComponentType::ParallelR:
        if (!(value > 0.0)) {
            *error = QStringLiteral("parallel R must be positive");
            return false;
        }
        *out = Mat2{1.0, 0.0, 1.0 / value, 1.0};
        return true;
    case MatchingComponentType::ParallelL:
        if (!(value > 0.0)) {
            *error = QStringLiteral("parallel L must be positive");
            return false;
        }
        if (!(omega > 0.0)) {
            *error = QStringLiteral("parallel L requires a positive frequency");
            return false;
        }
        *out = Mat2{1.0, 0.0, Complex(0.0, -1.0 / (omega * value)), 1.0};
        return true;
    case MatchingComponentType::ParallelC:
        if (!(value > 0.0)) {
            *error = QStringLiteral("parallel C must be positive");
            return false;
        }
        *out = Mat2{1.0, 0.0, Complex(0.0, omega * value), 1.0};
        return true;
    }
    *error = QStringLiteral("unknown matching component type");
    return false;
}

// Work looking into the selected connector, so the first component always faces the VNA.
// Port 2 is mirrored by exchanging DUT ports, not by reversing this product a second time.
bool networkS(const MatchingNetworkOptions &options, double frequencyHz, SParams *out,
              QString *error)
{
    Mat2 n = identity();
    for (const MatchingComponent &component : options.components) {
        Mat2 c;
        if (!componentAbcd(component, frequencyHz, &c, error))
            return false;
        n = mul(n, c);
    }
    if (!abcdToS(n, kZ0, out, error))
        return false;
    // Every lumped element is reciprocal. Avoid cancellation in AD-BC for deep stop bands.
    out->s12 = out->s21;
    return true;
}

// Solve the interface waves directly. Inverting the cascade equations rather than the
// network's S matrix also works when the inverse network alone has an S-parameter pole.
bool cascadeAtLeft(const SParams &n, const SParams &s, bool remove, SParams *out)
{
    const Complex product = n.s12 * n.s21;
    const Complex delta = s.s11 - n.s11;
    const Complex base = remove ? product : Complex{1.0};
    const Complex denominator = base + n.s22 * (remove ? delta : -s.s11);
    if (!finite(denominator) || std::abs(denominator) <= 1e-12 * std::max(1.0, std::abs(base))
        || (remove && std::abs(product) <= 1e-12))
        return false;
    out->s11 = remove ? delta / denominator : n.s11 + product * s.s11 / denominator;
    out->s12 = (remove ? n.s21 : n.s12) * s.s12 / denominator;
    out->s21 = (remove ? n.s12 : n.s21) * s.s21 / denominator;
    out->s22 = s.s22 + (remove ? -n.s22 : n.s22) * s.s12 * s.s21 / denominator;
    return finite(*out);
}

bool applyFixtureSide(QVector<SweepPoint> &data, const QVector<SweepPoint> &fixture,
                      bool right, bool flip, bool remove, QString *error)
{
    if (fixture.isEmpty())
        return true;
    const QString name = right ? QStringLiteral("right fixture") : QStringLiteral("left fixture");
    if (!checkIncreasingFrequency(fixture, name, error))
        return false;
    if (remove) {
        for (const auto &p : fixture) {
            if (std::abs(p.s21) <= kMinFixtureTransmission
                || std::abs(p.s12) <= kMinFixtureTransmission) {
                *error = QStringLiteral("%1 S21/S12 is zero or too small to invert at %2 Hz")
                             .arg(name).arg(p.freqHz);
                return false;
            }
        }
    }
    for (int i = 0; i < data.size(); ++i) {
        SweepPoint &p = data[i];
        SParams network;
        if (!referenceAt(fixture, i, p.freqHz, ReferenceKind::Fixture, &network, error)) {
            *error = QStringLiteral("%1 at %2 Hz: %3").arg(name).arg(p.freqHz).arg(*error);
            return false;
        }
        // Looking in from port 2 reverses the entire cascade, including the file:
        // reverse(DUT * R) = reverse(R) * reverse(DUT). User flips are independent.
        if (right != flip)
            network = reversed(network);
        const SParams input = paramsOf(p);
        SParams output;
        if (!cascadeAtLeft(network, right ? reversed(input) : input, remove, &output)) {
            *error = QStringLiteral("%1 cascade is singular at %2 Hz").arg(name).arg(p.freqHz);
            return false;
        }
        assign(&p, right ? reversed(output) : output);
    }
    return true;
}

} // namespace

DeembeddingResult applyTwoThru(const QVector<SweepPoint> &data,
                               const QVector<SweepPoint> &measured2xThru, int port1, int port2)
{
    if (!((port1 == 1 && port2 == 2) || (port1 == 2 && port2 == 1))) {
        return fail(QStringLiteral("2x-thru ports must be (1,2) or (2,1)"));
    }
    QString error;
    if (!checkSweep(data, &error))
        return fail(error);

    QVector<double> frequencies;
    QVector<Mat2> halves;
    TwoThruDiagnostics diag;
    if (!buildFixtureHalf(measured2xThru, &frequencies, &halves, &diag, &error))
        return fail(error);

    const bool reversed = port1 == 2;
    QVector<SweepPoint> work = data;
    if (reversed) {
        for (SweepPoint &p : work) {
            std::swap(p.s11, p.s22);
            std::swap(p.s21, p.s12);
        }
    }

    QVector<SweepPoint> result(work.size());
    for (int i = 0; i < work.size(); ++i) {
        const SweepPoint &in = work.at(i);
        Mat2 half;
        // The normal live case uses the capture grid: reuse the prepared root directly.
        if (i < frequencies.size() && frequencies.at(i) == in.freqHz)
            half = halves.at(i);
        else if (!interpolateHalf(frequencies, halves, measured2xThru, in.freqHz, &half, &diag, &error))
            return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));

        Mat2 halfInverse;
        if (!inverse(half, &halfInverse)) {
            return fail(QStringLiteral("2x-thru half network is singular at %1 Hz")
                            .arg(in.freqHz));
        }

        Mat2 measured;
        if (!sToAbcd(paramsOf(in), 1.0, &measured, &error)) {
            return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
        }

        // data = H * DUT * H  =>  DUT = H^-1 * data * H^-1
        const Mat2 deembedded = mul(mul(halfInverse, measured), halfInverse);
        SParams out;
        if (!abcdToS(deembedded, 1.0, &out, &error)) {
            return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
        }
        result[i] = in;
        assign(&result[i], out);
    }

    if (reversed) {
        for (SweepPoint &p : result) {
            std::swap(p.s11, p.s22);
            std::swap(p.s21, p.s12);
        }
    }
    DeembeddingResult response = succeed(std::move(result));
    response.twoThru = diag;
    return response;
}

DeembeddingResult applyFixtureNetworks(const QVector<SweepPoint> &data,
                                       const QVector<SweepPoint> &left,
                                       const QVector<SweepPoint> &right, bool flipLeft,
                                       bool flipRight, bool deembed)
{
    if (left.isEmpty() && right.isEmpty())
        return fail(QStringLiteral("at least one fixture is required"));
    QString error;
    if (!checkSweep(data, &error))
        return fail(error);
    QVector<SweepPoint> result = data;
    // Undo the last (right) cascade first. This keeps the intermediate network
    // identical in both directions, even if DUT * right alone would have a pole.
    if (deembed && !applyFixtureSide(result, right, true, flipRight, true, &error))
        return fail(error);
    if (!applyFixtureSide(result, left, false, flipLeft, deembed, &error))
        return fail(error);
    if (!deembed && !applyFixtureSide(result, right, true, flipRight, false, &error))
        return fail(error);
    return succeed(std::move(result));
}

DeembeddingResult applyMatchingNetwork(const QVector<SweepPoint> &data,
                                       const MatchingNetworkOptions &options)
{
    if (!options.enabled)
        return succeed(data);

    if (options.port != 1 && options.port != 2)
        return fail(QStringLiteral("matching network port must be 1 or 2"));

    if (data.isEmpty())
        return fail(QStringLiteral("sweep is empty"));
    MatchingChannels channels = options.channels;
    if (channels == MatchingChannels::Auto) {
        // Preserve legacy S11-only callers, including NanoVNA's missing S21 marker. Do not
        // classify a small but finite transmission as missing, nor hide a single bad sample.
        const bool missing = std::isnan(data.first().s21.real()) && std::isnan(data.first().s21.imag());
        const bool single = std::all_of(data.cbegin(), data.cend(), [missing](const SweepPoint &p) {
            const bool noS21 = missing ? std::isnan(p.s21.real()) && std::isnan(p.s21.imag())
                                       : p.s21 == Complex{};
            return noS21 && p.s12 == Complex{} && p.s22 == Complex{};
        });
        channels = single ? MatchingChannels::ReflectionOnly : MatchingChannels::TwoPort;
    }
    const bool full = channels == MatchingChannels::TwoPort;
    const bool forward = full || channels == MatchingChannels::Forward;
    if (!forward && channels != MatchingChannels::ReflectionOnly)
        return fail(QStringLiteral("unknown matching channel selection"));
    if (!full && options.port == 2)
        return fail(QStringLiteral("port 2 matching requires a complete two-port sweep"));

    QString error;
    QVector<SweepPoint> result(data.size());
    for (int i = 0; i < data.size(); ++i) {
        const SweepPoint &in = data.at(i);
        if (!std::isfinite(in.freqHz) || in.freqHz < 0.0)
            return fail(QStringLiteral("invalid frequency at point %1").arg(i));
        SParams input{in.s11, full ? in.s12 : Complex{}, forward ? in.s21 : Complex{},
                      full ? in.s22 : Complex{}};
        if (!finite(input))
            return fail(QStringLiteral("non-finite S parameter at point %1").arg(i));
        if (options.port == 2)
            input = reversed(input);
        SParams network;
        if (!networkS(options, in.freqHz, &network, &error)) {
            return fail(QStringLiteral("%1 (point %2)").arg(error).arg(i));
        }
        SParams output;
        if (!cascadeAtLeft(network, input, options.deembed, &output)) {
            return fail(QStringLiteral("matching network is singular at %1 Hz").arg(in.freqHz));
        }
        if (options.port == 2)
            output = reversed(output);
        result[i] = in;
        result[i].s11 = output.s11;
        if (forward)
            result[i].s21 = output.s21;
        if (full) {
            result[i].s12 = output.s12;
            result[i].s22 = output.s22;
        }
    }
    return succeed(result);
}

DeembeddingResult renormalizeSweep(const QVector<SweepPoint> &data, double newZ0, double oldZ0)
{
    if (!std::isfinite(newZ0) || !std::isfinite(oldZ0) || !(newZ0 > 0.0) || !(oldZ0 > 0.0))
        return fail(QStringLiteral("reference impedances must be positive and finite"));

    QString error;
    if (!checkSweep(data, &error))
        return fail(error);

    if (newZ0 == oldZ0)
        return succeed(data);

    const Complex rho = (oldZ0 - newZ0) / (oldZ0 + newZ0);
    QVector<SweepPoint> result(data.size());
    for (int i = 0; i < data.size(); ++i) {
        const SweepPoint &in = data.at(i);
        const SParams s = paramsOf(in);

        // S' = (S + rho I) * (I + rho S)^-1
        const Mat2 numerator{s.s11 + rho, s.s12, s.s21, s.s22 + rho};
        const Mat2 denominator{1.0 + rho * s.s11, rho * s.s12, rho * s.s21,
                               1.0 + rho * s.s22};
        Mat2 denominatorInverse;
        if (!inverse(denominator, &denominatorInverse)) {
            return fail(QStringLiteral("renormalization is singular at %1 Hz").arg(in.freqHz));
        }
        const Mat2 transformed = mul(numerator, denominatorInverse);
        SParams out{transformed.a00, transformed.a01, transformed.a10, transformed.a11};
        if (!finite(out)) {
            return fail(QStringLiteral("renormalization overflowed at %1 Hz").arg(in.freqHz));
        }
        result[i] = in;
        assign(&result[i], out);
    }
    return succeed(result);
}

DeembeddingResult normalizeThrough(const QVector<SweepPoint> &data,
                                   const QVector<SweepPoint> &thru, bool forwardOnly)
{
    QString error;
    if (!checkSweep(data, &error, forwardOnly)
        || !checkIncreasingFrequency(thru, QStringLiteral("through"), &error, forwardOnly))
        return fail(error);

    const auto kind = forwardOnly ? ReferenceKind::ForwardThrough : ReferenceKind::Through;
    const auto channels = forwardOnly ? QStringLiteral("S21") : QStringLiteral("S21/S12");
    for (const SweepPoint &p : thru) {
        if (std::abs(p.s21) <= kMinTransmission
            || (!forwardOnly && std::abs(p.s12) <= kMinTransmission)) {
            return fail(QStringLiteral("through %1 is zero or too small at %2 Hz")
                            .arg(channels).arg(p.freqHz));
        }
    }

    QVector<SweepPoint> result = data;
    for (int i = 0; i < result.size(); ++i) {
        SweepPoint &p = result[i];
        SParams through;
        if (!referenceAt(thru, i, p.freqHz, kind, &through, &error))
            return fail(QStringLiteral("through at %1 Hz: %2").arg(p.freqHz).arg(error));
        if (std::abs(through.s21) <= kMinTransmission
            || (!forwardOnly && std::abs(through.s12) <= kMinTransmission)) {
            return fail(QStringLiteral("interpolated through %1 is too small at %2 Hz")
                            .arg(channels).arg(p.freqHz));
        }
        p.s21 /= through.s21;
        if (!forwardOnly)
            p.s12 /= through.s12;
        if (!finite(p.s21) || (!forwardOnly && !finite(p.s12)))
            return fail(QStringLiteral("through normalization overflowed at %1 Hz").arg(p.freqHz));
    }
    return succeed(std::move(result));
}
