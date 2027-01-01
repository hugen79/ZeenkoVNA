#include "mainwindow.h"
#include "core/log.h"
#include "i18n.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QLabel>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>

bool MainWindow::frameHasGaps() const
{
    for (int i = 1; i < m_dataSegments.size(); ++i)
        if (m_dataSegments[i].startHz > m_dataSegments[i - 1].stopHz)
            return true;
    return false;
}

MainWindow::ProcessedFrame MainWindow::processFrame(const QVector<SweepPoint> &raw, bool beforeGate) const
{
    ProcessedFrame frame;
    frame.channels = {m_dataHasTransmission, m_dataHasReverse};
    if (raw.isEmpty())
        return frame;
    const auto fail = [&](const QString &message) {
        frame.error = message;
        return frame; // No partial data can escape on failure.
    };
    if (!m_acquisitionError.isEmpty())
        return fail(m_acquisitionError);
    const bool replay = m_frameReplay || m_simReplay;
    if (!replay && m_frameDeviceCal != m_deviceCal)
        return fail(trx(QStringLiteral("Calibration source changed. Run a new sweep.")));
    const bool fixture = !replay && m_twoThruCheck && m_twoThruCheck->isChecked();
    const bool through = !replay && m_throughNormCheck && m_throughNormCheck->isChecked();
    const bool external = m_networkEnabled && m_networkEnabled->isChecked();
    const bool removeExternal = external && m_networkOperation->currentData().toBool();
    if (external && (fixture || through))
        return fail(trx(QStringLiteral("Disable the captured reference before using S2P networks.")));
    if (external && !frame.channels.complete())
        return fail(trx(QStringLiteral("S2P networks require all four measured S-parameters.")));
    if ((fixture || through) && (!frame.channels.transmission || ((fixture || !m_forwardThrough) && !frame.channels.reverse) || frameHasGaps()
            || (fixture ? m_twoThruData : m_throughNormData).isEmpty()
            || m_referencePlane != displayTransformHash(true) || (fixture && through)))
        return fail(trx(QStringLiteral("Reference no longer matches this sweep. Clear or recapture it.")));
    if ((fixture || (removeExternal && !replay)) && (!m_fullCal || m_activeDeviceProfile != 2 || !m_calActive || !m_calApply || m_frameDeviceCal
        || m_fullCal->freqs.isEmpty() || raw.first().freqHz < m_fullCal->freqs.first()
        || raw.last().freqHz > m_fullCal->freqs.last()))
        return fail(trx(QStringLiteral("Fixture removal needs a valid 12-term calibration covering this sweep.")));

    auto data = displayData(raw, false);
    frame.metadata = m_dataMetadata;
    frame.metadata << QStringLiteral("Frame: %1").arg(m_dataSerial)
                   << (replay ? QStringLiteral("Source: file replay") : m_frameDeviceCal
                        ? QStringLiteral("Source: device calibration") : m_calActive && m_calApply
                        ? QStringLiteral("Source: application calibration") : QStringLiteral("Source: raw"));
    if (through) {
        const auto result = normalizeThrough(data, m_throughNormData, m_forwardThrough);
        if (!result.ok)
            return fail(QStringLiteral("Through: ") + trx(result.error));
        data = result.data;
        frame.metadata << (m_forwardThrough ? QStringLiteral("Through normalization: S21 only")
                                            : QStringLiteral("Through normalization: S21 and S12"));
    }
    if (!replay) {
        data = applyCalibration(data, ErrorTerms{}, m_correction);
        const auto &c = m_correction;
        if (c.s11Delay || c.s21Delay || c.s12Delay || c.s22Delay || c.s11DcLossDb || c.s22DcLossDb
            || c.s11LossDb || c.s22LossDb || c.s21OffsetDb || c.s12OffsetDb)
            frame.metadata << QStringLiteral("Port extension applied (S11/S21/S12/S22 delays in s): %1 %2 %3 %4")
                .arg(c.s11Delay).arg(c.s21Delay).arg(c.s12Delay).arg(c.s22Delay);
    }
    if (fixture) {
        const auto result = applyTwoThru(data, m_twoThruData);
        if (!result.ok)
            return fail(QStringLiteral("2xThru: ") + trx(result.error));
        data = result.data;
        frame.metadata << QStringLiteral("2xThru: symmetric reciprocal fixture");
    }
    if (fixture || through)
        frame.metadata << QStringLiteral("Reference UTC: ") + m_referenceCapturedUtc;
    if (external) {
        const auto result = applyFixtureNetworks(data, m_fixture[0].points, m_fixture[1].points,
                                                m_fixture[0].flip->isChecked(), m_fixture[1].flip->isChecked(), removeExternal);
        if (!result.ok)
            return fail(QStringLiteral("S2P: ") + trx(result.error));
        data = result.data;
        frame.metadata << (removeExternal ? QStringLiteral("S2P: de-embed") : QStringLiteral("S2P: embed"));
        for (int i = 0; i < 2; ++i)
            if (!m_fixture[i].points.isEmpty())
                frame.metadata << QStringLiteral("%1: %2%3").arg(i ? "Right" : "Left", m_fixture[i].name,
                   m_fixture[i].flip->isChecked() ? QStringLiteral(" (flipped)") : QString{});
    }
    auto network = currentMatchingOptions();
    if (!replay && network.enabled) {
        if (network.components.isEmpty())
            return fail(trx(QStringLiteral("No matching components")));
        network.channels = frame.channels.complete() ? MatchingChannels::TwoPort
            : frame.channels.transmission ? MatchingChannels::Forward : MatchingChannels::ReflectionOnly;
        const auto result = applyMatchingNetwork(data, network);
        if (!result.ok)
            return fail(trx(QStringLiteral("Matching network")) + QStringLiteral(": ") + trx(result.error));
        data = result.data;
        frame.metadata << QStringLiteral("Matching network: port %1, %2").arg(network.port)
            .arg(network.deembed ? QStringLiteral("de-embed") : QStringLiteral("embed"));
    }
    if (m_referenceZ0 != 50.0) {
        const auto result = changeReference(data, frame.channels, m_referenceZ0);
        if (!result.ok)
            return fail(trx(result.error));
        data = result.data;
    }
    frame.reference = m_referenceZ0;
    const auto gate = currentTimeGateOptions();
    if (gate.enabled && !beforeGate) {
        if (frameHasGaps() || !frame.channels.has(gate.channel))
            return fail(trx(QStringLiteral("Time gate needs a measured channel and a sweep without gaps.")));
        const auto result = applyTimeGate(data, gate);
        if (!result.ok)
            return fail(trx(QStringLiteral("Time gate (frequency domain)")) + QStringLiteral(": ") + trx(result.error));
        data = result.data;
        frame.metadata << QStringLiteral("Time gate: %1 %2 %3..%4 ns, window %5")
            .arg(QStringList{"S11", "S21", "S12", "S22"}.at(gate.channel), gate.bandStop ? QStringLiteral("stop") : QStringLiteral("pass"))
            .arg(gate.startSeconds * 1e9, 0, 'g', 15).arg(gate.stopSeconds * 1e9, 0, 'g', 15).arg(gate.window);
        if (result.resampled)
            frame.metadata << QStringLiteral("Gate grid resampled; interpolation residual %1").arg(result.maxInterpolationError);
    }
    if (data.size() != raw.size() || !std::all_of(data.cbegin(), data.cend(), [&](const auto &p) {
            return frame.channels.valid(p);
        }))
        return fail(trx(QStringLiteral("Invalid or incomplete processed sweep.")));
    frame.data = std::move(data);
    return frame;
}

