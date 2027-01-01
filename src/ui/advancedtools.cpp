#include "mainwindow.h"
#include "gateeditor.h"
#include "tdrpeaks.h"
#include "core/calslot.h"
#include "core/units.h"
#include "i18n.h"
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {
QString refType(refdata::Kind kind)
{
    if (kind == refdata::Kind::TwoThru) return QStringLiteral("2xThru");
    return kind == refdata::Kind::Through ? QStringLiteral("Through · S21/S12") : QStringLiteral("Through · S21");
}
}

void MainWindow::buildReferenceTools(QVBoxLayout *g)
{
    auto *parent = g->parentWidget();
    auto *files = new QHBoxLayout;
    m_saveReference = new QPushButton(QStringLiteral("Save reference..."), parent);
    m_saveReference->setEnabled(false);
    auto *load = new QPushButton(QStringLiteral("Load reference..."), parent);
    files->addWidget(m_saveReference);
    files->addWidget(load);
    g->addLayout(files);
    connect(load, &QPushButton::clicked, this, &MainWindow::loadReferenceFile);
    connect(m_saveReference, &QPushButton::clicked, this, [this] {
        QFileDialog chooser(this, trx(QStringLiteral("Save reference...")),
                            QStringLiteral("reference.zref"), QStringLiteral("ZeenkoVNA reference (*.zref)"));
        chooser.setAcceptMode(QFileDialog::AcceptSave);
        chooser.setDefaultSuffix(QStringLiteral("zref")); // confirm overwrite on the actual destination
        if (chooser.exec() != QDialog::Accepted || chooser.selectedFiles().isEmpty()) return;
        const QString path = chooser.selectedFiles().first();
        QString error;
        if (!saveReferenceFile(path, &error))
            QMessageBox::warning(this, trx(QStringLiteral("Save reference...")), trx(error));
        else
            notifySaved(path);
    });

    m_fixtureTools = new QWidget(parent);
    auto *fixtureLayout = new QVBoxLayout(m_fixtureTools);
    fixtureLayout->setContentsMargins(0, 0, 0, 0);
    fixtureLayout->setSpacing(4);
    auto *heading = new QLabel(QStringLiteral("Fixture networks (S2P)"), m_fixtureTools);
    heading->setObjectName(QStringLiteral("subHeader"));
    fixtureLayout->addWidget(heading);
    auto *hint = new QLabel(QStringLiteral("Port 1 → Left → DUT → Right → Port 2. Flip reverses a file's ports."), m_fixtureTools);
    hint->setWordWrap(true);
    fixtureLayout->addWidget(hint);
    for (int i = 0; i < 2; ++i) {
        auto &side = m_fixture[i];
        auto *row = new QHBoxLayout;
        auto *choose = new QPushButton(i ? QStringLiteral("Right S2P...") : QStringLiteral("Left S2P..."), m_fixtureTools);
        side.flip = new QCheckBox(QStringLiteral("Flip"), m_fixtureTools);
        side.flip->setEnabled(false);
        auto *clear = new QPushButton(QStringLiteral("Clear"), m_fixtureTools);
        row->addWidget(choose, 1);
        row->addWidget(side.flip);
        row->addWidget(clear);
        fixtureLayout->addLayout(row);
        side.label = new QLabel(m_fixtureTools);
        side.label->setWordWrap(true);
        side.label->setTextFormat(Qt::PlainText);
        side.label->setObjectName(QStringLiteral("dimLabel"));
        fixtureLayout->addWidget(side.label);
        connect(choose, &QPushButton::clicked, this, [this, i] {
            const auto revision = m_connectionRevision;
            const QString path = QFileDialog::getOpenFileName(this, trx(QStringLiteral("Fixture networks (S2P)")),
                                                               {}, QStringLiteral("Touchstone (*.s2p *.S2P)"));
            if (path.isEmpty() || revision != m_connectionRevision) return;
            QString error;
            if (!loadFixtureSide(i, path, &error))
                QMessageBox::warning(this, trx(QStringLiteral("Fixture networks (S2P)")), trx(error));
        });
        connect(clear, &QPushButton::clicked, this, [this, i] { loadFixtureSide(i, {}, nullptr); });
        connect(side.flip, &QCheckBox::toggled, this, [this] { refreshGraphsNow(); });
    }
    auto *mode = new QHBoxLayout;
    m_networkEnabled = new QCheckBox(QStringLiteral("Apply S2P networks"), m_fixtureTools);
    m_networkOperation = new QComboBox(m_fixtureTools);
    m_networkOperation->addItem(QStringLiteral("De-embed"), true);
    m_networkOperation->addItem(QStringLiteral("Embed"), false);
    mode->addWidget(m_networkEnabled, 1);
    mode->addWidget(m_networkOperation);
    fixtureLayout->addLayout(mode);
    g->addWidget(m_fixtureTools);
    resetFixtureNetworks();
    connect(m_networkEnabled, &QCheckBox::toggled, this, [this] { refreshGraphsNow(); });
    connect(m_networkOperation, &QComboBox::currentIndexChanged, this, [this] { refreshGraphsNow(); });
}

