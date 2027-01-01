#include "tdrpeaks.h"
#include "core/tdrpeaksearch.h"
#include "core/units.h"
#include "dialogchrome.h"
#include "i18n.h"
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int kMaxRows = 256;
enum Column { Time, Distance, Magnitude, Decibels, ColumnCount };

// Sort by the unrounded value, not the displayed string with its SI prefix.
class PeakItem final : public QTableWidgetItem {
public:
    PeakItem(int index, double value, const QString &text) : QTableWidgetItem(text)
    {
        setData(Qt::UserRole, index);
        setData(Qt::UserRole + 1, value);
        setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    bool operator<(const QTableWidgetItem &other) const override
    {
        return data(Qt::UserRole + 1).toDouble() < other.data(Qt::UserRole + 1).toDouble();
    }
};
} // namespace

TdrPeaksDialog::TdrPeaksDialog(const TdrResult &result, const TdrOptions &options, QWidget *parent)
    : QDialog(parent), m_result(result), m_options(options)
{
    const bool zh = language() == Lang::Zh;
    const bool distance = options.xAxis == 1;
    setWindowTitle((zh ? QStringLiteral("时域峰值表 · ") : QStringLiteral("TDR peak table · "))
                   + (options.channel == 3 ? QStringLiteral("S22") : QStringLiteral("S11")));
    auto *root = new QVBoxLayout(this);
    auto *layout = new QVBoxLayout;
    layout->setContentsMargins(0, 8, 0, 10);
    layout->setSpacing(8);
    root->addLayout(layout);

    auto *controls = new QHBoxLayout;
    controls->addWidget(new QLabel(trx(QStringLiteral("Threshold")), this));
    m_threshold = new QDoubleSpinBox(this);
    m_threshold->setObjectName(QStringLiteral("tdrPeakThreshold"));
    m_threshold->setRange(-241, 120);
    m_threshold->setSuffix(QStringLiteral(" dB"));
    m_threshold->setToolTip(zh ? QStringLiteral("绝对冲激幅度阈值（|ρ| = 1 对应 0 dB）。调至最小值时不限。")
                               : QStringLiteral("Absolute impulse level (|ρ| = 1 is 0 dB). Set to the minimum to disable."));
    m_threshold->setSpecialValueText(zh ? QStringLiteral("不限") : QStringLiteral("Off"));
    m_threshold->setValue(m_threshold->minimum());
    m_threshold->setKeyboardTracking(false);
    controls->addWidget(m_threshold);
    controls->addSpacing(10);
    controls->addWidget(new QLabel(zh ? QStringLiteral("最小峰间距") : QStringLiteral("Min. spacing"), this));
    m_spacing = new QDoubleSpinBox(this);
    m_spacing->setObjectName(QStringLiteral("tdrPeakSpacing"));
    m_spacing->setDecimals(6);
    m_spacing->setRange(0, 1e9);
    m_spacing->setSuffix(distance ? QStringLiteral(" m") : QStringLiteral(" ns"));
    m_spacing->setSingleStep(distance ? 0.1 : 1.0);
    m_spacing->setKeyboardTracking(false);
    controls->addWidget(m_spacing);
    controls->addStretch();
    m_count = new QLabel(this);
    controls->addWidget(m_count);
    layout->addLayout(controls);

    m_table = new QTableWidget(0, ColumnCount, this);
    m_table->setObjectName(QStringLiteral("tdrPeakTable"));
    m_table->setHorizontalHeaderLabels({zh ? QStringLiteral("往返时间") : QStringLiteral("Round-trip time"),
                                       trx(QStringLiteral("Distance")),
                                       zh ? QStringLiteral("冲激 |ρ|") : QStringLiteral("Impulse |ρ|"),
                                       zh ? QStringLiteral("冲激 (dB)") : QStringLiteral("Impulse (dB)")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->horizontalHeader()->setSortIndicator(Magnitude, Qt::DescendingOrder);
    layout->addWidget(m_table, 1);

    QString note = trx(QStringLiteral("Candidate peaks may be window sidelobes or reference-plane leakage; verify independently."));
    if (result.peakSearchExcludesEnd)
        note += QLatin1Char('\n') + trArgs(QStringLiteral("Periodic boundary excluded from peak search after {0}; echoes there remain on the plot."),
                                           {si(result.peakSearchEndTime, QStringLiteral("s"), 6)});
    if (distance && options.maxDist > 0)
        note += QLatin1Char('\n') + (zh ? QStringLiteral("最大搜索距离：") : QStringLiteral("Maximum search distance: "))
                + si(options.maxDist, QStringLiteral("m"), 6);
    auto *hint = new QLabel(note, this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto *buttons = new QDialogButtonBox(this);
    m_jump = buttons->addButton(zh ? QStringLiteral("定位标记") : QStringLiteral("Move marker"), QDialogButtonBox::AcceptRole);
    m_jump->setObjectName(QStringLiteral("tdrPeakJump"));
    m_jump->setDefault(true);
    buttons->addButton(zh ? QStringLiteral("取消") : QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        m_jump->setEnabled(selectedPoint() >= 0);
    });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        m_table->selectRow(row);
        if (selectedPoint() >= 0)
            accept();
    });
    connect(m_threshold, &QDoubleSpinBox::valueChanged, this, &TdrPeaksDialog::refresh);
    connect(m_spacing, &QDoubleSpinBox::valueChanged, this, &TdrPeaksDialog::refresh);
    refresh();
    installDialogChrome(this);
    resize(680, 440);
}

int TdrPeaksDialog::selectedPoint() const
{
    const auto rows = m_table->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : rows.first().data(Qt::UserRole).toInt();
}

void TdrPeaksDialog::refresh()
{
    const int previous = selectedPoint();
    const double db = m_threshold->value() == m_threshold->minimum()
        ? -std::numeric_limits<double>::infinity() : m_threshold->value();
    const double spacing = m_spacing->value() * (m_options.xAxis == 1 ? 1.0 : 1e-9);
    const auto peaks = findTdrPeaks(m_result, m_options, db, spacing, kMaxRows + 1);
    const int count = std::min(kMaxRows, int(peaks.size()));
    m_table->setSortingEnabled(false);
    m_table->clearContents();
    m_table->setRowCount(count);
    QTableWidgetItem *selected = nullptr;
    for (int row = 0; row < count; ++row) {
        const int index = peaks[row];
        const auto &p = m_result.points.at(index);
        const double level = 20.0 * std::log10(p.impulse);
        auto *time = new PeakItem(index, p.t, si(p.t, QStringLiteral("s"), 7));
        m_table->setItem(row, Time, time);
        m_table->setItem(row, Distance, new PeakItem(index, p.dist, si(p.dist, QStringLiteral("m"), 7)));
        m_table->setItem(row, Magnitude, new PeakItem(index, p.impulse, QString::number(p.impulse, 'g', 7)));
        m_table->setItem(row, Decibels, new PeakItem(index, level, QString::number(level, 'f', 3)));
        if (index == previous)
            selected = time;
    }
    m_table->setSortingEnabled(true);
    if (count > 0)
        m_table->selectRow(selected ? selected->row() : 0);
    m_jump->setEnabled(selectedPoint() >= 0);
    m_count->setText(peaks.size() > kMaxRows
        ? (language() == Lang::Zh ? QStringLiteral("最强 %1 个峰") : QStringLiteral("Top %1 peaks")).arg(kMaxRows)
        : trArgs(QStringLiteral("{0} peaks"), {QString::number(count)}));
}
