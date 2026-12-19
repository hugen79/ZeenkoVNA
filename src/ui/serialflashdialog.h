#pragma once
// Firmware update for a LiteVNA that booted into its own **serial** bootloader (no USB DFU class
// device involved): the app is already connected to the bootloader's CDC port, so the image is
// written through the normal link with the bootloader's flash registers. This is the counterpart of
// WebVNA's FirmwareUpdater overlay; the STM32 ROM DFU path (0483:df11) uses FirmwareDialog instead.
#include <QDialog>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class DeviceService;

class SerialFlashDialog : public QDialog {
    Q_OBJECT
public:
    explicit SerialFlashDialog(DeviceService *service, QWidget *parent = nullptr);

    // Called when a connection turned out to be a bootloader: fills the model line and enables the
    // flash button. Also refreshes when the device is reconnected.
    void setDeviceText(const QString &model);

protected:
    void reject() override;

private slots:
    void browse();
    void flash();
    void onProgress(int percent);
    void onFinished(bool ok, const QString &error);

private:
    void resetOutcome();
    void setStatusResult(const QString &result);
    void updateResultLabel();
    void updateButtons();
    void onDeviceGone();

    DeviceService *m_service = nullptr;
    QLabel *m_modelLabel = nullptr;
    QLabel *m_hint = nullptr;
    QLineEdit *m_fileEdit = nullptr;
    QPushButton *m_browseBtn = nullptr;
    QPushButton *m_flashBtn = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_status = nullptr;
    QPlainTextEdit *m_log = nullptr;
    QByteArray m_image;
    bool m_busy = false;
    bool m_libre = false;
    // Outcome of the last upload: the status label keeps a success/failure colour and a hint to
    // close the window once the device has disconnected. The window cannot reconnect the device
    // itself; the main window does that after the dialog is closed.
    bool m_resultKnown = false;
    bool m_resultOk = false;
    QString m_resultError;
    bool m_deviceGone = false;
};
