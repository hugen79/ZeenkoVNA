#include "core/librevna/device.h"
#include "core/deviceservice.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <cstdio>
#include <cstdlib>

int main(int argc,char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    QCoreApplication app(argc,argv);
    LibreVnaDevice device;
    QString error;
    const QStringList devices=LibreVnaDevice::availableDevices();
    std::printf("LibreVNA devices: %d\n",int(devices.size()));
    for(const QString &s:devices) std::printf("  serial=%s\n",s.toUtf8().constData());
    if(devices.isEmpty()){std::fprintf(stderr,"no WinUSB LibreVNA interface found\n");return 2;}
    const QString serial = argc > 1 ? QString::fromLocal8Bit(argv[1]) : devices.first();
    if(!device.open(serial,&error)){std::fprintf(stderr,"open/handshake failed: %s\n",error.toUtf8().constData());return 3;}
    const DeviceInfo info=device.info();
    std::printf("connected: %s serial=%s fw=%d.%d protocol=%d hw=%d maxPts=%d range=%.0f..%.0f IFBW=%d power=%.2f standby=%s\n",
       info.model.toUtf8().constData(),device.readSerial().toUtf8().constData(),info.fwMajor,info.fwMinor,info.protocol,info.hardware,info.maxPoints,info.minHz,info.maxHz,device.ifBandwidth(),device.powerDbm(),
       device.usesStandby() ? "on" : "off");
    const auto t0=QDateTime::currentMSecsSinceEpoch();
    const QVector<SweepPoint> points=device.sweep(10e6,100e6,21,&error);
    const qint64 ms=QDateTime::currentMSecsSinceEpoch()-t0;
    if(!error.isEmpty()||points.size()!=21){std::fprintf(stderr,"sweep failed after %lld ms: %s points=%d\n",(long long)ms,error.toUtf8().constData(),int(points.size()));device.close();return 4;}
    for(int i:{0,10,20}){
      const auto &p=points[i];
      std::printf("point[%d] %.0f Hz S11=(%.6f,%+.6f) S21=(%.6f,%+.6f) S12=(%.6f,%+.6f) S22=(%.6f,%+.6f)\n",i,p.freqHz,p.s11.real(),p.s11.imag(),p.s21.real(),p.s21.imag(),p.s12.real(),p.s12.imag(),p.s22.real(),p.s22.imag());
    }
    std::printf("sweep: %d points in %lld ms temp=%.1fC stats=%.1fms bad=%lld\n",int(points.size()),(long long)ms,device.temperatureC(),device.stats().lastSweepMs,(long long)device.stats().badChecksum);
    // Repeating the same stimulus must reuse the free-running configuration: the first pass pays
    // for taking the device over, the following ones must not reconfigure the hardware again.
    QVector<qint64> repeats;
    bool allComplete = true;
    for (int i = 0; i < 5; ++i) {
        const auto t = QDateTime::currentMSecsSinceEpoch();
        const QVector<SweepPoint> again = device.sweep(10e6, 100e6, 21, &error);
        repeats << QDateTime::currentMSecsSinceEpoch() - t;
        allComplete = allComplete && error.isEmpty() && again.size() == 21;
    }
    QStringList text;
    for (qint64 v : repeats) text << QString::number(v);
    std::printf("repeat sweeps (ms): %s\n", text.join(QStringLiteral(", ")).toUtf8().constData());
    if (!allComplete) { std::fprintf(stderr, "a repeated sweep failed: %s\n", error.toUtf8().constData()); device.close(); return 5; }
    // A free-running pass still has to wait for the sweep to start at point 0, so it is not faster
    // than one pass, but it must not carry the 120 ms takeover plus a full reconfiguration.
    if (repeats.last() > ms + 100)
        std::fprintf(stderr, "warning: repeated sweep (%lld ms) is slower than the first (%lld ms)\n",
                     (long long)repeats.last(), (long long)ms);

    // 201 points is the app default: report the steady-state rate a continuous display gets.
    repeats.clear();
    for (int i = 0; i < 4; ++i) {
        const auto t = QDateTime::currentMSecsSinceEpoch();
        const QVector<SweepPoint> again = device.sweep(10e6, 100e6, 201, &error);
        repeats << QDateTime::currentMSecsSinceEpoch() - t;
        if (!error.isEmpty() || again.size() != 201)
            std::fprintf(stderr, "201-point sweep failed: %s (%d points)\n",
                         error.toUtf8().constData(), int(again.size()));
    }
    text.clear();
    for (qint64 v : repeats) text << QString::number(v);
    std::printf("201-point sweeps (ms): %s\n", text.join(QStringLiteral(", ")).toUtf8().constData());

    // The UI paints between sweeps, so a new sweep starts tens of milliseconds after the previous
    // one. The driver must pick up the pass that began meanwhile (its point 0) instead of waiting
    // for the following zero - that wait looked like "one sweep, then a pause".
    QVector<qint64> gaps;
    for (int i = 0; i < 4; ++i) {
        QThread::msleep(60);   // stand-in for one UI repaint
        const auto t = QDateTime::currentMSecsSinceEpoch();
        const QVector<SweepPoint> again = device.sweep(10e6, 100e6, 201, &error);
        gaps << QDateTime::currentMSecsSinceEpoch() - t;
        if (!error.isEmpty() || again.size() != 201) {
            std::fprintf(stderr, "gapped sweep failed: %s (%d points)\n", error.toUtf8().constData(),
                         int(again.size()));
            device.close();
            return 6;
        }
    }
    text.clear();
    for (qint64 v : gaps) text << QString::number(v);
    std::printf("sweeps after a 60 ms gap (ms): %s\n", text.join(QStringLiteral(", ")).toUtf8().constData());
    for (int i = 0; i < gaps.size(); ++i) {
        if (gaps[i] > repeats[i % repeats.size()] + 120)
            std::fprintf(stderr, "warning: sweep %d after a gap took %lld ms (back-to-back %lld ms)\n", i,
                         (long long)gaps[i], (long long)repeats[i % repeats.size()]);
    }

    // The continuous display may join a pass in the middle instead of waiting for the next point 0.
    // Same gap as above, so the difference is purely the collection rule.
    device.setStreaming(true);
    QVector<qint64> streamed;
    for (int i = 0; i < 5; ++i) {
        QThread::msleep(60);
        const auto t = QDateTime::currentMSecsSinceEpoch();
        const QVector<SweepPoint> again = device.sweep(10e6, 100e6, 201, &error);
        streamed << QDateTime::currentMSecsSinceEpoch() - t;
        if (!error.isEmpty() || again.size() != 201) {
            std::fprintf(stderr, "streamed sweep failed: %s (%d points)\n", error.toUtf8().constData(),
                         int(again.size()));
            device.close();
            return 7;
        }
    }
    device.setStreaming(false);
    text.clear();
    for (qint64 v : streamed) text << QString::number(v);
    std::printf("streaming sweeps after a 60 ms gap (ms): %s\n",
                text.join(QStringLiteral(", ")).toUtf8().constData());
    device.close();

    // The calibration buttons supersede a running sweep instead of waiting for it (continuous mode
    // chains the next pass immediately, so a sweep is almost always in flight). Verify the service
    // really drops the superseded sweep and reports only the newer one - the calibration capture
    // depends on exactly this.
    DeviceService service;
    int finished = 0;
    quint64 lastId = 0;
    int lastPoints = 0;
    QObject::connect(&service, &DeviceService::sweepFinished,
                     [&](quint64 id, const QVector<SweepPoint> &pts, const QString &) {
                         ++finished;
                         lastId = id;
                         lastPoints = int(pts.size());
                     });
    if (!service.open(QStringLiteral("usb:") + serial, &error)) {
        std::fprintf(stderr, "service open failed: %s\n", error.toUtf8().constData());
        return 8;
    }
    SweepRequest request;
    request.startHz = 10e6;
    request.stopHz = 100e6;
    request.points = 201;
    request.continuous = true;
    const quint64 first = service.reserveSweepId();
    service.requestSweep(request, first);
    QThread::msleep(30);   // the first sweep is now running
    const quint64 second = service.reserveSweepId();
    service.requestSweep(request, second);
    QElapsedTimer wait;
    wait.start();
    while (finished == 0 && wait.elapsed() < 8000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
    // Give a late completion of the superseded sweep a chance to show up.
    QThread::msleep(300);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    std::printf("supersede: %d completion(s), last id %llu (expected %llu), %d points\n", finished,
                static_cast<unsigned long long>(lastId), static_cast<unsigned long long>(second),
                lastPoints);
    const bool superseded = finished == 1 && lastId == second && lastPoints == 201;
    if (!superseded)
        std::fprintf(stderr, "FAIL: a superseded sweep must not report a result\n");
    service.close();
    return superseded ? 0 : 9;
}
