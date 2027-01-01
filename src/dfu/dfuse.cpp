#include "dfuse.h"
#include <QElapsedTimer>
#include <QSet>
#include <QThread>
#include <algorithm>

enum Request { DETACH, DNLOAD, UPLOAD, GETSTATUS, CLRSTATUS, GETSTATE, ABORT };
enum State { dfuIDLE = 2, dfuDNLOAD_SYNC = 3, dfuDNBUSY = 4, dfuDNLOAD_IDLE = 5,
             dfuMANIFEST_SYNC = 6, dfuMANIFEST = 7, dfuMANIFEST_WAIT_RESET = 8, dfuERROR = 10 };

// The status loop does not sleep the bwPollTimeout the bootloader reports (dfu-util's ":fast"
// mode). The STM32F072 bootloader of the NanoVNA-H reports timeouts that make dfu-util take
// minutes through some USB ports; polling straight away finishes the same erase in seconds.
// A stalled status request (the bootloader busy while the pipe is STALLed) is retried a few
// times, as dfu-util does. The time limit still prevents an endless loop on a wedged device.
constexpr int kStatusTimeoutMs = 10000;
constexpr int kStallRetries = 3;
// Block 0 is a command, 1 is reserved. Sequential transfers must never wrap back to 0.
constexpr int kMaxTransferBytes = (65536 - 2) * DfuSe::kTransfer;
// The legacy STTub30 driver can answer GETSTATUS with a transient appIDLE (0) while the
// bootloader is still executing a request. Wait briefly and poll again instead of treating that as
// a fatal byte from the device; the DFU bootloader has no appIDLE state of its own.
constexpr int kAppIdleRetryMs = 10;

// The F072 bootloader often parks in dfuMANIFEST and only finishes manifestation / jumps while
// the host keeps polling it; stopping at the first dfuMANIFEST can leave it in DFU until a
// power cycle (RustVNA measured this while porting the DFU flow). Keep polling through MANIFEST
// for at most two seconds, like dfu-util does not give up immediately either; the caller closes
// the interface and checks for the device disappearing when this wait runs out.
constexpr int kManifestTimeoutMs = 2000;
constexpr int kManifestPollIntervalMs = 5;

static void waitForPoll(int ms, QDeadlineTimer deadline)
{
    QThread::msleep(std::min<qint64>(ms, deadline.remainingTime()));
}

static QString statusText(int s)
{
    static const char *kText[] = {"OK", "target not supported", "file wrong", "cannot write", "cannot erase",
                                  "erase check failed", "cannot program", "verify failed",
                                  "address out of range", "not done", "firmware corrupt", "vendor error",
                                  "unexpected USB reset", "unexpected power-on reset", "unknown error",
                                  "unexpected request"};
    return s >= 0 && s < 16 ? kText[s] : QString("error %1").arg(s);
}

static QByteArray le32(quint32 v)
{
    return QByteArray(1, char(v)) + char(v >> 8) + char(v >> 16) + char(v >> 24);
}

DfuSe::DfuSe(DfuTransport &t, Progress progress, ReadTimeouts timeouts)
    : m_t(t), m_progress(std::move(progress)),
      m_timeouts{std::max(1, timeouts.blockMs), std::max(1, timeouts.operationMs)}
{
    bool ok = false;
    m_flash = parseFlashLayout(t.layout(), &ok);
    // Never guess sector boundaries for an erase. Leave/restart remains available without a map.
    // STTub30 + the F303 bootloader (256 KB) can misreport a status poll issued immediately while
    // dfuDNBUSY as appIDLE (0). The working tinySA-app waits bwPollTimeout there. Keep the F072 H
    // bootloader (128 KB) on the fast path: its timeouts are huge and waiting makes updates slow.
    // It can still report the same transient 0; idle()/download() retry that for STTub30. When the
    // layout string is unreadable we cannot know whether this is an F303, so take the safe paced
    // path rather than the unpaced one that triggered the original error.
    m_paced = t.pacedStatusPolling() && (!ok || m_flash.size() >= 256 * 1024);
}

bool DfuSe::fail(const QString &what)
{
    m_error = m_t.error.isEmpty() ? what : what + " (" + m_t.error + ")";
    return false;
}

