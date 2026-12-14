#pragma once
// Common VNA device interface + port auto-detection.
#include "sweep.h"
#include <functional>
#include <memory>
#include <QByteArray>
#include <QString>

// A device sweep is a blocking transfer on the calling (UI) thread. While sweeping continuously the
// UI installs this hook so the driver can let paint/menu events through between transfer chunks
// instead of freezing for the whole transfer. Empty when not sweeping continuously.
extern std::function<void()> g_sweepYield;

enum class VnaKind { Unknown, NanoVNA, LiteVNA, LibreVNA, Simulator };

// Device screen capture (RGB888, width*height*3 bytes).
struct Screenshot {
    int width = 0;
    int height = 0;
    QByteArray rgb;
};
// Sent across threads by DeviceService::screenshotReady(), so the UI never captures on its thread.
Q_DECLARE_METATYPE(Screenshot)

// Link-level counters the Device panel shows (WebVNA DevicePanel "Records"/"Last sweep").
struct DeviceStats {
    qint64 records = 0;      // sweep records read from the device
    qint64 badChecksum = 0;  // records dropped because of a bad/zero FIFO checksum
    double lastSweepMs = 0;  // wall time of the last sweep
};

class VnaDevice {
public:
    virtual ~VnaDevice() = default;
    VnaKind kind() const { return m_kind; }

    virtual bool open(const QString &port, QString *error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual const DeviceInfo &info() const = 0;
    virtual int maxSweepPoints() const { return info().maxPoints; }
    virtual QVector<SweepPoint> sweep(double startHz, double stopHz, int points, QString *error) = 0;
    virtual void setAverage(int n) = 0;  // LiteVNA 1..80; nanoVNA no-op
    virtual bool supportsAveraging() const { return true; }
    virtual bool supportsReverseParameters() const { return false; }
    virtual bool hasBattery() const { return true; }
    virtual bool isLibreVna() const { return kind() == VnaKind::LibreVNA; }
    // IF bandwidth (nanoVNA-H/H4 text protocol). Empty list = the device has no such control.
    virtual QVector<int> ifBandwidthChoices() const { return {}; }  // Hz
    virtual int ifBandwidth() const { return 0; }                   // Hz, 0 = unknown
    virtual void setIfBandwidth(int hz) { Q_UNUSED(hz); }
    virtual void pause() = 0;    virtual void resume() = 0;
    // Take the device over for a sweep. Devices that can be left free-running override this
    // with a no-op so a continuous display does not restart the hardware on every pass.
    virtual void ensureActive() { pause(); }
    // True while the host runs the continuous display loop. A driver may then keep the hardware
    // free-running and carry a sample over between passes; a one-off capture must not.
    virtual void setStreaming(bool on) { Q_UNUSED(on); }
    virtual double readVbat() = 0;
    virtual bool screenshot(Screenshot *shot, QString *error)
    {
        Q_UNUSED(shot);
        if (error)
            *error = QStringLiteral("Screenshot not supported by this device.");
        return false;
    }
    virtual bool setClock(qint64 unixSeconds, QString *error)
    {
        Q_UNUSED(unixSeconds);
        if (error)
            *error = QStringLiteral("Clock not supported by this device.");
        return false;
    }
    // Board serial number ("xxxxxxxx-xxxxxxxx-xxxxxxxx"); empty when the device has none.
    virtual QString readSerial() { return QString(); }
    virtual const DeviceStats &stats() const { return m_stats; }
    // The cable was pulled / the device vanished: the link is dead and the UI must disconnect.
    virtual bool linkLost() { return false; }

    // Worker-thread callbacks for progressive display. Check readiness before building a snapshot.
    using PartialSink = std::function<void(const QVector<SweepPoint> &)>;
    using PartialReady = std::function<bool(int)>;
    void setPartialSink(PartialSink sink, PartialReady ready = {})
    {
        m_partial = std::move(sink);
        m_partialReady = std::move(ready);
    }

    void setSweepCancellation(std::function<bool()> cancelled) { m_sweepCancelled = std::move(cancelled); }

protected:
    bool wantsPartial(int count) const { return m_partial && (!m_partialReady || m_partialReady(count)); }
    bool sweepCancelled() const { return m_sweepCancelled && m_sweepCancelled(); }

private:
    PartialReady m_partialReady;
    std::function<bool()> m_sweepCancelled;

protected:
    VnaKind m_kind = VnaKind::Unknown;
    DeviceStats m_stats;
    PartialSink m_partial;  // installed by the UI; empty when nothing wants partial sweeps
};

// Open the port, probe the protocol and return the matching, identified driver.
std::unique_ptr<VnaDevice> openVna(const QString &port, QString *error);
