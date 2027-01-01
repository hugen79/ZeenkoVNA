#include "gateeditor.h"
#include "dialogchrome.h"
#include "gateeditor_translations.h"
#include "theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {

constexpr double kLightSpeed = 299792458.0;
constexpr double kNs = 1e-9;

double propagationSpeed(int channel, double velocityFactor)
{
    if (!(velocityFactor > 0 && velocityFactor <= 1))
        return 0;
    return kLightSpeed * velocityFactor / ((channel == 0 || channel == 3) ? 2 : 1);
}

// Match the main panel's 0.001 ns resolution before calculating the preview,
// including after distance entry. Switching display units alone never edits it.
double panelSeconds(double seconds)
{
    return (std::round(seconds * 1e12) / 1000.0) * kNs;
}

QString number(double value)
{
    return QString::number(value, 'g', 5);
}

} // namespace

class GatePlot final : public QWidget {
public:
    GatePlot(const QVector<SweepPoint> &data, const TimeGateOptions &gate, QWidget *parent)
        : QWidget(parent), preview(timeGatePreview(data, gate))
    {
        setObjectName(QStringLiteral("gatePlot"));
        setMinimumSize(420, 210);
        setMouseTracking(true);
        if (!preview.magnitude.isEmpty()) {
            const double peak = *std::max_element(preview.magnitude.cbegin(), preview.magnitude.cend());
            m_top = peak > 0 ? peak : 1.0;
        }
    }

    const TimeGatePreview preview;
    std::function<void(double, double)> intervalChanged;

    void setGate(TimeGateOptions gate, double scale, bool metres)
    {
        m_gate = gate;
        m_scale = scale;
        m_unit = metres ? QStringLiteral("m") : QStringLiteral("ns");
        update();
    }

    bool fullPeriod() const
    {
        return m_gate.stopSeconds - m_gate.startSeconds >= preview.periodSeconds * (1.0 - 1e-12);
    }