MainWindow::ProcessedFrame MainWindow::exportFrame() const
{
    auto result = processFrame(m_data);
    if (!result.data.isEmpty() && m_accumDataValid && m_accumDataSerial == m_dataSerial
        && m_accumTransformHash == displayTransformHash()) {
        result.data = m_accumulatedData;
        result.metadata << QStringLiteral("Display accumulation: mode %1, depth %2")
            .arg(int(m_accumulator.mode())).arg(m_accumulator.depth());
    }
    return result;
}

void MainWindow::reportProcessing(const QString &error)
{
    if (m_processingError == error)
        return;
    m_processingError = error;
    if (!error.isEmpty())
        logLine(LogLevel::Warn, error);
    m_processingWarning->setText(trx(QStringLiteral("INVALID")) + QStringLiteral(" · ") + error);
    m_processingWarning->setVisible(!error.isEmpty());
}

void MainWindow::changeDisplayReference(double z0)
{
    m_referenceZ0 = z0;
    setReferenceImpedance(z0);
    for (int i = 0; i < m_memories.size(); ++i) {
        const auto &stored = m_memoryFrames[i];
        if (stored.original.isEmpty())
            continue;
        const auto result = changeReference(stored.original, stored.channels, z0, stored.reference);
        m_memories[i] = result.data; // never show a stale basis; retain the original snapshot
        if (!result.ok)
            logLine(LogLevel::Warn, QStringLiteral("Memory hidden: %1").arg(result.error));
    }
    for (ChartPane *p : m_panes)
        p->setMemories(m_memories);
    syncMemoryCombo();
    pushRefs();
}

