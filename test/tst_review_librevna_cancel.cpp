#include "librevna/firmware.h"
#include "librevna/protocol.h"
#include <QByteArray>
#include <QVector>
#include <cstdio>

int main()
{
    int failures = 0;
    const auto check = [&](bool ok, const char *name) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", name);
        failures += !ok;
    };
    const QByteArray image(3 * 256, '\x5a');
    constexpr quint8 idle = quint8(LibreVnaProtocol::Packet::SetIdle);
    constexpr quint8 erase = 8, page = 6, apply = 9;
    for (int cancelAfter : {0, 1, 2, 3, 4, 5}) {
        QVector<quint8> packets;
        bool cancelled = cancelAfter == 0;
        QString error;
        const auto command = [&](quint8 type, const QByteArray &, int, const QString &, QString *) {
            packets << type;
            if (packets.size() == cancelAfter)
                cancelled = true; // command finished (ACK) before the boundary is observed
            return true;
        };
        const bool ok = LibreVnaFirmware::transferStagedImage(image, command, [&] { return cancelled; }, {}, &error);
        check(!ok && !packets.contains(apply) && !error.isEmpty(),
              "cancellation at each staging boundary never sends apply");
        check(packets.size() == cancelAfter, "no additional command after cancellation");
    }
    {
        QVector<quint8> packets;
        bool cancelDuringApply = false;
        QString error;
        const auto command = [&](quint8 type, const QByteArray &, int, const QString &, QString *) {
            packets << type;
            if (type == apply) cancelDuringApply = true;
            return true;
        };
        check(LibreVnaFirmware::transferStagedImage(image, command, [&] { return cancelDuringApply; }, {}, &error)
                  && packets == QVector<quint8>({idle, erase, page, page, page, apply}),
              "completed apply is not reported as pre-apply cancellation");
    }
    {
        QVector<quint8> packets;
        QString error;
        const auto command = [&](quint8 type, const QByteArray &, int, const QString &, QString *detail) {
            packets << type;
            if (type != page) return true;
            *detail = QStringLiteral("page timeout");
            return false;
        };
        check(!LibreVnaFirmware::transferStagedImage(image, command, {}, {}, &error)
                  && !packets.contains(apply) && error == QStringLiteral("page timeout"),
              "failed page cannot apply firmware");
    }
    return failures ? 1 : 0;
}
