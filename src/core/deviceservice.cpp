#include "deviceservice.h"
#include "sweepavere.h"
#include "litevna.h"
#include "nanovna.h"
#include "librevna/device.h"
#include "log.h"
#include "simulator.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <algorithm>
#include <cmath>

DeviceService::DeviceService(QObject *parent) : QObject(parent)
{
    // screenshotReady() carries a Screenshot across the worker/UI thread boundary.
    qRegisterMetaType<Screenshot>("Screenshot");
    // The object itself lives in the worker thread; everything below runs there.
    m_thread = new QThread;
    m_thread->setObjectName(QStringLiteral("vna-device"));
    moveToThread(m_thread);
    m_thread->start();
}

DeviceService::~DeviceService()
{
    shutdown();
    if (QThread::currentThread() == m_thread) {
        // The thread object must outlive its running thread even if destruction is initiated there.
        QObject::connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    } else {
        delete m_thread;
    }
}

void DeviceService::shutdown()
{
    if (!m_thread || m_shutdown)
        return;
    m_shutdown = true;
    m_activeSweepId = 0;
    if (m_thread->isRunning()) {
        m_thread->requestInterruption();
        auto cleanup = [this] {
            if (m_device) {
                if (m_device->isOpen()) {
                    m_device->close();
                }
                m_device.reset();
            }
            m_open = false;
            m_flashing = false;
            m_simulator = false;
            m_lite = false;
            m_libre = false;
            m_reverse = false;
            m_kind = int(VnaKind::Unknown);
            m_thread->quit();
        };
        if (QThread::currentThread() == m_thread)
            cleanup();
        else
            QMetaObject::invokeMethod(this, cleanup, Qt::QueuedConnection);
        // Never destroy a live worker or terminate it while it owns device resources.
        // Some non-serial operations may still have to finish before this returns.
        if (QThread::currentThread() != m_thread)
            m_thread->wait();
    }
    m_shutdown = true;
}

bool DeviceService::checkLink(bool force, bool expectedRestart)
{
    if (!m_device)
        return false;
    // Either the link latched a fatal error, or the driver quietly considers itself closed (or the
    // caller already knows sweeps keep failing).
    if (!force && !m_device->linkLost() && m_device->isOpen())
        return false;
    const bool simulated = m_simulator.load();
    const QString why = force ? QStringLiteral("device stopped answering") : QStringLiteral("cable unplugged?");
    m_open = false;
    m_flashing = false;
    m_deviceCalCapable = false;
    m_deviceCalAppliedValid = false;
    m_simulator = false;
    m_lite = false;
    m_libre = false;
    m_reverse = false;
    m_kind = int(VnaKind::Unknown);
    m_deadSweeps = 0;
    if (expectedRestart) {
        emit deviceRestarting(m_port);
    } else {
        logLine(LogLevel::Warn, QStringLiteral("Device lost: it stopped answering (%1)").arg(why));
        emit deviceLost(why, m_port, simulated);
    }
    return true;
}

void DeviceService::refreshStats()
{
    if (!m_device)
        return;
    const DeviceStats st = m_device->stats();
    if (auto *libre = dynamic_cast<LibreVnaDevice *>(m_device.get())) {
        m_powerDbm = libre->powerDbm();
        m_temperatureC = libre->temperatureC();
    }
    // Cache the controls the device panel asks for: reading them used to be a round trip to this
    // worker, which blocked the UI for a whole sweep whenever a sweep was running.
    const int ifbw = m_device->ifBandwidth();
    const bool averaging = m_device->supportsAveraging();
    const QVector<int> choices = m_device->ifBandwidthChoices();
    QMutexLocker lock(&m_stateLock);
    if (m_ifbwChoices != choices)
        m_ifbwChoices = choices;
    m_ifbw = ifbw;
    m_averaging = averaging;
    m_stats = st;
}

