#include "litevna.h"
#include "imaging.h"
#include "log.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <cmath>
#include <limits>

// Build a byte command from a list of byte values (avoids QByteArray braced-init ambiguity).
static QByteArray bytes(std::initializer_list<int> v)
{
    QByteArray out;
    out.reserve(int(v.size()));
    for (int b : v)
        out.append(char(b));
    return out;
}

static DeviceInfo identify(int variant, int hardware, int fwMajor)
{
    DeviceInfo d;
    d.variant = variant;
    d.hardware = hardware;
    d.minHz = 10e3;
    d.binary = true;
    if (variant != 2) {
        d.model = QStringLiteral("Unknown device (variant %1)").arg(variant);
        d.maxPoints = 1024;
        d.maxHz = 3e9;
        return d;
    }
    if (fwMajor == 0xff) {
        d.model = QStringLiteral("LiteVNA in DFU/bootloader mode");
        d.maxPoints = 0;
        d.maxHz = 0;
        return d;
    }
    if (hardware == 2 && fwMajor == 2) {
        d.model = QStringLiteral("LiteVNA");
        d.maxPoints = 65535;
        d.maxHz = 9e9;
        return d;
    }
    switch (hardware) {
    case 2: d.model = QStringLiteral("NanoVNA V2.2"); d.maxPoints = 1024; d.maxHz = 3e9; break;
    case 3: d.model = QStringLiteral("NanoVNA V2 Plus"); d.maxPoints = 1024; d.maxHz = 3e9; break;
    case 4: d.model = QStringLiteral("NanoVNA V2 Plus4"); d.maxPoints = 65535; d.maxHz = 4.4e9; break;
    default: d.model = QStringLiteral("NanoVNA V2 (hw rev %1)").arg(hardware); d.maxPoints = 1024; d.maxHz = 3e9; break;
    }
    return d;
}

void LiteVna::reset()
{
    m_link.send(QByteArray(8, '\0'));  // 8× NOP
}

void LiteVna::cmd(const QByteArray &bytes, QString *error)
{
    const quint8 op = quint8(bytes[0]);
    if (op == Op::WRITEFIFO || (op >= Op::WRITE && op <= Op::WRITE8 && isForbiddenWrite(quint8(bytes[1]), op, quint8(bytes[2])))) {
        if (error)
            *error = QStringLiteral("Refusing to write protected register 0x%1.").arg(quint8(bytes[1]), 0, 16);
        return;
    }
    m_link.send(bytes);
}

bool LiteVna::open(const QString &port, QString *error)
{
    if (!m_link.open(port, error))
        return false;

    auto fail = [&](const QString &reason) {
        if (error)
            *error = reason;
        m_link.close();
        return false;
    };
    reset();
    m_link.send(QByteArray(1, char(Op::INDICATE)));
    QString readError;
    const QByteArray r = m_link.readBytes(1, 1500, &readError);
    if (!readError.isEmpty())
        return fail(readError);
    if (r.size() != 1 || quint8(r[0]) != 0x32)
        return fail(QStringLiteral("Unexpected reply to INDICATE. Is this a LiteVNA / NanoVNA V2?"));

    auto checkedRead1 = [&](quint8 addr, int *value) {
        readError.clear();
        *value = read1(addr, &readError);
        return readError.isEmpty();
    };
    int variant = 0, protocol = 0, hardware = 0, fwMajor = 0, fwMinor = 0;
    if (!checkedRead1(Reg::VARIANT, &variant) || !checkedRead1(Reg::PROTOCOL, &protocol)
        || !checkedRead1(Reg::HW_REV, &hardware) || !checkedRead1(Reg::FW_MAJOR, &fwMajor)
        || !checkedRead1(Reg::FW_MINOR, &fwMinor))
        return fail(readError);

    m_info = identify(variant, hardware, fwMajor);
    m_info.sweepMaxHz = std::min(6.3e9, m_info.maxHz);  // WebVNA: rated width below the harmonic range
    m_info.fwMajor = fwMajor;
    m_info.fwMinor = fwMinor;
    m_info.protocol = protocol;
    m_kind = VnaKind::LiteVNA;
    m_firstSweep = true;
    m_exited = false;
    logLine(LogLevel::Info, QStringLiteral("LiteVNA: %1 (variant %2, hw %3, fw %4.%5, protocol %6)")
                                .arg(m_info.model).arg(variant).arg(hardware).arg(fwMajor).arg(fwMinor).arg(protocol));
    return true;
}

