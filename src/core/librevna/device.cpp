#include "device.h"
#include "../log.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace LibreVnaProtocol;
constexpr quint8 StatusHardwareV1 = 0x01;
constexpr quint8 BulkOut = 0x01;
constexpr quint8 BulkIn = 0x81;
constexpr quint16 UsbIds[][2] = {{Vid, Pid}, {0x0483, 0x4121}, {0x0483, 0x564e}};
}

QStringList LibreVnaDevice::availableDevices()
{
    QStringList devices;
    for (const auto &id : UsbIds)
        devices.append(WinUsbDevice::findDevices(id[0], id[1]));
    devices.removeDuplicates();
    return devices;
}

bool LibreVnaDevice::open(const QString &serial, QString *error)
{
    close();
    QString firstError;
    bool connected = false;
    for (const auto &id : UsbIds) {
        if (QThread::currentThread()->isInterruptionRequested()) {
            if (error) *error = QStringLiteral("Device connection cancelled.");
            return false;
        }
        QString detail;
        if (m_usb.open(id[0], id[1], serial, &detail, BulkOut, BulkIn)) {
            connected = true;
            break;
        }
        if (firstError.isEmpty())
            firstError = detail;
    }
    if (!connected) {
        if (error)
            *error = firstError;
        return false;
    }
    m_serial = m_usb.serial();
    m_rx.clear();
    m_linkLost = false;
    m_open = true;
    m_kind = VnaKind::LibreVNA;
    if (!handshake(error)) {
        closeTransport();
        return false;
    }
    m_info.model = QStringLiteral("LibreVNA");
    m_info.fwMajor = m_protocolInfo.fwMajor;
    m_info.fwMinor = m_protocolInfo.fwMinor;
    m_info.maxPoints = firmwareOnly() ? 0 : m_protocolInfo.maxPoints;
    m_info.minHz = double(m_protocolInfo.minHz);
    m_info.maxHz = double(m_protocolInfo.maxHz);
    m_info.sweepMaxHz = double(m_protocolInfo.maxHz);
    m_info.hardware = m_protocolInfo.hardware;
    m_info.variant = m_protocolInfo.revision;
    m_info.protocol = m_protocolInfo.protocol;
    m_info.binary = true;
    if (!firmwareOnly()) {
        m_info.minPowerDbm = m_protocolInfo.minPowerCdbm / 100.0;
        m_info.maxPowerDbm = m_protocolInfo.maxPowerCdbm / 100.0;
        setIfBandwidth(1000);
        setPowerDbm(-10.0);
    }
    return true;
}

void LibreVnaDevice::close()
{
    if (m_open && !firmwareOnly()) {
        QString ignored;
        writeFrame(LibreVnaProtocol::Packet::SetIdle, {}, &ignored);
    }
    closeTransport();
}

void LibreVnaDevice::closeTransport()
{
    m_usb.close();
    m_rx.clear();
    m_open = false;
    m_idle = true;
    m_running.reset();
}

bool LibreVnaDevice::writeFrame(LibreVnaProtocol::Packet packet, const QByteArray &payload, QString *error,
                                bool interruptible)
{
    if (interruptible && QThread::currentThread()->isInterruptionRequested()) {
        if (error) *error = QStringLiteral("LibreVNA operation cancelled.");
        return false;
    }
    if (!m_open) { if(error)*error=QStringLiteral("LibreVNA is not connected."); return false; }
    if (!m_usb.write(LibreVnaProtocol::encode(packet,payload),error)) { m_linkLost=true; return false; }
    return true;
}

bool LibreVnaDevice::readFrame(LibreVnaProtocol::Frame *frame, int timeoutMs, QString *error,
                               bool duringSweep, bool interruptible)
{
    QElapsedTimer timer;
    timer.start();
    for (;;) {
        if ((interruptible && QThread::currentThread()->isInterruptionRequested())
            || (duringSweep && sweepCancelled())) {
            if (error)
                *error = QStringLiteral("Sweep cancelled.");
            return false;
        }
        quint64 badChecksums = 0;
        const bool decoded = LibreVnaProtocol::decodeOne(&m_rx, frame, &badChecksums);
        m_stats.badChecksum += qint64(badChecksums);
        if (decoded)
            return true;
        const int left = timeoutMs - int(timer.elapsed());
        if (left <= 0)
            break;
        QString readError;
        const QByteArray chunk = m_usb.readChunk((duringSweep || interruptible) ? std::min(200, left) : left, &readError);
        if (!readError.isEmpty()) {
            if (error)
                *error = readError;
            m_linkLost = true;
            return false;
        }
        m_rx += chunk;
        if (m_rx.size() > (1 << 20)) {
            m_rx.clear();
            if (error)
                *error = QStringLiteral("LibreVNA receive buffer exceeded 1 MiB.");
            m_linkLost = true;
            return false;
        }
    }
    if (error)
        *error = QStringLiteral("Timeout waiting for LibreVNA packet.");
    return false;
}