bool DeviceService::open(const QString &port, QString *error)
{
    if (m_shutdown) {
        if (error)
            *error = QStringLiteral("Device service is shutting down.");
        return false;
    }
    return blocking([&] {
        if (m_device) {
            if (m_device->isOpen()) {
                m_device->resume();
                m_device->close();
            }
            m_device.reset();
            m_open = false;
        }
        QString err;
        std::unique_ptr<VnaDevice> dev = openVna(port, &err);
        if (!dev) {
            if (error)
                *error = err;
            return false;
        }
        m_device = std::move(dev);
        m_port = m_device->isLibreVna() ? QStringLiteral("usb:") + m_device->readSerial() : port;
        m_simulator = false;
        m_lite = dynamic_cast<LiteVna *>(m_device.get()) != nullptr;
        m_libre = m_device->isLibreVna();
        m_reverse = m_device->supportsReverseParameters();
        m_kind = int(m_libre ? VnaKind::LibreVNA : m_lite ? VnaKind::LiteVNA : VnaKind::NanoVNA);
        // Cached so the UI never has to ask the worker (it would block behind a running sweep).
        m_deviceCalCapable = dynamic_cast<LiteVna *>(m_device.get()) != nullptr
                             || (dynamic_cast<NanoVna *>(m_device.get())
                                 && dynamic_cast<NanoVna *>(m_device.get())->supportsDeviceCal());
        m_deviceCalAppliedValid = false;   // a freshly opened device has to be told again
        m_deadSweeps = 0;
        if (auto *libre = dynamic_cast<LibreVnaDevice *>(m_device.get())) {
            m_powerDbm = libre->powerDbm();
            m_temperatureC = libre->temperatureC();
        }
        {
            QMutexLocker lock(&m_stateLock);
            m_info = m_device->info();
            m_serial = m_device->readSerial();
            m_stats = m_device->stats();
        }
        m_open = m_device->isOpen(); // publish only after cached identity is ready
        m_device->pause();
        return m_open.load();
    });
}

bool DeviceService::openSimulator(int dut, QString *error)
{
    if (m_shutdown) {
        if (error)
            *error = QStringLiteral("Device service is shutting down.");
        return false;
    }
    return blocking([&] {
        if (m_device) {
            if (m_device->isOpen()) {
                m_device->resume();
                m_device->close();
            }
            m_device.reset();
        }
        auto dev = std::make_unique<SimulatorVna>();
        QString err;
        if (!dev->open(QString(), &err)) {
            if (error)
                *error = err;
            return false;
        }
        dev->setDut(Dut(dut));
        m_device = std::move(dev);
        m_simulator = true;
        m_twoPortDemo = false;
        m_lite = false;
        m_libre = false;
        m_reverse = false;
        m_deviceCalCapable = false;
        m_deviceCalAppliedValid = false;
        m_deadSweeps = 0;
        m_kind = int(VnaKind::Simulator);
        {
            QMutexLocker lock(&m_stateLock);
            m_info = m_device->info();
            m_serial = m_device->readSerial();
            m_stats = m_device->stats();
        }
        m_open = m_device->isOpen();
        m_device->pause();
        return m_open.load();
    });
}

void DeviceService::close()
{
    if (m_shutdown)
        return;
    blocking([this] {
        if (m_device) {
            if (m_device->isOpen()) {
                m_device->resume();
                m_device->close();
            }
            m_device.reset();
        }
        m_open = false;
        m_flashing = false;
        m_deviceCalAppliedValid = false;
        m_simulator = false;
        m_lite = false;
    });
}

// Queue a teardown without waiting for the worker. The visible state flips immediately, so the
// header/buttons update even while a stuck sweep still holds the worker for a few seconds.
void DeviceService::requestClose()
{
    if (m_shutdown)
        return;
    m_activeSweepId = 0;
    m_flashing = false;
    m_deviceCalCapable = false;
    m_open = false;
    m_simulator = false;
    m_lite = false;
    QMetaObject::invokeMethod(
        this,
        [this] {
            if (m_shutdown) return;
            if (m_device) {
                if (m_device->isOpen()) {
                    m_device->resume();
                    m_device->close();
                }
                m_device.reset();
            }
            {
                QMutexLocker lock(&m_stateLock);
                m_info = DeviceInfo();
                m_serial.clear();
            }
            m_open = false;
            m_deviceCalAppliedValid = false;
            emit closed();
        },
        Qt::QueuedConnection);
}

