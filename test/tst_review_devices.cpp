// Standalone regression tests; build against the same core/dfu objects as tst_core.
#include "nanovna.h"
#include "librevna/protocol.h"
#include "dfufile.h"
#include "dfuse.h"
#include "deviceservice.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <thread>
#include <atomic>
#include <chrono>
#ifdef __linux__
#include <fcntl.h>
#include <poll.h>
#include <cstdlib>
#include <unistd.h>
#endif

namespace {
constexpr quint32 flashBase = 0x08000000;

// Two adjacent elements in reverse address order, like sparse images from a packer.
QByteArray dfuFile()
{
    QByteArray bytes(11 + 274 + 2 * 12 + 16, '\0');
    bytes.replace(0, 5, "DfuSe");
    bytes[5] = 1;
    qToLittleEndian<quint32>(bytes.size(), bytes.data() + 6);
    bytes[10] = 1;
    bytes.replace(11, 6, "Target");
    qToLittleEndian<quint32>(24, bytes.data() + 11 + 266);
    qToLittleEndian<quint32>(2, bytes.data() + 11 + 270);
    for (int i = 0; i < 2; ++i) {
        char *element = bytes.data() + 11 + 274 + 12 * i;
        qToLittleEndian<quint32>(flashBase + (1 - i) * 4, element);
        qToLittleEndian<quint32>(4, element + 4);
    }
    bytes.replace(bytes.size() - 16, 12, QByteArray::fromHex("000011df83041a0155464410"));
    qToLittleEndian<quint32>(dfuCrc(bytes), bytes.data() + bytes.size() - 4);
    return bytes;
}

// Inject legacy appIDLE only between successful UPLOADs, not during initial idle or SET_ADDRESS.
struct ReviewDfuTransport : DfuTransport {
    QString map = QStringLiteral("@Internal Flash /0x08000000/04*002Kg");
    int transfers = 0, erases = 0, writes = 0, uploads = 0, appIdle = 0, delayMs = 0;
    bool manifested = false;
    bool pacedStatusPolling() const override { return true; }
    QString layout() override { return map; }
    bool out(quint8 request, quint16 block, const QByteArray &data) override
    {
        ++transfers;
        if (request != 1) return false;
        if (data.isEmpty()) manifested = true;
        else if (!block && data[0] == 0x41) ++erases;
        else if (block >= 2) ++writes;
        return true;
    }
    bool in(quint8 request, quint16, int length, QByteArray *data) override
    {
        ++transfers;
        *data = QByteArray(length, '\0');
        if (request == 3 && length == 6) {
            if (uploads == 1 && appIdle > 0) --appIdle;
            else (*data)[4] = 2;
            return true;
        }
        if (request != 2) return false;
        if (delayMs) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        ++uploads;
        return true;
    }
};
}

