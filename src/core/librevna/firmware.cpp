#include "firmware.h"
#include "device.h"
#include <QByteArrayView>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QThread>
#include <QtEndian>
#include <algorithm>

namespace {
using LibreVnaProtocol::Frame;
using LibreVnaProtocol::Packet;

constexpr qsizetype HeaderSize = 24;
constexpr qsizetype PageSize = 256;
constexpr quint32 MaxFpgaSize = 512000;
constexpr quint32 MaxCpuSize = 128 * 1024;

// Firmware-only packet types in the LibreVNA v14 protocol.
constexpr auto FirmwarePacket = Packet(6);
constexpr auto ClearFlash = Packet(8);
constexpr auto PerformFirmwareUpdate = Packet(9);
constexpr int IdleTimeoutMs = 2000;
constexpr int EraseTimeoutMs = 20000;
constexpr int PageTimeoutMs = 2000;
constexpr int ApplyTimeoutMs = 10000;

QByteArrayView firmwareMagic(quint8 hardware)
{
    switch (hardware) {
    case 0x01: return "VNA!";
    case 0xD0: return "VHP1";
    case 0xE0: return "VNS1";
    case 0xE1: return "VNS2";
    case 0xFE: return "VNP2";
    case 0xFF: return "VNPT";
    default: return {};
    }
}

quint32 continueCrc32(quint32 previous, QByteArrayView bytes)
{
    quint32 crc = ~previous;
    for (unsigned char byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}
}

bool LibreVnaFirmware::validateImage(const QByteArray &image, quint8 hardware, quint8 revision,
                                     QString *error, bool trustDeviceMagic)
{
    if (image.size() < HeaderSize)
        return fail(error, QStringLiteral("The LibreVNA firmware file is shorter than its 24-byte header."));
    if (image.size() > MaxImageSize)
        return fail(error, QStringLiteral("The LibreVNA firmware file exceeds the 1 MiB firmware area."));
    if (image.size() % PageSize != 0)
        return fail(error, QStringLiteral("The LibreVNA firmware file size must be a multiple of 256 bytes."));

    if (revision < 'B')
        return fail(error, QStringLiteral("LibreVNA USB firmware updates require hardware revision B or later."));
    const char *bytes = image.constData();
    if (!trustDeviceMagic) {
        const QByteArrayView expectedMagic = firmwareMagic(hardware);
        if (expectedMagic.isEmpty())
            return fail(error, QStringLiteral("Firmware updates are unsupported for LibreVNA hardware ID 0x%1.")
                                  .arg(hardware, 2, 16, QLatin1Char('0')));
        if (QByteArrayView(bytes, 4) != expectedMagic)
            return fail(error, QStringLiteral("The firmware header does not match this LibreVNA hardware (expected %1).")
                                  .arg(QString::fromLatin1(expectedMagic.data(), expectedMagic.size())));
    }

    const quint32 fpgaOffset = qFromLittleEndian<quint32>(bytes + 4);
    const quint32 fpgaSize = qFromLittleEndian<quint32>(bytes + 8);
    const quint32 cpuOffset = qFromLittleEndian<quint32>(bytes + 12);
    const quint32 cpuSize = qFromLittleEndian<quint32>(bytes + 16);
    const quint32 expectedCrc = qFromLittleEndian<quint32>(bytes + 20);
    if (fpgaSize == 0 || fpgaSize > MaxFpgaSize)
        return fail(error, QStringLiteral("The LibreVNA FPGA image size is out of range."));
    if (cpuSize == 0 || cpuSize > MaxCpuSize)
        return fail(error, QStringLiteral("The LibreVNA CPU image size is out of range."));
    if (fpgaOffset != HeaderSize || cpuOffset != fpgaOffset + fpgaSize)
        return fail(error, QStringLiteral("The LibreVNA firmware header has invalid FPGA or CPU offsets."));
    if (qsizetype(cpuOffset) + cpuSize > image.size())
        return fail(error, QStringLiteral("The LibreVNA firmware file is truncated."));

    // The image CRC starts at 0xffffffff and covers only the FPGA and CPU data.
    const quint32 fpgaCrc = continueCrc32(0xffffffffu, QByteArrayView(bytes + fpgaOffset, fpgaSize));
    const quint32 imageCrc = continueCrc32(fpgaCrc, QByteArrayView(bytes + cpuOffset, cpuSize));
    if (imageCrc != expectedCrc)
        return fail(error, QStringLiteral("The LibreVNA firmware checksum does not match the header."));
    return true;
}

bool LibreVnaFirmware::transferStagedImage(const QByteArray &image, const FirmwareCommand &command,
                                            const std::function<bool()> &cancelled,
                                            const std::function<void(double)> &progress, QString *error)
{
    if (!command || image.isEmpty() || image.size() > MaxImageSize || image.size() % PageSize != 0)
        return fail(error, QStringLiteral("Invalid staged firmware transfer."));
    const auto stopped = [&] {
        if (!cancelled || !cancelled())
            return false;
        fail(error, QStringLiteral("Firmware staging was cancelled. No apply/restart command was sent; "
                                   "reconnect and restart the update before using the device."));
        return true;
    };
    const auto run = [&](Packet packet, const QByteArray &payload, int timeout, const QString &step) {
        if (stopped())
            return false;
        if (!command(quint8(packet), payload, timeout, step, error))
            return false;
        return !stopped();
    };
    if (stopped())
        return false;
    if (progress)
        progress(0.0);
    if (!run(Packet::SetIdle, {}, IdleTimeoutMs, QStringLiteral("stopping the sweep"))
        || !run(ClearFlash, {}, EraseTimeoutMs, QStringLiteral("erasing firmware storage")))
        return false;
    if (progress)
        progress(0.02);
    QByteArray payload(sizeof(quint32) + PageSize, '\0');
    for (qsizetype address = 0; address < image.size(); address += PageSize) {
        qToLittleEndian<quint32>(quint32(address), payload.data());
        std::copy_n(image.constData() + address, PageSize, payload.data() + sizeof(quint32));
        if (!run(FirmwarePacket, payload, PageTimeoutMs,
                 QStringLiteral("writing firmware page at byte %1").arg(address)))
            return false;
        if (progress)
            progress(0.02 + 0.96 * double(address + PageSize) / double(image.size()));
    }
    // Final cancellation checkpoint. Once apply is sent it cannot safely be undone;
    // await its ACK/timeout without interruption and let the device complete its transition.
    if (stopped())
        return false;
    if (!command(quint8(PerformFirmwareUpdate), {}, ApplyTimeoutMs,
                 QStringLiteral("applying the firmware"), error))
        return false;
    if (progress)
        progress(1.0);
    return true;
}

bool LibreVnaDevice::flashFirmware(const QByteArray &image, const std::function<void(double)> &progress,
                                    QString *error)
{
    if (!m_open || m_linkLost)
        return fail(error, QStringLiteral("LibreVNA is not connected."));
    const QByteArray data = image;
    const bool foreignProtocol = firmwareOnly();
    if (!LibreVnaFirmware::validateImage(data, m_protocolInfo.hardware, m_protocolInfo.revision, error,
                                        foreignProtocol))
        return false;

    // After a failed command, an untagged acknowledgement can still arrive. Release
    // the connection on every exit from the transfer, including the expected reboot.
    auto releaseTransport = qScopeGuard([this] { closeTransport(); });

    // Normal sweep and pause calls can leave a SetIdle acknowledgement pending.
    // DeviceInfo follows its own Ack and all earlier responses on this endpoint.
    QByteArray hostProtocol(sizeof(quint16), '\0');
    qToLittleEndian<quint16>(LibreVnaProtocol::ProtocolVersion, hostProtocol.data());
    Frame infoFrame;
    if (!command(Packet::RequestDeviceInfo, hostProtocol, Packet::DeviceInfo, &infoFrame, 5000, error))
        return false;
    LibreVnaProtocol::DeviceInfo currentInfo;
    if (!LibreVnaProtocol::DeviceInfo::parse(infoFrame.payload, &currentInfo) ||
        currentInfo.protocol != m_protocolInfo.protocol ||
        currentInfo.hardware != m_protocolInfo.hardware || currentInfo.revision != m_protocolInfo.revision) {
        return fail(error, QStringLiteral("LibreVNA device identification changed before the firmware update."));
    }

    const auto sendAndWaitForAck = [this](quint8 type, const QByteArray &payload, int timeoutMs,
                                          const QString &step, QString *error) {
        const Packet packet = Packet(type);
        QString detail;
        if (!writeFrame(packet, payload, &detail, false))
            return fail(error, QStringLiteral("%1 failed. %2").arg(step, detail));

        QElapsedTimer deadline;
        deadline.start();
        for (;;) {
            const int left = timeoutMs - int(deadline.elapsed());
            if (left <= 0)
                break;
            Frame reply;
            // Read in slices: a quiet wire only means the device is still busy (a flash erase
            // answers late), so keep waiting until the overall deadline instead of aborting the
            // command on the first silent second.
            if (!readFrame(&reply, std::min(left, 1000), &detail, false, false)) {
                if (m_linkLost)
                    return fail(error, QStringLiteral("%1 failed. %2").arg(step, detail));
                continue;
            }
            if (reply.type == Packet::Ack && reply.payload.isEmpty())
                return true;
            if (reply.type == Packet::Nack && reply.payload.isEmpty())
                return fail(error, QStringLiteral("LibreVNA rejected %1.").arg(step));
            if (reply.type == Packet::DeviceStatus)
                applyStatus(reply.payload);
        }
        return fail(error, QStringLiteral("Timed out waiting for LibreVNA to acknowledge %1.").arg(step));
    };

    if (!LibreVnaFirmware::transferStagedImage(data, sendAndWaitForAck,
                                               [] { return QThread::currentThread()->isInterruptionRequested(); },
                                               progress, error))
        return false;

    closeTransport();
    releaseTransport.dismiss();
    return true;
}