// Try the candidate ports on the worker thread and report the outcome. Probing a port that is not a
// VNA costs two timeouts, so this must never run on the UI thread.
void DeviceService::requestOpen(const QStringList &ports)
{
    if (m_shutdown)
        return;
    m_open = false;
    QMetaObject::invokeMethod(
        this,
        [this, ports] {
            if (m_shutdown) return;
            QString firstError;
            for (const QString &port : ports) {
                if (m_shutdown) return;
                if (m_device) {
                    if (m_device->isOpen()) {
                        m_device->resume();
                        m_device->close();
                    }
                    m_device.reset();
                }
                QString err;
                std::unique_ptr<VnaDevice> dev = openVna(port, &err);
                if (!dev) {
                    if (firstError.isEmpty())
                        firstError = err;
                    logLine(LogLevel::Warn, QStringLiteral("%1: %2").arg(port, err));
                    continue;
                }
                m_device = std::move(dev);
                m_port = port;
                m_simulator = false;
                m_lite = dynamic_cast<LiteVna *>(m_device.get()) != nullptr;
                m_libre = m_device->isLibreVna();
                m_reverse = m_device->supportsReverseParameters();
                m_kind = int(m_libre ? VnaKind::LibreVNA : m_lite ? VnaKind::LiteVNA : VnaKind::NanoVNA);
                m_twoPortDemo = false;
                m_deviceCalCapable = dynamic_cast<LiteVna *>(m_device.get()) != nullptr
                                     || (dynamic_cast<NanoVna *>(m_device.get())
                                         && dynamic_cast<NanoVna *>(m_device.get())->supportsDeviceCal());
                m_deviceCalAppliedValid = false;
                m_deadSweeps = 0;
                refreshStats();
                {
                    QMutexLocker lock(&m_stateLock);
                    m_info = m_device->info();
                    m_serial = m_device->readSerial();
                    m_stats = m_device->stats();
                }
                m_open = m_device->isOpen();
                m_device->pause();
                emit opened(true, port, QString());
                return;
            }
            if (firstError.isEmpty())
                firstError = QStringLiteral("No compatible VNA found on the available serial ports.");
            emit opened(false, QString(), firstError);
        },
        Qt::QueuedConnection);
}

// Switch to the built-in simulator. Queued for the same reason as requestOpen(): the worker may
// still be tearing down a lost serial device, and the UI must not wait for that.
void DeviceService::requestOpenSimulator(int dut, bool twoPort)
{
    if (m_shutdown)
        return;
    m_open = false;
    QMetaObject::invokeMethod(
        this,
        [this, dut, twoPort] {
            if (m_shutdown) return;
            if (m_device) {
                if (m_device->isOpen()) {
                    m_device->resume();
                    m_device->close();
                }
                m_device.reset();
            }
            auto dev = std::make_unique<SimulatorVna>(twoPort);
            QString err;
            if (!dev->open(QString(), &err)) {
                emit opened(false, QString(), err);
                return;
            }
            dev->setDut(Dut(dut));
            m_device = std::move(dev);
            m_simulator = true;
            m_twoPortDemo = twoPort;
            m_port.clear();
            m_lite = false;
            m_libre = false;
            m_reverse = m_device->supportsReverseParameters();
            m_kind = int(VnaKind::Simulator);
            {
                QMutexLocker lock(&m_stateLock);
                m_info = m_device->info();
                m_serial = m_device->readSerial();
                m_stats = m_device->stats();
            }
            m_open = m_device->isOpen();
            m_device->pause();
            emit opened(true, QString(), QString());
        },
        Qt::QueuedConnection);
}

QVector<SweepPoint> DeviceService::sweep(const SweepRequest &req, QString *error)
{
    if (m_shutdown) {
        if (error)
            *error = QStringLiteral("Device service is shut down.");
        return {};
    }
    return blocking([&] { return sweepImpl(req, error); });
}

