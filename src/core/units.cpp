#include "units.h"
#include <algorithm>
#include <cmath>
#include <limits>

static const struct { double k; QString p; } kPrefixes[] = {
    {1e12, "T"}, {1e9, "G"}, {1e6, "M"}, {1e3, "k"}, {1, ""},
    {1e-3, "m"}, {1e-6, "µ"}, {1e-9, "n"}, {1e-12, "p"}, {1e-15, "f"},
};

QString si(double v, const QString &unit, int digits)
{
    if (!std::isfinite(v))
        return v > 0 ? QStringLiteral("∞") : v < 0 ? QStringLiteral("−∞") : QStringLiteral("—");
    if (v == 0)
        return (QStringLiteral("0 ") + unit).trimmed();
    const double a = std::abs(v);
    for (const auto &pf : kPrefixes) {
        if (a >= pf.k * 0.9999995) {
            const double x = v / pf.k;
            const double ax = std::abs(x);
            const int d = std::max(0, digits - (ax >= 100 ? 3 : ax >= 10 ? 2 : 1));
            return (QString::number(x, 'f', d) + QLatin1Char(' ') + pf.p + unit).trimmed();
        }
    }
    return (QString::number(v, 'e', digits - 1) + QLatin1Char(' ') + unit).trimmed();
}

QString fmtHz(double f, int digits)
{
    const double a = std::abs(f);
    if (a >= 1e9) return QString::number(f / 1e9, 'f', std::min(digits, 6)) + QStringLiteral(" GHz");
    if (a >= 1e6) return QString::number(f / 1e6, 'f', std::min(digits, 6)) + QStringLiteral(" MHz");
    if (a >= 1e3) return QString::number(f / 1e3, 'f', std::min(digits, 3)) + QStringLiteral(" kHz");
    return QString::number(f, 'f', 0) + QStringLiteral(" Hz");
}

QString fmtHzShort(double f)
{
    auto trim = [](QString s) {
        while (s.endsWith(QLatin1Char('0'))) s.chop(1);
        if (s.endsWith(QLatin1Char('.'))) s.chop(1);
        return s;
    };
    const double a = std::abs(f);
    if (a >= 1e9) return trim(QString::number(f / 1e9, 'f', 3)) + QLatin1Char('G');
    if (a >= 1e6) return trim(QString::number(f / 1e6, 'f', 3)) + QLatin1Char('M');
    if (a >= 1e3) return trim(QString::number(f / 1e3, 'f', 2)) + QLatin1Char('k');
    return QString::number(f, 'f', 0);
}

double parseHz(const QString &s, bool *ok)
{
    const QString t = s.trimmed();
    if (ok) *ok = false;
    int i = 0;
    if (t.isEmpty()) return 0;
    // numeric part
    int start = i;
    if (t[i] == QLatin1Char('+') || t[i] == QLatin1Char('-')) ++i;
    while (i < t.size() && (t[i].isDigit() || t[i] == QLatin1Char('.'))) ++i;
    if (i == start) return 0;
    double v = t.mid(start, i - start).toDouble(ok);
    if (ok && !*ok) return 0;
    // optional exponent
    if (i < t.size() && (t[i] == QLatin1Char('e') || t[i] == QLatin1Char('E'))) {
        int j = i + 1;
        if (j < t.size() && (t[j] == QLatin1Char('+') || t[j] == QLatin1Char('-'))) ++j;
        while (j < t.size() && t[j].isDigit()) ++j;
        v *= std::pow(10.0, t.mid(i + 1, j - i - 1).toDouble());
        i = j;
    }
    // unit prefix
    if (i < t.size()) {
        const QChar c = t[i];
        const QString u = t.mid(i).trimmed().toLower();
        if (u == QLatin1String("k") || u == QLatin1String("khz")) v *= 1e3;
        else if (u == QLatin1String("m") || u == QLatin1String("mhz")) v *= 1e6;
        else if (u == QLatin1String("g") || u == QLatin1String("ghz")) v *= 1e9;
        else if (c.isDigit() || c == QLatin1Char(' ') || c == QLatin1Char('h') || c == QLatin1Char('z') || c == QLatin1Char('H') || c == QLatin1Char('Z')) { /* plain Hz */ }
        else return 0;
    }
    if (ok) *ok = true;
    return v;
}

