#include "gateeditor.h"
#include "i18n.h"
#include "theme.h"
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QtTest>
#include <cmath>
#include <limits>

namespace {

QVector<SweepPoint> sweep(int n = 64)
{
    QVector<SweepPoint> data(n);
    for (int i = 0; i < n; ++i) {
        // T = 1000 ns, two paths at 1/4 T and 3/4 T, non-zero start frequency.
        data[i].freqHz = 2.1e9 + i * 1e6;
        const Complex echo = std::polar(1.0, -0.5 * 3.141592653589793 * i);
        data[i].s11 = echo + 0.4 * std::conj(echo);
        data[i].s21 = 0.5 * echo;
        data[i].s12 = 0.25 * echo;
        data[i].s22 = 0.125 * echo;
    }
    return data;
}

TimeGateOptions initial()
{
    TimeGateOptions gate;
    gate.startSeconds = 125e-9;
    gate.stopSeconds = 375e-9;
    return gate;
}

} // namespace

class ReviewGateEditor : public QObject {
    Q_OBJECT
private slots:
    void exactPreview();
    void fieldsAndUnits();
    void cancelAndDrag();
    void invalidInputs();
    void wrapAndWindow();
};

void ReviewGateEditor::exactPreview()
{
    const auto data = sweep();
    auto gate = initial();
    for (int ch = 0; ch < 4; ++ch) {
        gate.channel = ch;
        const auto preview = timeGatePreview(data, gate);
        QVERIFY(preview.error.isEmpty());
        QCOMPARE(preview.magnitude.size(), 256);
        QCOMPARE(preview.periodSeconds, 1e-6);
        QCOMPARE(preview.magnitude.at(64), std::ldexp(0.25, -ch));
        QVERIFY(std::abs(preview.magnitude.at(192) - (ch == 0 ? 0.1 : 0)) < 1e-12);
    }
    auto jittered = data;
    jittered[1].freqHz += 0.2e6;
    const auto preview = timeGatePreview(jittered, gate);
    QVERIFY(preview.resampled);
    QVERIFY(preview.magnitude.at(64) < 0.03125);

    gate.channel = 0;
    gate.enabled = true;
    gate.padFactor = 1;
    gate.startSeconds = 250e-9;
    for (int window = 0; window <= 2; ++window) {
        gate.window = window;
        const double pass = timeGatePassWeight(gate.startSeconds, 1e-6, gate);
        QCOMPARE(timeGatePassWeight(gate.stopSeconds, 1e-6, gate), 0.0);
        for (bool stop : {true, false}) {
            gate.bandStop = stop;
            const auto applied = applyTimeGate(data, gate);
            QVERIFY(applied.ok);
            const auto after = timeGatePreview(applied.data, gate);
            QVERIFY(std::abs(after.magnitude.at(16) - (stop ? 1.0 - pass : pass)) < 1e-12);
            QVERIFY(std::abs(after.magnitude.at(48) - (stop ? 0.4 : 0)) < 1e-12);
        }
    }
}

void ReviewGateEditor::fieldsAndUnits()
{
    for (int ch = 0; ch < 4; ++ch) {
        auto gate = initial();
        gate.channel = ch;
        GateEditor editor(sweep(), gate, 0.8);
        QVERIFY(editor.isModal());
        auto *start = editor.findChild<QDoubleSpinBox *>("gateStart");
        auto *stop = editor.findChild<QDoubleSpinBox *>("gateStop");
        auto *center = editor.findChild<QDoubleSpinBox *>("gateCenter");
        auto *span = editor.findChild<QDoubleSpinBox *>("gateSpan");
        auto *units = editor.findChild<QComboBox *>("gateUnits");
        auto *type = editor.findChild<QComboBox *>("gateType");
        auto *window = editor.findChild<QComboBox *>("gateWindow");
        QVERIFY(start && stop && center && span && units && type && window);
        QCOMPARE(center->value(), 250.0);
        QCOMPARE(span->value(), 250.0);
        start->setValue(100);
        stop->setValue(400);
        QCOMPARE(span->value(), 300.0);
        center->setValue(300);
        span->setValue(200);
        QCOMPARE(start->value(), 200.0);
        QCOMPARE(stop->value(), 400.0);
        const double speed = 299792458.0 * 0.8 / ((ch == 0 || ch == 3) ? 2 : 1);
        units->setCurrentIndex(1);
        QVERIFY(std::abs(start->value() - 200e-9 * speed) < 1e-7);
        stop->setValue(500e-9 * speed);
        QVERIFY(std::abs(center->value() - 350e-9 * speed) < 1e-7);
        for (int i = 0; i < 12; ++i)
            units->setCurrentIndex(i % 2);
        units->setCurrentIndex(0);
        QCOMPARE(start->value(), 200.0);
        QCOMPARE(stop->value(), 500.0);
        type->setCurrentIndex(1);
        window->setCurrentIndex(2);
        editor.accept();
        QCOMPARE(editor.result(), int(QDialog::Accepted));
        const auto result = editor.options();
        QVERIFY(result.enabled && result.bandStop);
        QCOMPARE(result.window, 2);
        QCOMPARE(result.channel, ch);
        QCOMPARE(result.padFactor, gate.padFactor);
        QCOMPARE(result.startSeconds, 200e-9);
        QCOMPARE(result.stopSeconds, 500e-9);
    }
}

