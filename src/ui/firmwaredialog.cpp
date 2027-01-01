#include "firmwaredialog.h"
#include "dialogchrome.h"
#include "i18n.h"

#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

FirmwareDialog::FirmwareDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Firmware update (DFU)"));
    resize(520, 420);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 10);

    auto *devBar = new QHBoxLayout();
    devBar->addWidget(new QLabel(QStringLiteral("DFU device"), this));
    m_deviceCombo = new QComboBox(this);
    m_deviceCombo->setMinimumWidth(260);
    auto *refreshBtn = new QPushButton(QStringLiteral("Refresh"), this);
    devBar->addWidget(m_deviceCombo, 1);
    devBar->addWidget(refreshBtn);
    root->addLayout(devBar);

    auto *fileBar = new QHBoxLayout();
    fileBar->addWidget(new QLabel(QStringLiteral("Firmware"), this));
    m_fileEdit = new QLineEdit(this);
    auto *browseBtn = new QPushButton(QStringLiteral("Browse..."), this);
    fileBar->addWidget(m_fileEdit, 1);
    fileBar->addWidget(browseBtn);
    root->addLayout(fileBar);

    auto *actionRow = new QHBoxLayout();
    m_uploadBtn = new QPushButton(QStringLiteral("Upload"), this);
    // A finished update already restarts the device; this button is for a unit that is still sitting
    // in its bootloader (flashed by another tool, or a restart that was not confirmed).
    m_restartBtn = new QPushButton(QStringLiteral("Restart device"), this);
    m_restartBtn->setToolTip(QStringLiteral("Leave DFU mode and start the firmware that is on the device"));
    actionRow->addWidget(m_uploadBtn, 1);
    actionRow->addWidget(m_restartBtn, 0);
    root->addLayout(actionRow);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setMinimumHeight(16);   // otherwise the bar collapses to a few pixels
    root->addWidget(m_progress);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("dimLabel"));
    root->addWidget(m_status);

    m_log = new QPlainTextEdit(this);
    m_log->setMinimumHeight(80);
    m_log->setReadOnly(true);
    root->addWidget(m_log, 1);

    auto *hint = new QLabel(QStringLiteral("Put the device in DFU mode (restart with the jog/button held, or use its `dfu` command), then Refresh."), this);
    hint->setWordWrap(true);
    // Without a maximum width the wrapped label makes the *unwrapped* width the layout minimum:
    // the dialog then grew to ~825 px and still cut the last line off. 600 px wraps it cleanly.
    hint->setMaximumWidth(400);   // narrow dialog: wrap the hint instead of widening the window
    // QLabel does not ask for the extra height its wrapping will need, so the last line was cut off
    // by the window edge. Reserve two lines of text plus the layout's bottom margin.
    hint->setMinimumHeight(2 * hint->fontMetrics().height() + 6);
    root->addWidget(hint);

    connect(refreshBtn, &QPushButton::clicked, this, &FirmwareDialog::refreshDevices);
    connect(browseBtn, &QPushButton::clicked, this, &FirmwareDialog::browse);
    connect(m_uploadBtn, &QPushButton::clicked, this, &FirmwareDialog::upload);
    connect(m_restartBtn, &QPushButton::clicked, this, &FirmwareDialog::restartDevice);

    // A long phase (erasing, verifying) can take a while without the percentage moving; the
    // elapsed time keeps the status line alive so it never looks stuck.
    m_tick = new QTimer(this);
    m_tick->setInterval(1000);
    connect(m_tick, &QTimer::timeout, this, &FirmwareDialog::updateStatus);

    installDialogChrome(this);
    // Compact default: 1/3 narrower and half the height of the first version. The chrome adds a
    // title bar on top, so this is the *content* budget plus that bar.
    resize(440, 280);

    refreshDevices();
}

FirmwareDialog::~FirmwareDialog()
{
    if (m_thread) {
        m_thread->quit();
        m_thread->wait();
    }
}

void FirmwareDialog::reject()
{
    if (m_busy) {
        m_log->appendPlainText(trx(QStringLiteral("Firmware operation is running; wait for it to finish before closing.")));
        return;
    }
    QDialog::reject();
}

void FirmwareDialog::refreshDevices()
{
    const QVariant current = m_deviceCombo->currentData();
    const QString currentId = current.canConvert<DfuDevice>() ? current.value<DfuDevice>().instanceId
                                                            : QString();
    m_deviceCombo->clear();
    const QList<DfuDevice> devs = findDfuDevices();
    QStringList ids;
    for (const DfuDevice &d : devs) {
        m_deviceCombo->addItem(d.label(), QVariant::fromValue(d));
        ids << d.instanceId;
    }
    if (devs.isEmpty())
        m_deviceCombo->addItem(QStringLiteral("No DFU device found"), QVariant());
    // Keep the selected device across the periodic rescans the window triggers.
    for (int i = 0; i < m_deviceCombo->count(); ++i) {
        const QVariant v = m_deviceCombo->itemData(i);
        if (v.canConvert<DfuDevice>() && v.value<DfuDevice>().instanceId == currentId) {
            m_deviceCombo->setCurrentIndex(i);
            break;
        }
    }
    m_uploadBtn->setEnabled(!m_busy && !devs.isEmpty());
    retranslateWidgets(m_deviceCombo);   // placeholder text -> current language
    // The window rescans every few seconds while the dialog is open, so only log a real change -
    // otherwise the log fills with identical "Found 0 DFU device(s)." lines.
    if (ids != m_lastDeviceIds) {
        m_lastDeviceIds = ids;
        m_log->appendPlainText(trArgs(QStringLiteral("Found {0} DFU device(s)."), {QString::number(devs.size())}));
    }
}

