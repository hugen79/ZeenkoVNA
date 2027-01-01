#pragma once
#include "core/tdr.h"
#include <QDialog>

class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;

class TdrPeaksDialog : public QDialog {
    Q_OBJECT
public:
    TdrPeaksDialog(const TdrResult &result, const TdrOptions &options, QWidget *parent = nullptr);
    int selectedPoint() const;  // Original FFT index, or -1 if nothing is selected.

private:
    void refresh();

    const TdrResult m_result;
    const TdrOptions m_options;
    QDoubleSpinBox *m_threshold;
    QDoubleSpinBox *m_spacing;
    QTableWidget *m_table;
    QLabel *m_count;
    QPushButton *m_jump;
};
