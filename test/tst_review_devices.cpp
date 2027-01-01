// Standalone regression tests; build against the same core/dfu objects as tst_core.
#include "nanovna.h"
#include "librevna/protocol.h"
#include "dfufile.h"
#include "dfuse.h"
#include "deviceservice.h"
#include <QCoreApplication>
#include <QElapsedTimer>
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
    struct NoIoTransport : DfuTransport {
        int transfers = 0;
        bool out(quint8, quint16, const QByteArray &) override { ++transfers; return false; }
        bool in(quint8, quint16, int, QByteArray *) override { ++transfers; return false; }
        QString layout() override { return QStringLiteral("@Internal Flash /0x08000000/64*002Kg"); }
    } transport;
    DfuSe dfu(transport);
    FirmwareImage outside;
    outside.segments.append({0xffffffffu, QByteArray(1, '\0')});
    check(!dfu.write(outside, true) && transport.transfers == 0,
          "out-of-range firmware is rejected before any transfer");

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
