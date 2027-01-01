#include "tracepipeline.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr double kPi = 3.14159265358979323846;

class Expression {
public:
    Expression(const QString &text, double x, double m) : s(text), xValue(x), mValue(m) {}
    double evaluate(bool *ok, QString *error)
    {
        double result = expression();
        skip();
        if (!ok_ || pos != s.size()) {
            ok_ = false;
            if (error && error->isEmpty())
                *error = QStringLiteral("Invalid math expression near position %1.").arg(pos + 1);
        }
        *ok = ok_;
        return ok_ ? result : std::numeric_limits<double>::quiet_NaN();
    }
private:
    void skip() { while (pos < s.size() && s[pos].isSpace()) ++pos; }
    bool consume(QChar c) { skip(); if (pos < s.size() && s[pos] == c) { ++pos; return true; } return false; }
    double expression()
    {
        double v = term();
        for (;;) {
            skip();
            if (consume('+')) v += term();
            else if (consume('-')) v -= term();
            else return v;
        }
    }
    double term()
    {
        double v = unary();
        for (;;) {
            skip();
            if (consume('*')) v *= unary();
            else if (consume('/')) { double d = unary(); v = d == 0.0 ? nan() : v / d; }
            else return v;
        }
    }
    double power()
    {
        double v = primary();
        if (consume('^')) {
            double e = unary();
            if (!std::isfinite(v) || !std::isfinite(e)) return nan();
            v = std::pow(v, e);
        }
        return v;
    }
    double unary()
    {
        if (consume('+')) return unary();
        if (consume('-')) return -unary();
        return power();
    }
    double primary()
    {
        skip();
        if (consume('(')) {
            double v = expression();
            if (!consume(')')) { invalid(); return nan(); }
            return v;
        }
        if (pos >= s.size()) { invalid(); return nan(); }
        if (s[pos].isDigit() || s[pos] == QLatin1Char('.')) {
            const int begin = pos;
            bool seenDot = false;
            while (pos < s.size() && (s[pos].isDigit() || (!seenDot && s[pos] == QLatin1Char('.')))) {
                if (s[pos] == QLatin1Char('.')) seenDot = true;
                ++pos;
            }
            if (pos < s.size() && (s[pos] == QLatin1Char('e') || s[pos] == QLatin1Char('E'))) {
                ++pos;
                if (pos < s.size() && (s[pos] == QLatin1Char('+') || s[pos] == QLatin1Char('-'))) ++pos;
                while (pos < s.size() && s[pos].isDigit()) ++pos;
            }
            bool ok = false;
            const double v = s.mid(begin, pos - begin).toDouble(&ok);
            if (!ok || !std::isfinite(v)) { invalid(); return nan(); }
            return v;
        }
        if (s[pos].isLetter() || s[pos] == QLatin1Char('_')) {
            const int begin = pos;
            while (pos < s.size() && (s[pos].isLetterOrNumber() || s[pos] == QLatin1Char('_'))) ++pos;
            const QString name = s.mid(begin, pos - begin);
            if (consume('(')) {
                QVector<double> args;
                skip();
                if (!consume(')')) {
                    for (;;) {
                        args << expression();
                        if (consume(')')) break;
                        if (!consume(',')) { invalid(); return nan(); }
                    }
                }
                return function(name, args);
            }
            if (name.compare(QLatin1String("x"), Qt::CaseInsensitive) == 0) return xValue;
            if (name.compare(QLatin1String("m"), Qt::CaseInsensitive) == 0) return mValue;
            if (name.compare(QLatin1String("pi"), Qt::CaseInsensitive) == 0) return kPi;
            invalid();
            return nan();
        }
        invalid();
        return nan();
    }
    double function(const QString &name, const QVector<double> &a)
    {
        const QString n = name.toLower();
        if (a.size() != 1 && a.size() != 2) { invalid(); return nan(); }
        if (a.size() == 2 && n == QLatin1String("min")) return std::min(a[0], a[1]);
        if (a.size() == 2 && n == QLatin1String("max")) return std::max(a[0], a[1]);
        if (a.size() == 2 && n == QLatin1String("pow")) return std::pow(a[0], a[1]);
        if (a.size() != 1) { invalid(); return nan(); }
        const double v = a[0];
        if (n == QLatin1String("abs")) return std::abs(v);
        if (n == QLatin1String("sqrt")) return v < 0 ? nan() : std::sqrt(v);
        if (n == QLatin1String("log10")) return v <= 0 ? nan() : std::log10(v);
        if (n == QLatin1String("log")) return v <= 0 ? nan() : std::log(v);
        if (n == QLatin1String("exp")) return std::exp(v);
        if (n == QLatin1String("sin")) return std::sin(v);
        if (n == QLatin1String("cos")) return std::cos(v);
        if (n == QLatin1String("tan")) return std::tan(v);
        invalid();
        return nan();
    }
    void invalid() { ok_ = false; }
    static double nan() { return std::numeric_limits<double>::quiet_NaN(); }

