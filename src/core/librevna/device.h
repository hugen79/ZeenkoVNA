#pragma once
#include "../vna.h"
#include "../winusb.h"
#include "protocol.h"
#include <optional>
#include <utility>

class LibreVnaDevice final : public VnaDevice {
public:
    static QStringList availableDevices();
    bool open(const QString &serial, QString *error) override;
    void close() override;
    bool isOpen() const override { return m_open; }
    bool supportsReverseParameters() const override { return true; }
    const DeviceInfo &info() const override { return m_info; }
    int maxSweepPoints() const override { return m_info.maxPoints; }
    bool firmwareOnly() const { return m_protocolInfo.protocol != LibreVnaProtocol::ProtocolVersion; }
    // (device, host) protocol revisions when they differ. Such a device is not driven at all
    // (every stimulus command is versioned) but can still be flashed from the app, because the
    // firmware-update commands predate the revision. Cleared when a matching firmware reconnects.
    std::optional<std::pair<quint16, quint16>> protocolMismatch() const
    {
        if (!firmwareOnly())
            return std::nullopt;
        return std::make_pair(m_protocolInfo.protocol, quint16(LibreVnaProtocol::ProtocolVersion));
    }
    QVector<SweepPoint> sweep(double startHz, double stopHz, int points, QString *error) override;
    void setAverage(int) override {}
    bool supportsAveraging() const override { return false; }
    QVector<int> ifBandwidthChoices() const override;
    int ifBandwidth() const override { return int(m_ifbw); }
    void setIfBandwidth(int hz) override;
    void setPowerDbm(double dbm);
    double powerDbm() const { return m_powerDbm; }
    double temperatureC() const { return m_temperatureC; }
    // Run on the device thread. Once transfer starts, the caller must reconnect afterwards.
    // The optional callback reports acknowledged progress from 0 to 1.
    bool flashFirmware(const QByteArray &image, const std::function<void(double)> &progress,
                       QString *error);
    QString readSerial() override { return m_serial; }
    bool linkLost() override { return m_linkLost; }
    void pause() override;
    void resume() override;
    // A sweep pass reuses a free-running configuration, so taking the device over is a no-op.
    void ensureActive() override {}
    void setStreaming(bool on) override { m_streaming = on; }
    // True while sweeps are triggered one at a time (standby operation, protocol 13+).
    bool usesStandby() const { return standbySupported(); }
    double readVbat() override { return 0.0; }
    bool screenshot(Screenshot *, QString *error) override;
    bool setClock(qint64, QString *error) override;
    const DeviceStats &stats() const override { return m_stats; }
private:
    // Stimulus a free-running sweep was started with. The firmware re-initialises the hardware
    // whenever the settings arrive again, so a continuous display must leave them untouched and
    // only reconfigure when one of these actually changed.
    struct RunningSettings {
        quint64 startHz = 0, stopHz = 0;
        quint16 points = 0;
        quint32 ifbw = 0;
        qint16 powerCdbm = 0;
        bool standby = false;
        bool operator==(const RunningSettings &other) const
        {
            return startHz == other.startHz && stopHz == other.stopHz && points == other.points
                   && ifbw == other.ifbw && powerCdbm == other.powerCdbm && standby == other.standby;
        }
    };
    void closeTransport();
    // Standby operation (protocol 13+): configure once, then trigger exactly one sweep per round.
    bool standbySupported() const;
    bool configureSweep(const RunningSettings &settings, QString *error);
    // Sends InitiateSweep and waits for the first datapoint of the triggered sweep. Returns false
    // when the trigger is rejected or stays silent.
    bool initiateSweep(LibreVnaProtocol::Frame *firstFrame, QString *error);
    bool writeFrame(LibreVnaProtocol::Packet packet, const QByteArray &payload, QString *error,
                    bool interruptible = true);
    bool readFrame(LibreVnaProtocol::Frame *frame, int timeoutMs, QString *error,
                   bool duringSweep = false, bool interruptible = true);
    bool command(LibreVnaProtocol::Packet packet, const QByteArray &payload,
                 LibreVnaProtocol::Packet response, LibreVnaProtocol::Frame *frame,
                 int timeoutMs, QString *error);
    bool handshake(QString *error);
    void applyStatus(const QByteArray &payload);

    WinUsbDevice m_usb;
    QByteArray m_rx;
    QString m_serial;
    LibreVnaProtocol::DeviceInfo m_protocolInfo;
    DeviceInfo m_info;
    DeviceStats m_stats;
    bool m_open=false, m_linkLost=false, m_idle=true;
    std::optional<RunningSettings> m_running;
    bool m_streaming = false;   // continuous display: samples may be carried between passes
    bool m_standbyOk = true;    // session flag: cleared when a trigger keeps failing
    quint32 m_ifbw=1000;
    double m_powerDbm=-10.0, m_temperatureC=-1000.0;
};