// The session hash is deliberately not portable. Persist the actual calibration
// and extension basis in a deterministic digest, without UI state or sweep IDs.
QString MainWindow::referenceFingerprint() const
{
    const bool app = m_calApply && m_calActive && !m_frameDeviceCal;
    QJsonObject state = calDataToJson(app ? m_cal : CalData{}, m_correction, app ? m_fullCal : std::nullopt);
    state.remove(QStringLiteral("name"));
    state["basis"] = QStringLiteral("ZeenkoVNA/50ohm/v1");
    state["source"] = m_frameDeviceCal ? "device" : app ? "application" : "raw";
    state["family"] = m_activeDeviceProfile;
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(state).toJson(QJsonDocument::Compact),
                                                       QCryptographicHash::Sha256).toHex());
}

bool MainWindow::saveReferenceFile(const QString &path, QString *error) const
{
    if (!m_linkUp || m_calDirty || m_frameReplay || m_simReplay || m_activeCalIdentity.isEmpty()
        || (m_twoThruData.isEmpty() && m_throughNormData.isEmpty()) || m_referencePlane != displayTransformHash(true)) {
        if (error) *error = QStringLiteral("Reference no longer matches this sweep. Clear or recapture it.");
        return false;
    }
    refdata::Snapshot snapshot;
    snapshot.kind = !m_twoThruData.isEmpty() ? refdata::Kind::TwoThru
        : m_forwardThrough ? refdata::Kind::ForwardThrough : refdata::Kind::Through;
    snapshot.data = m_twoThruData.isEmpty() ? m_throughNormData : m_twoThruData;
    snapshot.identity = m_activeCalIdentity;
    snapshot.plane = referenceFingerprint();
    snapshot.capturedUtc = m_referenceCapturedUtc;
    return refdata::save(path, snapshot, error);
}

bool MainWindow::validateReferenceFile(const refdata::Snapshot &snapshot, QString *error) const
{
    const auto reason = referencePrecondition(snapshot.kind);
    if (!reason.isEmpty()) {
        if (error) *error = reason;
        return false;
    }
    if (!refdata::compatible(snapshot, m_activeCalIdentity, referenceFingerprint(), m_data, error)) return false;
    auto data = displayData(m_data, false);
    const auto check = snapshot.kind == refdata::Kind::TwoThru
        ? applyTwoThru(applyCalibration(data, ErrorTerms{}, m_correction), snapshot.data)
        : normalizeThrough(data, snapshot.data, snapshot.kind == refdata::Kind::ForwardThrough);
    if (!check.ok && error) *error = check.error;
    return check.ok;
}

