#include "calibration.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtMath>
#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;

Complex gammaZ(const Complex &z) { return (z - Z0) / (z + Z0); }
Complex expj(double t) { return Complex(std::cos(t), std::sin(t)); }

// Offset transmission line (delay + loss) per the LibreVNA model.
Complex withOffset(const Complex &g, double f, double delayPs, double loss)
{
    if (delayPs == 0 && loss == 0)
        return g;
    const double w = 2.0 * kPi * f;
    const double delayS = delayPs * 1e-12;
    const double lossO = loss * 1e9;      // GΩ/s → Ω/s
    const double fSqrt = std::sqrt(f / 1e9);
    const double x = (lossO / (2.0 * w)) * fSqrt;
    const Complex Zc(Z0 + x, -x);
    const double a = (lossO * delayS / (2.0 * Z0)) * fSqrt;
    const Complex gammaL(a, w * delayS + a);
    const Complex e2 = expj(-2.0 * gammaL.imag()) * std::exp(-2.0 * gammaL.real());
    const Complex Gamma1 = (Zc - Z0) / (Zc + Z0);
    const Complex num = Gamma1 * ((Complex(1, 0) - e2) - Gamma1 * g) + e2 * g;
    const Complex den = Complex(1, 0) - Gamma1 * (e2 * Gamma1 + g * (Complex(1, 0) - e2));
    return num / den;
}

bool finiteComplex(const Complex &z) { return std::isfinite(z.real()) && std::isfinite(z.imag()); }

QVector<Complex> solve3(const QVector<QVector<Complex>> &A, const QVector<Complex> &b)
{
    QVector<QVector<Complex>> M(3, QVector<Complex>(4));
    double scale = 0;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            if (!finiteComplex(A[r][c])) return {};
            M[r][c] = A[r][c];
            scale = std::max(scale, std::abs(A[r][c]));
        }
        if (!finiteComplex(b[r])) return {};
        M[r][3] = b[r];
    }
    for (int c = 0; c < 3; ++c) {
        int p = c;
        for (int r = c + 1; r < 3; ++r)
            if (std::abs(M[r][c]) > std::abs(M[p][c])) p = r;
        if (std::abs(M[p][c]) <= 1e-12 * scale) return {};
        std::swap(M[c], M[p]);
        for (int r = 0; r < 3; ++r) {
            if (r == c) continue;
            const Complex k = M[r][c] / M[c][c];
            for (int j = c; j < 4; ++j)
                M[r][j] = M[r][j] - k * M[c][j];
        }
    }
    return {M[0][3] / M[0][0], M[1][3] / M[1][1], M[2][3] / M[2][2]};
}

struct SOL3 { Complex e00, e11, T; bool valid = false; };

// M = e00 + T·Γ/(1 − e11·Γ)  ⇔  e00 + (Γ·M)·e11 − Γ·Δe = M, with Δe = e00·e11 − T.
SOL3 solveSOLGeneral(const Complex meas[3], const Complex gam[3])
{
    QVector<QVector<Complex>> A(3, QVector<Complex>(3));
    QVector<Complex> b(3);
    for (int r = 0; r < 3; ++r) {
        for (int j = 0; j < r; ++j) {
            if (std::abs(gam[r] - gam[j]) <= 1e-9 || std::abs(meas[r] - meas[j]) <= 1e-9)
                return {};
        }
        A[r][0] = Complex(1, 0);
        A[r][1] = gam[r] * meas[r];
        A[r][2] = -gam[r];
        b[r] = meas[r];
    }
    const QVector<Complex> x = solve3(A, b);
    if (x.size() != 3) return {};
    const Complex tracking = x[0] * x[1] - x[2];
    if (!finiteComplex(x[0]) || !finiteComplex(x[1]) || !finiteComplex(tracking)
        || std::abs(tracking) <= 1e-12 * std::max({1.0, std::abs(x[0]), std::abs(x[2])}))
        return {};
    return {x[0], x[1], tracking, true};
}

Complex interp(const QVector<double> &freqs, const QVector<Complex> &arr, double f, int &hint)
{
    const int n = freqs.size();
    if (n == 1 || f <= freqs[0]) return arr[0];
    if (f >= freqs[n - 1]) return arr[n - 1];
    int i = std::clamp(hint, 0, n - 2);
    while (i > 0 && freqs[i] > f) --i;
    while (i < n - 2 && freqs[i + 1] < f) ++i;
    hint = i;
    const double df = freqs[i + 1] - freqs[i];
    const double t = df != 0 ? (f - freqs[i]) / df : 0.0;
    return arr[i] + (arr[i + 1] - arr[i]) * t;
}
} // namespace

