#pragma once
// Simulated VNA: a device driver that synthesises S11/S21 for a set of simple
// DUT models (ported from WebVNA's mock.ts) so the UI can be exercised without
// hardware. The sweep returns *uncalibrated* data (a fixed error model + noise),
// so the SOLT calibration flow can be tested end to end.
#include "vna.h"

enum class Dut { Antenna, Filter, Crystal, Cable, Rlc, Open, Short, Load, Thru, Isolation, File, Open2, Short2, Load2 };

struct DutDef {
    Dut id;
    QString label;
};
const QVector<DutDef> &dutDefs();

class SimulatorVna : public VnaDevice {
public:
    explicit SimulatorVna(bool twoPort = false);

    bool open(const QString &port, QString *error) override;
    void close() override;
    bool isOpen() const override;
    // ZEENKOVNA_SIM_DROP_AFTER=N makes the simulator "unplug itself" after N sweeps, so the unexpected
    // disconnect path (device lost -> UI back to disconnected -> auto-reconnect) can be tested
    // without hardware.
    bool linkLost() override { return m_dropped; }
    const DeviceInfo &info() const override;
    QVector<SweepPoint> sweep(double startHz, double stopHz, int points, QString *error) override;
    void setAverage(int n) override;
    QVector<int> ifBandwidthChoices() const override;   // same menu as a nanoVNA-H max-bandwidth device
    int ifBandwidth() const override { return m_ifbw; }
    void setIfBandwidth(int hz) override { m_ifbw = hz; }
    void pause() override;
    void resume() override;
    double readVbat() override;
    bool screenshot(Screenshot *shot, QString *error) override;
    bool setClock(qint64 unixSeconds, QString *error) override;
    QString readSerial() override;
    qint64 clock() const { return m_clock; }

    void setDut(Dut d) { m_dut = d; }
    Dut dut() const { return m_dut; }
    void setFileData(const QVector<SweepPoint> &data, bool reverseAvailable = false)
    {
        m_fileData = data;
        m_fileHasReverse = reverseAvailable;
    }
    bool supportsReverseParameters() const override { return m_dut == Dut::File ? m_fileHasReverse : m_twoPort; }

private:
    const bool m_twoPort;
    bool m_open = false;
    int m_dropAfter = -1;  // sweeps before a simulated cable pull (-1 = never)
    int m_sweepCount = 0;
    bool m_dropped = false;
    Dut m_dut = Dut::Antenna;
    int m_average = 1;
    int m_ifbw = 8000;   // Hz: the default of a 16 kHz-max nanoVNA-H
    bool m_roundHz = false;   // test hook: round start/step to whole Hz like LiteVNA
    QVector<SweepPoint> m_fileData;
    bool m_fileHasReverse = false;
    qint64 m_clock = 0;
    DeviceInfo m_info;
};