bool LibreVnaDevice::command(Packet packet,const QByteArray &payload,Packet response,Frame *frame,int timeoutMs,QString *error)
{
    if(!writeFrame(packet,payload,error))return false;
    QElapsedTimer timer;timer.start();
    bool ack=false;
    while(timer.elapsed()<timeoutMs){
        Frame next; QString e;
        if(!readFrame(&next,timeoutMs-int(timer.elapsed()),&e)) { if(error)*error=e;return false; }
        if(next.type==Packet::Nack){if(error)*error=QStringLiteral("LibreVNA rejected packet %1.").arg(int(packet));return false;}
        if(next.type==Packet::Ack){ack=true;continue;}
        if(next.type==response){if(frame)*frame=next;return true;}
    }
    if(error)*error=ack?QStringLiteral("Timed out waiting for LibreVNA response packet."):QStringLiteral("LibreVNA ACK timed out.");
    return false;
}

bool LibreVnaDevice::handshake(QString *error)
{
    if(!writeFrame(Packet::SetIdle,{},error))return false;
    m_usb.drainUntilSilent(50,300);
    Frame response;
    QByteArray hostProtocol(sizeof(quint16), '\0');
    qToLittleEndian<quint16>(LibreVnaProtocol::ProtocolVersion, hostProtocol.data());
    if(!command(Packet::RequestDeviceInfo,hostProtocol,Packet::DeviceInfo,&response,5000,error))return false;
    if(!LibreVnaProtocol::DeviceInfo::parse(response.payload,&m_protocolInfo)){if(error)*error=QStringLiteral("Invalid LibreVNA DeviceInfo payload.");return false;}
    if (firmwareOnly()) {
        logLine(LogLevel::Warn, QStringLiteral("LibreVNA reports protocol %1. ZeenkoVNA requires protocol %2. Update the device firmware to enable measurements.")
                                    .arg(m_protocolInfo.protocol).arg(LibreVnaProtocol::ProtocolVersion));
        return true;
    }
    if (m_protocolInfo.maxPoints < 2 || m_protocolInfo.minHz > m_protocolInfo.maxHz
        || m_protocolInfo.minIfbw == 0 || m_protocolInfo.minIfbw > m_protocolInfo.maxIfbw
        || m_protocolInfo.maxIfbw > quint32(std::numeric_limits<int>::max())
        || m_protocolInfo.minPowerCdbm > m_protocolInfo.maxPowerCdbm || m_protocolInfo.ports < 2) {
        if (error)
            *error = QStringLiteral("Invalid LibreVNA sweep capabilities.");
        return false;
    }
    if(!command(Packet::RequestDeviceStatus,{},Packet::DeviceStatus,&response,3000,error))return false;
    applyStatus(response.payload);
    m_rx.clear();
    m_usb.drainUntilSilent(20, 300);
    m_idle=true;
    return true;
}

void LibreVnaDevice::applyStatus(const QByteArray &payload)
{
    const int offset = m_protocolInfo.hardware == StatusHardwareV1 ? 3 : 1;
    if (payload.size() > offset)
        m_temperatureC = quint8(payload[offset]);
}

QVector<int> LibreVnaDevice::ifBandwidthChoices() const
{
    QVector<int> out; const int lo=int(m_protocolInfo.minIfbw),hi=int(m_protocolInfo.maxIfbw);
    if(lo<=0||hi<lo)return out;
    for(int v : {lo,100,300,1000,3000,10000,20000,50000,hi})if(v>=lo&&v<=hi&&!out.contains(v))out<<v;
    std::sort(out.begin(),out.end());return out;
}

void LibreVnaDevice::setIfBandwidth(int hz)
{
    if (firmwareOnly())
        return;
    m_ifbw=quint32(std::clamp(hz,int(m_protocolInfo.minIfbw),int(m_protocolInfo.maxIfbw)));
}

void LibreVnaDevice::setPowerDbm(double dbm)
{
    if (firmwareOnly())
        return;
    if (std::isfinite(dbm))
        m_powerDbm = std::clamp(dbm, m_info.minPowerDbm, m_info.maxPowerDbm);
}

bool LibreVnaDevice::standbySupported() const
{
    return m_standbyOk && !firmwareOnly()
           && m_protocolInfo.protocol >= LibreVnaProtocol::StandbyProtocolVersion;
}