const CalKit &idealKit()
{
    static const CalKit k = [] {
        CalKit c;
        c.name = QStringLiteral("Ideal");
        return c;
    }();
    return k;
}

const CalKit &smaKit()
{
    static const CalKit k = [] {
        CalKit c = idealKit();
        c.name = QStringLiteral("Generic SMA");
        c.open.c0 = 50;  // fF
        return c;
    }();
    return k;
}

const Correction &noCorrection()
{
    static const Correction c;
    return c;
}

Complex kitGamma(const CalKit &kit, Std std, double f)
{
    const double w = 2.0 * kPi * f;
    if (std == Std::Open) {
        const CalStandard &o = kit.open;
        const double c = o.c0 * 1e-15 + o.c1 * 1e-27 * f + o.c2 * 1e-36 * f * f + o.c3 * 1e-45 * f * f * f;
        const Complex g = c > 0 ? gammaZ(Complex(0, -1.0 / (w * c))) : Complex(1, 0);
        return withOffset(g, f, o.delayPs, o.loss);
    }
    if (std == Std::Short) {
        const CalStandard &s = kit.shrt;
        const double l = s.l0 * 1e-12 + s.l1 * 1e-24 * f + s.l2 * 1e-33 * f * f + s.l3 * 1e-42 * f * f * f;
        return withOffset(gammaZ(Complex(0, w * l)), f, s.delayPs, s.loss);
    }
    const CalStandard &l = kit.load;
    Complex z(l.r, 0);
    if (l.cFirst) z = z + Complex(0, w * l.lPh * 1e-12);
    if (l.cParallel > 0) {
        const Complex zc(0, -1.0 / (w * l.cParallel * 1e-12));
        z = (z * zc) / (z + zc);
    }
    if (!l.cFirst) z = z + Complex(0, w * l.lPh * 1e-12);
    return withOffset(gammaZ(z), f, l.delayPs, l.loss);
}

Complex correctS11(const Complex &m, const Complex &e00, const Complex &e11, const Complex &T)
{
    const Complex d = m - e00;
    return d / (T + e11 * d);
}

static bool isIdeal(const CalKit &k)
{
    return k.open.c0 == 0 && k.open.c1 == 0 && k.open.c2 == 0 && k.open.c3 == 0 && k.open.delayPs == 0 && k.open.loss == 0
        && k.shrt.l0 == 0 && k.shrt.l1 == 0 && k.shrt.l2 == 0 && k.shrt.l3 == 0 && k.shrt.delayPs == 0 && k.shrt.loss == 0
        && k.load.r == 50 && k.load.lPh == 0 && k.load.cParallel == 0 && k.load.delayPs == 0 && k.load.loss == 0;
}

bool calDataIsWellFormed(const CalData &cal, QString *error)
{
    auto fail = [&](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    const int n = cal.freqs.size();
    if (n == 0)
        return fail(QStringLiteral("Calibration has no frequency points."));
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(cal.freqs[i]) || cal.freqs[i] <= 0
            || (i > 0 && cal.freqs[i] <= cal.freqs[i - 1]))
            return fail(QStringLiteral("Calibration frequencies must be finite, positive, and increasing."));
    }
    auto exactOrEmpty = [n](const QVector<Complex> &v) { return v.isEmpty() || v.size() == n; };
    const QVector<const QVector<Complex> *> arrays = {
        &cal.open, &cal.shrt, &cal.load, &cal.isolation, &cal.thru, &cal.thru11,
        &cal.stdOpen, &cal.stdShort, &cal.stdLoad, &cal.stdThru};
    for (const auto *v : arrays) {
        if (!exactOrEmpty(*v))
            return fail(QStringLiteral("Calibration data vector length does not match the frequency grid."));
        if (!std::all_of(v->cbegin(), v->cend(), finiteComplex))
            return fail(QStringLiteral("Calibration contains a non-finite measurement or standard."));
    }
    const bool anyEcalRefl = !cal.stdOpen.isEmpty() || !cal.stdShort.isEmpty() || !cal.stdLoad.isEmpty();
    if (anyEcalRefl && (cal.stdOpen.isEmpty() || cal.stdShort.isEmpty() || cal.stdLoad.isEmpty()))
        return fail(QStringLiteral("Electronic calibration requires Open, Short, and Load standards."));
    if (error)
        error->clear();
    return true;
}

