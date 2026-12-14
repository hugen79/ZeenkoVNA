#pragma once
// LiteVNA / NanoVNA V2 binary-protocol driver.
#include "vna.h"
#include "link.h"
#include "protocol.h"
#include <QString>
#include <functional>

class LiteVna : public VnaDevice {
public:
    bool open(const QString &port, QString *error) override;   // open + identify (INDICATE + variant regs)
    void close() override { m_link.close(); }
    bool isOpen() const override { return m_link.isOpen(); }
    bool linkLost() override { return m_link.linkLost(); }
    const DeviceInfo &info() const override { return m_info; }

    // One linear segment; S11 = r0/fwd, S21 = r1/fwd (raw, not device-calibrated).
    QVector<SweepPoint> sweep(double startHz, double stopHz, int points, QString *error) override;
    bool validateSweep(double startHz, double stopHz, int points, QString *error) const;

    // Flash a .bin image through the LiteVNA's own serial bootloader (WebVNA src/lib/flash.ts).
    // Only valid while the device already runs it: identify() reports fwMajor 0xff / maxPoints 0.
    // This writes the bootloader's flash registers (0xE0 address, 0xE4 data FIFO, 0xEF reboot),
    // which cmd() refuses in normal mode on purpose.
    bool flashFirmware(const QByteArray &image, const std::function<void(int percent)> &progress,
                       QString *error);

    void setAverage(int n) override;   // 1..80
    void setPower(int lf, int hf);
    void setChannels(int mode);
    void pause() override;   // take the device over for USB-driven sweeps (no-op when already ours)
    void resume() override;  // hand it back: DATA_MODE=2 makes the device run its own screen again
    double readVbat() override;
    // Device screen: 8×NOP, write CAPTURE (0xEE), read the 5-byte header then RGB565 pixels.
    bool screenshot(Screenshot *shot, QString *error) override;
    // RTC register 0x58 (u32 Unix seconds).
    bool setClock(qint64 unixSeconds, QString *error) override;
    // Three u32 words at 0xD0..0xD8 -> "xxxxxxxx-xxxxxxxx-xxxxxxxx".
    QString readSerial() override;
    // Device-calibrated data (DATA_MODE 3) instead of raw S-parameters.
    void setDeviceCal(bool on);

private:
    // Zero span (CW): the device measures one frequency per sweep, so `n` single-point sweeps make
    // the time series that a real VNA shows in zero span (level over the sweep points).
    QVector<SweepPoint> sweepZeroSpan(qint64 startHz, int n, QString *error);
    void reset();
    void cmd(const QByteArray &bytes, QString *error = nullptr);
    quint8 read1(quint8 addr, QString *error = nullptr);
    quint16 read2(quint8 addr, QString *error = nullptr);
    quint32 read4(quint8 addr, QString *error = nullptr);
    void write1(quint8 addr, quint8 v, QString *error = nullptr);
    void write2(quint8 addr, quint16 v, QString *error = nullptr);
    void write4(quint8 addr, quint32 v, QString *error = nullptr);
    void write8(quint8 addr, quint64 v, QString *error = nullptr);

    SerialLink m_link;
    DeviceInfo m_info;
    int m_average = 1;
    bool m_firstSweep = true;  // the reset settle delay is only needed right after opening
    bool m_exited = false;     // the device was handed back (DATA_MODE=2) and must be re-armed
    quint8 m_dataMode = DATA_MODE_USB;  // DATA_MODE to restore when re-entering USB mode
};
