#include "mathpipeline.h"
#include "mainwindow.h"
#include "i18n.h"
#include "dialogchrome.h"
#include "theme.h"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

QString typeLabel(TraceMathType type)
{
    switch (type) {
    case TraceMathType::Median: return QStringLiteral("Median filter");
    case TraceMathType::Add: return QStringLiteral("Add value");
    case TraceMathType::Subtract: return QStringLiteral("Subtract value");
    case TraceMathType::Multiply: return QStringLiteral("Multiply by value");
    case TraceMathType::Divide: return QStringLiteral("Divide by value");
    case TraceMathType::Normalize: return QStringLiteral("Normalize to first point");
    case TraceMathType::NormalizePeak: return QStringLiteral("Normalize to peak");
    case TraceMathType::MemoryAdd: return QStringLiteral("Add memory");
    case TraceMathType::MemorySubtract: return QStringLiteral("Subtract memory");
    case TraceMathType::MemoryDivide: return QStringLiteral("Divide by memory");
    case TraceMathType::Expression: return QStringLiteral("Expression");
    }
    return {};
}

QString describe(const TraceMathOperation &op)
{
    QString text = trx(typeLabel(op.type));
    if (op.type == TraceMathType::Median)
        text += QStringLiteral(" (%1)").arg(op.width);
    else if (op.type == TraceMathType::Expression)
        text += QStringLiteral(": %1").arg(op.expression);
    else if (op.type == TraceMathType::Add || op.type == TraceMathType::Subtract
             || op.type == TraceMathType::Multiply || op.type == TraceMathType::Divide)
        text += QStringLiteral(" %1").arg(op.value, 0, 'g', 9);
    return text;
}

bool needsValue(TraceMathType type)
{
    return type == TraceMathType::Add || type == TraceMathType::Subtract
        || type == TraceMathType::Multiply || type == TraceMathType::Divide;
}

int oddWidth(int width)
{
    width = std::clamp(width, 3, 51);
    if ((width & 1) == 0)
        ++width;
    return width > 51 ? 51 : width;
}

} // namespace