double residualDirectivityDb(const CalData &cal, const ErrorTerms &terms)
{
    if (!terms.valid || cal.freqs.isEmpty())
        return std::numeric_limits<double>::quiet_NaN();
    const QVector<Complex> *raw = nullptr;
    if (cal.load.size() == cal.freqs.size())
        raw = &cal.load;
    if (!raw || terms.e00.size() != cal.freqs.size() || terms.e11.size() != cal.freqs.size()
        || terms.T.size() != cal.freqs.size())
        return std::numeric_limits<double>::quiet_NaN();
    double worst = 0.0;
    for (int i = 0; i < cal.freqs.size(); ++i) {
        const Complex got = correctS11(raw->at(i), terms.e00[i], terms.e11[i], terms.T[i]);
        const Complex ideal = cal.stdLoad.size() == cal.freqs.size()
            ? cal.stdLoad[i] : kitGamma(cal.kit, Std::Load, cal.freqs[i]);
        if (!finiteComplex(got) || !finiteComplex(ideal))
            return std::numeric_limits<double>::quiet_NaN();
        worst = std::max(worst, std::abs(got - ideal));
    }
    return 20.0 * std::log10(std::max(worst, 1e-15));
}

ErrorTerms computeErrorTerms(const CalData &cal)
{
    ErrorTerms t;
    const int n = cal.freqs.size();
    if (!calDataIsWellFormed(cal) || n == 0)
        return t;
    t.freqs = cal.freqs;
    const CalKit &kit = cal.kit;
    const bool haveEcalRefl = !cal.stdOpen.isEmpty();

    if (!cal.open.isEmpty() && !cal.shrt.isEmpty() && !cal.load.isEmpty()) {
        t.e00.resize(n); t.e11.resize(n); t.T.resize(n);
        if (haveEcalRefl) {
            for (int i = 0; i < n; ++i) {
                const Complex meas[3] = {cal.open[i], cal.shrt[i], cal.load[i]};
                const Complex gam[3] = {cal.stdOpen[i], cal.stdShort[i], cal.stdLoad[i]};
                const SOL3 e = solveSOLGeneral(meas, gam);
                if (!e.valid) return ErrorTerms{};
                t.e00[i] = e.e00; t.e11[i] = e.e11; t.T[i] = e.T;
            }
        } else if (isIdeal(kit)) {
            for (int i = 0; i < n; ++i) {
                const Complex a = cal.open[i] - cal.load[i];
                const Complex b = cal.shrt[i] - cal.load[i];
                const Complex amb = a - b;
                const double scale = std::max({1.0, std::abs(cal.open[i]), std::abs(cal.shrt[i]), std::abs(cal.load[i])});
                if (!finiteComplex(a) || !finiteComplex(b) || std::abs(amb) <= 1e-12 * scale
                    || std::abs(a) <= 1e-12 * scale || std::abs(b) <= 1e-12 * scale)
                    return ErrorTerms{};
                t.e00[i] = cal.load[i];
                t.e11[i] = (a + b) / amb;
                t.T[i] = -2.0 * a * b / amb;
                if (!finiteComplex(t.e11[i]) || !finiteComplex(t.T[i]))
                    return ErrorTerms{};
            }
        } else {
            for (int i = 0; i < n; ++i) {
                const double f = cal.freqs[i];
                const Complex meas[3] = {cal.open[i], cal.shrt[i], cal.load[i]};
                const Complex gam[3] = {kitGamma(kit, Std::Open, f), kitGamma(kit, Std::Short, f), kitGamma(kit, Std::Load, f)};
                const SOL3 e = solveSOLGeneral(meas, gam);
                if (!e.valid) return ErrorTerms{};
                t.e00[i] = e.e00; t.e11[i] = e.e11; t.T[i] = e.T;
            }
        }
        t.valid = true;
    } else if (!cal.open.isEmpty() || !cal.shrt.isEmpty()) {
        // Response-only reflection calibration (with directivity if a load was measured).
        t.e00.resize(n); t.e11.resize(n); t.T.resize(n);
        const QVector<Complex> &src = !cal.open.isEmpty() ? cal.open : cal.shrt;
        for (int i = 0; i < n; ++i) {
            t.e00[i] = !cal.load.isEmpty() ? cal.load[i] : Complex(0, 0);
            t.e11[i] = Complex(0, 0);
            const double f = cal.freqs[i];
            const Complex g = kitGamma(kit, !cal.open.isEmpty() ? Std::Open : Std::Short, f);
            if (!finiteComplex(g) || std::abs(g) <= 1e-12 || !finiteComplex(src[i])
                || !finiteComplex(t.e00[i]) || std::abs(src[i] - t.e00[i]) <= 1e-12)
                return ErrorTerms{};
            t.T[i] = (src[i] - t.e00[i]) / g;
            if (!finiteComplex(t.T[i]) || std::abs(t.T[i]) <= 1e-12)
                return ErrorTerms{};
        }
        t.valid = true;
    }

    if (!cal.isolation.isEmpty())
        t.iso = cal.isolation;

    if (!cal.thru.isEmpty()) {
        t.thruTrue.resize(n);
        if (!cal.stdThru.isEmpty()) {
            t.thruTrue = cal.stdThru;
        } else {
            for (int i = 0; i < n; ++i) {
                const double f = cal.freqs[i];
                const double w = 2.0 * kPi * f;
                const double delayS = kit.thru.delayPs * 1e-12;
                const double lossO = kit.thru.loss * 1e9;
                const double a = (lossO * delayS / (2.0 * Z0)) * std::sqrt(f / 1e9);
                t.thruTrue[i] = expj(-(w * delayS + a)) * std::exp(-a);
            }
        }
        t.tr.resize(n);
        t.enhancedResponse = cal.enhancedResponse && !cal.thru11.isEmpty()
            && !cal.open.isEmpty() && !cal.shrt.isEmpty() && !cal.load.isEmpty();
        if (t.enhancedResponse)
            t.e22.resize(n);
        for (int i = 0; i < n; ++i) {
            const Complex x = t.iso.isEmpty() ? cal.thru[i] : cal.thru[i] - t.iso[i];
            const Complex s21t = t.thruTrue[i];
            if (!finiteComplex(x) || !finiteComplex(s21t) || std::abs(s21t) <= 1e-12)
                return ErrorTerms{};
            t.tr[i] = x / s21t;
            if (t.enhancedResponse) {
                // SOL gives the input reflection of the terminated thru, already including
                // both trips along the line. Use the same 1 - e11*Gamma_in as on the DUT.
                const Complex input = correctS11(cal.thru11[i], t.e00[i], t.e11[i], t.T[i]);
                t.e22[i] = input / (s21t * s21t);
                if (!finiteComplex(t.e22[i])) return ErrorTerms{};
                t.tr[i] *= 1.0 - t.e11[i] * input;
            }
            if (!finiteComplex(t.tr[i]) || std::abs(t.tr[i]) <= 1e-12)
                return ErrorTerms{};
        }
        t.valid = true;
    }
    return t;
}