quint8 LiteVna::read1(quint8 addr, QString *error)
{
    m_link.flush();
    m_link.send(bytes({Op::READ, addr}));
    const QByteArray b = m_link.readBytes(1, 2000, error);
    return b.isEmpty() ? 0 : quint8(b[0]);
}

quint16 LiteVna::read2(quint8 addr, QString *error)
{
    m_link.flush();
    m_link.send(bytes({Op::READ2, addr}));
    const QByteArray b = m_link.readBytes(2, 2000, error);
    return b.size() < 2 ? 0 : quint16(quint8(b[0]) | (quint8(b[1]) << 8));
}

quint32 LiteVna::read4(quint8 addr, QString *error)
{
    m_link.flush();
    m_link.send(bytes({Op::READ4, addr}));
    const QByteArray b = m_link.readBytes(4, 2000, error);
    return b.size() < 4 ? 0 : quint32(quint8(b[0]) | (quint8(b[1]) << 8) | (quint8(b[2]) << 16) | (quint8(b[3]) << 24));
}

void LiteVna::write1(quint8 addr, quint8 v, QString *error)
{
    cmd(bytes({Op::WRITE, addr, v}), error);
}

void LiteVna::write2(quint8 addr, quint16 v, QString *error)
{
    cmd(bytes({Op::WRITE2, addr}) + leValue(v, 2), error);
}

void LiteVna::write4(quint8 addr, quint32 v, QString *error)
{
    cmd(bytes({Op::WRITE4, addr}) + leValue(v, 4), error);
}

void LiteVna::write8(quint8 addr, quint64 v, QString *error)
{
    cmd(bytes({Op::WRITE8, addr}) + leValue(v, 8), error);
}

void LiteVna::setAverage(int n)
{
    m_average = std::clamp(n, 1, 80);
    write1(Reg::AVERAGE, quint8(m_average));
}

void LiteVna::setPower(int lf, int hf)
{
    write1(Reg::POWER_LF, quint8(lf));
    write1(Reg::POWER_HF, quint8(hf));
}

void LiteVna::setChannels(int mode)
{
    write1(Reg::CHANNELS, quint8(mode));
}

double LiteVna::readVbat()
{
    return read2(Reg::VBAT_MV) / 1000.0;
}

bool LiteVna::setClock(qint64 unixSeconds, QString *error)
{
    if (!m_link.isOpen()) {
        if (error)
            *error = QStringLiteral("Device is not open.");
        return false;
    }
    write4(Reg::UNIX_TIME, quint32(quint64(unixSeconds) & 0xffffffffu), error);
    return error ? error->isEmpty() : true;
}

QString LiteVna::readSerial()
{
    const quint32 w0 = read4(Reg::SERIAL);
    const quint32 w1 = read4(Reg::SERIAL + 4);
    const quint32 w2 = read4(Reg::SERIAL + 8);
    if (w0 == 0 && w1 == 0 && w2 == 0)
        return QString();
    return QStringLiteral("%1-%2-%3")
        .arg(w0, 8, 16, QLatin1Char('0'))
        .arg(w1, 8, 16, QLatin1Char('0'))
        .arg(w2, 8, 16, QLatin1Char('0'));
}

void LiteVna::setDeviceCal(bool on)
{
    m_dataMode = quint8(on ? DATA_MODE_DEVICE_CAL : DATA_MODE_USB);
    write1(Reg::DATA_MODE, m_dataMode);
}