double parseSI(const QString &s, bool *ok)
{
    const QString t = s.trimmed();
    if (ok) *ok = false;
    if (t.isEmpty()) return 0;
    int i = 0;
    if (t[i] == QLatin1Char('+') || t[i] == QLatin1Char('-')) ++i;
    const int start = i;
    while (i < t.size() && (t[i].isDigit() || t[i] == QLatin1Char('.'))) ++i;
    double v = t.mid(start, i - start).toDouble(ok);
    if (ok && !*ok) return 0;
    if (i < t.size()) {
        const QString p = t.mid(i).trimmed();
        if (p == QLatin1String("f")) v *= 1e-15;
        else if (p == QLatin1String("p")) v *= 1e-12;
        else if (p == QLatin1String("n")) v *= 1e-9;
        else if (p == QLatin1String("u") || p == QLatin1String("µ")) v *= 1e-6;
        else if (p == QLatin1String("m")) v *= 1e-3;
        else if (p == QLatin1String("k")) v *= 1e3;
        else if (p == QLatin1String("M")) v *= 1e6;
        else if (p == QLatin1String("G")) v *= 1e9;
        else if (!p.isEmpty()) return 0;
    }
    if (ok) *ok = true;
    return v;
}

double niceStep(double raw)
{
    if (!(raw > 0) || !std::isfinite(raw)) return 1;
    const double p = std::pow(10.0, std::floor(std::log10(raw)));
    const double m = raw / p;
    return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10) * p;
}

double stepScale(double v, int dir)
{
    if (!(v > 0) || !std::isfinite(v))
        return dir > 0 ? 10.0 : 1.0;
    static const double seq[4] = {1.0, 2.0, 5.0, 10.0};
    const double e = std::floor(std::log10(v));
    const double p = std::pow(10.0, e);
    const double m = v / p;
    if (dir > 0) {
        for (double x : seq)
            if (x > m + 1e-9)
                return x * p;
        return 10.0 * p;
    }
    for (int i = 3; i >= 0; --i)
        if (seq[i] < m - 1e-9)
            return seq[i] * p;
    return 5.0 * std::pow(10.0, e - 1.0);
}

AutoScale autoScaleFor(double lo, double hi, int divisions)
{
    AutoScale r;
    if (!std::isfinite(lo) || !std::isfinite(hi) || divisions <= 0 || hi < lo)
        return r;
    if (hi - lo < 1e-15) {
        const double d = std::abs(hi) * 0.1 > 0 ? std::abs(hi) * 0.1 : 1.0;
        lo -= d;
        hi += d;
    }
    const double n = divisions;
    double perDiv = niceStep((hi - lo) / n);
    double ref = std::floor(lo / perDiv) * perDiv;
    if (ref + perDiv * n < hi) {
        perDiv = niceStep((hi - ref) / n);
        ref = std::floor(lo / perDiv) * perDiv;
    }
    r.perDiv = perDiv;
    r.ref = ref;
    return r;
}

AutoScale autoScaleValues(const QVector<double> &values, int divisions, double clampLo, double clampHi)
{
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for (double v : values) {
        if (!std::isfinite(v))
            continue;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    if (!std::isfinite(lo) || !std::isfinite(hi))
        return AutoScale();  // no data: 1 unit/div around 0
    if (clampLo != 0.0)
        lo = clampLo;
    if (clampHi != 0.0)
        hi = std::min(hi, clampHi);
    return autoScaleFor(lo, hi, divisions);
}