void FirmwareDialog::browse()
{
    const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Choose firmware")),
                                                      QString(), QStringLiteral("Firmware (*.dfu *.hex *.bin);;All files (*)"));
    if (!path.isEmpty())
        m_fileEdit->setText(path);
}

void FirmwareDialog::upload()
{
    if (m_busy)
        return;
    const QVariant v = m_deviceCombo->currentData();
    if (!v.canConvert<DfuDevice>() || m_fileEdit->text().isEmpty()) {
        m_log->appendPlainText(trx(QStringLiteral("Select a DFU device and a firmware file first.")));
        return;
    }
    const DfuDevice dev = v.value<DfuDevice>();
    const QString file = m_fileEdit->text();

    if (!m_thread) {
        m_thread = new QThread(this);
        m_updater = new FirmwareUpdater;
        m_updater->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_updater, &QObject::deleteLater);
        connect(m_updater, &FirmwareUpdater::progress, this, &FirmwareDialog::onProgress);
        connect(m_updater, &FirmwareUpdater::log, this, &FirmwareDialog::onLog);
        connect(m_updater, &FirmwareUpdater::finished, this, &FirmwareDialog::onFinished);
        m_thread->start();
    }

    m_busy = true;
    m_uploadBtn->setEnabled(false);
    if (m_restartBtn)
        m_restartBtn->setEnabled(false);
    m_progress->setValue(0);
    m_step.clear();
    m_percent = 0;
    m_startedMs = QDateTime::currentMSecsSinceEpoch();
    if (m_tick)
        m_tick->start();
    m_log->clear();
    m_log->appendPlainText(trArgs(QStringLiteral("Uploading {0} to {1}..."), {file, dev.label()}));
    QMetaObject::invokeMethod(m_updater, "write", Qt::QueuedConnection,
                              Q_ARG(DfuDevice, dev), Q_ARG(QString, file), Q_ARG(bool, true));
}

void FirmwareDialog::restartDevice()
{
    if (m_busy)
        return;
    const QVariant v = m_deviceCombo->currentData();
    if (!v.canConvert<DfuDevice>()) {
        m_log->appendPlainText(trx(QStringLiteral("Select a DFU device first.")));
        return;
    }
    const DfuDevice dev = v.value<DfuDevice>();
    if (!m_thread) {
        m_thread = new QThread(this);
        m_updater = new FirmwareUpdater;
        m_updater->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_updater, &QObject::deleteLater);
        connect(m_updater, &FirmwareUpdater::progress, this, &FirmwareDialog::onProgress);
        connect(m_updater, &FirmwareUpdater::log, this, &FirmwareDialog::onLog);
        connect(m_updater, &FirmwareUpdater::finished, this, &FirmwareDialog::onFinished);
        m_thread->start();
    }
    m_busy = true;
    m_uploadBtn->setEnabled(false);
    if (m_restartBtn)
        m_restartBtn->setEnabled(false);
    m_step = QStringLiteral("Restarting the device...");
    m_percent = 0;
    m_startedMs = QDateTime::currentMSecsSinceEpoch();
    if (m_tick)
        m_tick->start();
    updateStatus();
    QMetaObject::invokeMethod(m_updater, "leave", Qt::QueuedConnection, Q_ARG(DfuDevice, dev));
}

void FirmwareDialog::onProgress(int percent, const QString &step)
{
    m_progress->setValue(percent);
    m_step = step;
    m_percent = percent;
    updateStatus();
}

void FirmwareDialog::updateStatus()
{
    if (!m_status)
        return;
    if (m_step.isEmpty()) {
        m_status->clear();
        return;
    }
    const qint64 seconds = m_startedMs > 0
        ? (QDateTime::currentMSecsSinceEpoch() - m_startedMs) / 1000 : 0;
    m_status->setText(QStringLiteral("%1  %2%  ·  %3 s")
                          .arg(trx(m_step)).arg(m_percent).arg(seconds));
}

void FirmwareDialog::onLog(const QString &line)
{
    m_log->appendPlainText(line);
}

void FirmwareDialog::onFinished(bool ok, const QString &message)
{
    m_busy = false;
    if (m_tick)
        m_tick->stop();
    m_uploadBtn->setEnabled(true);
    if (m_restartBtn)
        m_restartBtn->setEnabled(true);
    m_progress->setValue(ok ? 100 : m_progress->value());
    m_log->appendPlainText(QStringLiteral("[%1] %2").arg(ok ? trx(QStringLiteral("OK")) : trx(QStringLiteral("FAIL")), message));
    if (m_status) {
        // "Upload failed: <detail>" -> translate the head, keep the technical detail as it is.
        QString head = message;
        const int colon = head.indexOf(QStringLiteral(": "));
        if (!ok && colon > 0)
            head = head.left(colon);
        const qint64 seconds = m_startedMs > 0
            ? (QDateTime::currentMSecsSinceEpoch() - m_startedMs) / 1000 : 0;
        m_status->setText((ok ? trx(message) : trx(head) + (colon > 0 ? message.mid(colon) : QString()))
                          + QStringLiteral("  ·  %1 s").arg(seconds));
    }
    m_step.clear();
    m_startedMs = 0;
}
