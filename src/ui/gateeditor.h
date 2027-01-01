#pragma once

#include "timegate.h"
#include <QDialog>

class GatePlot;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

// Edit a snapshot of the pre-gate sweep. The caller owns all processing state
// and commits options() only when exec() returns Accepted.
class GateEditor : public QDialog {
    Q_OBJECT
public:
    GateEditor(const QVector<SweepPoint> &data, TimeGateOptions initial, double velocityFactor,
               QWidget *parent = nullptr);
    TimeGateOptions options() const;
    void done(int result) override;

private:
    double scale() const;
    void setInterval(double start, double stop);
    void refresh();

    const QVector<SweepPoint> m_data;
    const TimeGateOptions m_initial;
    TimeGateOptions m_gate;
    const double m_metresPerSecond;
    GatePlot *m_plot;
    QComboBox *m_units;
    QDoubleSpinBox *m_start, *m_stop, *m_center, *m_span;
    QLabel *m_status;
    QPushButton *m_apply;
};