QVector<SweepPoint> DeviceService::sweepImpl(const SweepRequest &req, QString *error, quint64 sweepId)
{
    QVector<SweepPoint> out;
    QString ignoredError;
    if (!error)
        error = &ignoredError;
    error->clear();
    if (!m_device || !m_device->isOpen()) {
        if (error)
            *error = QStringLiteral("Not connected");
        return out;
    }
    if (m_device->info().maxPoints == 0) {
        if (error)
            *error = QStringLiteral("The connected device is in firmware update mode.");
        return out;
    }
    if (m_flashing) {
        if (error)
            *error = QStringLiteral("A firmware update is running.");
        return out;
    }
    double start = req.startHz;
    double stop = req.stopHz;
    int points = req.points;
    const int maxPoints = std::max(2, m_device->maxSweepPoints());
    SweepSegmentPlan segmentPlan;
    bool segmented = req.mode == 3 || !req.segments.isEmpty();
    if (!segmented && points > kMaxSweepPoints) {
        if (error)
            *error = QStringLiteral("A sweep cannot exceed %1 points.").arg(kMaxSweepPoints);
        return out;
    }
    bool autoLog = false;
    bool autoCw = false;
    if (segmented) {
        if (!planSweepSegments(req.segments, m_device->maxSweepPoints(), &segmentPlan, error))
            return out;
        start = segmentPlan.startHz;
        stop = segmentPlan.stopHz;
        points = segmentPlan.totalPoints;
    } else if (req.mode == 2) {  // CW: zero span — keep `points`: the trace is the level over the samples
        start = stop = req.cwHz;
        autoCw = points > maxPoints;
    } else if (req.mode == 1 && start > 0) {
        autoLog = points > maxPoints;
        if (!autoLog)
            points = std::clamp(points, 2, maxPoints);
    } else if (start == stop) {
        autoCw = points > maxPoints;
        if (!autoCw)
            points = std::clamp(points, 2, maxPoints);
    } else if (points > maxPoints) {
        // The normal sweep asks for more points than the instrument can transfer in one pass.
        // Split the single range into contiguous automatic passes, just like the custom segment
        // mode, but keep the request in mode 0/1 so the UI still calls it a normal sweep.
        SweepSegmentPlan autoPlan;
        if (!planAutoSplice(start, stop, points, maxPoints, &autoPlan, error))
            return out;
        segmentPlan = autoPlan;
        start = autoPlan.startHz;
        stop = autoPlan.stopHz;
        points = autoPlan.totalPoints;
        segmented = true;
    } else {
        points = std::clamp(points, 2, maxPoints);
    }
    // Take the instrument over for a sweep. A LibreVNA that is already free-running must be left
    // alone: pausing it would restart the hardware on every pass.
    m_device->setStreaming(req.continuous);
    m_device->ensureActive();
    // The data source has to match what the app will do with it: raw while its own calibration is
    // in use, device-calibrated only when that was asked for. A calibration capture always gets
    // raw data, whatever the display is set to.
    applyDeviceCalMode(!req.rawData && req.deviceCal.value_or(m_deviceCalWanted.load()));
    const int avg = std::max(1, req.avg);
    const int discard = std::clamp(req.discard, 0, avg - 1);
    // Progress reporting for the UI: republish the driver's partial data (throttled). The guard
    // makes sure the sink never outlives this call (an early error return would otherwise leave a
    // lambda pointing at dead locals inside the driver).
    QVector<SweepPoint> done;  // segments finished in the current pass
    qsizetype segmentStart = 0;  // later segments repeat the previous boundary sample
    QElapsedTimer partialTimer;
    partialTimer.start();
    qsizetype lastPartialCount = 0;
    struct SinkGuard {
        VnaDevice *dev;
        ~SinkGuard()
        {
            dev->setPartialSink(nullptr);
            dev->setSweepCancellation({});
        }
    } sinkGuard{m_device.get()};
    const auto cancelled = [this, sweepId] {
        return m_shutdown || (sweepId != 0 && m_activeSweepId.load() != sweepId);
    };
    m_device->setSweepCancellation(cancelled);
    // Single exit point: bookkeeping (stats, dead-sweep counter, link check) must run on the error
    // paths too — that is exactly what the first version missed.
    auto finish = [this, sweepId, &cancelled](QVector<SweepPoint> result, bool invalidTrace = false) {
        refreshStats();
        if (cancelled()) {
            if (!m_shutdown && m_open)
                checkLink();
            return QVector<SweepPoint>{};
        }
        if (result.isEmpty() && !invalidTrace)
            ++m_deadSweeps;
        else
            m_deadSweeps = 0;
        // The UI reconnects after an empty streaming sweep. Blocking calibration callers can
        // retry a missing trace while the driver still reports a working link.
        if (m_deadSweeps >= 1 && sweepId != 0)
            checkLink(true);
        else
            checkLink();
        return result;
    };
    const int requestedPoints = points;
    static const bool partialEnabled = !qEnvironmentVariableIsSet("ZEENKOVNA_NO_PARTIAL");
    const bool progressEnabled = sweepId != 0 && partialEnabled && avg == 1;
    // Segment boundaries and the driver's own in-segment partial reports share one throttle.
    // Without this, a slow segmented or automatically spliced sweep on a NanoVNA (whose driver
    // has no in-segment partial support) shows nothing until the complete trace arrives.
    const auto publishProgress = [this, &partialTimer, &lastPartialCount, requestedPoints, sweepId,
                                  progressEnabled](const QVector<SweepPoint> &merged) {
        if (!progressEnabled || merged.isEmpty() || merged.size() >= requestedPoints)
            return;
        if (merged.size() <= lastPartialCount || partialTimer.elapsed() < 120)
            return;
        lastPartialCount = merged.size();
        partialTimer.restart();
        emit sweepPartial(sweepId, merged);
    };
    if (progressEnabled) {
        m_device->setPartialSink(
            [this, &done, &segmentStart, &publishProgress, requestedPoints](
                const QVector<SweepPoint> &pts) {
                const qsizetype fresh = pts.size() - segmentStart;
                if (fresh <= 0 || done.size() + fresh >= requestedPoints)
                    return;
                QVector<SweepPoint> merged = done;
                merged.reserve(done.size() + fresh);
                for (qsizetype i = segmentStart; i < pts.size(); ++i)
                    merged.append(pts[i]);
                publishProgress(merged);
            },
            [this, &done, &segmentStart, &partialTimer, &lastPartialCount, requestedPoints, sweepId](int count) {
                const qsizetype total = done.size() + std::max<qsizetype>(0, count - segmentStart);
                return m_open && m_activeSweepId.load() == sweepId && total < requestedPoints && total > lastPartialCount
                    && partialTimer.elapsed() >= 120;
            });
    }

    const auto *lite = dynamic_cast<const LiteVna *>(m_device.get());
    const auto incomplete = [error](qsizetype received, int expected) {
        if (received == expected)
            return false;
        if (error)
            *error = QStringLiteral("Sweep returned %1 of %2 points.").arg(received).arg(expected);
        return true;
    };
    QVector<QVector<SweepPoint>> passes;
    if (discard > 0)
        passes.reserve(avg);
    for (int n = 0; n < avg; ++n) {
        if (cancelled())
            return finish({});
        QVector<SweepPoint> d;
        done.clear();
        segmentStart = 0;
        if (segmented) {
            // Custom segmented sweep: run each band as its own linear sweep and join the results.
            // A shared boundary sample is measured by both bands; skip the duplicate.
            double previousStop = 0.0;
            for (int s = 0; s < segmentPlan.segments.size(); ++s) {
                if (cancelled())
                    return finish({});
                const SweepSegment &segment = segmentPlan.segments.at(s);
                const bool shared = s > 0 && segment.startHz == previousStop;
                // Devices such as the LiteVNA round the start/step to whole Hz, so the last sample
                // of a pass can be a few Hz away from its nominal stop. Start the next contiguous
                // pass from that actual endpoint instead of the nominal one; otherwise its first
                // samples can be below the previous sample and the joined grid is rejected.
                const double passStart = shared && !d.isEmpty() ? d.last().freqHz : segment.startHz;
                if (lite && !lite->validateSweep(passStart, segment.stopHz, segment.points, error))
                    return finish({}, true);
                segmentStart = shared ? 1 : 0;
                const QVector<SweepPoint> part =
                    m_device->sweep(passStart, segment.stopHz, segment.points, error);
                if (error && !error->isEmpty())
                    return finish({});
                if (incomplete(part.size(), segment.points))
                    return finish({}, !part.isEmpty());
                for (qsizetype i = segmentStart; i < part.size(); ++i)
                    d.append(part[i]);
                previousStop = segment.stopHz;
                done = d;
                publishProgress(d);
            }
        } else if (autoCw) {
            // Zero-span trace larger than one device pass: repeat the same frequency in groups.
            // The trace is a sequence of samples, so duplicate frequencies are intentional.
            // Distribute the samples so the final pass is never a single sample (the drivers
            // clamp a request to at least two points); when the final count would be 1, request 2
            // and keep the first sample.
            const qint64 groupCount = (qint64(points) + maxPoints - 1) / maxPoints;
            const int groups = int(std::max<qint64>(1, groupCount));
            const int base = points / groups;
            const int extra = points % groups;
            for (int g = 0; g < groups; ++g) {
                if (cancelled())
                    return finish({});
                const int count = base + (g < extra ? 1 : 0);
                const int requestCount = std::max(2, count);
                segmentStart = 0;
                const QVector<SweepPoint> part = m_device->sweep(start, stop, requestCount, error);
                if (error && !error->isEmpty())
                    return finish({});
                if (incomplete(part.size(), requestCount))
                    return finish({}, !part.isEmpty());
                for (int i = 0; i < count; ++i)
                    d.append(part[i]);
                done = d;
                publishProgress(d);
            }
        } else if (req.mode == 1 && start > 0) {
            // Logarithmic sweep built from linear segments. The normal path clamps the total to the
            // device capability; an oversized normal sweep instead allocates as many short linear
            // segments as the requested point count needs and joins them at their shared boundaries.
            int segs = std::max(1, std::min(points / 10, 32));
            if (autoLog) {
                // Use the fewest passes whose per-pass sample count fits. The old points/10
                // heuristic turned a 2001-point log sweep on a 401-point H4 into 200 tiny passes.
                const qint64 intervals = qint64(points) - 1;
                const qint64 maxIntervals = qint64(maxPoints) - 1;
                segs = int(std::max<qint64>(1, (intervals + maxIntervals - 1) / maxIntervals));
            }
            const int base = (points - 1) / segs;
            const int extra = (points - 1) % segs;
            const double ratio = stop / start;
            int pointOffset = 0;
            for (int s = 0; s < segs; ++s) {
                if (cancelled())
                    return finish({});
                const int per = base + (s < extra ? 1 : 0) + 1;
                double a = start * std::pow(ratio, double(pointOffset) / (points - 1));
                // As in the segmented branch, continue from the previous pass's actual last
                // sample: LiteVNA rounds the start and step to whole Hz.
                if (s > 0 && !d.isEmpty())
                    a = d.last().freqHz;
                pointOffset += per - 1;
                const double b = start * std::pow(ratio, double(pointOffset) / (points - 1));
                if (lite && !lite->validateSweep(a, b, per, error))
                    return finish({}, true);
                segmentStart = s == 0 ? 0 : 1;
                const QVector<SweepPoint> seg = m_device->sweep(a, b, per, error);
                if (error && !error->isEmpty())
                    return finish({});
                if (incomplete(seg.size(), per))
                    return finish({}, !seg.isEmpty());
                // Both segments measure the shared boundary. Integer-Hz step rounding
                // can make those two measurements differ slightly in frequency.
                for (qsizetype i = segmentStart; i < seg.size(); ++i)
                    d.append(seg[i]);
                done = d;
                publishProgress(d);
            }
        } else {
            if (lite && !lite->validateSweep(start, stop, points, error))
                return finish({}, true);
            d = m_device->sweep(start, stop, points, error);
            if (error && !error->isEmpty())
                return finish({});
        }
        if (incomplete(d.size(), points))
            return finish({}, !d.isEmpty());
        const bool zeroSpan = start == stop;
        for (qsizetype i = 0; i < d.size(); ++i) {
            const double hz = d[i].freqHz;
            if (!std::isfinite(hz) || (!zeroSpan && i > 0 && hz <= d[i - 1].freqHz)
                || (!out.isEmpty() && std::abs(out[i].freqHz - hz) > 1.0)) {
                *error = QStringLiteral("Sweep returned an invalid or inconsistent frequency grid.");
                return finish({}, true);
            }
        }
        if (discard > 0) {
            if (out.isEmpty())
                out = d;
            passes.append(d);
        } else if (out.isEmpty()) {
            out = d;
        } else {
            for (qsizetype i = 0; i < out.size(); ++i) {
                out[i].s11 += d[i].s11;
                out[i].s21 += d[i].s21;
                out[i].s12 += d[i].s12;
                out[i].s22 += d[i].s22;
            }
        }
    }
    m_device->setPartialSink(nullptr);
    if (discard > 0) {
        out = averageSweeps(passes, discard);
    } else if (avg > 1) {
        for (SweepPoint &p : out) {
            p.s11 /= double(avg);
            p.s21 /= double(avg);
            p.s12 /= double(avg);
            p.s22 /= double(avg);
        }
    }
    return finish(out);
}

