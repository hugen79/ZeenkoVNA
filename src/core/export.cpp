#include "export.h"
#include <QDateTime>
#include <algorithm>
#include <cmath>
#include <limits>

static QString num(double v, int digits = 12)
{
    return QString::number(v, 'g', digits);
}

// S-parameter columns use exponential notation, like WebVNA's writer (toExponential(9)).
static void appendNumber(QString &out, double value)
{
    out += QString::number(value, 'e', 9);
}

static void appendPair(QString &out, const Complex &c, TouchstoneFormat fmt)
{
    double a = c.real(), b = c.imag();
    if (fmt == TouchstoneFormat::MA) {
        a = std::abs(c);
        b = std::arg(c) * 180.0 / 3.14159265358979323846;
    } else if (fmt == TouchstoneFormat::DB) {
        a = 20.0 * std::log10(std::max(std::abs(c), 1e-15));
        b = std::arg(c) * 180.0 / 3.14159265358979323846;
    }
    out += QStringLiteral(" ");
    appendNumber(out, a);
    out += QLatin1Char(' ');
    appendNumber(out, b);
}

static const char *formatTag(TouchstoneFormat fmt)
{
    switch (fmt) {
    case TouchstoneFormat::MA: return "MA";
    case TouchstoneFormat::DB: return "DB";
    case TouchstoneFormat::RI:
    default: return "RI";
    }
}

static QString header(TouchstoneFormat fmt, double z0, const QStringList &metadata)
{
    QString out;
    out.reserve(96 + metadata.size() * 48);
    out += QStringLiteral("! ZeenkoVNA ");
    out += QDateTime::currentDateTime().toString(Qt::ISODate);
    out += QLatin1Char('\n');
    for (const QString &entry : metadata) {
        QString line = entry;
        line.replace(QLatin1Char('\r'), QLatin1Char(' '));
        line.replace(QLatin1Char('\n'), QLatin1Char(' '));
        out += QStringLiteral("! ");
        out += line;
        out += QLatin1Char('\n');
    }
    out += QStringLiteral("# Hz S ");
    out += QString::fromLatin1(formatTag(fmt));
    out += QStringLiteral(" R ");
    out += num(z0);
    out += QLatin1Char('\n');
    return out;
}

QString touchstoneS1P(const QVector<SweepPoint> &data, double z0, TouchstoneFormat fmt,
                      const QStringList &metadata)
{
    QString out = header(fmt, z0, metadata);
    out.reserve(out.size() + data.size() * 64);
    for (const SweepPoint &p : data) {
        out += num(p.freqHz, std::numeric_limits<double>::max_digits10);
        appendPair(out, p.s11, fmt);
        out += QLatin1Char('\n');
    }
    return out;
}

QString touchstoneS2P(const QVector<SweepPoint> &data, double z0, TouchstoneFormat fmt,
                      const QStringList &metadata, bool reverseMeasured)
{
    QStringList annotated = metadata;
    if (!reverseMeasured) {
        annotated << QStringLiteral("ZeenkoVNA-reverse-measured: false");
        annotated << QStringLiteral("S12 and S22 were not measured: S12 is copied from S21; S22 is set to zero.");
    }
    QString out = header(fmt, z0, annotated);
    out.reserve(out.size() + data.size() * 160);
    const Complex isolation(0.0, 0.0);
    for (const SweepPoint &p : data) {
        out += num(p.freqHz, std::numeric_limits<double>::max_digits10);
        appendPair(out, p.s11, fmt);
        appendPair(out, p.s21, fmt);
        // Preserve the current LiteVNA convention unless the caller confirms this trace is a
        // true four-parameter measurement.
        appendPair(out, reverseMeasured ? p.s12 : p.s21, fmt);
        appendPair(out, reverseMeasured ? p.s22 : isolation, fmt);
        out += QLatin1Char('\n');
    }
    return out;
}

QString csvExport(const QVector<SweepPoint> &data, bool reverseMeasured)
{
    QString out = QStringLiteral("Frequency Hz,S11 Re,S11 Im,S21 Re,S21 Im");
    if (reverseMeasured)
        out += QStringLiteral(",S12 Re,S12 Im,S22 Re,S22 Im");
    out += QLatin1Char('\n');

    for (const SweepPoint &p : data) {
        out += QStringLiteral("%1,%2,%3,%4,%5")
                   .arg(num(p.freqHz, std::numeric_limits<double>::max_digits10), num(p.s11.real()), num(p.s11.imag()),
                        num(p.s21.real()), num(p.s21.imag()));
        if (reverseMeasured)
            out += QStringLiteral(",%1,%2,%3,%4")
                       .arg(num(p.s12.real()), num(p.s12.imag()), num(p.s22.real()), num(p.s22.imag()));
        out += QLatin1Char('\n');
    }
    return out;
}