#ifdef __linux__
// A slow text-protocol command can finish after the host has cancelled it. The next
// command must consume that old prompt before sending anything, not mistake its
// result for a fresh frequency scan or calibration measurement.
static bool cancelledScanResynchronizes()
{
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        if (master >= 0) close(master);
        return false;
    }
    const char *name = ptsname(master);
    if (!name) { close(master); return false; }
    const QString port = QString::fromLocal8Bit(name);
    std::atomic_bool stop{false}, secondCommand{false}, cancelled{false};
    std::thread responder([&] {
        QByteArray command;
        int measurement = 0;
        while (!stop) {
            pollfd fd{master, POLLIN, 0};
            if (poll(&fd, 1, 50) <= 0) continue;
            char ch;
            if (::read(master, &ch, 1) != 1) continue;
            if (ch != '\r') { command += ch; continue; }
            QByteArray response;
            if (command == "info") response = "NanoVNA-H";
            else if (command == "version") response = "1.2.52";
            else if (command == "bandwidth") response = "bandwidth 0 (1000Hz)";
            else if (command.endsWith("0b001")) response = "1000000\n2000000\n3000000";
            else if (command.endsWith("0b1110")) {
                if (measurement++ == 0) {
                    secondCommand = true;
                    std::this_thread::sleep_for(std::chrono::milliseconds(300));
                    response = "0.1 0 0.2 0\n0.1 0 0.2 0\n0.1 0 0.2 0";
                } else {
                    response = "0.9 0 0.8 0\n0.9 0 0.8 0\n0.9 0 0.8 0";
                }
            } else response = "unknown";
            response += "\r\nch>";
            (void)::write(master, response.constData(), size_t(response.size()));
            command.clear();
        }
    });
    NanoVna device;
    QString error;
    bool success = device.open(port, &error);
    if (success) {
        device.setSweepCancellation([&] { return cancelled.load(); });
        std::thread cancel([&] {
            while (!secondCommand && !stop) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!stop) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); cancelled = true; }
        });
        const QVector<SweepPoint> first = device.sweep(1e6, 3e6, 3, &error);
        stop = first.isEmpty() && !secondCommand; // bound the test if setup fails
        cancel.join();
        cancelled = false;
        error.clear();
        const QVector<SweepPoint> second = device.sweep(1e6, 3e6, 3, &error);
        success = first.isEmpty() && second.size() == 3 && error.isEmpty()
                  && std::abs(second[0].s11.real() - 0.9) < 1e-12;
    }
    device.close();
    stop = true;
    responder.join();
    close(master);
    return success;
}
#endif

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *name) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", name);
        failures += !ok;
    };
    using LibreVnaProtocol::DeviceInfo;
    for (int n = 0; n < 54; ++n) {
        QByteArray p(n, '\0');
        if (n >= 2) p[0] = 10;
        DeviceInfo info;
        info.fwMajor = 42;
        check(!DeviceInfo::parse(p, &info) && info.fwMajor == 42, "short DeviceInfo rejected without mutation");
    }
    QByteArray legacy(56, '\0');
    legacy[0] = 9;
    DeviceInfo info;
    check(!DeviceInfo::parse(legacy, &info), "short legacy DeviceInfo");
    legacy.append('\0');
    check(DeviceInfo::parse(legacy, &info), "complete legacy DeviceInfo");

    FirmwareImage image;
    QString error;
    const QByteArray data = ":0100000001FE\n";
    const QByteArray eof = ":00000001FF\n";
    check(parseIntelHex(data + eof, &image, &error) && image.size() == 1, "valid HEX");
    check(!parseIntelHex(data, &image, &error), "missing EOF");
    check(!parseIntelHex(data + eof + eof, &image, &error), "duplicate EOF");
    check(!parseIntelHex(data + eof + data, &image, &error), "data after EOF");
    check(!parseIntelHex(":0100000001F!E\n" + eof, &image, &error), "invalid hex digit");
    check(!parseIntelHex(data + ":00000101FE\n", &image, &error), "EOF address must be zero");
    check(!parseIntelHex(data + ":00000006FA\n" + eof, &image, &error), "unknown record type");
    check(!parseIntelHex(":020000040000FA\n:02FFFF000102FD\n" + eof, &image, &error), "data record crosses address window");
    const QByteArray validFile = dfuFile();
    check(parseDfuSe(validFile, &image, &error) && image.size() == 8 && image.segments.size() == 2,
          "DfuSe replaces prior image with adjacent, out-of-order elements");
    auto parseModified = [&](int offset, quint32 value, int width = 4) {
        QByteArray bytes = validFile;
        if (width == 1) bytes[offset] = char(value);
        else qToLittleEndian<quint32>(value, bytes.data() + offset);
        // Recompute CRC so each case hits structural validation rather than the CRC guard.
        qToLittleEndian<quint32>(dfuCrc(bytes), bytes.data() + bytes.size() - 4);
        return parseDfuSe(bytes, &image, &error);
    };
    check(parseModified(6, validFile.size() - 16), "DfuSe also accepts image length excluding suffix");
    check(parseModified(validFile.size() - 14, 0xffffffffu), "DfuSe wildcard VID and PID");
    check(!parseModified(5, 2, 1), "DfuSe unknown format version");
    check(!parseModified(6, 1), "DfuSe bad image size");
    check(!parseModified(10, 2, 1), "DfuSe multiple targets rejected");
    check(!parseModified(17, 1, 1), "DfuSe unsupported alternate setting");
    check(!parseModified(validFile.size() - 14, 0x1234abcd), "DfuSe mismatched device");
    check(!parseModified(validFile.size() - 5, 15, 1), "DfuSe incorrect suffix length");
    check(!parseModified(11 + 266, 23), "DfuSe incorrect target length");
    check(!parseModified(11 + 270, 1), "DfuSe trailing data rejected");
    check(!parseModified(285 + 12 + 4, 0), "DfuSe empty element");
    check(!parseModified(285 + 12 + 4, 0xffffffffu), "DfuSe oversized last element");
    check(!parseModified(285 + 12, 0xffffffffu), "DfuSe overflowing address range");
    check(!parseModified(285 + 12, flashBase + 2) && error.contains("overlap") && image.size() == 8,
          "DfuSe overlapping elements rejected without publishing partial data");

    ReviewDfuTransport transport;
    DfuSe dfu(transport);
    FirmwareImage outside;
    outside.segments.append({0xffffffffu, QByteArray(1, '\0')});
    check(!dfu.write(outside, true) && transport.transfers == 0,
          "out-of-range firmware is rejected before any transfer");
    FirmwareImage emptyLast{{{flashBase, "abcd"}, {flashBase + 64, {}}}};
    check(!dfu.write(emptyLast, true) && !transport.transfers, "empty last segment prevents any I/O");
    for (quint32 offset : {0u, 2u}) {
        FirmwareImage conflict{{{flashBase, "abcd"}, {flashBase + offset, "efgh"}}};
        check(!dfu.write(conflict, true) && !dfu.write(conflict, false) && transport.transfers == 0,
              "direct write rejects duplicate or overlapping segments before any transfer");
    }
    for (const char *map : {"", "@Option Bytes /0x08000000/1*2Kg", "@Internal Flash /0x08000000/1*2Ka",
                            "@Internal Flash /0x08000000/1*2Kg,oops", "@Internal Flash /0x08000000/1*0Kg",
                            "@Internal Flash /0x08000000/2147483647*2Mg", "@Internal Flash /0x08000000/128*1Mg"}) {
        ReviewDfuTransport invalid;
        invalid.map = QString::fromLatin1(map);
        check(!DfuSe(invalid).write(image, false) && !invalid.transfers, "untrusted flash map never erased");
    }
    check(dfu.write(image, true, false) && transport.erases == 1 && transport.writes == 2,
          "adjacent elements on one page erase it exactly once");
    ReviewDfuTransport mixed;
    mixed.map = QStringLiteral("@Internal Flash  /0x08000000/04*016Kg,01*064Kg");
    FirmwareImage boundary{{{flashBase + 65534, "abcd"}}};
    check(DfuSe(mixed).write(boundary, false, false) && mixed.erases == 2,
          "erase both pages crossing a sector-size boundary");

    QByteArray back("unchanged");
    ReviewDfuTransport stuck;
    stuck.appIdle = 100; // finite backstop: a broken deadline fails this test instead of hanging CI
    DfuSe reader(stuck, {}, {40, 2000});
    check(!reader.readFlash(&back) && reader.error().contains("timeout") && stuck.uploads == 1
              && stuck.appIdle > 0 && back == "unchanged", "persistent appIDLE times out without partial backup");
    ReviewDfuTransport transient;
    transient.appIdle = 2;
    check(DfuSe(transient).readFlash(&back) && transient.uploads == 4 && back.size() == 8192,
          "transient STTub30 appIDLE during read is still retried");
    ReviewDfuTransport verify;
    verify.appIdle = 100;
    DfuSe writer(verify, {}, {40, 2000});
    FirmwareImage twoBlocks{{{flashBase, QByteArray(4096, '\0')}}};
    check(!writer.write(twoBlocks, true) && verify.uploads == 1 && writer.error().contains("timeout")
              && !verify.manifested, "verify timeout cannot trigger manifestation");
    ReviewDfuTransport slow;
    slow.delayMs = 40;
    DfuSe slowReader(slow, {}, {1000, 65});
    check(!slowReader.readFlash(&back) && slow.uploads < 4 && slowReader.error().contains("timeout"),
          "read deadline is not renewed after a successful block");
    ReviewDfuTransport slowVerify;
    slowVerify.delayMs = 40;
    DfuSe slowWriter(slowVerify, {}, {1000, 65});
    check(!slowWriter.write(image, true) && !slowVerify.manifested && slowWriter.error().contains("timeout"),
          "verify deadline is not renewed for each segment");

    QVector<Complex> reflection{Complex(1, 2), Complex(3, 4)};
    QVector<Complex> transmission{Complex(5, 6), Complex(7, 8)};
    auto points = nanoVnaAssembleSweep({}, reflection, transmission, 100, 200, 2, &error);
    check(points.size() == 2 && points[1].freqHz == 200 && points[1].s21 == transmission[1], "complete sweep");
    points = nanoVnaAssembleSweep({}, reflection, {}, 100, 200, 2, &error);
    check(points.size() == 2 && std::isnan(points[0].s21.real()), "one-port transmission unavailable");
    check(nanoVnaAssembleSweep({}, {reflection[0]}, transmission, 100, 200, 2, &error).isEmpty(), "short S11 rejected");
    check(nanoVnaAssembleSweep({}, reflection, {transmission[0]}, 100, 200, 2, &error).isEmpty(), "short S21 rejected");
    check(nanoVnaAssembleSweep({100}, reflection, transmission, 100, 200, 2, &error).isEmpty(), "short frequencies rejected");
#ifdef __linux__
    check(cancelledScanResynchronizes(), "cancelled NanoVNA scan consumes old prompt before new sweep");
#endif
    {
        DeviceService service;
        QElapsedTimer timer;
        timer.start();
        service.requestOpenSimulator(0);
        service.shutdown();
        check(timer.elapsed() < 3000 && !service.isOpen(), "shutdown safely cancels queued open");
    }
    {
        DeviceService service;
        service.shutdown();
        check(service.readVbat() == 0.0, "blocking calls after shutdown do not hang");
    }
    return failures ? 1 : 0;
}
