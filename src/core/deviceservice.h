#pragma once
// Device I/O service: owns the VNA driver **inside a worker thread** so a blocking sweep can never
// freeze the UI (QSerialPort is thread-affine, so the driver has to be created and used there).
//
// The UI talks to it in two ways:
//  * blocking helpers (open/close/sweep/screenshot/...) that hop to the worker thread and wait —
//    used by one-shot actions where the caller needs the result;
//  * requestSweep(), which runs in the worker and reports through sweepPartial()/sweepFinished(),
//    used by the continuous sweep so the UI keeps painting while the transfer runs.
#include "sweep.h"
#include "vna.h"
#include <QObject>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QElapsedTimer>
#include <QVector>
#include <atomic>
#include <cstdio>
#include <memory>
#include <optional>
#include <utility>

class QThread;

// Everything the driver needs for one sweep (built from the Stimulus panel).
struct SweepRequest {
    double startHz = 0.0;
    double stopHz = 0.0;
    int points = 101;
    int mode = 0;   // 0 = linear, 1 = logarithmic, 2 = CW (zero span), 3 = custom segments
    int avg = 1;    // software averaging passes
    int discard = 0; // discard this many samples farthest from the mean per point
    double cwHz = 0.0;
    // mode 3 / segmented sweep: sorted by the planner; startHz/stopHz/points are derived from this.
    QVector<SweepSegment> segments;
    // Continuous display may reuse a running configuration, never samples from different passes.
    bool continuous = false;
    // Calibration captures must see the device's uncalibrated data even when "use the device's own
    // calibration" is switched on for the display.
    bool rawData = false;
    // Snapshot the requested source when queuing a UI sweep. Other callers can
    // retain the existing service default; raw calibration captures override it.
    std::optional<bool> deviceCal;
};

class DeviceService : public QObject {
    Q_OBJECT
public:
    explicit DeviceService(QObject *parent = nullptr);
    ~DeviceService() override;

    // --- state, safe to read from the UI thread (cached copies) ---
    bool isOpen() const { return m_open.load(); }
    DeviceInfo info() const { QMutexLocker lock(&m_stateLock); return m_info; }
    QString serial() const { QMutexLocker lock(&m_stateLock); return m_serial; }
    DeviceStats stats() const { QMutexLocker lock(&m_stateLock); return m_stats; }
    bool isSimulator() const { return m_simulator; }
    bool isTwoPortDemo() const { return m_simulator && m_twoPortDemo; }
    bool isLiteVna() const { return m_lite; }
    bool isLibreVna() const { return m_open && m_libre; }
    VnaKind kind() const { return static_cast<VnaKind>(m_kind.load()); }
    bool supportsReverseParameters() const { return m_reverse; }
    double outputPowerDbm() const { return m_powerDbm.load(); }
    double temperatureC() const { return m_temperatureC.load(); }
    // A LiteVNA that is running its serial bootloader (identify: fwMajor 0xff, maxPoints 0).
    bool isBootloader() const;
    // (device, host) protocol revisions of a connected LibreVNA this build cannot drive. The
    // session stays up so the firmware updater can reach the device; sweeping is refused.
    std::optional<std::pair<quint16, quint16>> protocolMismatch() const;
    // True from the moment a firmware upload is requested until it finished (or failed).
    bool isFlashing() const { return m_flashing.load(); }

    // --- blocking helpers (safe from any thread) ---
    bool open(const QString &port, QString *error);
    bool openSimulator(int dut, QString *error);
    void close();
    QVector<SweepPoint> sweep(const SweepRequest &req, QString *error);    void setAverage(int n);
    void setIfBandwidth(int hz);
    bool supportsAveraging();
    QVector<int> ifBandwidthChoices();
    int ifBandwidth();
    void pause();
    void resume();
    double readVbat();
    bool screenshot(Screenshot *out, QString *error);
    bool setClock(qint64 unixSeconds, QString *error);
    void setDeviceCal(bool on);
    // True when the connected device can return data calibrated by its own firmware
    // (LiteVNA DATA_MODE 3, nanoVNA masked scan).
    bool supportsDeviceCal();
    // Worker thread: force the device's data source to the wanted mode before a sweep.
    void applyDeviceCalMode(bool want);
    void releaseDevice();  // hand the device back to its own screen/sweeps (after leaving continuous)
    void setPower(int lf, int hf);
    void setPowerLevel(int level);   // nanoVNA: single level 0..3, 255 = firmware automatic
    void setLibrePowerDbm(double dbm);
    void setChannels(int mode);
    void setSimDut(int dut);
    int simDut() const;   // current simulator DUT, -1 when no simulator is open
    void setSimFileData(const QVector<SweepPoint> &data, bool reverseAvailable = false);
    // Flash an image through the connected device's updater on the worker thread.
    void requestFlash(const QByteArray &image);

    // --- asynchronous sweep (worker thread; keeps the UI responsive) ---
    void requestSweep(const SweepRequest &req);
    quint64 reserveSweepId();
    quint64 requestSweep(const SweepRequest &req, quint64 id);