bool DeviceService::isBootloader() const
{
    QMutexLocker lock(&m_stateLock);
    return m_open && m_info.maxPoints == 0;
}

std::optional<std::pair<quint16, quint16>> DeviceService::protocolMismatch() const
{
    const auto *libre = dynamic_cast<const LibreVnaDevice *>(m_device.get());
    if (!libre || !m_open)
        return std::nullopt;
    return libre->protocolMismatch();
}

void DeviceService::requestFlash(const QByteArray &image)
{
    if (m_shutdown) return;
    // Set before queueing so no sweep can start between the click and the worker taking over.
    if (m_flashing.exchange(true)) {
        emit flashFinished(false, QStringLiteral("A firmware update is already running."));
        return;
    }
    QMetaObject::invokeMethod(this, [this, image] {
        if (m_shutdown) { m_flashing = false; return; }
        if (auto *libre = dynamic_cast<LibreVnaDevice *>(m_device.get()); libre && libre->isOpen()) {
            QString error;
            const bool ok = libre->flashFirmware(image, [this](double fraction) {
                emit flashProgress(int(std::lround(fraction * 100.0)));
            }, &error);
            m_flashing = false;
            emit flashFinished(ok, error);
            if (!libre->isOpen())
                checkLink(false, ok);
            return;
        }
        auto *lite = dynamic_cast<LiteVna *>(m_device.get());
        if (!lite || !lite->isOpen() || !isBootloader()) {
            m_flashing = false;
            emit flashFinished(false, QStringLiteral("Firmware update over the serial link is only "
                                                     "implemented for the LiteVNA."));
            return;
        }
        QString err;
        const bool ok = lite->flashFirmware(image, [this](int percent) { emit flashProgress(percent); }, &err);
        m_flashing = false;
        emit flashFinished(ok, err);
        // Mirror the LibreVNA path: if the bootloader dropped off the bus while flashing, let the
        // normal link-loss handling arm reconnect and tell the firmware window the device is gone.
        if (!lite->isOpen())
            checkLink(false, ok);
    }, Qt::QueuedConnection);
}

