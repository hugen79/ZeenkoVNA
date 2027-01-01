#pragma once
// Firmware update (DFU) dialog: pick a DFU device + firmware file, upload with progress.
#include <QDialog>
#include <QStringList>
#include "dfu/firmwareupdater.h"

class QComboBox;
class QLineEdit;
class QPushButton;
class QLabel;
class QProgressBar;
class QPlainTextEdit;
class QThread;
class QTimer;

class FirmwareDialog : public QDialog {
    Q_OBJECT
    friend struct MainWindowReviewTest;
public:
    explicit FirmwareDialog(QWidget *parent = nullptr);
    ~FirmwareDialog() override;

    // Rescans the USB bus for a DFU bootloader (also called while the dialog is open, and by the
    // window when a device shows up so the list is already filled in).
    void refreshDevices();
    bool isBusy() const { return m_busy; }

protected:
    void reject() override;

private slots:
    void browse();
    void upload();
    void restartDevice();   // leave DFU mode and run the firmware already on the device
    void onProgress(int percent, const QString &step);
    void onLog(const QString &line);
    void onFinished(bool ok, const QString &message);
    void updateStatus();   // step + percent + elapsed, refreshed once a second

private:
    QComboBox *m_deviceCombo = nullptr;
    QStringList m_lastDeviceIds{QStringLiteral("<initial>")};  // log only when the bus changed
    QLineEdit *m_fileEdit = nullptr;
    QPushButton *m_uploadBtn = nullptr;
    QPushButton *m_restartBtn = nullptr;   // restart a unit that is still in its bootloader
    QProgressBar *m_progress = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QLabel *m_status = nullptr;   // translated step (Erasing/Writing/Verifying) + percent
    QThread *m_thread = nullptr;
    FirmwareUpdater *m_updater = nullptr;
    QTimer *m_tick = nullptr;     // keeps the elapsed time visible during a long phase
    qint64 m_startedMs = 0;
    QString m_step;
    int m_percent = 0;
    bool m_busy = false;
};