// WebVNA exitUsbMode(): a reset, then DATA_MODE=2 hands the device back to its own firmware, so its
// screen shows its own sweeps again instead of a frozen USB-driven state.
void LiteVna::resume()
{
    if (!m_link.isOpen() || m_exited)
        return;
    reset();
    write1(Reg::DATA_MODE, quint8(DATA_MODE_EXIT));
    m_exited = true;
}

// WebVNA enterUsbMode(): re-arm the device before the host drives it again (reset + INDICATE must
// answer '2'), then restore the data mode that exitUsbMode() dropped. Cheap no-op when the device
// is already ours, so continuous sweeps don't pay for it.
void LiteVna::pause()
{
    if (!m_link.isOpen() || !m_exited)
        return;
    reset();
    QThread::msleep(5);
    m_link.flush();
    m_link.send(QByteArray(1, char(Op::INDICATE)));
    const QByteArray r = m_link.readBytes(1, 1500);
    if (r.size() != 1 || quint8(r[0]) != 0x32)
        return;  // leave m_exited set: the next sweep tries again
    m_exited = false;
    write1(Reg::DATA_MODE, m_dataMode);
}

bool LiteVna::screenshot(Screenshot *shot, QString *error)
{
    if (!m_link.isOpen()) {
        if (error)
            *error = QStringLiteral("Device is not open.");
        return false;
    }
    reset();                        // 8× NOP: back to a known state
    QThread::msleep(50);
    m_link.flush();                 // drop queued sweep records, the reply must start clean
    write1(Reg::CAPTURE, 0, error);

    const QByteArray h = m_link.readBytes(5, 15000, error);
    if (h.size() < 5) {
        if (error && error->isEmpty())
            *error = QStringLiteral("No reply to the screenshot request.");
        return false;
    }
    const int width = quint8(h[0]) | (quint8(h[1]) << 8);
    const int height = quint8(h[2]) | (quint8(h[3]) << 8);
    const int bpp = quint8(h[4]);
    if (bpp != 16) {
        if (error)
            *error = QStringLiteral("Unsupported screenshot pixel format: %1 bits").arg(bpp);
        return false;
    }
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        if (error)
            *error = QStringLiteral("Unexpected screenshot size %1×%2").arg(width).arg(height);
        return false;
    }
    const int pixels = width * height;
    const QByteArray px = m_link.readBytes(pixels * 2, 15000, error);
    if (px.size() < pixels * 2) {
        if (error && error->isEmpty())
            *error = QStringLiteral("Screenshot incomplete: received %1 of %2 bytes").arg(px.size()).arg(pixels * 2);
        return false;
    }
    shot->width = width;
    shot->height = height;
    shot->rgb = rgb565beToRgb888(px, pixels);
    return true;
}

// Zero span (CW): start == stop. The LiteVNA then emits a single FIFO record per sweep, so the
// plot is built from `n` consecutive single-point measurements — the level at one frequency over
// time, which is what a real VNA shows in zero span. (Asking for a 1 Hz step instead made the
// firmware repeat one record index, and the transfer stalled after two points.)
// Serial bootloader flashing, ported from WebVNA's src/lib/flash.ts:
//   WRITE4 0xE0 = 0x08004000 (flash start address), then 252-byte WRITEFIFO 0xE4 chunks followed by
//   0x0d, each acknowledged with '2', and finally WRITE 0xEF = 0x5E to reboot into the new image.
bool LiteVna::flashFirmware(const QByteArray &image, const std::function<void(int)> &progress,
                            QString *error)
{
    if (m_info.maxPoints != 0) {
        if (error)
            *error = QStringLiteral("The device is not in bootloader mode.");
        return false;
    }
    if (image.isEmpty()) {
        if (error)
            *error = QStringLiteral("The firmware file is empty.");
        return false;
    }
    m_link.flush();
    m_link.send(QByteArray::fromHex("22e000400008"));   // WRITE4 0xE0 = 0x08004000

    constexpr int kChunk = 252;
    for (int off = 0; off < image.size(); off += kChunk) {
        const QByteArray part = image.mid(off, kChunk);
        QByteArray cmd;
        cmd.append(char(0x28));                          // WRITEFIFO
        cmd.append(char(0xE4));
        cmd.append(char(part.size()));
        cmd.append(part);
        cmd.append(char(0x0D));
        m_link.send(cmd);
        const QByteArray ack = m_link.readBytes(1, 3000, error);
        if (ack.size() != 1 || quint8(ack.at(0)) != 0x32) {
            if (error)
                *error = QStringLiteral("The bootloader rejected the chunk at offset %1 (got 0x%2).")
                             .arg(off)
                             .arg(ack.isEmpty() ? QStringLiteral("none")
                                                : QString::number(quint8(ack.at(0)), 16));
            return false;
        }
        if (progress)
            progress(int(100 * (off + part.size()) / image.size()));
    }
    m_link.send(QByteArray::fromHex("20ef5e"));          // WRITE 0xEF = 0x5E -> reboot
    return true;
}

