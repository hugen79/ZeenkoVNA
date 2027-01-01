#include "ecaldialog.h"
#include "dialogchrome.h"
#include "i18n.h"
#include "core/log.h"
#include "core/deviceservice.h"
#include "core/ecalcapture.h"
#include <cmath>
#include <algorithm>
#include <limits>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QScopedValueRollback>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSerialPortInfo>
#include <QStringList>
#include <QThread>
#include <QVBoxLayout>


ECalDialog::ECalDialog(DeviceService *device, double startHz, double stopHz, int points, QWidget *parent)
    : QDialog(parent), m_device(device), m_startHz(startHz), m_stopHz(stopHz), m_points(points)
{
    setWindowTitle(QStringLiteral("Electronic calibration (LibreCAL)"));
    auto *v = new QVBoxLayout(this);

    // `杩炴帴`: port + state, in one aligned form (the labels used to jump around with each control).
    auto *connHdr = new QLabel(QStringLiteral("Module"), this);
    connHdr->setObjectName(QStringLiteral("subHeader"));
    v->addWidget(connHdr);
    auto *form = new QGridLayout();
    form->setHorizontalSpacing(6);
    form->setVerticalSpacing(4);
    form->setColumnMinimumWidth(0, 84);
    form->setColumnStretch(1, 1);

    form->addWidget(new QLabel(QStringLiteral("Port"), this), 0, 0);
    auto *portRow = new QHBoxLayout();
    portRow->setSpacing(4);
    m_portCombo = new QComboBox(this);
    m_connectBtn = new QPushButton(QStringLiteral("Connect"), this);
    m_connectBtn->setCheckable(true);
    auto *refreshBtn = new QPushButton(QStringLiteral("Refresh"), this);
    portRow->addWidget(m_portCombo, 1);
    portRow->addWidget(refreshBtn);
    portRow->addWidget(m_connectBtn);
    form->addLayout(portRow, 0, 1);

    form->addWidget(new QLabel(QStringLiteral("Status"), this), 1, 0);
    m_statusLabel = new QLabel(QStringLiteral("Not connected"), this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addWidget(m_statusLabel, 1, 1);
    v->addLayout(form);

    // `鏍″噯`: which coefficient set, and how the module's ports map onto the VNA.
    auto *calHdr = new QLabel(QStringLiteral("Calibration"), this);
    calHdr->setObjectName(QStringLiteral("subHeader"));
    v->addWidget(calHdr);
    auto *calForm = new QGridLayout();
    calForm->setHorizontalSpacing(6);
    calForm->setVerticalSpacing(4);
    calForm->setColumnMinimumWidth(0, 84);
    calForm->setColumnStretch(1, 1);
    calForm->addWidget(new QLabel(QStringLiteral("Coefficient set"), this), 0, 0);
    auto *setRow = new QHBoxLayout();
    setRow->setSpacing(4);
    m_setCombo = new QComboBox(this);
    auto *setRefresh = new QPushButton(QStringLiteral("Refresh sets"), this);
    setRow->addWidget(m_setCombo, 1);
    setRow->addWidget(setRefresh);
    calForm->addLayout(setRow, 0, 1);

    calForm->addWidget(new QLabel(QStringLiteral("Port mapping"), this), 1, 0);
    auto *mapRow = new QHBoxLayout();
    mapRow->setSpacing(4);
    m_port1Combo = new QComboBox(this);
    m_port2Combo = new QComboBox(this);
    for (int i = 1; i <= 4; ++i) {
        m_port1Combo->addItem(QString::number(i), i);
        m_port2Combo->addItem(QString::number(i), i);
    }
    m_port2Combo->setCurrentIndex(1);
    mapRow->addWidget(new QLabel(QStringLiteral("VNA Port 1"), this));
    mapRow->addWidget(m_port1Combo, 1);
    auto *port2Label = new QLabel(QStringLiteral("VNA Port 2"), this);
    mapRow->addWidget(port2Label);
    mapRow->addWidget(m_port2Combo, 1);
    calForm->addLayout(mapRow, 1, 1);
    // Only a full two-port VNA measures the second port; a one-port instrument calibrates port 1.
    if (!m_device->isLibreVna()) {
        port2Label->hide();
        m_port2Combo->hide();
    }
    if (m_device->isLibreVna()) {
        m_powerSpin = new QDoubleSpinBox(this);
        const DeviceInfo info = m_device->info();
        m_powerSpin->setRange(info.minPowerDbm, info.maxPowerDbm);
        m_powerSpin->setDecimals(2);
        m_powerSpin->setSingleStep(0.25);
        m_powerSpin->setValue(m_device->outputPowerDbm());
        calForm->addWidget(new QLabel(QStringLiteral("Power (dBm)"), this), 2, 0);
        calForm->addWidget(m_powerSpin, 2, 1);
    }
    v->addLayout(calForm);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFormat(QStringLiteral("%p%"));
    m_progress->setMinimumHeight(16);
    m_progress->setTextVisible(true);
    v->addWidget(m_progress);

    auto *btnRow = new QHBoxLayout();
    m_calBtn = new QPushButton(QStringLiteral("Calibrate"), this);
    auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
    m_calBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    closeBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    btnRow->addWidget(m_calBtn, 1);
    btnRow->addWidget(closeBtn, 1);
    v->addLayout(btnRow);

    connect(refreshBtn, &QPushButton::clicked, this, &ECalDialog::refreshPorts);
    connect(m_connectBtn, &QPushButton::clicked, this, &ECalDialog::toggleConnect);
    connect(setRefresh, &QPushButton::clicked, this, &ECalDialog::refreshSets);
    connect(m_calBtn, &QPushButton::clicked, this, &ECalDialog::runCalibration);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    refreshPorts();
    // One module: connect straight away and show its serial. Several: pick one, then connect.
    if (m_portCombo->count() == 1 && !m_portCombo->currentData().toString().isEmpty())
        QMetaObject::invokeMethod(this, [this] { if (!m_librecal.isOpen()) toggleConnect(); },
                                  Qt::QueuedConnection);
    connect(m_portCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_librecal.isOpen() || m_portCombo->currentData().toString().isEmpty())
            return;
        toggleConnect();
    });

    installDialogChrome(this);
    // Size to the content: the log pane used to absorb the extra height, so a fixed taller window
    // now just spreads the rows apart (and squeezes the progress bar).
    if (layout())
        resize(500, layout()->sizeHint().height());
}

