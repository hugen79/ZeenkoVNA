#include "ui/traceprocessing.h"
#include <QtTest>
#include <cmath>

class TraceMathTest : public QObject {
    Q_OBJECT
private slots:
    void arithmetic();
    void normalization();
    void invalidInputs();
};

static QVector<SweepPoint> sweep(double a, double b)
{
    QVector<SweepPoint> data(2);
    data[0].freqHz = 100; data[0].s11 = Complex(a, 0);
    data[1].freqHz = 200; data[1].s11 = Complex(b, 0);
    return data;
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