QVector<SweepPoint> LiteVna::sweepZeroSpan(qint64 startHz, int n, QString *error)
{
    QElapsedTimer timer;
    timer.start();
    reset();
    if (m_firstSweep) {
        m_firstSweep = false;
        QThread::msleep(20);
    }
    write8(Reg::SWEEP_START, quint64(startHz), error);
    write8(Reg::SWEEP_STEP, 0, error);
    write2(Reg::SWEEP_POINTS, 1, error);
    write2(Reg::VALUES_PER_FREQ, 1, error);
    write1(Reg::VALUES_FIFO, 0, error);
    QThread::msleep(2);
    m_link.flush();

    QVector<SweepPoint> out;
    out.reserve(n);
    int stall = 0;
    while (out.size() < n) {
        if (sweepCancelled()) {
            if (error)
                *error = QStringLiteral("Sweep cancelled.");
            return {};
        }
        const int want = std::min<int>(8, n - int(out.size()));
        m_link.send(bytes({Op::READFIFO, Reg::VALUES_FIFO, want}));
        const QByteArray d = m_link.readBytes(want * 32, stall > 0 ? 400 : 2000, error);
        int fresh = 0;
        for (int k = 0; k < want; ++k) {
            const int off = k * 32;
            if (off + 32 > d.size())
                break;
            const quint8 *rec = reinterpret_cast<const quint8 *>(d.constData()) + off;
            ++m_stats.records;
            // A checksum of 0 is a valid value: only a mismatch means a torn/empty record.
            if (fifoChecksum(rec) != rec[31]) {
                ++m_stats.badChecksum;
                continue;
            }
            const auto i32 = [](const quint8 *p) {
                return double(qint32(quint32(quint8(p[0]) | (quint8(p[1]) << 8) | (quint8(p[2]) << 16)
                                           | (quint8(p[3]) << 24))));
            };
            const Complex fwd(i32(rec), i32(rec + 4));
            if (!(std::hypot(fwd.real(), fwd.imag()) > 0)) {
                ++m_stats.badChecksum;
                continue;
            }
            const Complex r0(i32(rec + 8), i32(rec + 12));
            const Complex r1(i32(rec + 16), i32(rec + 20));
            SweepPoint p;
            p.freqHz = double(startHz);
            p.s11 = r0 / fwd;
            p.s21 = r1 / fwd;
            out.append(p);
            ++fresh;
        }
        if (fresh == 0) {
            if (m_link.linkLost()) {
                if (error)
                    *error = QStringLiteral("device disappeared (cable unplugged?)");
                return {};
            }
            if (++stall >= 4)
                break;
        } else {
            stall = 0;
        }
        if (fresh > 0 && out.size() < n && wantsPartial(int(out.size())))
            m_partial(out);
        if (g_sweepYield)
            g_sweepYield();
    }
    m_stats.lastSweepMs = double(timer.elapsed());
    return out;
}