bool DfuSe::status(Status *s)
{
    QByteArray r;
    if (!m_t.in(GETSTATUS, 0, 6, &r) || r.size() < 6)
        return fail("no status from the bootloader");
    s->status = quint8(r[0]);
    s->pollMs = quint8(r[1]) | quint8(r[2]) << 8 | quint8(r[3]) << 16;
    s->state = quint8(r[4]);
    return true;
}

bool DfuSe::idle(QDeadlineTimer deadline)
{
    // Clear an error and abort leftover states, but never ABORT an erase/write that is still in
    // progress: on the STM32F072 that leaves the bootloader stuck in dfuDNBUSY until a power cycle.
    // Wait for it instead (fast polling, with the same stall tolerance as download()).
    deadline = std::min(deadline, QDeadlineTimer(kStatusTimeoutMs));
    int stalls = 0;
    bool aborted = false;
    for (;;) {
        if (deadline.hasExpired())
            return fail("bootloader idle timeout (unplug and re-plug it if the update does not finish)");
        Status s;
        if (!status(&s)) {
            if (m_t.stall && stalls < kStallRetries) {
                ++stalls;
                continue;
            }
            return false;
        }
        if (s.status != 0) {
            if (s.state == dfuERROR) {
                m_t.out(CLRSTATUS, 0, {});
                continue;
            }
            // Some bootloaders report a rejected request in bStatus while already back in idle.
            // Do not disguise that as a clean idle state.
            return fail("bootloader: " + statusText(s.status));
        }
        if (s.state == dfuIDLE) {
            // dfu-util's dfu_abort_to_idle() waits the bwPollTimeout reported by the status after
            // the abort before going on (e.g. into the leave sequence). Without that wait the
            // STM32F072 bootloader can remain in DFU after the leave request.
            if (aborted && s.pollMs > 0) {
                if (s.pollMs > deadline.remainingTime())
                    return fail("bootloader idle delay exceeds the remaining timeout");
                QThread::msleep(s.pollMs);
            }
            if (deadline.hasExpired()) return fail("bootloader idle timeout");
            m_error.clear();
            return true;
        }
        if (s.state == dfuERROR) {
            m_t.out(CLRSTATUS, 0, {});
            continue;
        }
        if (s.state == dfuDNBUSY || s.state == dfuDNLOAD_SYNC) {
            if (m_paced)
                waitForPoll(std::clamp(s.pollMs, 1, 1000), deadline);
            continue;   // an operation from before is still finishing
        }
        if (s.state == 0 && m_t.pacedStatusPolling()) {
            // STTub30 can report appIDLE on an immediate poll while the operation is still in
            // progress. Never ABORT over a transient value: wait for the next status.
            waitForPoll(kAppIdleRetryMs, deadline);
            continue;
        }
        m_t.out(ABORT, 0, {});
        aborted = true;
    }
}

// Download request, then poll GETSTATUS until the bootloader has done the work. The reported
// bwPollTimeout is deliberately not slept (dfu-util's ":fast"); see the comment on the constants.
bool DfuSe::download(quint16 block, const QByteArray &data, QDeadlineTimer deadline)
{
    if (deadline.hasExpired()) return fail("flash read timeout");
    if (!m_t.out(DNLOAD, block, data))
        return fail("download request failed");
    deadline = std::min(deadline, QDeadlineTimer(kStatusTimeoutMs));
    int stalls = 0;
    for (;;) {
        if (deadline.hasExpired())
            return fail("bootloader busy timeout (unplug and re-plug it if the update does not finish)");
        Status s;
        if (!status(&s)) {
            if (m_t.stall && stalls < kStallRetries) {
                ++stalls;
                continue;
            }
            return false;
        }
        if (s.status != 0)
            return fail("bootloader: " + statusText(s.status));
        if (s.state == dfuDNLOAD_IDLE || s.state == dfuIDLE) {
            m_error.clear();   // a retried stall is not an error of the operation
            return true;
        }
        if (s.state == 0 && m_t.pacedStatusPolling()) {
            // Same legacy STTub30 transient as in idle(): the write/erase is still running.
            waitForPoll(kAppIdleRetryMs, deadline);
            continue;
        }
        if (s.state != dfuDNBUSY && s.state != dfuDNLOAD_SYNC)
            return fail(QString("unexpected bootloader state %1").arg(s.state));
        if (m_paced)
            waitForPoll(std::clamp(s.pollMs, 1, 1000), deadline);
    }
}

