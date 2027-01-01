#pragma once
// A small, ordered trace-math pipeline. Operations act on the displayed scalar
// trace values in the current Format; they never modify the measured S-parameters.
#include "formats.h"
#include "sweep.h"
#include <QString>
#include <QVector>

enum class TraceMathType {
    Median,
    Add,
    Subtract,
    Multiply,
    Divide,
    Normalize,
    NormalizePeak,
    MemoryAdd,
    MemorySubtract,
    MemoryDivide,
    Expression,
};

struct TraceMathOperation {
    TraceMathType type = TraceMathType::Multiply;
    double value = 1.0;       // Add/Subtract/Multiply/Divide operand
    int width = 3;            // Median window (odd, 3..51)
    QString expression = QStringLiteral("x"); // variables x, m; functions abs/sqrt/log10/exp/pow/min/max
    bool operator==(const TraceMathOperation &o) const {
        return type == o.type && value == o.value && width == o.width && expression == o.expression;
    }
};

constexpr int kMaxTraceMathOps = 32;
constexpr int kMaxTraceMathExpression = 512;
bool traceMathOperationNeedsMemory(const TraceMathOperation &operation);
bool traceMathNeedsMemory(const QVector<TraceMathOperation> &operations);
bool validateTraceMathExpression(const QString &expression, QString *error = nullptr);

// Returns NaN for every point when an operation is invalid, memory is absent or
// on a different frequency grid, an expression fails, or a result is non-finite.
// `error` is set for an invalid operation/expression; data-domain failures such
// as division by zero simply produce NaN, matching the legacy trace math.
QVector<double> evaluateTraceMathPipeline(const QVector<SweepPoint> &data, int channel, Format fmt,
                                          int smoothing, const QVector<SweepPoint> *memory,
                                          const QVector<TraceMathOperation> &ops,
                                          QString *error = nullptr);