bool LibreVnaDevice::configureSweep(const RunningSettings &settings, QString *error)
{
    if (m_idle) {
        QThread::msleep(120);
        m_rx.clear();
        m_usb.drainUntilSilent(20, 300);
    }
    if (sweepCancelled()) {
        if (error)
            *error = QStringLiteral("Sweep cancelled.");
        return false;
    }
    const QByteArray payload = LibreVnaProtocol::encodeSweep(
        settings.startHz, settings.stopHz, settings.points, settings.ifbw, settings.powerCdbm,
        settings.standby);
    if (!writeFrame(Packet::SweepSettings, payload, error))
        return false;
    m_idle = false;
    m_running = settings;
    return true;
}

bool LibreVnaDevice::initiateSweep(Frame *firstFrame, QString *error)
{
    if (!writeFrame(Packet::InitiateSweep, {}, error))
        return false;
    // The first sweep after a configuration re-initialises the PLLs, so the wait is generous.
    constexpr int kTriggerWaitMs = 1500;
    QElapsedTimer deadline;
    deadline.start();
    while (deadline.elapsed() < kTriggerWaitMs) {
        Frame frame;
        QString readError;
        const int left = int(kTriggerWaitMs - deadline.elapsed());
        if (left <= 0)
            break;
        if (!readFrame(&frame, std::min(left, 250), &readError, true)) {
            if (sweepCancelled()) {
                if (error)
                    *error = QStringLiteral("Sweep cancelled.");
                return false;
            }
            if (m_linkLost) {
                if (error)
                    *error = readError;
                return false;
            }
            continue;   // a quiet slice only means the device is still arming the sweep
        }
        if (frame.type == Packet::Datapoint) {
            if (firstFrame)
                *firstFrame = frame;
            return true;
        }
        if (frame.type == Packet::Nack)
            return false;   // this firmware does not know the trigger
        if (frame.type == Packet::DeviceStatus)
            applyStatus(frame.payload);
    }
    if (error)
        *error = QStringLiteral("LibreVNA did not start a triggered sweep.");
    return false;
}

