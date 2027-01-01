#pragma once

#include "core/tracepipeline.h"
#include <QDialog>
#include <QVector>

class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;

// Edit an ordered per-trace scalar math chain. The dialog owns no processing
// state; the caller commits operations() only when Accepted.
class MathPipelineDialog : public QDialog {
    Q_OBJECT
public:
    explicit MathPipelineDialog(const QVector<TraceMathOperation> &operations,
                                bool hasMemory, QWidget *parent = nullptr);
    QVector<TraceMathOperation> operations() const;
    void accept() override;

private:
    void addOperation();
    void updateSelected();
    void moveSelected(int direction);
    void fillControls(const TraceMathOperation &op);
    void refreshList();

    QVector<TraceMathOperation> m_operations;
    QListWidget *m_list;
    QComboBox *m_type;
    QDoubleSpinBox *m_value;
    QSpinBox *m_width;
    QLineEdit *m_expression;
    QPushButton *m_update;
    QWidget *m_valueLabel;
    QWidget *m_widthLabel;
    QWidget *m_expressionLabel;
    QLabel *m_error;
    bool m_hasMemory;
};