bool DfuSe::setAddress(quint32 a, QDeadlineTimer deadline)
{
    return download(0, char(0x21) + le32(a), deadline);
}

// Read a range back. One address command for the whole range and sequential block numbers after
// it (the reference implementation does the same): a SET_ADDRESS round trip per chunk was what made the verify pass slow,
// and the bootloader advances its pointer by the length it just sent anyway.
bool DfuSe::upload(quint32 address, int length, QByteArray *data, QDeadlineTimer deadline)
{
    if (length <= 0 || length > kMaxTransferBytes)
        return fail("missing or unsupported STM32 internal flash layout");
    if (!idle(deadline) || !setAddress(address, deadline) || !idle(deadline))
        return false;
    QByteArray result;
    quint16 block = 2;
    while (result.size() < length) {
        const int n = std::min(kTransfer, length - int(result.size()));
        const auto until = std::min(deadline, QDeadlineTimer(m_timeouts.blockMs));
        // One status read per block: it is what tells the bootloader the previous upload is
        // consumed and lets the next block be requested. Use the same stall/appIDLE tolerance as
        // download(): verification must not fail just because the status pipe stalled once.
        Status s;
        int stalls = 0;
        for (;;) {
            if (until.hasExpired()) return fail("flash read status timeout");
            if (!status(&s)) {
                if (m_t.stall && stalls < kStallRetries) {
                    ++stalls;
                    continue;
                }
                return false;
            }
            if (s.status != 0)
                return fail("bootloader: " + statusText(s.status));
            if (s.state == 0 && m_t.pacedStatusPolling()) {
                waitForPoll(kAppIdleRetryMs, until);
                continue;
            }
            break;
        }
        if (until.hasExpired()) return fail("flash read status timeout");
        QByteArray chunk;
        if (!m_t.in(UPLOAD, block, n, &chunk) || chunk.size() != n)
            return fail(QString("read failed at 0x%1").arg(address + result.size(), 8, 16, QChar('0')));
        if (until.hasExpired()) return fail("flash read timeout");
        result += chunk;
        ++block;
        if (m_progress)
            m_progress(int(100LL * result.size() / length), "Reading");
    }
    if (!idle(deadline)) return false;
    *data = std::move(result);
    return true;
}

bool DfuSe::readFlash(QByteArray *data)
{
    return data && upload(m_flash.base, m_flash.size(), data, QDeadlineTimer(m_timeouts.operationMs));
}

