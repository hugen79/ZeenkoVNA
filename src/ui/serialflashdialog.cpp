#include "serialflashdialog.h"
#include "core/deviceservice.h"
#include "core/librevna/firmware.h"
#include "dialogchrome.h"
#include "i18n.h"
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

SerialFlashDialog::SerialFlashDialog(DeviceService *service, QWidget *parent)
    : QDialog(parent)
    , m_service(service)
{
    setWindowTitle(QStringLiteral("Firmware update (bootloader)"));
    setModal(false);
    setAttribute(Qt::WA_DeleteOnClose, false);
    resize(560, 420);

    auto *root = new QVBoxLayout(this);

    m_modelLabel = new QLabel(this);
    m_modelLabel->setWordWrap(true);
    root->addWidget(m_modelLabel);

    auto *hint = m_hint = new QLabel(QStringLiteral("The device is in bootloader (DFU) mode. Choose the "
                                           "LiteVNA firmware (.bin) and flash it."),
                            this);
    hint->setWordWrap(true);
    hint->setMaximumWidth(560);   // see FirmwareDialog: a wrapped label must not set the minimum width
    hint->setMinimumHeight(2 * hint->fontMetrics().height() + 6);
    root->addWidget(hint);

    auto *warning = new QLabel(QStringLiteral("Do not disconnect the device while flashing."), this);
    warning->setWordWrap(true);
    warning->setMaximumWidth(560);
    warning->setMinimumHeight(warning->fontMetrics().height() + 2);
    warning->setObjectName(QStringLiteral("warnLabel"));
    root->addWidget(warning);

    auto *fileRow = new QHBoxLayout();
    m_fileEdit = new QLineEdit(this);
    m_fileEdit->setReadOnly(true);
    m_browseBtn = new QPushButton(QStringLiteral("Choose firmware file..."), this);
    fileRow->addWidget(m_fileEdit, 1);
    fileRow->addWidget(m_browseBtn);
    root->addLayout(fileRow);

    auto *btnRow = new QHBoxLayout();
    m_flashBtn = new QPushButton(QStringLiteral("Flash firmware"), this);
    m_flashBtn->setEnabled(false);
    auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
    btnRow->addWidget(m_flashBtn, 1);
    btnRow->addWidget(closeBtn, 1);
    root->addLayout(btnRow);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setMinimumHeight(16);   // otherwise the bar collapses to a few pixels
    m_progress->setValue(0);
    root->addWidget(m_progress);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("dimLabel"));
    m_status->setWordWrap(true);
    // Reserve room for the success/failure line and the close-window hint, so neither is clipped
    // when the result is shown.
    m_status->setMinimumHeight(2 * m_status->fontMetrics().height() + 6);
    root->addWidget(m_status);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setObjectName(QStringLiteral("logView"));
    root->addWidget(m_log, 1);

    connect(m_browseBtn, &QPushButton::clicked, this, &SerialFlashDialog::browse);
    connect(m_flashBtn, &QPushButton::clicked, this, &SerialFlashDialog::flash);

    installDialogChrome(this);
    resize(620, 560);   // room for the title bar, hint lines and the two-line result status
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);
    if (m_service) {
        connect(m_service, &DeviceService::flashProgress, this, &SerialFlashDialog::onProgress,
                Qt::QueuedConnection);
        connect(m_service, &DeviceService::flashFinished, this, &SerialFlashDialog::onFinished,
                Qt::QueuedConnection);
        // After (or while) an upload the link can disappear. The dialog has no way to reconnect it,
        // so record the loss and turn the result line into a coloured "close this window" hint.
        connect(m_service, &DeviceService::deviceLost, this,
                [this](const QString &, const QString &, bool) { onDeviceGone(); },
                Qt::QueuedConnection);
        connect(m_service, &DeviceService::deviceRestarting, this,
                [this](const QString &) { onDeviceGone(); }, Qt::QueuedConnection);
    }
}

void SerialFlashDialog::setDeviceText(const QString &model)
{
    // "LiteVNA in DFU/bootloader mode" is a state, not a product name: translate it (trx()
    // returns the input unchanged for model names that have no entry).
    const bool libre = m_service && m_service->isLibreVna();
    if (libre != m_libre && !m_busy) {
        m_image.clear();
        m_fileEdit->clear();
    }
    m_libre = libre;
    setWindowTitle(trx(libre ? QStringLiteral("LibreVNA firmware update") : QStringLiteral("Firmware update (bootloader)")));
    m_hint->setText(trx(libre ? QStringLiteral("Choose a LibreVNA firmware image (.vnafw).")
                              : QStringLiteral("The device is in bootloader (DFU) mode. Choose the LiteVNA firmware (.bin) and flash it.")));
    m_modelLabel->setText(trx(model));
    // A hidden window is being opened for a fresh update session: discard a stale result banner.
    // While the window is visible the outcome stays on screen until the user closes it.
    if (!m_busy && !isVisible())
        resetOutcome();
    updateButtons();
}