void DeviceService::requestSweep(const SweepRequest &req)
{
    const quint64 id = reserveSweepId();
    requestSweep(req, id);
}

quint64 DeviceService::reserveSweepId()
{
    return ++m_nextSweepId;
}

quint64 DeviceService::requestSweep(const SweepRequest &req, quint64 id)
{
    if (m_shutdown)
        return 0;
    m_activeSweepId = id;
    QMetaObject::invokeMethod(
        this,
        [this, req, id] {
            if (m_shutdown || m_activeSweepId.load() != id)
                return;
            QString err;
            const QVector<SweepPoint> pts = sweepImpl(req, &err, id);
            if (m_activeSweepId.load() != id)
                return;
            refreshStats();
            emit sweepFinished(id, pts, err);
        },
        Qt::QueuedConnection);
    return id;
}

void DeviceService::setAverage(int n)
{
    blocking([&] {
        if (!m_device)
            return;
        m_device->pause();
        m_device->setAverage(n);
        m_device->resume();
    });
}
void DeviceService::setIfBandwidth(int hz)
{
    blocking([&] {
        if (!m_device)
            return;
        m_device->pause();
        m_device->setIfBandwidth(hz);
        m_device->resume();
    });
}
void DeviceService::pause() { blocking([&] { if (m_device) m_device->pause(); }); }
void DeviceService::resume() { blocking([&] { if (m_device) m_device->resume(); }); }
double DeviceService::readVbat()
{
    return blocking([&] {
        if (m_device)
            m_device->pause();
        const double v = m_device ? m_device->readVbat() : 0.0;
        if (m_device)
            m_device->resume();
        checkLink();
        return v;
    });
}