bool calInterpolates(const QVector<SweepPoint> &raw, const ErrorTerms &terms)
{
    if (raw.isEmpty() || terms.freqs.isEmpty())
        return false;
    if (raw.size() != terms.freqs.size())
        return true;
    for (int i = 0; i < raw.size(); ++i) {
        const double a = raw[i].freqHz, b = terms.freqs[i];
        if (std::abs(a - b) > std::max(1.0, std::abs(b) * 1e-9))
            return true;
    }
    return false;
}

bool calOutOfRange(const QVector<SweepPoint> &raw, const ErrorTerms &terms)
{
    if (raw.isEmpty() || terms.freqs.isEmpty())
        return false;
    const double lo = terms.freqs.first(), hi = terms.freqs.last();
    const double tol = std::max(1.0, std::abs(hi) * 1e-9);
    for (const SweepPoint &p : raw)
        if (p.freqHz < lo - tol || p.freqHz > hi + tol)
            return true;
    return false;
}

QVector<SweepPoint> applyCalibration(const QVector<SweepPoint> &raw, const ErrorTerms &terms,
                                     const Correction &corr)
{
    const bool same = raw.size() == terms.freqs.size() && !calInterpolates(raw, terms);
    int hint = 0;
    const double off = std::pow(10.0, corr.s21OffsetDb / 20.0);
    const double off12 = std::pow(10.0, corr.s12OffsetDb / 20.0);
    QVector<SweepPoint> out;
    out.reserve(raw.size());
    for (int i = 0; i < raw.size(); ++i) {
        const SweepPoint &p = raw[i];
        Complex s11 = p.s11, s21 = p.s21, s12 = p.s12, s22 = p.s22;
        auto at = [&](const QVector<Complex> &a) -> Complex {
            return same ? a[i] : interp(terms.freqs, a, p.freqHz, hint);
        };
        if (terms.valid && !terms.e00.isEmpty() && !terms.e11.isEmpty() && !terms.T.isEmpty())
            s11 = correctS11(p.s11, at(terms.e00), at(terms.e11), at(terms.T));
        Complex x = terms.iso.isEmpty() ? p.s21 : p.s21 - at(terms.iso);
        if (!terms.tr.isEmpty()) {
            x = x / at(terms.tr);
            if (terms.enhancedResponse)
                x = x * (Complex(1, 0) - at(terms.e11) * s11);
        }
        s21 = x;

        const double w = 2.0 * kPi * p.freqHz;
        if (corr.s11Delay != 0)
            s11 = s11 * expj(w * corr.s11Delay);
        const double s11LossDb = corr.s11DcLossDb
            + (corr.s11LossFreq != 0 ? corr.s11LossDb * std::sqrt(p.freqHz / corr.s11LossFreq) : 0.0);
        if (s11LossDb != 0)
            s11 = s11 * std::pow(10.0, s11LossDb / 10.0);
        if (corr.s21Delay != 0)
            s21 = s21 * expj(w * corr.s21Delay);
        if (off != 1.0)
            s21 = s21 * off;
        if (corr.s12Delay != 0)
            s12 = s12 * expj(w * corr.s12Delay);
        if (off12 != 1.0)
            s12 = s12 * off12;
        // Port 2 has its own delay and loss terms (the reference implementation's S22 group); they only matter on a
        // two-port instrument, where S22 is a real measurement rather than a copy of S11.
        if (corr.s22Delay != 0)
            s22 = s22 * expj(w * corr.s22Delay);
        const double s22LossDb = corr.s22DcLossDb
            + (corr.s22LossFreq != 0 ? corr.s22LossDb * std::sqrt(p.freqHz / corr.s22LossFreq) : 0.0);
        if (s22LossDb != 0)
            s22 = s22 * std::pow(10.0, s22LossDb / 10.0);

        SweepPoint q = p;
        q.s11 = s11;
        q.s21 = s21;
        q.s12 = s12;
        q.s22 = s22;
        out.append(q);
    }
    return out;
}