    bool hasActiveSample() const
    {
        // The largest pass weight is at one of the two bins nearest the
        // midpoint. Test both since the right edge is exclusive.
        const double period = preview.periodSeconds;
        const int size = int(preview.magnitude.size());
        const double center = (m_gate.startSeconds + m_gate.stopSeconds) * 0.5;
        const int bin = int(std::fmod(center, period) / period * size);
        return pass(bin % size) > 0 || pass((bin + 1) % size) > 0;
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const ThemeColors &colors = themeColors();
        p.fillRect(rect(), colors.chartBg);
        if (preview.magnitude.isEmpty())
            return;

        const QRectF box = plotRect();
        const QColor raw = onSurface(QColor(86, 165, 255));
        const QColor gated = m_gate.bandStop ? colors.warn : colors.pass;
        const int line = fontMetrics().height();
        const auto legend = [&](int x, const QColor &color, const QString &name) {
            p.setPen(QPen(color, 3));
            p.drawLine(x, line, x + 20, line);
            p.setPen(colors.chartText);
            p.drawText(QRect(x + 27, 0, width() - x - 27, 2 * line), Qt::AlignVCenter, name);
            return x + 47 + fontMetrics().horizontalAdvance(name);
        };
        p.setPen(colors.chartLabel);
        p.drawText(QRect(8, 0, 50, 2 * line), Qt::AlignVCenter, QStringLiteral("|h|"));
        const int x = legend(int(box.left()), raw, gateText("Before gate"));
        if (m_gate.enabled)
            legend(x, gated, gateText("After gate"));

        if (m_gate.enabled) {
            QColor shade = gated;
            shade.setAlpha(40);
            const auto band = [&](double a, double b) {
                p.fillRect(QRectF(a, box.top(), b - a, box.height()), shade);
            };
            const double a = handleX(false), b = handleX(true);
            if (fullPeriod()) {
                band(box.left(), box.right());
            } else if (a <= b) {
                band(a, b);
            } else {
                band(box.left(), b);
                band(a, box.right());
            }
        }

        const int divisions = box.width() > 600 ? 8 : 4;
        for (int i = 0; i <= divisions; ++i) {
            const double u = double(i) / divisions;
            const double x = box.left() + box.width() * u;
            p.setPen(colors.grid);
            p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
            p.setPen(colors.chartText);
            p.drawText(QRectF(x - 48, box.bottom() + 4, 96, line), Qt::AlignCenter,
                       number(preview.periodSeconds * u * m_scale));
        }
        p.drawText(QRectF(0, box.bottom() + line + 5, width(), line), Qt::AlignCenter, m_unit);
        for (int i = 0; i <= 4; ++i) {
            const double y = box.bottom() - box.height() * i / 4.0;
            p.setPen(colors.grid);
            p.drawLine(QPointF(box.left(), y), QPointF(box.right(), y));
            p.setPen(colors.chartText);
            p.drawText(QRectF(0, y - line * 0.5, box.left() - 7, line),
                       Qt::AlignRight | Qt::AlignVCenter, number(m_top * (0.25 * i)));
        }

        // Max-hold per pixel, separately before and after the gate. Evaluate
        // all samples so even a one-bin echo survives display decimation.
        QPolygonF before, after;
        const int size = int(preview.magnitude.size());
        const int columns = std::min(size, int(box.width()));
        for (int i = 0; i < columns; ++i) {
            const int begin = int(qint64(i) * size / columns);
            const int end = int(qint64(i + 1) * size / columns);
            double peak = 0, weighted = 0;
            for (int j = begin; j < end; ++j) {
                const double mag = preview.magnitude.at(j);
                peak = std::max(peak, mag);
                if (m_gate.enabled) {
                    const double weight = pass(j);
                    weighted = std::max(weighted, mag * (m_gate.bandStop ? 1.0 - weight : weight));
                }
            }
            const double x = box.left() + box.width() * begin / size;
            before << QPointF(x, box.bottom() - peak / m_top * box.height());
            after << QPointF(x, box.bottom() - weighted / m_top * box.height());
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(raw, 2));
        p.drawPolyline(before);
        if (!m_gate.enabled)
            return;
        p.setPen(QPen(gated, 1.7, Qt::DashLine));
        p.drawPolyline(after);
        for (bool stop : {false, true}) {
            const double x = handleX(stop);
            p.setPen(QPen(gated, 1.5));
            p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
            p.setBrush(gated);
            p.drawEllipse(QPointF(x, stop ? box.bottom() : box.top()), 5, 5);
        }
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        m_drag = handleAt(e->position());
        if (!m_drag)
            return;
        m_pressX = e->position().x();
        m_moved = false;
        // Fix the cycle on press. Recomputing it on every move would jump by
        // a period after reaching a chart edge or crossing the full-gate span.
        const double period = preview.periodSeconds;
        m_cycle = std::floor(m_gate.startSeconds / period + 1e-12);
        if (m_drag == 2 && !fullPeriod())
            m_cycle = std::ceil(m_gate.stopSeconds / period - 1e-12) - 1;
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        setCursor(m_drag || handleAt(e->position()) ? Qt::SizeHorCursor : Qt::ArrowCursor);
        if (m_drag)
            dragTo(e->position().x());
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (m_drag && e->button() == Qt::LeftButton) {
            dragTo(e->position().x());
            m_drag = 0;
        }
    }

private:
    double pass(int bin) const
    {
        const double t = double(bin) * preview.periodSeconds / double(preview.magnitude.size());
        return timeGatePassWeight(t, preview.periodSeconds, m_gate);
    }

    QRectF plotRect() const
    {
        const int line = fontMetrics().height();
        return QRectF(rect()).adjusted(78, 2 * line + 10, -48, -2 * line - 10);
    }

    double handleX(bool stop) const
    {
        const double t = stop ? m_gate.stopSeconds : m_gate.startSeconds;
        double u = std::fmod(t, preview.periodSeconds) / preview.periodSeconds;
        if (u < 1e-12 || u > 1.0 - 1e-12)
            u = stop ? 1.0 : 0.0;
        return plotRect().left() + plotRect().width() * u;
    }

    int handleAt(QPointF pos) const
    {
        if (!m_gate.enabled || !plotRect().adjusted(-9, -9, 9, 9).contains(pos))
            return 0;
        const double a = std::abs(pos.x() - handleX(false));
        const double b = std::abs(pos.x() - handleX(true));
        if (std::min(a, b) > 9)
            return 0;
        if (std::abs(a - b) < 1)
            return pos.y() < plotRect().center().y() ? 1 : 2;
        return a < b ? 1 : 2;
    }