void MainWindow::discardStaleReferences()
{
    if ((m_twoThruData.isEmpty() && m_throughNormData.isEmpty()) || m_referencePlane == displayTransformHash(true))
        return;
    // Keep an active switch checked so the failed reference blocks PASS/export
    // until the user explicitly clears it or captures a replacement.
    m_twoThruData.clear();
    m_throughNormData.clear();
    updateAdvancedDeembeddingUi();
    for (auto *box : {m_twoThruCheck, m_throughNormCheck})
        box->setEnabled(box->isChecked());
}

void MainWindow::captureReference(bool fixture)
{
    const auto reject = [&](const QString &reason) {
        const QString text = trArgs(fixture ? QStringLiteral("2xThru capture rejected: {0}")
            : QStringLiteral("Through capture rejected: {0}"), {trx(reason)});
        (fixture ? m_twoThruLabel : m_throughNormLabel)->setText(text);
        logLine(LogLevel::Warn, text);
    };
    const bool forward = !fixture && (!m_dataHasReverse || m_throughDirection->currentData().toBool());
    const auto kind = fixture ? refdata::Kind::TwoThru : forward ? refdata::Kind::ForwardThrough : refdata::Kind::Through;
    const auto reason = referencePrecondition(kind);
    if (!reason.isEmpty())
        return reject(reason);
    auto data = displayData(m_data, false);
    if (fixture)
        data = applyCalibration(data, ErrorTerms{}, m_correction);
    const auto check = fixture ? applyTwoThru(data, data) : normalizeThrough(data, data, forward);
    if (!check.ok)
        return reject(check.error);
    refdata::Snapshot snapshot;
    snapshot.kind = kind;
    snapshot.capturedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    snapshot.data = std::move(data);
    installReference(snapshot);
}

QString MainWindow::referencePrecondition(refdata::Kind kind) const
{
    if (m_networkEnabled->isChecked())
        return QStringLiteral("Disable S2P networks before capturing or loading a reference.");
    if (!m_captureReady || !m_linkUp || !m_acquisitionError.isEmpty() || m_sweepPending || m_continuous || m_pendingCapture || m_calDirty
        || m_frameReplay || m_simReplay || m_frameDeviceCal != m_deviceCal || m_data.size() < 2 || frameHasGaps())
        return QStringLiteral("Pause after a complete sweep without gaps.");
    if (!m_dataHasTransmission || (!m_dataHasReverse && kind != refdata::Kind::ForwardThrough))
        return QStringLiteral("The required transmission channels were not measured.");
    if (kind == refdata::Kind::TwoThru && (!m_calActive || !m_calApply || !m_fullCal || m_activeDeviceProfile != 2
        || m_frameDeviceCal || m_fullCal->freqs.isEmpty() || m_data.first().freqHz < m_fullCal->freqs.first()
        || m_data.last().freqHz > m_fullCal->freqs.last()))
        return QStringLiteral("2xThru needs a valid 12-term calibration covering this sweep.");
    return {};
}

void MainWindow::installReference(const refdata::Snapshot &snapshot)
{
    // Commit only after validation. The two procedures share a transmission
    // reference, so never apply them both to the same DUT.
    const QSignalBlocker b1(m_twoThruCheck), b2(m_throughNormCheck);
    const bool fixture = snapshot.kind == refdata::Kind::TwoThru;
    m_forwardThrough = snapshot.kind == refdata::Kind::ForwardThrough;
    m_referenceCapturedUtc = snapshot.capturedUtc;
    if (!fixture)
        m_throughDirection->setCurrentIndex(m_forwardThrough ? 1 : 0);
    m_referencePlane = displayTransformHash(true);
    m_twoThruData = fixture ? snapshot.data : QVector<SweepPoint>{};
    m_throughNormData = fixture ? QVector<SweepPoint>{} : snapshot.data;
    m_twoThruCheck->setChecked(fixture);
    m_throughNormCheck->setChecked(!fixture);
    updateAdvancedDeembeddingUi();
    refreshGraphsNow();
    scheduleSessionSave();
}

void MainWindow::changeDeviceCalSource()
{
    if (!m_dev || !m_dev->isOpen())
        return;
    m_dev->setDeviceCal(m_deviceCal);
    cancelSweepForPlanChange();
    m_captureReady = false;
    m_prevSweep.clear();
    if (m_continuous && m_timer)
        m_timer->start(0);
}

void MainWindow::claimMarkerTracking(int source)
{
    const auto &leader = m_markers[source];
    if (leader.group < 0 || leader.tracking < 0)
        return;
    for (int i = 0; i < m_markers.size(); ++i)
        if (i != source && m_markers[i].group == leader.group)
            m_markers[i].tracking = -1;
}