    const QString s;
    int pos = 0;
    bool ok_ = true;
    const double xValue, mValue;
};

QVector<double> allNaN(int n)
{
    return QVector<double>(n, std::numeric_limits<double>::quiet_NaN());
}

} // namespace

bool traceMathOperationNeedsMemory(const TraceMathOperation &operation)
{
    if (operation.type == TraceMathType::MemoryAdd || operation.type == TraceMathType::MemorySubtract
        || operation.type == TraceMathType::MemoryDivide)
        return true;
    if (operation.type != TraceMathType::Expression)
        return false;
    static const QRegularExpression variable(QStringLiteral("\\bm\\b"),
                                            QRegularExpression::CaseInsensitiveOption);
    return variable.match(operation.expression).hasMatch();
}

bool traceMathNeedsMemory(const QVector<TraceMathOperation> &operations)
{
    return std::any_of(operations.cbegin(), operations.cend(), [](const TraceMathOperation &op) {
        return traceMathOperationNeedsMemory(op);
    });
}

bool validateTraceMathExpression(const QString &expression, QString *error)
{
    if (error) error->clear();
    if (expression.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("Math expression is empty.");
        return false;
    }
    if (expression.size() > kMaxTraceMathExpression) {
        if (error) *error = QStringLiteral("Math expression is longer than %1 characters.").arg(kMaxTraceMathExpression);
        return false;
    }
    bool ok = false;
    Expression parser(expression, 1.0, 1.0);
    parser.evaluate(&ok, error);
    return ok;
}

