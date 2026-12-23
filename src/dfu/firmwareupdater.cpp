#include "firmwareupdater.h"
#include <QFile>
#include <QThread>

static bool waitForDfuGone(const DfuDevice &dev)
{
    // The F072 bootloader jumps to the application only after the host stops polling it in
    // dfuMANIFEST and the interface is closed. Its DFU interface then disappears; give it a
    // moment to re-enumerate as the VCP.
    for (int i = 0; i < 20; ++i) {
        QThread::msleep(100);
        if (!dfuDevicePresent(dev))
            return true;
    }
    return false;
}

std::unique_ptr<DfuTransport> FirmwareUpdater::open(const DfuDevice &dev)
{
    QString error;
    auto t = openDfu(dev, &error);
    if (!t)
        emit finished(false, "Cannot open " + dev.label() + ": " + error);
    else
        emit log("Opened " + dev.label()
                 + (t->transportInfo.isEmpty() ? QString() : " via " + t->transportInfo));
    return t;
}

void FirmwareUpdater::write(const DfuDevice &dev, const QString &file, bool verify)
{
    FirmwareImage img;
    QString error;
    if (!readFirmware(file, &img, &error))
        return emit finished(false, "Cannot read " + file + ": " + error);
    for (const FirmwareSegment &s : img.segments)
        emit log(QString("Image: %1 bytes at 0x%2").arg(s.data.size()).arg(s.address, 8, 16, QChar('0')));
    bool restarted = false;
    {
        auto t = open(dev);
        if (!t)
            return;
        DfuSe dfu(*t, [this](int p, const QString &step) { emit progress(p, step); });
        emit log(QString("Flash: %1 KB at 0x%2").arg(dfu.flash().size() / 1024).arg(dfu.flash().base, 8, 16, QChar('0')));
        if (!dfu.write(img, verify))
            return emit finished(false, "Upload failed: " + dfu.error());
    }
    // write() asked the bootloader to start the new firmware; the transport is closed now. Always
    // verify by enumeration: a lost/timed-out GETSTATUS is not proof that the bootloader jumped,
    // and the DFU interface can disappear only after it really leaves the bootloader.
    restarted = waitForDfuGone(dev);
    if (restarted)
        emit log("The device restarted into the new firmware");
    else
        emit log("The device did not confirm the restart; power-cycle it if it stays in DFU mode");
    emit finished(true, restarted
                            ? (verify ? "Firmware written, verified and restarted" : "Firmware written and restarted")
                            : (verify ? "Firmware written and verified" : "Firmware written"));
}

void FirmwareUpdater::read(const DfuDevice &dev, const QString &file)
{
    auto t = open(dev);
    if (!t)
        return;
    DfuSe dfu(*t, [this](int p, const QString &step) { emit progress(p, step); });
    QByteArray data;
    if (!dfu.readFlash(&data))
        return emit finished(false, "Reading the flash failed: " + dfu.error());
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size())
        return emit finished(false, "Cannot write " + file + ": " + f.errorString());
    emit finished(true, QString("Saved %1 KB of flash to %2").arg(data.size() / 1024).arg(file));
}

void FirmwareUpdater::leave(const DfuDevice &dev)
{
    bool restarted = false;
    {
        auto t = open(dev);
        if (!t)
            return;
        DfuSe dfu(*t);
        if (!dfu.leave())
            return emit finished(false, "Leaving DFU failed: " + dfu.error());
        restarted = dfu.restarted();
    }
    // As in write(), only a device that actually disappears from the DFU bus counts as restarted.
    restarted = waitForDfuGone(dev);
    emit log(restarted ? "The device restarted" : "The device did not respond to the restart");
    if (!restarted) {
        emit finished(false, "The device did not restart; power-cycle it if it stays in DFU mode");
        return;
    }
    emit finished(true, "The device starts its firmware");
}