QVector<SweepPoint> LibreVnaDevice::sweep(double startHz,double stopHz,int points,QString *error)
{
    if (!m_open) {
        if (error)
            *error = QStringLiteral("Not connected");
        return {};
    }
    if (firmwareOnly()) {
        if (error)
            *error = QStringLiteral("LibreVNA protocol %1 cannot sweep with host protocol %2. Update the device firmware first.")
                         .arg(m_protocolInfo.protocol).arg(LibreVnaProtocol::ProtocolVersion);
        return {};
    }
    if (!std::isfinite(startHz) || !std::isfinite(stopHz) || startHz < m_info.minHz
        || stopHz > m_info.maxHz || startHz > stopHz) {
        if (error)
            *error = QStringLiteral("The sweep range exceeds LibreVNA capabilities.");
        return {};
    }
    points = std::clamp(points, 2, int(m_protocolInfo.maxPoints));
    const qint16 power=qint16(std::llround(m_powerDbm*100.0));
    const bool useStandby = standbySupported();
    RunningSettings wanted{quint64(std::llround(startHz)), quint64(std::llround(stopHz)),
                           quint16(points), m_ifbw, power, useStandby};
    // A datapoint consumed while probing is the beginning of the pass we are about to collect,
    // so it is handed to the loop instead of being dropped (dropping it cost a whole sweep).
    Frame pendingFrame;
    bool hasPending = false;
    bool strictPass = !m_streaming;   // a capture must come from one single pass

    if (useStandby) {
        // Standby operation: configure once, then trigger exactly one sweep per round. The
        // triggered sweep starts at point 0, so nothing has to be drained or waited for.
        strictPass = true;
        QString triggerError;   // kept aside: a failed trigger is not a failed sweep yet
        if (!(m_running && *m_running == wanted) && !configureSweep(wanted, error))
            return {};
        hasPending = initiateSweep(&pendingFrame, &triggerError);
        if (!hasPending) {
            // The firmware timed out to idle or does not know the trigger: configure again and
            // retry once, otherwise fall back to free-running for the rest of the session.
            m_running.reset();
            if (!configureSweep(wanted, error))
                return {};
            hasPending = initiateSweep(&pendingFrame, &triggerError);
            if (!hasPending) {
                m_standbyOk = false;
                wanted.standby = false;
                strictPass = !m_streaming;
                if (!configureSweep(wanted, error))
                    return {};
            }
        }
        if (error)
            error->clear();   // the collection below decides whether the sweep worked
    } else if (m_running && *m_running == wanted) {
        // A free-running sweep is left alone: re-sending the settings restarts the hardware (the
        // first sweep after idle re-initialises the PLLs), which made a continuous display stutter.
        // "Running" is not proof that datapoints are coming: the firmware idles itself when the
        // host stops reading for about a second. Probe briefly and restart if the wire is quiet.
        QElapsedTimer probe;
        probe.start();
        bool streaming = false;
        while (!streaming && probe.elapsed() < 700) {
            Frame frame;
            QString readError;
            if (!readFrame(&frame, 200, &readError, true))
                break;
            if (frame.type == Packet::Datapoint) {
                streaming = true;
                pendingFrame = frame;
                hasPending = true;
            } else if (frame.type == Packet::DeviceStatus) {
                applyStatus(frame.payload);
            }
        }
        if (!streaming) {
            pause();  // also clears m_running
            if (!configureSweep(wanted, error))
                return {};
        }
    } else if (!configureSweep(wanted, error)) {
        return {};
    }
    QElapsedTimer timer;timer.start();
    // A frame already in hand (a triggered sweep's first point, or the probe's) means the device
    // acknowledged the settings; otherwise the loop waits for the Ack first.
    bool ack = hasPending;
    bool started = false;
    int received = 0;
    int contiguous = 0;
    QVector<SweepPoint> out(points);
    QVector<quint8> have(points, 0);
    const qint64 sweepTimeout = 5000 + qint64(points) * std::max<qint64>(50, 2500 / std::max(1, ifBandwidth()));
    while (timer.elapsed() < sweepTimeout) {
        Frame frame;
        QString readError;
        if (hasPending) {
            frame = pendingFrame;
            hasPending = false;
        } else {
            const int remaining = int(std::min<qint64>(3000, sweepTimeout - timer.elapsed()));
            if (remaining <= 0)
                break;
            if (!readFrame(&frame, remaining, &readError, true)) {
                if (sweepCancelled()) {
                    pause();
                    if (error)
                        *error = QStringLiteral("Sweep cancelled.");
                    return {};
                }
                if (!ack || m_linkLost) {
                    if (!m_linkLost)
                        pause();
                    if (error)
                        *error = readError;
                    return {};
                }
                continue;
            }
        }
        if (frame.type == Packet::Nack) {
            pause();
            if (error)
                *error = QStringLiteral("LibreVNA rejected sweep settings.");
            return {};
        }
        if(frame.type==Packet::Ack){ack=true;continue;}
        if (frame.type == Packet::DeviceStatus) {
            applyStatus(frame.payload);
            continue;
        }
        if (!ack || frame.type != Packet::Datapoint)
            continue;
        Point point;
        SweepPoint sample;
        if (!parsePoint(frame.payload, &point) || point.number >= points || !pointToSweep(point, &sample))
            continue;
        if (strictPass) {
            // Capture, or a triggered standby sweep: the whole trace comes from one single pass.
            if (point.number == 0) {
                if (started) {
                    have.fill(0);
                    received = contiguous = 0;
                }
                started = true;
            }
            if (!started || have[point.number])
                continue;
            out[point.number] = sample;
            have[point.number] = 1;
            ++received;
        } else {
            // Free-running continuous display: never wait for point 0. The device keeps sweeping
            // while the UI repaints, so a call that starts mid-pass fills the missing indices from
            // the next one and returns after one pass instead of discarding a pass and a half. The
            // trace can therefore span two adjacent passes - invisible on a live display, and the
            // price for a display that never stalls. Standby operation avoids this entirely.
            out[point.number] = sample;
            if (!have[point.number]) {
                have[point.number] = 1;
                ++received;
            }
        }
        ++m_stats.records;
        if (received == points) {
            // Standby: the device waits for the next trigger, so it counts as idle and the
            // configuration stays in place. Free-running: leave it streaming for the next call.
            m_idle = useStandby;
            m_stats.lastSweepMs = timer.elapsed();
            return out;
        }
        while (contiguous < points && have[contiguous])
            ++contiguous;
        if (contiguous > 0 && wantsPartial(contiguous))
            m_partial(out.mid(0, contiguous));
    }
    pause();
    if (error)
        *error = QStringLiteral("LibreVNA sweep timed out.");
    m_linkLost = true;
    return {};
}

void LibreVnaDevice::pause()
{
    if (m_open && !firmwareOnly() && !m_idle) {
        QString ignored;
        writeFrame(Packet::SetIdle, {}, &ignored);
    }
    m_idle = true;
    m_running.reset();
}
void LibreVnaDevice::resume(){m_idle=true;m_running.reset();}
bool LibreVnaDevice::screenshot(Screenshot *,QString *error){if(error)*error=QStringLiteral("LibreVNA does not provide a screen capture.");return false;}
bool LibreVnaDevice::setClock(qint64,QString *error){if(error)*error=QStringLiteral("LibreVNA has no clock to synchronise.");return false;}