void MainWindow::loadReferenceFile()
{
    const auto title = trx(QStringLiteral("Load reference..."));
    const auto path = QFileDialog::getOpenFileName(this, title, {}, QStringLiteral("ZeenkoVNA reference (*.zref)"));
    if (path.isEmpty()) return;
    const auto revision = m_connectionRevision;
    const auto serial = m_dataSerial;
    refdata::Snapshot snapshot;
    QString error;
    if (!refdata::load(path, &snapshot, &error) || !validateReferenceFile(snapshot, &error)) {
        QMessageBox::warning(this, title, trx(error));
        return;
    }
    QString preview = QStringLiteral("%1 · %2\n%3\n%4 · %5 – %6\n")
        .arg(refType(snapshot.kind), snapshot.capturedUtc, snapshot.identity, QString::number(snapshot.data.size()),
             fmtHz(snapshot.data.first().freqHz), fmtHz(snapshot.data.last().freqHz));
    if (snapshot.identity.startsWith("session/") || m_frameDeviceCal)
        preview += trx(QStringLiteral("Device identity or internal calibration cannot be fully verified. Check the instrument and calibration manually.")) + "\n";
    preview += trx(QStringLiteral("Replace the current reference and apply this file?"));
    QMessageBox confirm(QMessageBox::Question, title, preview, QMessageBox::Yes | QMessageBox::No, this);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::No);
    if (confirm.exec() != QMessageBox::Yes) return;
    if (revision != m_connectionRevision || serial != m_dataSerial || !validateReferenceFile(snapshot, &error)) {
        QMessageBox::warning(this, title, trx(QStringLiteral("Sweep changed. Please try again.")));
        return;
    }
    installReference(snapshot);
}

void MainWindow::resetFixtureNetworks()
{
    const QSignalBlocker enabled(m_networkEnabled), operation(m_networkOperation);
    m_networkEnabled->setChecked(false);
    m_networkEnabled->setEnabled(false);
    m_networkOperation->setCurrentIndex(0);
    for (auto &side : m_fixture) {
        const QSignalBlocker flip(side.flip);
        side.points.clear();
        side.name.clear();
        side.label->clear();
        side.label->setToolTip({});
        side.flip->setChecked(false);
        side.flip->setEnabled(false);
    }
    ++m_networkRevision;
}

bool MainWindow::loadFixtureSide(int index, const QString &path, QString *error)
{
    if (index < 0 || index > 1) return false;
    QVector<SweepPoint> points;
    if (!path.isEmpty()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            if (error) *error = file.errorString();
            return false;
        }
        constexpr qint64 maxBytes = 32 * 1024 * 1024;
        const auto bytes = file.read(maxBytes + 1);
        if (bytes.size() > maxBytes || file.error() != QFileDevice::NoError) {
            if (error) *error = QStringLiteral("Cannot read S2P file or size exceeds 32 MiB.");
            return false;
        }
        MeasuredChannels channels;
        if (!parseTouchstone(QString::fromUtf8(bytes), &points, error, &channels.reverse, &channels.transmission)) return false;
        if (!channels.complete() || points.size() < 2 || points.size() > kMaxSweepPoints
            || points.first().freqHz >= points.last().freqHz) {
            if (error) *error = QStringLiteral("Use a swept S2P with four measured channels (2–65535 points).");
            return false;
        }
    }
    auto &side = m_fixture[index];
    const QSignalBlocker flip(side.flip);
    side.points = std::move(points);
    side.name = QFileInfo(path).fileName();
    side.flip->setChecked(false);
    side.flip->setEnabled(!path.isEmpty());
    side.label->setText(path.isEmpty() ? QString{} : QStringLiteral("%1 · %2 · %3 – %4").arg(side.name,
        QString::number(side.points.size()), fmtHz(side.points.first().freqHz), fmtHz(side.points.last().freqHz)));
    side.label->setToolTip(path);
    ++m_networkRevision;
    const QSignalBlocker block(m_networkEnabled);
    m_networkEnabled->setChecked(false); // avoid applying a half-edited cascade
    m_networkEnabled->setEnabled(!m_fixture[0].points.isEmpty() || !m_fixture[1].points.isEmpty());
    refreshGraphsNow();
    return true;
}