    // --- asynchronous connection control (never blocks the UI thread) ---
    // A blocking close()/open() from the UI freezes the whole window for as long as the worker is
    // busy (a lost device can hold it for several seconds of serial timeouts, which is what made
    // "Disconnect" look like a hang). These queue the work and report back through the signals.
    void requestClose();
    void requestOpen(const QStringList &ports);   // tries each port, reports the first that answers
    void requestOpenSimulator(int dut, bool twoPort = false);           // built-in simulator (no serial port involved)
    // Capture the device screen in the worker and report through screenshotReady(). Never blocks
    // the caller: a capture can spend several serial timeouts (pause + echo + pixels + resume) and
    // waits behind whatever sweep is in flight.
    void requestScreenshot();

    // Stop the worker thread (waits for the current operation). Call once, from the owner.
    void shutdown();

signals:
    void sweepFinished(quint64 id, const QVector<SweepPoint> &points, const QString &error);
    void sweepPartial(quint64 id, const QVector<SweepPoint> &points);
    // The cable was pulled / the device disappeared: the UI must fall back to "disconnected".
    void deviceLost(const QString &reason, const QString &port, bool simulated);
    void deviceRestarting(const QString &port);
    void flashProgress(int percent);
    void flashFinished(bool ok, const QString &error);
    // Result of requestClose()/requestOpen().
    void closed();
    void opened(bool ok, const QString &port, const QString &error);
    // Result of requestScreenshot(): the worker captures, the UI shows it when it arrives. A
    // screenshot round-trip is several serial timeouts long in the worst case (a device in another
    // screenshot format answers with a whole file), which is why it must never block the UI thread.
    void screenshotReady(const Screenshot &shot, const QString &error);

private:
    // Run `fn` on the worker thread and wait for its result (直接调用 when already there).
    template <typename Fn>
    decltype(auto) blocking(Fn &&fn)
    {
        using R = decltype(fn());
        if (m_shutdown) {
            if constexpr (std::is_void_v<R>) return;
            else return R{};
        }
        if (QThread::currentThread() == thread())
            return fn();
        // ZEENKOVNA_LOG_TIMING=1 reports waits long enough to be felt: they freeze the whole window
        // while the worker is inside a sweep.
        const bool timed = qEnvironmentVariableIsSet("ZEENKOVNA_LOG_TIMING");
        QElapsedTimer timer;
        if (timed)
            timer.start();
        auto report = [&timer, timed] {
            if (timed && timer.elapsed() > 100)
                std::fprintf(stderr, "TIMING blocking wait: %lld ms\n",
                             static_cast<long long>(timer.elapsed()));
        };
        if constexpr (std::is_void_v<R>) {
            QMetaObject::invokeMethod(this, [&] { fn(); }, Qt::BlockingQueuedConnection);
            report();
        } else {
            R result{};
            QMetaObject::invokeMethod(this, [&] { result = fn(); }, Qt::BlockingQueuedConnection);
            report();
            return result;
        }
    }

    std::atomic<quint64> m_nextSweepId{0};
    std::atomic<quint64> m_activeSweepId{0};
    QVector<SweepPoint> sweepImpl(const SweepRequest &req, QString *error, quint64 sweepId = 0);
    void refreshStats();                                                    // worker thread
    // Closes the driver and reports a lost link (worker thread). Returns true when it fired.
    // `force` skips the linkLost() check (used when sweeps keep failing: the OS can still list a
    // COM port that no longer answers).
    bool checkLink(bool force = false, bool expectedRestart = false);

    QThread *m_thread = nullptr;
    std::unique_ptr<VnaDevice> m_device;  // created/used in the worker thread only
    std::atomic_bool m_simulator{false};
    std::atomic_bool m_lite{false};
    std::atomic_bool m_libre{false};
    std::atomic_bool m_reverse{false};
    std::atomic_bool m_twoPortDemo{false};
    std::atomic_int m_kind{int(VnaKind::Unknown)};
    std::atomic<double> m_powerDbm{-10.0};
    std::atomic<double> m_temperatureC{-1000.0};
    std::atomic_bool m_open{false};
    std::atomic_bool m_shutdown{false};
    std::atomic_bool m_flashing{false};
    std::atomic_bool m_deviceCalCapable{false};   // device can return data calibrated by its own firmware
    std::atomic_bool m_deviceCalWanted{false};     // what the app expects the device to send
    std::atomic_bool m_deviceCalApplied{false};    // what the device was last told
    std::atomic_bool m_deviceCalAppliedValid{false};   // false after open/close: re-apply on next sweep
    std::atomic_int m_ifbw{0};        // cached, so the device panel never blocks on the worker
    std::atomic_bool m_averaging{false};
    QVector<int> m_ifbwChoices;       // guarded by m_stateLock
    DeviceInfo m_info;
    QString m_serial;
    QString m_port;  // the COM port this device was opened on (for auto-reconnect)
    DeviceStats m_stats;
    mutable QMutex m_stateLock;  // guards m_info / m_serial / m_stats across the thread boundary
    int m_deadSweeps = 0;  // consecutive sweeps that returned nothing / failed (worker thread)
};