MathPipelineDialog::MathPipelineDialog(const QVector<TraceMathOperation> &operations, bool hasMemory, QWidget *parent)
    : QDialog(parent), m_operations(operations), m_hasMemory(hasMemory)
{
    setWindowTitle(trx(QStringLiteral("Math pipeline...")));
    auto *root = new QVBoxLayout(this);
    auto *intro = new QLabel(hasMemory
        ? trx(QStringLiteral("Operations run in order on this trace's displayed values. Memory is available."))
        : trx(QStringLiteral("Operations run in order on this trace's displayed values. No memory is selected.")), this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("mathPipelineList"));
    m_list->setMinimumHeight(140);
    root->addWidget(m_list);

    auto *form = new QFormLayout;
    m_type = new QComboBox(this);
    m_type->setObjectName(QStringLiteral("mathPipelineType"));
    for (int i = 0; i <= int(TraceMathType::Expression); ++i)
        m_type->addItem(trx(typeLabel(TraceMathType(i))), i);
    form->addRow(trx(QStringLiteral("Operation")), m_type);

    m_value = new QDoubleSpinBox(this);
    m_value->setRange(-1e30, 1e30);
    m_value->setDecimals(9);
    m_value->setValue(1.0);
    m_valueLabel = new QLabel(trx(QStringLiteral("Value")), this);
    form->addRow(m_valueLabel, m_value);

    m_width = new QSpinBox(this);
    m_width->setRange(3, 51);
    m_width->setSingleStep(2);
    m_width->setValue(3);
    m_widthLabel = new QLabel(trx(QStringLiteral("Median width")), this);
    form->addRow(m_widthLabel, m_width);

    m_expression = new QLineEdit(QStringLiteral("x"), this);
    m_expression->setMaxLength(kMaxTraceMathExpression);
    m_expression->setToolTip(trx(QStringLiteral("Variables x (current value), m (memory); functions abs, sqrt, log10, log, exp, sin, cos, tan, min, max, pow.")));
    m_expressionLabel = new QLabel(trx(QStringLiteral("Expression")), this);
    form->addRow(m_expressionLabel, m_expression);
    root->addLayout(form);
    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setStyleSheet(QStringLiteral("color:%1;").arg(themeColors().fail.name()));
    root->addWidget(m_error);

    auto *buttons = new QHBoxLayout;
    auto *add = new QPushButton(trx(QStringLiteral("Add")), this);
    m_update = new QPushButton(trx(QStringLiteral("Update selected")), this);
    auto *remove = new QPushButton(trx(QStringLiteral("Remove")), this);
    auto *up = new QPushButton(QStringLiteral("↑"), this);
    auto *down = new QPushButton(QStringLiteral("↓"), this);
    auto *clear = new QPushButton(trx(QStringLiteral("Clear")), this);
    buttons->addWidget(add);
    buttons->addWidget(m_update);
    buttons->addWidget(remove);
    buttons->addWidget(up);
    buttons->addWidget(down);
    buttons->addWidget(clear);
    root->addLayout(buttons);

    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    root->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(add, &QPushButton::clicked, this, &MathPipelineDialog::addOperation);
    connect(m_update, &QPushButton::clicked, this, &MathPipelineDialog::updateSelected);
    connect(remove, &QPushButton::clicked, this, [this] {
        const int row = m_list->currentRow();
        if (row >= 0 && row < m_operations.size()) m_operations.removeAt(row);
        refreshList();
    });
    connect(clear, &QPushButton::clicked, this, [this] { m_operations.clear(); refreshList(); });
    connect(up, &QPushButton::clicked, this, [this] { moveSelected(-1); });
    connect(down, &QPushButton::clicked, this, [this] { moveSelected(1); });
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_operations.size()) fillControls(m_operations[row]);
    });
    connect(m_type, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        const auto type = TraceMathType(m_type->currentData().toInt());
        m_valueLabel->setEnabled(needsValue(type));
        m_value->setEnabled(needsValue(type));
        m_widthLabel->setEnabled(type == TraceMathType::Median);
        m_width->setEnabled(type == TraceMathType::Median);
        m_expressionLabel->setEnabled(type == TraceMathType::Expression);
        m_expression->setEnabled(type == TraceMathType::Expression);
    });
    refreshList();
    if (!m_operations.isEmpty())
        m_list->setCurrentRow(0);
    else
        fillControls(TraceMathOperation{});
    installDialogChrome(this);
    resize(620, 500);
}

void MathPipelineDialog::fillControls(const TraceMathOperation &op)
{
    const QSignalBlocker b1(m_type);
    const QSignalBlocker b2(m_value);
    const QSignalBlocker b3(m_width);
    const QSignalBlocker b4(m_expression);
    m_type->setCurrentIndex(std::max(0, m_type->findData(int(op.type))));
    m_value->setValue(op.value);
    m_width->setValue(std::clamp(op.width, 3, 51));
    m_expression->setText(op.expression);
    const bool valueOn = needsValue(op.type);
    m_valueLabel->setEnabled(valueOn);
    m_value->setEnabled(valueOn);
    const bool medianOn = op.type == TraceMathType::Median;
    m_widthLabel->setEnabled(medianOn);
    m_width->setEnabled(medianOn);
    const bool exprOn = op.type == TraceMathType::Expression;
    m_expressionLabel->setEnabled(exprOn);
    m_expression->setEnabled(exprOn);
}

void MathPipelineDialog::refreshList()
{
    const QSignalBlocker b(m_list);
    const int selected = m_list->currentRow();
    m_list->clear();
    for (const TraceMathOperation &op : m_operations)
        m_list->addItem(describe(op));
    if (!m_operations.isEmpty())
        m_list->setCurrentRow(std::clamp(selected < 0 ? 0 : selected, 0, int(m_operations.size()) - 1));
    const int row = m_list->currentRow();
    if (row >= 0 && row < m_operations.size())
        fillControls(m_operations[row]);
    else
        fillControls(TraceMathOperation{});
    m_update->setEnabled(!m_operations.isEmpty());
}