bool DeviceService::supportsAveraging()
{
    return m_averaging.load();
}

QVector<int> DeviceService::ifBandwidthChoices()
{
    QMutexLocker lock(&m_stateLock);
    return m_ifbwChoices;
}

int DeviceService::ifBandwidth()
{
    return m_ifbw.load();
}

bool DeviceService::screenshot(Screenshot *out, QString *error)
{
    return blocking([&] {
        if (!m_device) {
            if (error)
                *error = QStringLiteral("Not connected");
            return false;
        }
        m_device->pause();
        const bool ok = m_device->screenshot(out, error);
        m_device->resume();
        return ok;
    });
}

// The blocking screenshot() above is only for the hardware smoke tests. The UI uses this: the
// capture runs on the worker and the result arrives as a signal, so a slow or mis-answering device
// cannot freeze the window (the old call blocked on a queued connection for the whole capture).
void DeviceService::requestScreenshot()
{
    if (m_shutdown)
        return;
    QMetaObject::invokeMethod(
        this,
        [this] {
            if (m_shutdown) return;
            Screenshot shot;
            QString error;
            bool ok = false;
            if (!m_device || !m_device->isOpen()) {
                error = QStringLiteral("Not connected");
            } else {
                m_device->pause();
                ok = m_device->screenshot(&shot, &error);
                m_device->resume();
                if (ok && shot.width <= 0)
                    ok = false;
            }
            if (!ok) {
                if (error.isEmpty())
                    error = QStringLiteral("Screenshot not supported");
                logLine(LogLevel::Warn, error);
            }
            emit screenshotReady(ok ? shot : Screenshot{}, error);
        },
        Qt::QueuedConnection);
}

