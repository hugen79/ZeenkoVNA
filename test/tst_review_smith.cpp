#include "ui/smithchart.h"
#include "ui/theme.h"
#include "core/settings.h"
#include "ui/mathpipeline.h"
#include <QApplication>
#include <QImage>
#include <QListWidget>
#include <QPushButton>
#include <QPainter>
#include <QtTest>

class SmithConstantsTest : public QObject {
    Q_OBJECT
private slots:
    void constantsChangeDrawing();
    void settingsRoundTrip();
    void mathDialogRoundTrip();
};

void SmithConstantsTest::constantsChangeDrawing()
{
    setTheme(Theme::Dark);
    const QRect area(0, 0, 360, 360);
    const SmithGeometry g = smithGeometry(area);
    const auto render = [&](const SmithConstantOptions &options) {
        QImage image(360, 360, QImage::Format_ARGB32);
        image.fill(Qt::black);
        QPainter painter(&image);
        smithPaintGrid(painter, g, false, false, options);
        painter.end();
        return image;
    };
    const QImage off = render(SmithConstantOptions{});
    SmithConstantOptions on;
    on.enabled = true;
    const QImage all = render(on);
    QVERIFY(!(off == all));
    SmithConstantOptions onlyVswr;
    onlyVswr.enabled = true;
    onlyVswr.resistance = onlyVswr.reactance = onlyVswr.q = false;
    const QImage vswr = render(onlyVswr);
    QVERIFY(!(vswr == all));
    QVERIFY(on == on);
    SmithConstantOptions other = on;
    other.q = false;
    QVERIFY(!(other == on));
}

void SmithConstantsTest::mathDialogRoundTrip()
{
    TraceMathOperation op;
    op.type = TraceMathType::Median;
    op.width = 5;
    MathPipelineDialog dialog({op}, true);
    QCOMPARE(dialog.operations().size(), 1);
    QCOMPARE(dialog.operations()[0].width, 5);
    auto *list = dialog.findChild<QListWidget *>(QStringLiteral("mathPipelineList"));
    QVERIFY(list);
    QCOMPARE(list->count(), 1);
    MathPipelineDialog two({op, op}, true);
    auto *twoList = two.findChild<QListWidget *>(QStringLiteral("mathPipelineList"));
    QPushButton *remove = nullptr;
    for (QPushButton *button : two.findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("Remove"))
            remove = button;
    QVERIFY(twoList && remove);
    twoList->setCurrentRow(0);
    QTest::mouseClick(remove, Qt::LeftButton);
    QCOMPARE(twoList->count(), 1);
    QCOMPARE(two.operations().size(), 1);
}

void SmithConstantsTest::settingsRoundTrip()
{
    AppSettings settings;
    settings.smithConstants = true;
    TraceMathOperation op;
    op.type = TraceMathType::Expression;
    op.expression = QStringLiteral("x + 2*m");
    settings.traces[0].mathPipeline << op;
    QString error;
    AppSettings decoded;
    QVERIFY2(settingsFromJson(settingsToJson(settings), &decoded, &error), qPrintable(error));
    QVERIFY(decoded.smithConstants);
    QCOMPARE(decoded.traces[0].mathPipeline.size(), 1);
    QCOMPARE(decoded.traces[0].mathPipeline[0].type, TraceMathType::Expression);
    QCOMPARE(decoded.traces[0].mathPipeline[0].expression, QStringLiteral("x + 2*m"));
}

QTEST_MAIN(SmithConstantsTest)
#include "tst_review_smith.moc"