QVector<double> evaluateTraceMathPipeline(const QVector<SweepPoint> &data, int channel, Format fmt,
                                          int smoothing, const QVector<SweepPoint> *memory,
                                          const QVector<TraceMathOperation> &ops, QString *error)
{
    if (error) error->clear();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const int n = data.size();
    if (n == 0)
        return {};
    if (formatDef(fmt).circular || channel < 0 || channel > 3)
        return allNaN(n);
    if (ops.size() > kMaxTraceMathOps) {
        if (error) *error = QStringLiteral("A math pipeline supports at most %1 operations.").arg(kMaxTraceMathOps);
        return allNaN(n);
    }
    const QVector<SweepPoint> smooth = smoothSweep(data, smoothing);
    QVector<double> values = traceValues(smooth, channel, fmt);
    const bool logMagnitude = fmt == Format::LogMag || fmt == Format::S21Gain;
    QVector<double> mem;
    QVector<double> memMagnitude;
    if (memory && memory->size() == data.size()) {
        bool sameGrid = true;
        for (int i = 0; i < n; ++i)
            if (!std::isfinite(data[i].freqHz) || !std::isfinite((*memory)[i].freqHz)
                || data[i].freqHz != (*memory)[i].freqHz) {
                sameGrid = false;
                break;
            }
        if (sameGrid) {
            const QVector<SweepPoint> smoothMem = smoothSweep(*memory, smoothing);
            mem = traceValues(smoothMem, channel, fmt);
            memMagnitude.resize(n);
            for (int i = 0; i < n; ++i)
                memMagnitude[i] = std::abs(channelValue(smoothMem[i], channel));
        }
    }
    const bool haveMemory = mem.size() == n;

    for (const TraceMathOperation &op : ops) {
        if (op.expression.size() > kMaxTraceMathExpression) {
            if (error) *error = QStringLiteral("Math expression is longer than %1 characters.").arg(kMaxTraceMathExpression);
            return allNaN(n);
        }
        switch (op.type) {
        case TraceMathType::Median: {
            if (op.width < 3 || op.width > 51 || (op.width & 1) == 0) {
                if (error) *error = QStringLiteral("Median width must be an odd number from 3 to 51.");
                return allNaN(n);
            }
            QVector<double> out = values;
            for (int i = 0; i < n; ++i) {
                if (!std::isfinite(values[i])) { out[i] = nan; continue; }
                const int a = std::max(0, i - op.width / 2);
                const int b = std::min(n - 1, i + op.width / 2);
                QVector<double> window;
                for (int k = a; k <= b; ++k)
                    if (std::isfinite(values[k])) window << values[k];
                if (window.isEmpty()) { out[i] = nan; continue; }
                std::sort(window.begin(), window.end());
                const int middle = window.size() / 2;
                out[i] = (window.size() & 1) ? window[middle]
                                             : (window[middle - 1] + window[middle]) / 2.0;
            }
            values = std::move(out);
            break;
        }
        case TraceMathType::Add:
        case TraceMathType::Subtract:
        case TraceMathType::Multiply:
        case TraceMathType::Divide: {
            if (!std::isfinite(op.value)) {
                if (error) *error = QStringLiteral("Math operand must be finite.");
                return allNaN(n);
            }
            for (double &v : values) {
                if (!std::isfinite(v)) { v = nan; continue; }
                if (op.type == TraceMathType::Add) v += op.value;
                else if (op.type == TraceMathType::Subtract) v -= op.value;
                else if (op.type == TraceMathType::Multiply) {
                    if (logMagnitude) v = op.value == 0.0 ? nan : v + 20.0 * std::log10(std::abs(op.value));
                    else v *= op.value;
                } else if (logMagnitude) {
                    v = op.value == 0.0 ? nan : v - 20.0 * std::log10(std::abs(op.value));
                } else {
                    v = op.value == 0.0 ? nan : v / op.value;
                }
                if (!std::isfinite(v)) v = nan;
            }
            break;
        }
        case TraceMathType::Normalize: {
            const double base = values.isEmpty() ? nan : values.first();
            if (!std::isfinite(base) || (!logMagnitude && base == 0.0)
                || (logMagnitude && (!smooth.isEmpty() && std::abs(channelValue(smooth.first(), channel)) == 0.0))) {
                values = allNaN(n);
                break;
            }
            for (double &v : values) {
                if (!std::isfinite(v)) { v = nan; continue; }
                v = logMagnitude ? v - base : v / base;
                if (!std::isfinite(v)) v = nan;
            }
            break;
        }
        case TraceMathType::NormalizePeak: {
            if (logMagnitude) {
                bool nonzero = false;
                for (const SweepPoint &point : smooth)
                    nonzero |= std::abs(channelValue(point, channel)) > 0.0;
                if (!nonzero) {
                    values = allNaN(n);
                    break;
                }
            }
            double base = nan;
            for (double v : values) {
                if (!std::isfinite(v)) continue;
                const double candidate = logMagnitude ? v : std::abs(v);
                if (!std::isfinite(base) || candidate > base) base = candidate;
            }
            if (!std::isfinite(base) || (!logMagnitude && base == 0.0)) {
                values = allNaN(n);
                break;
            }
            for (double &v : values) {
                if (!std::isfinite(v)) { v = nan; continue; }
                v = logMagnitude ? v - base : v / base;
                if (!std::isfinite(v)) v = nan;
            }
            break;
        }
        case TraceMathType::MemoryAdd:
        case TraceMathType::MemorySubtract:
        case TraceMathType::MemoryDivide: {
            if (!haveMemory) {
                values = allNaN(n);
                break;
            }
            for (int i = 0; i < n; ++i) {
                if (!std::isfinite(values[i]) || !std::isfinite(mem[i])) {
                    values[i] = nan;
                    continue;
                }
                if (op.type == TraceMathType::MemoryAdd) {
                    values[i] += mem[i];
                } else if (op.type == TraceMathType::MemorySubtract) {
                    values[i] -= mem[i];
                } else if (logMagnitude) {
                    values[i] = memMagnitude[i] > 0.0 ? values[i] - mem[i] : nan;
                } else {
                    values[i] = mem[i] != 0.0 ? values[i] / mem[i] : nan;
                }
                if (!std::isfinite(values[i])) values[i] = nan;
            }
            break;
        }
        case TraceMathType::Expression: {
            if (op.expression.trimmed().isEmpty()) {
                if (error) *error = QStringLiteral("Math expression is empty.");
                return allNaN(n);
            }
            for (int i = 0; i < n; ++i) {
                bool ok = false;
                QString reason;
                Expression parser(op.expression, values[i], haveMemory ? mem[i] : nan);
                const double v = parser.evaluate(&ok, &reason);
                if (!ok) {
                    if (error) *error = reason;
                    return allNaN(n);
                }
                values[i] = std::isfinite(v) ? v : nan;
            }
            break;
        }
        }
    }
    for (double &v : values)
        if (!std::isfinite(v)) v = nan;
    return values;
}