// The dialog only shows the current step (the long version stays in the app's log dock). Steps come
// from ecal::capture() as English source text, so translate them here: fixed sentences hit the
// dictionary, already-substituted ones (with a port or an error message) pass through unchanged.
void ECalDialog::setStep(const QString &step)
{
    if (m_statusLabel)
        m_statusLabel->setText(trx(step));
}

void ECalDialog::refreshPorts()
{
    const QString currentPort = m_portCombo->currentData().toString();
    m_portCombo->clear();
    const QStringList ports = LibreCal::availablePorts();
    for (const QString &p : ports)
        m_portCombo->addItem(QStringLiteral("%1  (LibreCAL)").arg(p), p);
    if (m_portCombo->count() == 0)
        m_portCombo->addItem(QStringLiteral("(no LibreCAL found)"), QString());
    const int idx = m_portCombo->findData(currentPort);
    if (idx >= 0)
        m_portCombo->setCurrentIndex(idx);
    if (m_statusLabel && ports.isEmpty())
        m_statusLabel->setText(trArgs(QStringLiteral("No LibreCAL on a COM port (VID {0}:{1}). Plug it in and press Refresh."),
                                      {QStringLiteral("%1").arg(LIBRECAL_VID, 4, 16, QLatin1Char('0')),
                                       QStringLiteral("%1").arg(LIBRECAL_PID, 4, 16, QLatin1Char('0'))}));
}

void ECalDialog::toggleConnect()
{
    if (m_busy)
        return;  // an open()/close() is already in flight (auto-connect + manual click can overlap)
    if (m_librecal.isOpen()) {
        m_librecal.close();
        m_connectBtn->setChecked(false);
        m_connectBtn->setText(trx(QStringLiteral("Connect")));
        m_statusLabel->setText(trx(QStringLiteral("Disconnected")));
        setStep(trx(QStringLiteral("Disconnected")));
        return;
    }
    const QString port = m_portCombo->currentData().toString();
    if (port.isEmpty()) {
        m_connectBtn->setChecked(false);
        m_statusLabel->setText(trx(QStringLiteral("No LibreCAL found on a COM port - plug it in and press Refresh.")));
        return;
    }
    m_busy = true;
    QString err;
    const bool ok = m_librecal.open(port, &err);
    m_busy = false;
    if (!ok) {
        m_connectBtn->setChecked(false);
        m_statusLabel->setText(trArgs(QStringLiteral("Error: {0} - {1}"), {port, err}));
        return;
    }
    m_connectBtn->setChecked(true);
    m_connectBtn->setText(trx(QStringLiteral("Disconnect")));
    m_statusLabel->setText(trx(QStringLiteral("Connected")) + QStringLiteral(": ") + m_librecal.idn());
    setStep(trx(QStringLiteral("Connected")) + QStringLiteral(": ") + m_librecal.idn());
    refreshSets();
}
void ECalDialog::refreshSets()
{
    if (!m_librecal.isOpen())
        return;
    QString err;
    QStringList sets;
    if (!m_librecal.listCoefficientSets(&sets, &err)) {
        m_statusLabel->setText(trx(QStringLiteral("Error:")) + QStringLiteral(" ") + err);
        return;
    }
    m_setCombo->clear();
    for (const QString &s : sets)
        m_setCombo->addItem(s);
}