bool parseLibreVnaCalkit(const QString &text, CalKit *kit, CalKit *male, CalKit *female,
                         bool *separate, QString *error)
{
    if (separate) *separate = false;
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &perr);
    if (perr.error != QJsonParseError::NoError) {
        if (error) *error = QStringLiteral("Not valid JSON.");
        return false;
    }
    const QJsonObject j = doc.object();
    const QJsonArray standards = j.value("standards").toArray();
    if (standards.isEmpty()) {
        if (error) *error = QStringLiteral("Not a LibreVNA calibration kit (missing \"standards\").");
        return false;
    }
    auto ofType = [&](const QString &type) {
        QVector<QJsonObject> out;
        for (const QJsonValue &v : standards) {
            const QJsonObject s = v.toObject();
            if (s.value("type").toString() == type)
                out << s.value("params").toObject();
        }
        return out;
    };
    const QVector<QJsonObject> open = ofType(QStringLiteral("Open"));
    const QVector<QJsonObject> shrt = ofType(QStringLiteral("Short"));
    const QVector<QJsonObject> load = ofType(QStringLiteral("Load"));
    const QVector<QJsonObject> thru = ofType(QStringLiteral("Through"));
    if (open.isEmpty() || shrt.isEmpty() || load.isEmpty()) {
        if (error) *error = QStringLiteral("Calibration kit is missing OPEN / SHORT / LOAD standards.");
        return false;
    }
    auto toKit = [](const QJsonObject &o, const QJsonObject &s, const QJsonObject &l, const QJsonObject &t, const QString &nm) {
        CalKit k;
        k.name = nm;
        k.open.c0 = o.value("C0").toDouble(0); k.open.c1 = o.value("C1").toDouble(0);
        k.open.c2 = o.value("C2").toDouble(0); k.open.c3 = o.value("C3").toDouble(0);
        k.open.delayPs = o.value("delay").toDouble(0); k.open.loss = o.value("loss").toDouble(0);
        k.shrt.l0 = s.value("L0").toDouble(0); k.shrt.l1 = s.value("L1").toDouble(0);
        k.shrt.l2 = s.value("L2").toDouble(0); k.shrt.l3 = s.value("L3").toDouble(0);
        k.shrt.delayPs = s.value("delay").toDouble(0); k.shrt.loss = s.value("loss").toDouble(0);
        k.load.r = l.value("resistance").toDouble(50);
        k.load.lPh = l.value("Lseries").toDouble(0) / 1e-12;      // H → pH
        k.load.cParallel = l.value("Cparallel").toDouble(0) / 1e-12;  // F → pF
        k.load.cFirst = l.value("Cfirst").toBool(true);
        k.load.delayPs = l.value("delay").toDouble(0); k.load.loss = l.value("loss").toDouble(0);
        k.thru.delayPs = t.value("delay").toDouble(0); k.thru.loss = t.value("loss").toDouble(0);
        return k;
    };
    const bool sep = open.size() > 1 || shrt.size() > 1 || load.size() > 1;
    const QString desc = j.value("Description").toString();
    const QString name = desc.isEmpty() ? QStringLiteral("Imported kit") : desc;
    if (separate) *separate = sep;
    if (!sep) {
        if (kit) *kit = toKit(open[0], shrt[0], load[0], thru.value(0), name);
        return true;
    }
    auto pick = [](const QVector<QJsonObject> &arr, bool fem) {
        for (const QJsonObject &p : arr)
            if (p.value("name").toString().contains("female", Qt::CaseInsensitive) == fem)
                return p;
        return arr.value(fem && arr.size() > 1 ? 1 : 0);
    };
    if (male) *male = toKit(pick(open, false), pick(shrt, false), pick(load, false), thru.value(0), QStringLiteral("Male"));
    if (female) *female = toKit(pick(open, true), pick(shrt, true), pick(load, true), thru.value(0), QStringLiteral("Female"));
    return true;
}