bool LiteVna::validateSweep(double startHz, double stopHz, int points, QString *error) const
{
    if (!std::isfinite(startHz) || !std::isfinite(stopHz) || startHz < 0 || stopHz < startHz
        || stopHz >= double(std::numeric_limits<qint64>::max())) {
        if (error)
            *error = QStringLiteral("Invalid LiteVNA sweep range.");
        return false;
    }
    const qint64 span = std::llround(stopHz) - std::llround(startHz);
    const int n = std::clamp(points, 2, std::max(2, m_info.maxPoints));
    if (startHz == stopHz || (span > 0 && std::llround(double(span) / (n - 1)) > 0))
        return true;
    if (error)
        *error = QStringLiteral("Sweep span is too narrow for this point count on LiteVNA.");
    return false;
}

QVector<SweepPoint> LiteVna::sweep(double startHz, double stopHz, int points, QString *error)
{
    if (!validateSweep(startHz, stopHz, points, error))
        return {};
    QElapsedTimer timer;
    timer.start();
    const int maxPoints = std::max(2, m_info.maxPoints);
    const int n = std::clamp(points, 2, maxPoints);
    const qint64 start = qint64(std::llround(startHz));
    const qint64 step = std::llround(double(std::llround(stopHz) - start) / (n - 1));

    if (qint64(std::llround(stopHz)) == start)
        return sweepZeroSpan(start, n, error);
    reset();
    if (m_firstSweep) {
        // Only the first sweep after opening needs the extra settle: the reset can otherwise drop
        // the first FIFO record. In continuous mode the 20 ms would cost every single sweep.
        m_firstSweep = false;
        QThread::msleep(20);
    }
    write8(Reg::SWEEP_START, quint64(start), error);
    write8(Reg::SWEEP_STEP, quint64(step), error);
    write2(Reg::SWEEP_POINTS, quint16(n), error);
    write2(Reg::VALUES_PER_FREQ, 1, error);

    // Complex S11/S21 per index, computed as soon as a record arrives. Repaired points interpolate
    // these instead of the raw forward/reflected channels: dividing two independently interpolated
    // channels can land outside the neighbouring points, which is what made a repaired point show
    // up as a single-point notch.
    QVector<Complex> s11v(n, Complex(0, 0)), s21v(n, Complex(0, 0));
    QVector<quint8> have(n, 0);
    int got = 0, reads = 0, stall = 0, firstIdx = -1, dups = 0;
    int badRecords = 0, zeroRecords = 0, staleDropped = 0;
    const int chunk = 16;
    const int perPoint = 40 * std::max(1, m_average);

    // Clear the device FIFO first, then drop whatever it had already pushed towards us (a record
    // produced just before the clear otherwise arrives as part of the first chunk and fails the
    // checksum, which cost the first frequency point: "the head of the trace twitches when the
    // sweep ends" was that hole being interpolated).
    write1(Reg::VALUES_FIFO, 0, error);
    QThread::msleep(2);
    m_link.flush();

    // Timing profile of a slow sweep: "points/ms" after each chunk shows whether the transfer is
    // limited by the device's own point rate (LF settles slower) or by the host's reads.
    QElapsedTimer prof;
    prof.start();
    QString profile;

    while (got < n) {
        if (sweepCancelled()) {
            if (error)
                *error = QStringLiteral("Sweep cancelled.");
            return {};
        }
        if (++reads > int(std::ceil(double(n) / chunk)) * 4 + 4)
            break;  // a few records were lost; interpolate the holes below
        const int cnt = std::min(chunk, n - got);
        const int gotBefore = got;
        m_link.send(bytes({Op::READFIFO, Reg::VALUES_FIFO, cnt}));
        // Once a chunk came back with nothing new the link is silent: retry with a short timeout so a
        // pulled cable is noticed in a few hundred ms instead of waiting out the full budget.
        const int readTimeout = stall > 0 ? 400 : (2000 + cnt * perPoint);
        const QByteArray d = m_link.readBytes(cnt * 32, readTimeout, error);
        for (int k = 0; k < cnt; ++k) {
            const int off = k * 32;
            if (off + 32 > d.size())
                break;
            const quint8 *rec = reinterpret_cast<const quint8 *>(d.constData()) + off;
            ++m_stats.records;
            // A checksum byte of 0 is a perfectly valid value (1 record in 256): rejecting it threw
            // away a real measurement, which then came back as an interpolated point - the
            // single-point notch the user saw while WebVNA (which accepts it) looked clean. Only a
            // *mismatch* means a torn or empty record.
            if (fifoChecksum(rec) != rec[31]) {
                ++badRecords;    // torn or empty: payload and checksum disagree
                ++m_stats.badChecksum;
                continue;
            }
            if (rec[31] == 0)
                ++zeroRecords;   // informational: a valid record whose checksum happens to be 0
            const int fi = int(quint8(rec[24]) | (quint8(rec[25]) << 8));
            if (fi < 0 || fi >= n)
                continue;
            // The device serves records in index order from a ring buffer, so a record whose index
            // is far ahead of the points received so far cannot belong to this sweep: it is a leftover
            // from the previous one (or the tail of a record the host already got past). Accepting it
            // would plant a value from another sweep into this trace - the "random abnormal points".
            // This used to be checked only during the first eight points, which let such records in
            // later. The margin keeps a normal pipeline of one or two chunks from being dropped.
            if (fi > got + 4 * chunk) {
                ++staleDropped;
                continue;
            }
            if (!have[fi]) {
                const auto i32 = [](const quint8 *p) {
                    return double(qint32(quint32(quint8(p[0]) | (quint8(p[1]) << 8) | (quint8(p[2]) << 16)
                                               | (quint8(p[3]) << 24))));
                };
                const Complex fwd(i32(rec), i32(rec + 4));
                const double fw = std::hypot(fwd.real(), fwd.imag());
                if (!(fw > 0)) {
                    // A record whose forward channel is zero would divide into inf: leave the slot
                    // empty so it is repaired like any other lost point.
                    ++badRecords;
                    continue;
                }
                ++got;
                have[fi] = 1;
                if (firstIdx < 0)
                    firstIdx = fi;  // where the stream really started (0 = clean start)
                s11v[fi] = Complex(i32(rec + 8), i32(rec + 12)) / fwd;
                s21v[fi] = Complex(i32(rec + 16), i32(rec + 20)) / fwd;
            } else {
                // Keep the first record of a frequency point: the LiteVNA sometimes repeats a low
                // index at the very end of a sweep with a different value, which made the head of
                // the trace jump once the sweep finished.
                ++dups;
            }
        }
        if (profile.size() < 512 && prof.elapsed() > 150)
            profile += QStringLiteral("%1/%2 ").arg(got).arg(prof.elapsed());
        // If the device has nothing new for several reads in a row it may just be slow to refill its
        // FIFO (the LiteVNA serves records from a small ring buffer, and a read can return records
        // that were already taken). WebVNA keeps asking until its read cap in exactly this case, so
        // do the same: giving up after four empty reads threw away the rest of the sweep and left
        // long interpolated stretches in the trace. A pulled cable is still noticed here through
        // linkLost(), and the read cap below ends a device that really has nothing more to give.
        if (got == gotBefore) {
            const bool lost = m_link.linkLost();
            if (lost) {
                if (error)
                    *error = QStringLiteral("device disappeared (cable unplugged?)");
                return {};
            }
            ++stall;
            // Still bounded: a device that answers nothing at all must not hold the worker thread
            // for the whole read cap (each stalled read uses the short 400 ms timeout).
            if (stall >= 12)
                break;
        } else {
            stall = 0;
        }
        // Let the UI draw what has arrived so far (WebVNA publishes onPartial after each chunk);
        // the chart then follows the sweep instead of freezing until the last point.
        if (got > gotBefore && got < n && wantsPartial(got)) {
            QVector<SweepPoint> partial;
            partial.reserve(got);
            for (int i = 0; i < n; ++i) {
                if (!have[i])
                    continue;
                SweepPoint p;
                p.freqHz = double(start) + i * step;
                p.s11 = s11v[i];
                p.s21 = s21v[i];
                partial.append(p);
            }
            m_partial(partial);
        }
        // Let the UI paint/repaint between transfer chunks (installed only while continuous).
        if (g_sweepYield)
            g_sweepYield();
    }

    // One compact line per slow sweep (at most every 10 s) so the transfer profile can be checked
    // on real hardware without drowning the log.
    if (!profile.isEmpty()) {
        static qint64 lastProfileMs = 0;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastProfileMs > 10000) {
            lastProfileMs = now;
            logLine(LogLevel::Info, QStringLiteral("LiteVNA sweep: %1 points in %2 ms, first idx %3, repeats %4 (points/ms: %5)")
                                        .arg(got).arg(prof.elapsed()).arg(firstIdx).arg(dups).arg(profile.trimmed()));
        }
    }

    // A dropped/bad-checksum record leaves a hole in the frequency series; fill it by
    // interpolating (or copying) the nearest valid neighbours, so the sweep always returns the
    // requested number of points instead of failing with "100 of 101".
    int filled = 0;
    QString filledIdx;
    for (int i = 0; i < n; ++i) {
        if (have[i])
            continue;
        if (filledIdx.size() < 80)
            filledIdx += QStringLiteral("%1 ").arg(i);
        int lo = i - 1, hi = i + 1;
        while (lo >= 0 && !have[lo]) --lo;
        while (hi < n && !have[hi]) ++hi;
        if (lo >= 0 && hi < n) {
            const double t = double(i - lo) / double(hi - lo);
            s11v[i] = s11v[lo] + (s11v[hi] - s11v[lo]) * t;
            s21v[i] = s21v[lo] + (s21v[hi] - s21v[lo]) * t;
            have[i] = 1;
        } else if (lo >= 0) {
            s11v[i] = s11v[lo]; s21v[i] = s21v[lo]; have[i] = 1;
        } else if (hi < n) {
            s11v[i] = s11v[hi]; s21v[i] = s21v[hi]; have[i] = 1;
        }
        if (have[i])
            ++filled;
    }
    if (filled > 0)
        logLine(LogLevel::Warn, QStringLiteral("LiteVNA sweep: interpolated %1 of %2 points (idx %3)")
                                    .arg(filled).arg(n).arg(filledIdx.trimmed()));
    // One line whenever this sweep had to repair or discard records: this is the evidence needed to
    // tell a host-side problem (repeats, corrupted payloads) from a device that simply stopped.
    if (filled > 0 || dups > 0 || badRecords > 0 || zeroRecords > 0 || staleDropped > 0 || got < n
        || firstIdx > 0) {
        static qint64 lastAnomalyMs = 0;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastAnomalyMs > 2000) {
            lastAnomalyMs = now;
            logLine(LogLevel::Warn,
                    QStringLiteral("LiteVNA sweep: %1/%2 points, first idx %3, repeats %4, bad records %5, "
                                   "zero-checksum %6, stale dropped %7, interpolated %8 (%9 ms)")
                        .arg(got).arg(n).arg(firstIdx).arg(dups).arg(badRecords).arg(zeroRecords)
                        .arg(staleDropped).arg(filled).arg(timer.elapsed()));
        }
    }
    // A sweep that got nothing, or had to invent a large part of itself, means the device stopped
    // answering mid-transfer (cable pulled). Reporting "success" here hid the disconnect: the app
    // kept showing a live-looking UI fed by interpolated points.
    if (got == 0) {
        if (error)
            *error = QStringLiteral("no data from the device (cable unplugged?)");
        return {};
    }
    if (filled * 2 > n) {
        if (error)
            *error = QStringLiteral("device stopped answering (%1 of %2 points missing)").arg(filled).arg(n);
        return {};
    }

    QVector<SweepPoint> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        if (!have[i])
            continue;
        SweepPoint p;
        p.freqHz = double(start) + i * step;
        p.s11 = s11v[i];
        p.s21 = s21v[i];
        out.append(p);
    }
    m_stats.lastSweepMs = double(timer.elapsed());
    return out;
}
