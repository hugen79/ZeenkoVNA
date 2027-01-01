// Standalone offscreen regression test. Link with vna_ui and Qt6::Test.
#include "core/tdrpeaksearch.h"
#include "ui/i18n.h"
#include "ui/tdrpeaks.h"
#include <QApplication>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTest>
#include <cmath>
#include <limits>

namespace {
TdrResult sample()
{
    TdrResult r;
    r.status = TdrStatus::Ok;
    r.zeroIndex = 3;
    for (int i = 0; i < 19; ++i) {
        const int bin = i - r.zeroIndex;
        r.points.append({bin * 1e-9, bin * 0.1, double(i), 0.0}); // monotone step
    }
    r.points[1].impulse = 2; // negative time
    r.points[3].impulse = 1; // reference plane
    r.points[5].impulse = 0.1;
    r.points[7].impulse = 0.5;
    r.points[8].impulse = 0.5;
    r.points[13].impulse = 0.2;
    r.points[16].impulse = 1e-7;
    r.points[18].impulse = 0.9; // no right neighbour
    return r;
}
} // namespace

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *what) {
        if (!ok) {
            qCritical("FAIL: %s", what);
            ++failures;
        }
    };
    TdrOptions opt;
    opt.mode = 1;
    opt.yAxis = 2;
    opt.channel = 3;
    auto r = sample();
    check(findTdrPeaks(r, opt, -200, 0, 256) == QVector<int>{7, 13, 5, 16},
          "positive-time impulse peaks only, one sample per plateau, weak echo retained");
    check(findTdrPeaks(r, opt, -20, 0, 256) == QVector<int>{7, 13, 5}, "inclusive absolute dB threshold");
    check(findTdrPeaks(r, opt, -200, 0.3, 256) == QVector<int>{7, 13, 16},
          "distance spacing favours strongest and allows exact separation");
    opt.maxDist = 0.4;
    check(findTdrPeaks(r, opt, -200, 0, 256) == QVector<int>{7, 5}, "distance display limit");
    opt.xAxis = 0;
    check(findTdrPeaks(r, opt, -200, 4e-9, 256) == QVector<int>{7, 13}, "time spacing ignores distance limit");
    r.points[5].impulse = 0.5;
    check(findTdrPeaks(r, opt, -200, 0, 1) == QVector<int>{5}, "earliest equal peak wins before truncation");
    r.points[6].impulse = std::numeric_limits<double>::quiet_NaN();
    r.points[13].dist = std::numeric_limits<double>::infinity();
    check(findTdrPeaks(r, opt, -200, 0, 256) == QVector<int>{16}, "ignore non-finite points and adjacent gaps");
    r = sample();
    r.peakSearchExcludesEnd = true;
    r.peakSearchEndTime = r.points[14].t;
    check(findTdrPeaks(r, opt, -200, 0, 256) == QVector<int>{7, 5},
          "band-pass end guard excludes even the right neighbour at the boundary");
    r.peakSearchEndTime = 0;
    check(findTdrPeaks(r, opt, -200, 0, 256).isEmpty(), "guard covering the whole period");
    r.status = TdrStatus::UnsupportedGrid;
    r.peakSearchExcludesEnd = false;
    check(findTdrPeaks(r, opt, -200, 0, 256).isEmpty(), "failed transforms cannot yield candidates");

    // A real padded transform: the exact sample cannot be recovered via the sweep index.
    QVector<SweepPoint> data(128);
    opt.padFactor = 8;
    for (int mode : {0, 1, 2}) {
        opt.mode = mode;
        const double delay = mode == 2 ? 701e-9 : 53e-9;
        for (int i = 0; i < data.size(); ++i) {
            data[i].freqHz = i * 1e6;
            data[i].s22 = std::polar(0.7, -2 * 3.141592653589793 * data[i].freqHz * delay);
        }
        const auto result = computeTdrResult(data, opt);
        TdrPeaksDialog peaks(result, opt);
        const int idx = peaks.selectedPoint();
        const int mapped = tdrDataIndexForPoint(opt, idx, data.size(), result.points.size());
        check(idx >= 0 && idx == result.largestIndex && std::abs(result.points[idx].t - delay) < 1e-9
              && idx != tdrPointForDataIndex(opt, mapped, data.size(), result.points.size()),
              "strongest S22 echo agrees with TDR search and retains exact padded FFT index");
    }

    setLanguage(Lang::En);
    opt.mode = 1;
    TdrPeaksDialog dlg(sample(), TdrOptions(opt)); // Both constructor inputs are temporaries.
    dlg.show();
    app.processEvents();
    auto *table = dlg.findChild<QTableWidget *>();
    auto *threshold = dlg.findChild<QDoubleSpinBox *>("tdrPeakThreshold");
    auto *spacing = dlg.findChild<QDoubleSpinBox *>("tdrPeakSpacing");
    auto *jump = dlg.findChild<QPushButton *>("tdrPeakJump");
    if (!table || !threshold || !spacing || !jump || table->rowCount() != 4 || table->columnCount() != 4)
        return 1;
    check(dlg.windowTitle().contains("S22") && dlg.selectedPoint() == 7
          && table->item(0, 2)->text().toDouble() == 0.5
          && std::abs(table->item(0, 3)->text().toDouble() + 6.021) < 0.001,
          "initial sort, impulse magnitude and absolute dB even in step/impedance view");
    table->sortItems(0, Qt::AscendingOrder);
    check(table->item(0, 0)->data(Qt::UserRole).toInt() == 5 && dlg.selectedPoint() == 7,
          "time sorts numerically and preserves selection");
    table->selectRow(2);
    spacing->setValue(4);
    check(table->rowCount() == 2 && dlg.selectedPoint() == 13, "preserve selected FFT sample after filtering in ns");
    threshold->setValue(0);
    check(table->rowCount() == 0 && !jump->isEnabled() && dlg.selectedPoint() == -1,
          "no stale marker when all peaks filtered out");
    threshold->setValue(-20);
    table->selectRow(1);
    jump->click();
    check(dlg.result() == QDialog::Accepted && dlg.selectedPoint() == 13, "confirm selected row");

    setLanguage(Lang::Zh);
    r = sample();
    r.peakSearchExcludesEnd = true;
    r.peakSearchEndTime = r.points[14].t;
    TdrPeaksDialog zh(r, TdrOptions{});
    zh.show();
    app.processEvents();
    bool warning = false;
    for (auto *label : zh.findChildren<QLabel *>())
        warning |= label->text().contains(QStringLiteral("旁瓣")) && label->text().contains(QStringLiteral("周期边界"));
    check(warning && zh.windowTitle().contains(QStringLiteral("峰值")), "Chinese candidate and guard notices");
    table = zh.findChild<QTableWidget *>();
    if (!table || table->rowCount() != 2)
        return 1;
    table->sortItems(1, Qt::AscendingOrder);
    const auto pos = table->visualItemRect(table->item(0, 1)).center();
    QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    check(zh.result() == QDialog::Accepted && zh.selectedPoint() == 5, "double-click after sorting returns FFT index");
    if (!failures)
        qInfo("TDR peak table tests passed");
    return failures ? 1 : 0;
}
