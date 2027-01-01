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

bool checkSweep(const QVector<SweepPoint> &points, QString *error)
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
        if (!finite(paramsOf(p))) {
            *error = QStringLiteral("non-finite S parameter at point %1").arg(i);
            return false;
        }
    }
    return true;
}

bool checkIncreasingFrequency(const QVector<SweepPoint> &points, const QString &name,
                              QString *error)
{
    if (!checkSweep(points, error)) {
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

// Recover the two identical fixture halves H from the measured 2x-thru M = H*H.
// The fixture is projected onto the symmetric reciprocal subspace first (S11=S22,
// S12=S21), which makes its ABCD matrix have A == D and det == 1. For such a matrix the
// square root is [[a, B/(2a)], [C/(2a), a]] with a^2 = (A+1)/2. The sign of a is a global
// sign of H; because ABCD->S is invariant under H -> -H, the half network's S parameters (and
// hence all de-embedded results) do not depend on that branch. The sign is still tracked so
// that the ABCD entries {a,b,c} can be interpolated continuously across frequency.
// Points where a is numerically zero cannot be recovered from M alone (a quarter-wave
// lossless half has A = -1 and M = -I, which loses the characteristic impedance); those rare
// points are filled by linear interpolation from their neighbours.
bool buildFixtureHalf(const QVector<SweepPoint> &fixture, QVector<double> *frequencies,
                      QVector<Mat2> *halves, QString *error)
{
    if (!checkIncreasingFrequency(fixture, QStringLiteral("2x-thru"), error))
        return false;

    const int n = fixture.size();
    frequencies->resize(n);
    halves->resize(n);
    QVector<bool> valid(n, false);
    Mat2 previous;
    bool havePrevious = false;

    for (int i = 0; i < n; ++i) {
        const SweepPoint &p = fixture.at(i);
        const SParams s = paramsOf(p);
        (*frequencies)[i] = p.freqHz;
        if (std::abs(s.s21) <= kMinTransmission || std::abs(s.s12) <= kMinTransmission) {
            *error = QStringLiteral("2x-thru S21/S12 is zero or too small at %1 Hz")
                         .arg(p.freqHz);
            return false;
        }

        SParams symmetric = s;
        symmetric.s11 = symmetric.s22 = (s.s11 + s.s22) / 2.0;
        symmetric.s21 = symmetric.s12 = (s.s21 + s.s12) / 2.0;

        Mat2 m;
        if (!sToAbcd(symmetric, kZ0, &m, error)) {
            *error = QStringLiteral("2x-thru at %1 Hz: %2").arg(p.freqHz).arg(*error);
            return false;
        }
        // sToAbcd of a reciprocal symmetric network already yields A == D; average to remove
        // the last floating-point difference before taking the square root.
        const Complex aDiag = (m.a00 + m.a11) / 2.0;
        m.a00 = aDiag;
        m.a11 = aDiag;

        const Complex a = std::sqrt((aDiag + 1.0) / 2.0);
        if (std::abs(a) > 1e-14) {
            Mat2 h{a, m.a01 / (2.0 * a), m.a10 / (2.0 * a), a};
            if (finite(h)) {
                const Mat2 hh = mul(h, h);
                const double tolerance = 1e-8 * magnitudeScale(m);
                const bool square = std::abs(hh.a00 - m.a00) <= tolerance
                                    && std::abs(hh.a01 - m.a01) <= tolerance
                                    && std::abs(hh.a10 - m.a10) <= tolerance
                                    && std::abs(hh.a11 - m.a11) <= tolerance;
                if (square) {
                    if (havePrevious) {
                        const Complex dot =
                            std::conj(previous.a00) * h.a00 + std::conj(previous.a01) * h.a01
                            + std::conj(previous.a10) * h.a10
                            + std::conj(previous.a11) * h.a11;
                        if (dot.real() < 0.0)
                            h = negate(h);
                    }
                    if (!normalizeDeterminant(&h, error))
                        return false;
                    previous = h;
                    havePrevious = true;
                    (*halves)[i] = h;
                    valid[i] = true;
                }
            }
        }
    }

    bool anyValid = false;
    for (int i = 0; i < n; ++i)
        anyValid = anyValid || valid[i];
    if (!anyValid) {
        *error = QStringLiteral("2x-thru half network is singular at every frequency");
        return false;
    }

    for (int i = 0; i < n; ++i) {
        if (valid[i])
            continue;
        // Interpolate this point from up to four surrounding valid points. For a smooth
        // fixture a cubic fit is far more accurate across the singular quarter-wave point
        // than a straight line between the two neighbours (and the determinant
        // normalisation afterward restores the reciprocal half network exactly for a
        // dispersionless line).
        QVector<int> nodes;
        nodes.reserve(n);
        for (int j = 0; j < n; ++j) {
            if (valid[j])
                nodes.append(j);
        }
        std::sort(nodes.begin(), nodes.end(), [&](int x, int y) {
            const double dx = std::abs((*frequencies)[x] - (*frequencies)[i]);
            const double dy = std::abs((*frequencies)[y] - (*frequencies)[i]);
            if (dx != dy)
                return dx < dy;
            return x < y;
        });
        if (nodes.size() > 4)
            nodes.resize(4);
        std::sort(nodes.begin(), nodes.end());
        if (nodes.size() == 1) {
            (*halves)[i] = (*halves)[nodes.first()];
            continue;
        }
        Complex entries[4] = {Complex(0, 0), Complex(0, 0), Complex(0, 0), Complex(0, 0)};
        for (int a : nodes) {
            Complex weight(1.0, 0.0);
            for (int b : nodes) {
                if (b == a)
                    continue;
                weight *= ((*frequencies)[i] - (*frequencies)[b])
                          / ((*frequencies)[a] - (*frequencies)[b]);
            }
            entries[0] += weight * (*halves)[a].a00;
            entries[1] += weight * (*halves)[a].a01;
            entries[2] += weight * (*halves)[a].a10;
            entries[3] += weight * (*halves)[a].a11;
        }
        (*halves)[i] = Mat2{entries[0], entries[1], entries[2], entries[3]};
        if (!normalizeDeterminant(&(*halves)[i], error))
            return false;
    }
    return true;
}

bool interpolateHalf(const QVector<double> &frequencies, const QVector<Mat2> &halves, double f,
                     Mat2 *out, QString *error)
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
    *out = lerp(halves.at(lower), halves.at(index), t);
    return normalizeDeterminant(out, error);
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

// Build the network ABCD facing the VNA connector. Components are listed from the port-1
// side towards the port-2 side: port 1 uses the list order, port 2 uses the mirrored order.
bool networkAbcd(const MatchingNetworkOptions &options, double frequencyHz, Mat2 *out,
                 QString *error)
{
    Mat2 n = identity();
    if (options.port == 1) {
        for (const MatchingComponent &component : options.components) {
            Mat2 c;
            if (!componentAbcd(component, frequencyHz, &c, error))
                return false;
            n = mul(n, c);
        }
    } else {
        for (int i = options.components.size() - 1; i >= 0; --i) {
            Mat2 c;
            if (!componentAbcd(options.components.at(i), frequencyHz, &c, error))
                return false;
            n = mul(n, c);
        }
    }
    *out = n;
    return true;
}

// Reflection coefficient seen through a network (or its inverse) terminated by gammaIn.
bool reflectThroughNetwork(const Mat2 &network, Complex gammaIn, double z0, Complex *gammaOut,
                           QString *error)
{
    const double eps = 1e-12;
    Complex inputImpedance;
    if (std::abs(1.0 - gammaIn) <= eps) {
        // Open termination: take the limit of (A Z_L + B)/(C Z_L + D) as Z_L -> infinity.
        if (std::abs(network.a10) > eps) {
            inputImpedance = network.a00 / network.a10;
        } else if (std::abs(network.a00) <= eps) {
            inputImpedance = network.a01 / network.a11;
        } else {
            *gammaOut = 1.0;
            return true;
        }
    } else {
        const Complex load = z0 * (1.0 + gammaIn) / (1.0 - gammaIn);
        const Complex denominator = network.a10 * load + network.a11;
        const double scale = std::max({1.0, std::abs(network.a10 * load),
                                       std::abs(network.a11)});
        if (std::abs(denominator) <= eps * scale) {
            *error = QStringLiteral("matching network drives the port impedance to infinity");
            return false;
        }
        inputImpedance = (network.a00 * load + network.a01) / denominator;
    }
    const Complex denominator = inputImpedance + z0;
    const double scale = std::max({1.0, std::abs(inputImpedance), z0});
    if (std::abs(denominator) <= eps * scale) {
        *gammaOut = -1.0;
        return true;
    }
    *gammaOut = (inputImpedance - z0) / denominator;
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
    if (!buildFixtureHalf(measured2xThru, &frequencies, &halves, &error))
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
        if (!interpolateHalf(frequencies, halves, in.freqHz, &half, &error))
            return fail(error);

        Mat2 halfInverse;
        if (!inverse(half, &halfInverse)) {
            return fail(QStringLiteral("2x-thru half network is singular at %1 Hz")
                            .arg(in.freqHz));
        }

        Mat2 measured;
        if (!sToAbcd(paramsOf(in), kZ0, &measured, &error)) {
            return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
        }

        // data = H * DUT * H  =>  DUT = H^-1 * data * H^-1
        const Mat2 deembedded = mul(mul(halfInverse, measured), halfInverse);
        SParams out;
        if (!abcdToS(deembedded, kZ0, &out, &error)) {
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
    return succeed(result);
}

DeembeddingResult applyMatchingNetwork(const QVector<SweepPoint> &data,
                                       const MatchingNetworkOptions &options)
{
    if (!options.enabled)
        return succeed(data);

    if (options.port != 1 && options.port != 2)
        return fail(QStringLiteral("matching network port must be 1 or 2"));

    QString error;
    if (!checkSweep(data, &error))
        return fail(error);

    bool singlePort = true;
    for (const SweepPoint &p : data) {
        if (std::abs(p.s21) > kMinTransmission || std::abs(p.s12) > kMinTransmission
            || std::abs(p.s22) > kMinTransmission) {
            singlePort = false;
            break;
        }
    }
    if (singlePort && options.port == 2) {
        return fail(QStringLiteral(
            "single-port sweep has no port 2; matching network can only be attached at port 1"));
    }

    QVector<SweepPoint> result(data.size());
    for (int i = 0; i < data.size(); ++i) {
        const SweepPoint &in = data.at(i);
        Mat2 network;
        if (!networkAbcd(options, in.freqHz, &network, &error)) {
            return fail(QStringLiteral("%1 (point %2)").arg(error).arg(i));
        }

        Mat2 effective = network;
        if (options.deembed && !inverse(network, &effective)) {
            return fail(QStringLiteral("matching network is singular at %1 Hz").arg(in.freqHz));
        }

        const SParams input = paramsOf(in);
        SParams output = input;

        if (std::abs(input.s21) > kMinTransmission) {
            Mat2 measured;
            if (!sToAbcd(input, kZ0, &measured, &error)) {
                return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
            }
            const Mat2 transformed =
                options.port == 1 ? mul(effective, measured) : mul(measured, effective);
            SParams converted;
            if (!abcdToS(transformed, kZ0, &converted, &error)) {
                return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
            }
            output = converted;
        } else {
            // No transmission (one-port or isolated two-port): the ports are uncoupled. Only
            // the selected port's reflection coefficient is changed by the network.
            const Complex gamma = options.port == 1 ? input.s11 : input.s22;
            Complex transformedGamma;
            if (!reflectThroughNetwork(effective, gamma, kZ0, &transformedGamma, &error)) {
                return fail(QStringLiteral("data at %1 Hz: %2").arg(in.freqHz).arg(error));
            }
            if (options.port == 1)
                output.s11 = transformedGamma;
            else
                output.s22 = transformedGamma;
        }

        result[i] = in;
        assign(&result[i], output);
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
                                   const QVector<SweepPoint> &thru)
{
    QString error;
    if (!checkSweep(data, &error))
        return fail(error);
    if (!checkIncreasingFrequency(thru, QStringLiteral("through"), &error))
        return fail(error);

    for (const SweepPoint &p : thru) {
        if (std::abs(p.s21) <= kMinTransmission || std::abs(p.s12) <= kMinTransmission) {
            return fail(QStringLiteral("through S21/S12 is zero or too small at %1 Hz")
                            .arg(p.freqHz));
        }
    }

    QVector<SweepPoint> result(data.size());
    for (int i = 0; i < data.size(); ++i) {
        const SweepPoint &in = data.at(i);
        const double f = in.freqHz;
        if (f < thru.front().freqHz || f > thru.back().freqHz) {
            return fail(QStringLiteral("data frequency %1 Hz is outside the through range")
                            .arg(f));
        }

        auto it = std::lower_bound(thru.begin(), thru.end(), f,
                                   [](const SweepPoint &p, double frequency) {
                                       return p.freqHz < frequency;
                                   });
        const int index = int(it - thru.begin());
        SParams through;
        if (index < thru.size() && thru.at(index).freqHz == f) {
            through = paramsOf(thru.at(index));
        } else {
            if (index <= 0 || index >= thru.size()) {
                return fail(QStringLiteral(
                    "data frequency %1 Hz is outside the through range").arg(f));
            }
            const SweepPoint &low = thru.at(index - 1);
            const SweepPoint &high = thru.at(index);
            const double t = (f - low.freqHz) / (high.freqHz - low.freqHz);
            through = lerp(paramsOf(low), paramsOf(high), t);
        }

        if (std::abs(through.s21) <= kMinTransmission
            || std::abs(through.s12) <= kMinTransmission) {
            return fail(QStringLiteral("interpolated through S21/S12 is zero at %1 Hz").arg(f));
        }

        const SParams s = paramsOf(in);
        SParams out = s;
        out.s21 = s.s21 / through.s21;
        out.s12 = s.s12 / through.s12;
        if (!finite(out)) {
            return fail(QStringLiteral("through normalization overflowed at %1 Hz").arg(f));
        }
        result[i] = in;
        assign(&result[i], out);
    }
    return succeed(result);
}