void ECalDialog::runCalibration()
{
    if (m_busy)
        return;
    if (!m_librecal.isOpen()) {
        m_statusLabel->setText(trx(QStringLiteral("Connect LibreCAL first")));
        return;
    }
    const int p1 = m_port1Combo->currentData().toInt();
    const int p2 = m_port2Combo->currentData().toInt();
    ecal::Settings settings;
    settings.set = m_setCombo->currentText().trimmed();
    settings.port1 = p1;
    settings.port2 = p2;
    settings.startHz = m_startHz;
    settings.stopHz = m_stopHz;
    settings.points = m_points;
    // A two-port VNA gets the full 12-term capture; everything else calibrates port 1 only.
    settings.twoPort = m_device->isLibreVna();
    QString error;
    if (!ecal::validate(settings, &error)) {
        setStep(error);
        return;
    }

    QScopedValueRollback busy(m_busy, true);
    struct ResetRelays {
        LibreCal &module;
        ~ResetRelays()
        {
            QString resetError;
            if (!module.reset(&resetError))
                logLine(LogLevel::Warn, QStringLiteral("Could not reset LibreCAL relays: %1").arg(resetError));
        }
    } resetRelays{m_librecal};

    const bool full = settings.twoPort;
    const double previousPower = m_device->outputPowerDbm();
    const QString serial = m_device->serial();
    const auto kind = m_device->kind();
    const QString model = m_device->info().model;
    // Progress updates pump the event loop. A reconnect (even with the same or an
    // empty serial) must not let retries combine standards from different sessions.
    bool interrupted = false;
    QObject captureSession;
    const auto interrupt = [&interrupted] { interrupted = true; };
    connect(m_device, &DeviceService::deviceLost, &captureSession, interrupt);
    connect(m_device, &DeviceService::closed, &captureSession, interrupt);
    connect(m_device, &DeviceService::opened, &captureSession, interrupt);
    const auto sameDevice = [&] {
        if (!m_device->isOpen() || m_device->kind() != kind || m_device->serial() != serial
            || m_device->info().model != model || m_device->isLibreVna() != full)
            interrupted = true;
        return !interrupted;
    };
    const double calibrationPower = m_powerSpin ? m_powerSpin->value() : previousPower;
    struct RestorePower {
        DeviceService *device;
        double power;
        const decltype(sameDevice) &stillConnected;
        ~RestorePower()
        {
            if (device && stillConnected())
                device->setLibrePowerDbm(power);
        }
    } restore{full ? m_device : nullptr, previousPower, sameDevice};

    const auto sweep = [&](double startHz, double stopHz, int points, QString *sweepError) {
        if (!sameDevice()) {
            if (sweepError)
                *sweepError = trx(QStringLiteral("The VNA disconnected during the calibration."));
            return QVector<SweepPoint>{};
        }
        if (full)
            m_device->setLibrePowerDbm(calibrationPower);
        SweepRequest request;
        request.startHz = startHz;
        request.stopHz = stopHz;
        request.points = points;
        request.rawData = true;   // the 12-term solve needs the device's uncalibrated data
        auto trace = m_device->sweep(request, sweepError);
        if (!sameDevice())
            return QVector<SweepPoint>{};
        return trace;
    };
    const auto progress = [this](const ecal::StepText &step, int percent) {
        setStep(trArgs(step.text, step.args));
        m_progress->setValue(percent);
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    };

    const ecal::Result captured = ecal::capture(m_librecal, settings, sweep, progress);
    if (!sameDevice()) {
        m_progress->setValue(0);
        setStep(QStringLiteral("The VNA disconnected during the calibration."));
        return;
    }
    if (!captured.ok) {
        m_progress->setValue(0);
        if (!captured.solveError.text.isEmpty())
            setStep(trArgs(captured.solveError.text, captured.solveError.args));
        else
            setStep(captured.error.isEmpty() ? trx(QStringLiteral("Calibration failed")) : captured.error);
        return;
    }
    m_result = captured.cal;
    m_fullResult = captured.full;
    m_progress->setValue(100);
    accept();
}