bool DeviceService::setClock(qint64 unixSeconds, QString *error)
{
    return blocking([&] {
        if (!m_device) {
            if (error)
                *error = QStringLiteral("Not connected");
            return false;
        }
        m_device->pause();
        const bool ok = m_device->setClock(unixSeconds, error);
        m_device->resume();
        return ok;
    });
}

// Stores the wanted data source; the worker applies it before every sweep (see
// applyDeviceCalMode). Not a blocking call: the UI must never wait behind a running sweep.
void DeviceService::setDeviceCal(bool on)
{
    m_deviceCalWanted = on;
}

// Worker thread: make the device hand out what the app expects. Whenever the app's own
// calibration is in use the device has to send uncalibrated data, otherwise the trace would be
// corrected twice - so the mode is enforced here, before the sweep, instead of only when the
// checkbox is clicked.
void DeviceService::applyDeviceCalMode(bool want)
{
    if (m_deviceCalAppliedValid.load() && m_deviceCalApplied.load() == want)
        return;
    if (auto *lv = dynamic_cast<LiteVna *>(m_device.get()))
        lv->setDeviceCal(want);
    else if (auto *nv = dynamic_cast<NanoVna *>(m_device.get()))
        nv->setDeviceCal(want);
    m_deviceCalApplied = want;
    m_deviceCalAppliedValid = true;
}

bool DeviceService::supportsDeviceCal()
{
    return m_deviceCalCapable.load();
}

void DeviceService::releaseDevice()
{
    if (m_shutdown)
        return;
    QMetaObject::invokeMethod(this, [this] {
        if (m_shutdown) return;
        if (m_device && m_device->isOpen())
            m_device->resume();
    }, Qt::QueuedConnection);
}

void DeviceService::setPower(int lf, int hf)
{
    blocking([&] {
        if (auto *lv = dynamic_cast<LiteVna *>(m_device.get()))
            lv->setPower(lf, hf);
    });
}

void DeviceService::setPowerLevel(int level)
{
    blocking([&] {
        if (auto *nv = dynamic_cast<NanoVna *>(m_device.get()))
            nv->setPower(level);
    });
}

void DeviceService::setLibrePowerDbm(double dbm)
{
    blocking([&] {
        if (auto *libre = dynamic_cast<LibreVnaDevice *>(m_device.get())) {
            libre->setPowerDbm(dbm);
            m_powerDbm = libre->powerDbm();
        }
    });
}

void DeviceService::setChannels(int mode)
{
    blocking([&] {
        if (auto *lv = dynamic_cast<LiteVna *>(m_device.get()))
            lv->setChannels(mode);
    });
}

void DeviceService::setSimDut(int dut)
{
    blocking([&] {
        if (auto *sim = dynamic_cast<SimulatorVna *>(m_device.get())) {
            sim->setDut(Dut(dut));
            m_reverse = sim->supportsReverseParameters();
            const DeviceInfo info = sim->info();
            QMutexLocker lock(&m_stateLock);
            m_info = info;
        }
    });
}

int DeviceService::simDut() const
{
    const auto *sim = dynamic_cast<const SimulatorVna *>(m_device.get());
    return sim ? int(sim->dut()) : -1;
}

void DeviceService::setSimFileData(const QVector<SweepPoint> &data, bool reverseAvailable)
{
    blocking([&] {
        if (auto *sim = dynamic_cast<SimulatorVna *>(m_device.get())) {
            sim->setFileData(data, reverseAvailable);
            sim->setDut(Dut::File);
            m_reverse = sim->supportsReverseParameters();
            const DeviceInfo info = sim->info();
            QMutexLocker lock(&m_stateLock);
            m_info = info;
        }
    });
}
