#pragma once
// nanoVNA-H / nanoVNA-H4 driver (v1 ASCII text protocol, "ch>" prompt).
#include "vna.h"
#include "link.h"
#include <QDateTime>
#include <QPair>
#include <QStringList>

// One entry of the firmware's IF-bandwidth menu (nanovna.h / menu_bandwidth in ui.c):
// the shell command takes the audio divisor minus one, not Hz.
struct IfbwChoice {
    int hz = 0;
    int index = 0;
};

// IF-bandwidth menu entries the firmware offers for a device with `maxBandwidth` Hz
// (port of WebVNA src/lib/nanovna.ts ifbwChoices()).
QVector<IfbwChoice> ifbwChoices(int maxBandwidth);

// `time <field> <value>` command fields for an RTC timestamp (year is two digits, local time).
QVector<QPair<QString, int>> clockFields(const QDateTime &when);

// Maximum sweep points reported by the firmware's info banner, e.g. `[p:401, ...]`.
// The value is authoritative: an H4 running DipStick reports `p:201`, while stock reports 401.
// Older firmware without the field falls back to the board's rated maximum.
int nanoVnaReportedMaxPoints(const QString &infoText, int fallback);
bool nanoVnaIsDipStick(const QString &infoText);
// Empty S21 is permitted for genuine one-port firmware; its value is explicitly unavailable.
QVector<SweepPoint> nanoVnaAssembleSweep(const QVector<double> &freqs, const QVector<Complex> &s11,
                                         const QVector<Complex> &s21, qint64 start, qint64 stop,
                                         int points, QString *error);

class NanoVna : public VnaDevice {
public:
    bool open(const QString &port, QString *error) override;   // open + identify
    void close() override { m_link.close(); }
    bool isOpen() const override { return m_link.isOpen(); }
    bool linkLost() override { return m_link.linkLost(); }
    const DeviceInfo &info() const override { return m_info; }

    // One linear sweep; S11 and S21 corrected by the device (unless raw scan_mask).
    int maxSweepPoints() const override { return m_info.maxPoints; }
    QVector<SweepPoint> sweep(double startHz, double stopHz, int points, QString *error) override;

    void setAverage(int) override { }          // not supported by the v1 protocol
    bool supportsAveraging() const override { return false; }
    QVector<int> ifBandwidthChoices() const override;  // from the `bandwidth` reply at open
    int ifBandwidth() const override { return m_ifbw; }
    void setIfBandwidth(int hz) override;
    void setPower(int n);                       // 0..3 fixed, 255 auto (Si5351A)
    // Let the device apply its own stored calibration (scan mask 0b110 instead of raw 0b1110).
    // Only firmware with the masked `scan` command can do it.
    void setDeviceCal(bool on);
    bool supportsDeviceCal() const { return m_method == ScanMask; }
    void pause() override;                      // stop the device's own sweep
    void resume() override;                     // resume the device's own sweep
    double readVbat() override;
    // Device screen: `capture` then RGB565 pixels, 480×320 on the H4 / 320×240 on the H.
    bool screenshot(Screenshot *shot, QString *error) override;
    // RTC via the `time y|m|d|h|min|sec` shell commands (DiSlord/hugen firmware).
    bool setClock(qint64 unixSeconds, QString *error) override;

private:
    QStringList cmd(const QString &command, int timeoutMs = 4000, QString *error = nullptr);
    QVector<Complex> readPairs(const QString &command, QString *error, bool *unsupported = nullptr);
    bool isH4(const QString &banner) const;

    SerialLink m_link;
    // A cancelled or timed-out text command may still emit its response later.
    // No new command can be sent until its terminating prompt has been consumed.
    bool m_awaitingPrompt = false;
    DeviceInfo m_info;
    enum Method { Sweep, Scan, ScanMask } m_method = Sweep;
    bool m_deviceCal = false;   // let the device apply its own calibration (masked scan)
    int m_maxBandwidth = 0;   // Hz reported by `bandwidth` at open, 0 = firmware lacks it
    int m_ifbw = 0;           // Hz currently selected, 0 = unknown
};