void MainWindow::editTimeGate()
{
    const auto title = trx(QStringLiteral("Edit time gate..."));
    const auto frame = processFrame(m_data, true);
    const auto gate = currentTimeGateOptions();
    if (!frame.error.isEmpty() || m_continuous || m_sweepPending || frame.data.size() < 2 || frameHasGaps()
        || !frame.channels.has(gate.channel)) {
        QMessageBox::warning(this, title, frame.error.isEmpty() ? trx(QStringLiteral("Pause after a complete gap-free sweep and select a measured channel.")) : frame.error);
        return;
    }
    const auto revision = displayTransformHash();
    const auto serial = m_dataSerial;
    GateEditor editor(frame.data, gate, currentTdrOptions().vf, this);
    if (editor.exec() != QDialog::Accepted) return;
    if (revision != displayTransformHash() || serial != m_dataSerial) {
        QMessageBox::warning(this, title, trx(QStringLiteral("Sweep changed. Please try again.")));
        return;
    }
    const auto chosen = editor.options();
    const QSignalBlocker a(m_timeGateStart), b(m_timeGateStop), c(m_timeGateWindow), d(m_timeGateType), e(m_timeGateCheck);
    m_timeGateStart->setValue(chosen.startSeconds * 1e9);
    m_timeGateStop->setValue(chosen.stopSeconds * 1e9);
    m_timeGateWindow->setCurrentIndex(m_timeGateWindow->findData(chosen.window));
    m_timeGateType->setCurrentIndex(m_timeGateType->findData(chosen.bandStop ? 1 : 0));
    m_timeGateCheck->setChecked(chosen.enabled);
    refreshGraphsNow();
    scheduleSessionSave();
}

void MainWindow::showTimePeaks()
{
    const auto opts = currentTdrOptions();
    const auto serial = m_dataSerial;
    const auto transform = displayTransformHash();
    const auto data = displayData();
    const auto result = computeTdrResult(data, opts);
    if (frameHasGaps() || !MeasuredChannels{m_dataHasTransmission, m_dataHasReverse}.has(opts.channel)
        || result.status != TdrStatus::Ok) {
        QMessageBox::warning(this, trx(QStringLiteral("Peak table")), trx(QStringLiteral("A valid TDR response is required.")));
        return;
    }
    const auto revision = m_connectionRevision;
    TdrPeaksDialog dialog(result, opts, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto selectedOpts = currentTdrOptions();
    if (revision != m_connectionRevision || serial != m_dataSerial || transform != displayTransformHash()
        || !tdrMarkersActive() || m_data.size() != data.size()
        || m_data.first().freqHz != data.first().freqHz || m_data.last().freqHz != data.last().freqHz
        || selectedOpts.enabled != opts.enabled || selectedOpts.channel != opts.channel
        || selectedOpts.mode != opts.mode || selectedOpts.window != opts.window
        || selectedOpts.xAxis != opts.xAxis || selectedOpts.yAxis != opts.yAxis
        || selectedOpts.maxDist != opts.maxDist || selectedOpts.vf != opts.vf
        || selectedOpts.padFactor != opts.padFactor || selectedOpts.extrapolateDC != opts.extrapolateDC
        || !m_processingError.isEmpty()) return;
    placeTdrPeak(result, dialog.selectedPoint());
}

void MainWindow::placeTdrPeak(const TdrResult &result, int point)
{
    if (point < result.zeroIndex || point >= result.points.size() || m_data.isEmpty()
        || m_activeMarker < 0 || m_activeMarker >= m_markers.size()) return;
    auto &marker = m_markers[m_activeMarker];
    marker.enabled = true;
    marker.tracking = -1;
    marker.tdrSeconds = result.points[point].t;
    const int index = tdrDataIndexForPoint(currentTdrOptions(), point, int(m_data.size()), int(result.points.size()));
    marker.freqHz = m_data[index].freqHz;
    propagateMarkerGroup(m_activeMarker);
    updateMarkerTable();
    syncMarkerLines();
    syncMarkerControls();
}