QString serializeLibreVnaCalkit(const CalKit &kit)
{
    QJsonArray standards;
    auto add = [&](const QString &type, const QJsonObject &params) {
        QJsonObject s;
        s["type"] = type;
        s["params"] = params;
        standards.append(s);
    };
    auto base = [](const CalKit &k) {
        QJsonObject p;
        p["name"] = "Default";
        p["Z0"] = 50;
        return p;
    };
    QJsonObject op = base(kit);
    op["delay"] = kit.open.delayPs; op["loss"] = kit.open.loss;
    op["C0"] = kit.open.c0; op["C1"] = kit.open.c1; op["C2"] = kit.open.c2; op["C3"] = kit.open.c3;
    add(QStringLiteral("Open"), op);
    QJsonObject sp = base(kit);
    sp["delay"] = kit.shrt.delayPs; sp["loss"] = kit.shrt.loss;
    sp["L0"] = kit.shrt.l0; sp["L1"] = kit.shrt.l1; sp["L2"] = kit.shrt.l2; sp["L3"] = kit.shrt.l3;
    add(QStringLiteral("Short"), sp);
    QJsonObject lp = base(kit);
    lp["delay"] = kit.load.delayPs; lp["loss"] = kit.load.loss;
    lp["resistance"] = kit.load.r;
    lp["Cparallel"] = kit.load.cParallel * 1e-12;
    lp["Lseries"] = kit.load.lPh * 1e-12;
    lp["Cfirst"] = kit.load.cFirst;
    add(QStringLiteral("Load"), lp);
    QJsonObject tp = base(kit);
    tp["delay"] = kit.thru.delayPs; tp["loss"] = kit.thru.loss;
    add(QStringLiteral("Through"), tp);

    QJsonObject j;
    j["Description"] = kit.name;
    j["Manufacturer"] = "ZeenkoVNA";
    j["Serialnumber"] = "";
    j["standards"] = standards;
    j["version"] = "ZeenkoVNA";
    return QString::fromUtf8(QJsonDocument(j).toJson(QJsonDocument::Indented));
}