    void dragTo(double x)
    {
        if (!m_moved && x == m_pressX)
            return;
        m_moved = true;
        const double period = preview.periodSeconds;
        const double u = std::clamp((x - plotRect().left()) / plotRect().width(), 0.0, 1.0);
        double a = m_gate.startSeconds, b = m_gate.stopSeconds;
        const double t = (m_cycle + u) * period;
        if (m_drag == 1)
            a = std::min(t, b - 1e-12);
        else
            b = std::max(t, a + 1e-12);
        intervalChanged(std::max(0.0, a), std::min(1.0, b));
    }

    TimeGateOptions m_gate;
    double m_top = 1, m_scale = 1;
    QString m_unit;
    int m_drag = 0;
    double m_cycle = 0, m_pressX = 0;
    bool m_moved = false;
};

GateEditor::GateEditor(const QVector<SweepPoint> &data, TimeGateOptions initial, double velocityFactor,
                       QWidget *parent)
    : QDialog(parent), m_data(data), m_initial(initial), m_gate(initial),
      m_metresPerSecond(propagationSpeed(initial.channel, velocityFactor))
{
    setObjectName(QStringLiteral("gateEditor"));
    setModal(true);
    const QString channel = QStringList{"S11", "S21", "S12", "S22"}.value(initial.channel);
    setWindowTitle(gateText("Time gate editor") + QStringLiteral(" — ") + channel);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(2, 0, 2, 0);
    auto *layout = new QVBoxLayout;
    layout->setContentsMargins(14, 12, 14, 14);
    layout->setSpacing(10);
    root->addLayout(layout);

    auto *row = new QHBoxLayout;
    auto *type = new QComboBox(this);
    type->setObjectName(QStringLiteral("gateType"));
    type->addItems({trx("Band-pass"), trx("Band-stop")});
    type->setCurrentIndex(initial.bandStop ? 1 : 0);
    auto *window = new QComboBox(this);
    window->setObjectName(QStringLiteral("gateWindow"));
    window->addItems({trx("Rectangular window"), trx("Hann"), trx("Hamming")});
    window->setCurrentIndex(initial.window);
    m_units = new QComboBox(this);
    m_units->setObjectName(QStringLiteral("gateUnits"));
    m_units->addItem(trx("Time") + " (ns)");
    if (m_metresPerSecond > 0)
        m_units->addItem(trx("Distance") + " (m)");
    row->addWidget(new QLabel(trx("Gate type"), this));
    row->addWidget(type, 1);
    row->addSpacing(10);
    row->addWidget(new QLabel(trx("Window"), this));
    row->addWidget(window, 1);
    row->addSpacing(10);
    row->addWidget(new QLabel(trx("X axis"), this));
    row->addWidget(m_units, 1);
    layout->addLayout(row);

    m_plot = new GatePlot(data, initial, this);
    layout->addWidget(m_plot, 1);
    auto *hint = new QLabel(this);
    hint->setWordWrap(true);
    const auto &preview = m_plot->preview;
    if (preview.error.isEmpty()) {
        const double ns = preview.periodSeconds / kNs;
        QString text = gateText("Drag either edge. Delays wrap every T = 1/Δf = %1 ns. Sample step: %2 ns.")
                           .arg(number(ns), number(ns / preview.magnitude.size()));
        if (preview.resampled)
            text += "  ·  " + gateText("Resampled grid");
        hint->setText(text);
    }
    layout->addWidget(hint);

    auto *fields = new QGridLayout;
    auto add = [&](int r, int c, const char *name, const QString &caption) {
        auto *value = new QDoubleSpinBox(this);
        value->setObjectName(QString::fromLatin1(name));
        value->setKeyboardTracking(false);
        value->setAccessibleName(caption);
        auto *label = new QLabel(caption, this);
        label->setBuddy(value);
        fields->addWidget(label, r, c);
        fields->addWidget(value, r, c + 1);
        fields->setColumnStretch(c + 1, 1);
        return value;
    };
    m_start = add(0, 0, "gateStart", gateText("Start"));
    m_stop = add(0, 2, "gateStop", gateText("Stop"));
    m_center = add(1, 0, "gateCenter", gateText("Center"));
    m_span = add(1, 2, "gateSpan", gateText("Span"));
    layout->addLayout(fields);

    const bool reflection = initial.channel == 0 || initial.channel == 3;
    const QString formula = reflection ? gateText("Reflection · c × VF × t / 2")
                                       : gateText("Transmission · c × VF × t");
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("gateStatus"));
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(fontMetrics().height() + 2);
    layout->addWidget(m_status);
    auto *footer = new QHBoxLayout;
    footer->addWidget(new QLabel(formula + "   ·   VF = " + number(velocityFactor), this), 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_apply = buttons->button(QDialogButtonBox::Ok);
    m_apply->setObjectName(QStringLiteral("gateApply"));
    m_apply->setText(gateText("Apply gate"));
    m_apply->setDefault(true);
    buttons->button(QDialogButtonBox::Cancel)->setText(gateText("Cancel"));
    footer->addWidget(buttons);
    layout->addLayout(footer);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(type, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_gate.bandStop = i == 1;
        refresh();
    });
    connect(window, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_gate.window = i;
        refresh();
    });
    connect(m_units, &QComboBox::currentIndexChanged, this, &GateEditor::refresh);
    const auto endpoints = [this] { setInterval(m_start->value() / scale(), m_stop->value() / scale()); };
    const auto centered = [this] {
        const double half = m_span->value() * 0.5;
        setInterval((m_center->value() - half) / scale(), (m_center->value() + half) / scale());
    };
    for (auto *value : {m_start, m_stop})
        connect(value, &QDoubleSpinBox::valueChanged, this, endpoints);
    for (auto *value : {m_center, m_span})
        connect(value, &QDoubleSpinBox::valueChanged, this, centered);
    m_plot->intervalChanged = [this](double a, double b) { setInterval(a, b); };
    setInterval(initial.startSeconds, initial.stopSeconds);
    installDialogChrome(this);
    resize(800, 540);
}