void SerialFlashDialog::browse()
{
    const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Choose firmware")),
                                                      QString(),
                                                      m_libre ? QStringLiteral("LibreVNA firmware (*.vnafw)")
                                                              : QStringLiteral("Firmware (*.bin);;All files (*)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        m_log->appendPlainText(trArgs(QStringLiteral("Cannot open {0}"), {path}));
        return;
    }
    QByteArray image;
    if (m_libre) {
        image = f.read(LibreVnaFirmware::MaxImageSize + 1);
        const DeviceInfo info = m_service->info();
        QString error;
        // A device on a firmware protocol this build cannot drive cannot report trustworthy
        // hardware fields, so the magic pairing check is left to the device itself.
        const bool foreignProtocol = m_service->protocolMismatch().has_value();
        if (!LibreVnaFirmware::validateImage(image, quint8(info.hardware), quint8(info.variant), &error,
                                            foreignProtocol)) {
            m_image.clear();
            m_fileEdit->clear();
            m_flashBtn->setEnabled(false);
            m_log->appendPlainText(error);
            return;
        }
    } else {
        image = f.readAll();
    }
    m_image = std::move(image);
    m_fileEdit->setText(path);
    m_log->appendPlainText(trArgs(QStringLiteral("{0} ({1} bytes)"),
                                  {QFileInfo(path).fileName(), QString::number(m_image.size())}));
    updateButtons();
}

void SerialFlashDialog::flash()
{
    if (!m_service || m_image.isEmpty() || m_busy)
        return;
    if (m_service->isLibreVna() != m_libre || (!m_libre && !m_service->isBootloader()) || !m_service->isOpen())
        return;
    if (m_libre && QMessageBox::question(this, windowTitle(),
                                        trx(QStringLiteral("Flash this firmware to the connected LibreVNA?"))) != QMessageBox::Yes)
        return;
    m_busy = true;
    m_resultKnown = false;
    m_resultOk = false;
    m_resultError.clear();
    m_deviceGone = false;
    m_progress->setValue(0);
    if (m_status) {
        setStatusResult(QString());
        m_status->clear();
    }
    updateButtons();
    m_log->appendPlainText(trArgs(QStringLiteral("Flashing {0} ({1} bytes)..."),
                                  {QFileInfo(m_fileEdit->text()).fileName(), QString::number(m_image.size())}));
    m_service->requestFlash(m_image);
}

void SerialFlashDialog::reject()
{
    if (!m_busy)
        QDialog::reject();
    else
        m_log->appendPlainText(trx(QStringLiteral("Firmware operation is running; wait for it to finish before closing.")));
}

void SerialFlashDialog::onProgress(int percent)
{
    m_progress->setValue(percent);
    if (m_status) {
        setStatusResult(QString());
        m_status->setText(QStringLiteral("%1  %2%").arg(trx(QStringLiteral("Flashing"))).arg(percent));
    }
}

void SerialFlashDialog::onFinished(bool ok, const QString &error)
{
    m_busy = false;
    m_resultKnown = true;
    m_resultOk = ok;
    m_resultError = error;
    if (m_service && !m_service->isOpen())
        m_deviceGone = true;
    if (ok)
        m_progress->setValue(100);
    updateResultLabel();
    if (m_status && !m_status->text().isEmpty())
        m_log->appendPlainText(m_status->text());
    updateButtons();
}

void SerialFlashDialog::resetOutcome()
{
    m_resultKnown = false;
    m_resultOk = false;
    m_resultError.clear();
    m_deviceGone = false;
    if (m_progress)
        m_progress->setValue(0);
    if (m_status) {
        setStatusResult(QString());
        m_status->clear();
    }
    updateButtons();
}

// The result line uses a dynamic style-sheet property (see theme.cpp): green for success, red for
// failure. Repolish because changing a property does not re-run the style rules by itself.
void SerialFlashDialog::setStatusResult(const QString &result)
{
    if (!m_status)
        return;
    const QVariant current = m_status->property("flashResult");
    const bool matches = result.isEmpty() ? (!current.isValid() || current.toString().isEmpty())
                                          : current.toString() == result;
    if (matches)
        return;
    if (result.isEmpty())
        m_status->setProperty("flashResult", QVariant());
    else
        m_status->setProperty("flashResult", result);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->update();
}

void SerialFlashDialog::updateResultLabel()
{
    if (!m_status || !m_resultKnown)
        return;
    if (m_resultOk) {
        setStatusResult(QStringLiteral("ok"));
        m_status->setText(trx(QStringLiteral(
            "Firmware flashed successfully. Close this window and reconnect the device.")));
        return;
    }
    setStatusResult(QStringLiteral("fail"));
    QString text = trArgs(QStringLiteral("Flash failed: {0}"), {m_resultError});
    if (m_deviceGone)
        text += QLatin1Char('\n')
                + trx(QStringLiteral("The device disconnected. Close this window and reconnect it."));
    m_status->setText(text);
}

void SerialFlashDialog::onDeviceGone()
{
    if (!isVisible() || m_deviceGone)
        return;
    m_deviceGone = true;
    if (m_resultKnown) {
        updateResultLabel();
    } else if (!m_busy) {
        // The device vanished before an upload: there is nothing this window can do any more.
        setStatusResult(QStringLiteral("fail"));
        if (m_status)
            m_status->setText(trx(QStringLiteral(
                "The device disconnected. Close this window and reconnect it.")));
        m_log->appendPlainText(trx(QStringLiteral(
            "The device disconnected. Close this window and reconnect it.")));
    }
    updateButtons();
}

// A finished upload that succeeded always reboots the device; a failed one may or may not lose it.
// In both cases the window cannot reconnect, so disable its upload controls once the link is gone
// and let the status line tell the user to close it.
void SerialFlashDialog::updateButtons()
{
    const bool closeNeeded = (m_resultKnown && m_resultOk) || m_deviceGone;
    if (m_flashBtn)
        m_flashBtn->setEnabled(!m_image.isEmpty() && !m_busy && !closeNeeded);
    if (m_browseBtn)
        m_browseBtn->setEnabled(!m_busy && !closeNeeded);
}