void MathPipelineDialog::addOperation()
{
    if (m_operations.size() >= kMaxTraceMathOps)
        return;
    TraceMathOperation op;
    op.type = TraceMathType(m_type->currentData().toInt());
    op.value = m_value->value();
    op.width = oddWidth(m_width->value());
    op.expression = m_expression->text().trimmed();
    if (op.expression.isEmpty())
        op.expression = QStringLiteral("x");
    if (op.type == TraceMathType::Expression) {
        QString reason;
        if (!validateTraceMathExpression(op.expression, &reason)) {
            m_error->setText(trx(QStringLiteral("Invalid expression: {0}")).arg(reason));
            return;
        }
    }
    if (traceMathOperationNeedsMemory(op) && !m_hasMemory) {
        m_error->setText(trx(QStringLiteral("No memory is selected; store a Memory trace first.")));
        return;
    }
    m_error->clear();
    m_operations.append(op);
    refreshList();
    m_list->setCurrentRow(m_operations.size() - 1);
}

void MathPipelineDialog::updateSelected()
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_operations.size())
        return;
    TraceMathOperation &op = m_operations[row];
    op.type = TraceMathType(m_type->currentData().toInt());
    op.value = m_value->value();
    op.width = oddWidth(m_width->value());
    op.expression = m_expression->text().trimmed();
    if (op.expression.isEmpty())
        op.expression = QStringLiteral("x");
    if (op.type == TraceMathType::Expression) {
        QString reason;
        if (!validateTraceMathExpression(op.expression, &reason)) {
            m_error->setText(trx(QStringLiteral("Invalid expression: {0}")).arg(reason));
            return;
        }
    }
    if (traceMathOperationNeedsMemory(op) && !m_hasMemory) {
        m_error->setText(trx(QStringLiteral("No memory is selected; store a Memory trace first.")));
        return;
    }
    m_error->clear();
    refreshList();
    m_list->setCurrentRow(row);
}

void MathPipelineDialog::moveSelected(int direction)
{
    const int row = m_list->currentRow();
    const int target = row + direction;
    if (row < 0 || target < 0 || target >= m_operations.size())
        return;
    std::swap(m_operations[row], m_operations[target]);
    refreshList();
    m_list->setCurrentRow(target);
}

QVector<TraceMathOperation> MathPipelineDialog::operations() const
{
    return m_operations;
}

void MathPipelineDialog::accept()
{
    QString reason;
    for (const TraceMathOperation &op : m_operations) {
        if (traceMathOperationNeedsMemory(op) && !m_hasMemory) {
            m_error->setText(trx(QStringLiteral("No memory is selected; store a Memory trace first.")));
            return;
        }
        if (op.type == TraceMathType::Expression
            && !validateTraceMathExpression(op.expression, &reason)) {
            m_error->setText(trx(QStringLiteral("Invalid expression: {0}")).arg(reason));
            return;
        }
    }
    QDialog::accept();
}

void MainWindow::editTraceMathPipeline()
{
    if (m_activeTrace < 0 || m_activeTrace >= m_traces.size())
        return;
    TraceSpec &trace = m_traces[m_activeTrace];
    if (formatDef(trace.fmt).circular) {
        if (m_deviceLabel)
            m_deviceLabel->setText(trx(QStringLiteral("Trace math is not available for Smith or polar charts.")));
        return;
    }
    const bool hasMemory = trace.memory >= 0 && trace.memory < m_memories.size()
        && !m_memories[trace.memory].isEmpty();
    QVector<TraceMathOperation> initial = trace.mathPipeline;
    if (initial.isEmpty() && trace.math >= 1 && trace.math <= 5) {
        TraceMathOperation legacy;
        switch (trace.math) {
        case 1: legacy.type = TraceMathType::MemoryDivide; break;
        case 2: legacy.type = TraceMathType::MemoryAdd; break;
        case 3: legacy.type = TraceMathType::MemorySubtract; break;
        case 4: legacy.type = TraceMathType::Normalize; break;
        case 5: legacy.type = TraceMathType::NormalizePeak; break;
        default: break;
        }
        initial << legacy;
    }
    MathPipelineDialog dialog(initial, hasMemory, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    trace.mathPipeline = dialog.operations();
    trace.math = 0;
    syncMemoryCombo();
    refreshTraceAssignments();
}
