#pragma once
// Electronic calibration dialog: drives a libreCAL module (SCPI over serial) to
// measure OPEN/SHORT/LOAD/THROUGH with a real device and build a CalData.
#include <QDialog>
#include <optional>
#include "core/calibration.h"
#include "core/librecal.h"
#include "core/calibration12.h"

class DeviceService;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QProgressBar;

class ECalDialog : public QDialog {
    Q_OBJECT
public:
    ECalDialog(DeviceService *device, double startHz, double stopHz, int points, QWidget *parent = nullptr);
    const CalData &result() const { return m_result; }
    const std::optional<calibration12::TwelveTerm> &fullResult() const { return m_fullResult; }

private slots:
    void refreshPorts();
    void toggleConnect();
    void refreshSets();
    void runCalibration();
    void setStep(const QString &step);   // the one line that says what is happening now

private:
    DeviceService *m_device;
    double m_startHz, m_stopHz;
    int m_points;
    LibreCal m_librecal;
    CalData m_result;
    std::optional<calibration12::TwelveTerm> m_fullResult;
    bool m_busy = false;  // guards against re-entrant connect/calibrate while a USB operation runs

    QComboBox *m_portCombo = nullptr;
    QPushButton *m_connectBtn = nullptr;
    QLabel *m_statusLabel = nullptr;
    QComboBox *m_setCombo = nullptr;
    QComboBox *m_port1Combo = nullptr;
    QComboBox *m_port2Combo = nullptr;
    QDoubleSpinBox *m_powerSpin = nullptr;
    QPushButton *m_calBtn = nullptr;
    QProgressBar *m_progress = nullptr;
};