double GateEditor::scale() const
{
    return m_units->currentIndex() == 1 ? m_metresPerSecond : 1e9;
}

void GateEditor::setInterval(double start, double stop)
{
    m_gate.startSeconds = panelSeconds(start);
    m_gate.stopSeconds = panelSeconds(stop);
    refresh();
}

void GateEditor::refresh()
{
    const bool metres = m_units->currentIndex() == 1;
    const double a = m_gate.startSeconds, b = m_gate.stopSeconds;
    const auto sync = [&](QDoubleSpinBox *field, double seconds) {
        const QSignalBlocker block(field);
        field->setDecimals(metres ? 7 : (field == m_center ? 4 : 3));
        field->setRange(-scale(), 2.0 * scale());
        field->setSingleStep(metres ? 0.01 : 0.5);
        field->setSuffix(metres ? " m" : " ns");
        field->setValue(std::isfinite(seconds) ? seconds * scale() : 0.0);
    };
    sync(m_start, a);
    sync(m_stop, b);
    sync(m_center, (a + b) * 0.5);
    sync(m_span, b - a);

    const auto &preview = m_plot->preview;
    QString error = gateText(preview.error);
    if (error.isEmpty()) {
        if (m_metresPerSecond == 0)
            error = gateText("Invalid velocity factor (expected 0 < VF ≤ 1).");
        else if (m_gate.window < 0 || m_gate.window > 2)
            error = gateText("Select a gate window.");
        else if (!(a >= 0 && a <= 1 && b >= 0 && b <= 1))
            error = gateText("Gate endpoints must be between 0 and 1,000,000,000 ns.");
        else if (a >= b)
            error = trx("time gate stop must be greater than start");
    }
    m_gate.enabled = error.isEmpty();
    m_plot->setGate(m_gate, scale(), metres);
    QString notice;
    if (m_gate.enabled) {
        if (m_plot->fullPeriod())
            notice = m_gate.bandStop ? gateText("Full period: all samples are rejected; the window is ignored.")
                                     : gateText("Full period: all samples pass; the window is ignored.");
        else if (!m_plot->hasActiveSample())
            error = gateText("No active sample in this window. Widen the gate or move an edge.");
        else if (b > preview.periodSeconds * (1.0 + 1e-12))
            notice = gateText("Gate wraps around the displayed period.");
    }
    m_apply->setEnabled(error.isEmpty());
    const QColor color = error.isEmpty() ? themeColors().warn : themeColors().fail;
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
    m_status->setText(error.isEmpty() ? notice : error);
}

TimeGateOptions GateEditor::options() const
{
    return result() == QDialog::Accepted ? m_gate : m_initial;
}

void GateEditor::done(int result)
{
    if (result == QDialog::Accepted) {
        if (!m_apply->isEnabled())
            return;
        const auto applied = applyTimeGate(m_data, m_gate);
        if (!applied.ok) {
            m_status->setText(gateText(applied.error));
            m_apply->setEnabled(false);
            return;
        }
    }
    QDialog::done(result);
}
