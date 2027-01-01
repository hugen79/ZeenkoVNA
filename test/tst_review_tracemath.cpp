#include "ui/traceprocessing.h"
#include <QtTest>
#include <cmath>

class TraceMathTest : public QObject {
    Q_OBJECT
private slots:
    void arithmetic();
    void normalization();
    void invalidInputs();
    void pipeline();
};

static QVector<SweepPoint> sweep(double a, double b)
{
    QVector<SweepPoint> data(2);
    data[0].freqHz = 100; data[0].s11 = Complex(a, 0);
    data[1].freqHz = 200; data[1].s11 = Complex(b, 0);
    return data;
}

void TraceMathTest::pipeline()
{
    auto d = sweep(1.0, 3.0);
    d.append({300, Complex(100, 0), {}, {}});
    auto m = sweep(0.5, 1.0);
    m.append({300, Complex(2, 0), {}, {}});
    QVector<TraceMathOperation> ops;
    TraceMathOperation op;
    op.type = TraceMathType::Median; op.width = 3;
    ops << op;
    const auto median = evaluateTraceMathPipeline(d, 0, Format::Linear, 1, nullptr, ops);
    QCOMPARE(median[0], 2.0); QCOMPARE(median[1], 3.0); QCOMPARE(median[2], 51.5);
    op.type = TraceMathType::Expression; op.expression = QStringLiteral("x + 2*m");
    ops << op;
    const auto expression = evaluateTraceMathPipeline(d, 0, Format::Linear, 1, &m, ops);
    QCOMPARE(expression[0], 3.0); QCOMPARE(expression[1], 5.0); QCOMPARE(expression[2], 55.5);
    TraceMathOperation divide;
    divide.type = TraceMathType::MemoryDivide;
    const auto ratios = evaluateTraceMathPipeline(d, 0, Format::LogMag, 1, &m, {divide});
    QVERIFY(std::abs(ratios[0] - 20 * std::log10(2.0)) < 1e-10);
    divide.type = TraceMathType::Expression; divide.expression = QStringLiteral("x +");
    QString error;
    const auto bad = evaluateTraceMathPipeline(d, 0, Format::Linear, 1, &m, {divide}, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(std::all_of(bad.cbegin(), bad.cend(), [](double v) { return std::isnan(v); }));
    QVERIFY(std::isnan(evaluateTraceMathPipeline(d, 0, Format::Smith, 1, nullptr, {{TraceMathType::Add, 1, 3, {}}})[0]));
    TraceMathOperation logDivide;
    logDivide.type = TraceMathType::Divide;
    logDivide.value = 2.0;
    const auto logRatios = evaluateTraceMathPipeline(sweep(2.0, 4.0), 0, Format::LogMag, 1, nullptr, {logDivide});
    QVERIFY(std::abs(logRatios[0]) < 1e-10);
    QVERIFY(std::abs(logRatios[1] - 20.0 * std::log10(2.0)) < 1e-10);
    const auto zeroPeak = evaluateTraceMathPipeline(sweep(0.0, 0.0), 0, Format::LogMag, 1, nullptr,
                                                    {{TraceMathType::NormalizePeak, 1, 3, {}}});
    QVERIFY(std::isnan(zeroPeak[0]));
    TraceMathOperation precedence;
    precedence.type = TraceMathType::Expression;
    precedence.expression = QStringLiteral("-x^2");
    QCOMPARE(evaluateTraceMathPipeline(sweep(2.0, 2.0), 0, Format::Linear, 1, nullptr, {precedence})[0], -4.0);
    precedence.expression = QStringLiteral("2^-3^2");
    QCOMPARE(evaluateTraceMathPipeline(sweep(2.0, 2.0), 0, Format::Linear, 1, nullptr, {precedence})[0], 1.0 / 512.0);
    QVector<TraceMathOperation> tooMany;
    for (int i = 0; i < kMaxTraceMathOps + 1; ++i)
        tooMany << TraceMathOperation{};
    error.clear();
    QVERIFY(std::isnan(evaluateTraceMathPipeline(d, 0, Format::Linear, 1, nullptr, tooMany, &error)[0]));
    QVERIFY(!error.isEmpty());
    QVERIFY(!traceMathOperationNeedsMemory(TraceMathOperation{TraceMathType::Expression, 1, 3, QStringLiteral("max(x, 1)")}));
    QVERIFY(traceMathOperationNeedsMemory(TraceMathOperation{TraceMathType::Expression, 1, 3, QStringLiteral("x + m")}));
    TraceMathOperation addTen;
    addTen.type = TraceMathType::Add; addTen.value = 10.0;
    const QVector<TraceMathOperation> dispatchedOps{addTen};
    const auto dispatched = processedTraceValues(sweep(2.0, 4.0), 0, Format::LogMag, 1, 0, nullptr, &dispatchedOps);
    QVERIFY(std::abs(dispatched[0] - (20.0 * std::log10(2.0) + 10.0)) < 1e-10);
}

void TraceMathTest::arithmetic()
{
    const auto d = sweep(0.5, 0.25), m = sweep(0.25, 0.5);
    const auto div = processedTraceValues(d, 0, Format::Linear, 1, 1, &m);
    QCOMPARE(div[0], 2.0); QCOMPARE(div[1], 0.5);
    const auto add = processedTraceValues(d, 0, Format::Linear, 1, 2, &m);
    QCOMPARE(add[0], 0.75);
    const auto sub = processedTraceValues(d, 0, Format::Linear, 1, 3, &m);
    QCOMPARE(sub[0], 0.25); QCOMPARE(sub[1], -0.25);
    const auto db = processedTraceValues(d, 0, Format::LogMag, 1, 1, &m);
    QVERIFY(std::abs(db[0] - 20 * std::log10(2.0)) < 1e-10);
}

void TraceMathTest::normalization()
{
    const auto d = sweep(0.25, 0.5);
    const auto first = processedTraceValues(d, 0, Format::Linear, 1, 4);
    QCOMPARE(first[0], 1.0); QCOMPARE(first[1], 2.0);
    const auto peak = processedTraceValues(d, 0, Format::LogMag, 1, 5);
    QVERIFY(std::abs(peak[0] + 20 * std::log10(2.0)) < 1e-10);
    QVERIFY(std::abs(peak[1]) < 1e-10);
}

void TraceMathTest::invalidInputs()
{
    const auto d = sweep(0.5, 0.25);
    auto m = sweep(0.25, 0.0);
    QVERIFY(std::isnan(processedTraceValues(d, 0, Format::Linear, 1, 1, &m)[1]));
    m[0].freqHz += 1;
    const auto different = processedTraceValues(d, 0, Format::Linear, 1, 2, &m);
    QVERIFY(std::isnan(different[0])); QVERIFY(std::isnan(different[1]));
    QVERIFY(std::isnan(processedTraceValues(d, 0, Format::Linear, 1, 3)[0]));
    QVERIFY(std::isnan(processedTraceValues(d, 0, Format::Smith, 1, 0)[0]));
    QVERIFY(std::isnan(processedTraceValues(sweep(0, 0), 0, Format::Linear, 1, 5)[0]));
    QVERIFY(std::isinf(processedTraceValues(sweep(1, 1), 0, Format::Swr, 1, 0)[0]));
    QVERIFY(std::isnan(processedTraceValues(sweep(1, 1), 0, Format::Swr, 1, 4)[0]));
}

QTEST_APPLESS_MAIN(TraceMathTest)
#include "tst_review_tracemath.moc"
