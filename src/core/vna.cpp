#include "vna.h"
#include "nanovna.h"
#include "litevna.h"
#include "librevna/device.h"
#include "link.h"
#include <algorithm>
#include <cmath>

std::function<void()> g_sweepYield;

std::unique_ptr<VnaDevice> openVna(const QString &port, QString *error)
{
    const bool usb = port.startsWith(QLatin1String("usb:"), Qt::CaseInsensitive);
    if (usb || port.compare(QLatin1String("LibreVNA"), Qt::CaseInsensitive) == 0) {
        auto device = std::make_unique<LibreVnaDevice>();
        if (device->open(usb ? port.mid(4) : QString(), error))
            return device;
        return nullptr;
    }
    SerialLink probe;
    if (!probe.open(port, error))
        return nullptr;

    // LiteVNA / NanoVNA V2: answers INDICATE with '2' (0x32).
    probe.send(QByteArray(8, '\0'));                  // reset (harmless to v1)
    probe.send(QByteArray(1, char(Op::INDICATE)));
    const QByteArray r = probe.readBytes(1, 300);
    if (r.size() >= 1 && quint8(r[0]) == 0x32) {
        probe.close();
        auto d = std::make_unique<LiteVna>();
        if (!d->open(port, error))
            return nullptr;
        return d;
    }

    // nanoVNA-H / H4: v1 text protocol, "info" banner contains "NanoVNA".
    probe.flush();
    probe.send("info\r");
    const QByteArray banner = probe.readUntil("ch>", 800);
    probe.close();
    if (QString::fromUtf8(banner).contains(QLatin1String("NanoVNA"), Qt::CaseInsensitive)) {
        auto d = std::make_unique<NanoVna>();
        if (!d->open(port, error))
            return nullptr;
        return d;
    }

    if (error)
        *error = QStringLiteral("Unrecognised device on %1.").arg(port);
    return nullptr;
}