void ReviewGateEditor::cancelAndDrag()
{
    const auto gate = initial();
    GateEditor editor(sweep(), gate, 0.66);
    editor.show();
    QApplication::processEvents();
    auto *plot = editor.findChild<QWidget *>("gatePlot");
    auto *start = editor.findChild<QDoubleSpinBox *>("gateStart");
    auto *stop = editor.findChild<QDoubleSpinBox *>("gateStop");
    QVERIFY(plot && start && stop);
    const QImage before = plot->grab().toImage();
    const auto point = [plot](double part) {
        return QPoint(qRound(78 + (plot->width() - 78 - 48) * part), plot->height() / 2);
    };
    const auto drag = [plot, point](double from, double to) {
        QTest::mousePress(plot, Qt::LeftButton, Qt::NoModifier, point(from));
        QTest::mouseMove(plot, point(to));
        QTest::mouseRelease(plot, Qt::LeftButton, Qt::NoModifier, point(to));
    };
    QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier, point(0.125) + QPoint(3, 0));
    QCOMPARE(start->value(), 125.0);
    drag(0.125, 0.2);
    QVERIFY(std::abs(start->value() - 200) < 2);
    QCOMPARE(stop->value(), 375.0);
    drag(0.375, 0.6);
    QVERIFY(std::abs(stop->value() - 600) < 2);
    QVERIFY(plot->grab().toImage() != before);
    stop->setValue(1100);
    start->setValue(900);
    drag(0.1, 0.3);
    QVERIFY(std::abs(stop->value() - 1300) < 2);
    QTest::mousePress(plot, Qt::LeftButton, Qt::NoModifier, point(0.9));
    QTest::mouseMove(plot, point(1.0));
    QTest::mouseRelease(plot, Qt::LeftButton, Qt::NoModifier, point(0.8));
    QVERIFY(std::abs(start->value() - 800) < 2);
    QTest::keyClick(&editor, Qt::Key_Escape);
    QCOMPARE(editor.result(), int(QDialog::Rejected));
    QCOMPARE(editor.options().startSeconds, gate.startSeconds);
    QCOMPARE(editor.options().stopSeconds, gate.stopSeconds);
    QVERIFY(!editor.options().enabled);
}

void ReviewGateEditor::invalidInputs()
{
    const auto rejected = [](const QVector<SweepPoint> &data, TimeGateOptions gate, double vf = 0.8) {
        GateEditor editor(data, gate, vf);
        auto *apply = editor.findChild<QPushButton *>("gateApply");
        auto *status = editor.findChild<QLabel *>("gateStatus");
        QVERIFY(apply && status);
        QVERIFY(!apply->isEnabled());
        QVERIFY(!status->text().isEmpty());
        editor.accept();
        QCOMPARE(editor.result(), int(QDialog::Rejected));
    };
    rejected({}, initial());
    rejected(sweep(1), initial());
    auto data = sweep();
    data[1].freqHz += 0.26e6;
    rejected(data, initial());
    data[1].freqHz = data[0].freqHz;
    rejected(data, initial());
    data = sweep();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    data[3].s11 = Complex(nan, 0);
    rejected(data, initial());
    rejected(sweep(), initial(), nan);
    rejected(sweep(), initial(), 0);
    auto bad = initial();
    bad.channel = 4;
    rejected(sweep(), bad);
    bad = initial();
    bad.padFactor = 64;
    rejected(sweep(16385), bad);
    bad.padFactor = 0;
    rejected(sweep(), bad);
    bad = initial();
    bad.window = 3;
    rejected(sweep(), bad);
    bad = initial();
    bad.stopSeconds = nan;
    rejected(sweep(), bad);
    bad.stopSeconds = bad.startSeconds;
    rejected(sweep(), bad);
    bad.stopSeconds = 100e-9;
    rejected(sweep(), bad);
    bad.stopSeconds = bad.startSeconds + 0.001e-9; // Only a zero Hann endpoint.
    rejected(sweep(), bad);
}

void ReviewGateEditor::wrapAndWindow()
{
    setLanguage(Lang::Zh);
    auto gate = initial();
    gate.startSeconds = 900e-9;
    gate.stopSeconds = 1100e-9;
    GateEditor editor(sweep(), gate, 0.8);
    auto *status = editor.findChild<QLabel *>("gateStatus");
    auto *stop = editor.findChild<QDoubleSpinBox *>("gateStop");
    auto *apply = editor.findChild<QPushButton *>("gateApply");
    QVERIFY(status && stop && apply);
    QVERIFY(editor.windowTitle().contains("时间门"));
    QVERIFY(status->text().contains("回绕"));
    stop->setValue(1900);
    QVERIFY(status->text().contains("整个周期"));
    QVERIFY(apply->isEnabled());
    stop->setValue(899);
    QVERIFY(!apply->isEnabled());
    stop->setValue(1100);
    apply->click();
    QCOMPARE(editor.result(), int(QDialog::Accepted));
    QCOMPARE(editor.options().stopSeconds, 1100e-9);
    setLanguage(Lang::En);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    setTheme(Theme::Dark);
    setLanguage(Lang::En);
    ReviewGateEditor test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_review_gateeditor.moc"