bool DfuSe::write(const FirmwareImage &img, bool verify, bool restart)
{
    m_restarted = false;
    if (!img.validateSegments(&m_error)) return false;
    const quint64 flashBegin = m_flash.base;
    const int flashSize = m_flash.size();
    if (flashSize <= 0 || flashSize > kMaxTransferBytes)
        return fail("missing or unsupported STM32 internal flash layout");
    const quint64 flashEnd = flashBegin + quint64(flashSize);
    QList<quint32> pages;
    QSet<quint32> seen;
    for (const FirmwareSegment &seg : img.segments) {
        const quint64 begin = seg.address;
        const quint64 end = begin + quint64(seg.data.size());
        if (begin < flashBegin || end > flashEnd)
            return fail(QString("the image does not fit the flash (0x%1)").arg(seg.address, 8, 16, QChar('0')));
        for (quint64 a = m_flash.pageStart(seg.address); a < end;) {
            const int pageSize = m_flash.pageSize(quint32(a));
            if (pageSize <= 0 || a + quint64(pageSize) > flashEnd)
                return fail(QString("the image does not fit the flash (0x%1)").arg(a, 8, 16, QChar('0')));
            if (!seen.contains(quint32(a))) {
                seen.insert(quint32(a));
                pages << quint32(a);
            }
            a += quint64(pageSize);
        }
    }
    int chunks = 0;
    for (const FirmwareSegment &seg : img.segments)
        chunks += int((seg.data.size() + kTransfer - 1) / kTransfer);
    const int work = int(pages.size()) + chunks * (verify ? 2 : 1);
    int done = 0;
    auto step = [&](const QString &what, int units = 1) {
        done += units;
        if (m_progress)
            m_progress(int(100LL * done / work), what);
    };
    if (!idle())
        return false;
    for (quint32 page : pages) {  // only what the image covers: stored config survives
        if (!download(0, char(0x41) + le32(page)))
            return false;
        step("Erasing");
    }
    // One address command per segment, then sequential block numbers (2, 3, 4, ...): the
    // bootloader advances its own write pointer by the length of the block it just received, so a
    // per-chunk SET_ADDRESS only doubled the control transfers. The last chunk may be shorter - it
    // is the last one, so nothing after it depends on the pointer.
    for (const FirmwareSegment &seg : img.segments) {
        if (!setAddress(seg.address))
            return false;
        quint16 block = 2;
        for (int off = 0; off < seg.data.size(); off += kTransfer, ++block) {
            if (!download(block, seg.data.mid(off, kTransfer)))
                return false;
            step("Writing");
        }
    }
    QDeadlineTimer deadline = QDeadlineTimer::Forever;
    if (verify) {
        deadline.setRemainingTime(m_timeouts.operationMs);
        for (const FirmwareSegment &seg : img.segments) {
            const int segChunks = int((seg.data.size() + kTransfer - 1) / kTransfer);
            const int before = done;
            // Read the segment back with progress mapped into this segment's share of the work:
            // without it the bar sat at the value after the last write for the whole verify pass
            // and then jumped to 100 %.
            const Progress outer = std::exchange(m_progress, {});
            m_progress = [outer, before, segChunks, work](int p, const QString &) {
                if (!outer)
                    return;
                const int units = (p * segChunks) / 100;
                outer(int(100LL * (before + units) / work),
                      QStringLiteral("Verifying"));
            };
            QByteArray back;
            const bool ok = upload(seg.address, int(seg.data.size()), &back, deadline);
            m_progress = outer;
            if (!ok)
                return false;
            for (int i = 0; i < seg.data.size(); ++i)
                if (back[i] != seg.data[i])
                    return fail(QString("verify failed at 0x%1").arg(seg.address + i, 8, 16, QChar('0')));
            done = before + segChunks;
            if (m_progress)
                m_progress(int(100LL * done / work), QStringLiteral("Verifying"));
        }
    }
    if (!idle(deadline))
        return false;
    // The image is in place: tell the bootloader to manifest and start it. A failure here does not
    // mean the flash went wrong (the device usually resets while the manifest state is polled), so
    // the caller only learns about it through restarted().
    if (restart)
        leave(m_flash.base);
    return true;
}

bool DfuSe::leave(quint32 address)
{
    m_restarted = false;
    if (!idle() || !setAddress(address))
        return false;
    if (!m_t.out(DNLOAD, 2, {}))  // zero-length download: manifest and start the firmware
        return fail("leave request failed");
    // Keep polling GETSTATUS through dfuMANIFEST until the device stops answering (it jumped to
    // the new firmware) or the two second manifest timeout runs out. The F072 parks in
    // dfuMANIFEST until the host keeps polling; stopping at the first answer can leave it there
    // until a power cycle. The F303 resets immediately, so GETSTATUS fails at once.
    QElapsedTimer timer;
    timer.start();
    int stalls = 0;
    for (;;) {
        if (timer.elapsed() > kManifestTimeoutMs)
            break;   // still answering; the caller closes and waits for the device to disappear
        Status s;
        if (!status(&s)) {
            if (m_t.stall) {
                if (stalls < kStallRetries) {
                    ++stalls;
                    continue;
                }
                return false;
            }
            m_restarted = true;   // gone: the new firmware is running
            break;
        }
        stalls = 0;
        if (s.status != 0)
            return fail("bootloader: " + statusText(s.status));
        if (s.state == dfuMANIFEST || s.state == dfuMANIFEST_SYNC || s.state == dfuMANIFEST_WAIT_RESET) {
            QThread::msleep(kManifestPollIntervalMs);
            continue;
        }
        if (s.state == dfuIDLE || s.state == dfuDNLOAD_IDLE)
            break;
        if (s.state == dfuERROR)
            return fail("bootloader: " + statusText(s.status));
        if (s.state == 0 && m_t.pacedStatusPolling())
            QThread::msleep(kAppIdleRetryMs);   // transient STTub30 appIDLE while busy
        // busy: poll again (dfu-util ":fast" does not wait the reported timeout)
    }
    return true;
}
