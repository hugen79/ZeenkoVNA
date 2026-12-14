#pragma once
// LibreVNA protocol v14 framing and packet helpers (from the official firmware protocol).
#include "../sweep.h"
#include <QByteArray>
#include <QVector>

namespace LibreVnaProtocol {
constexpr quint8 Header = 0x5a;
constexpr int ProtocolVersion = 14;
// Last protocol whose DeviceInfo predates the hardware_version field (LibreVNA v1.2.x and older).
constexpr quint16 LegacyProtocolVersion = 9;
// First protocol with standby operation: the device configures the sweep and waits, and every
// InitiateSweep produces exactly one sweep that starts at point 0.
constexpr quint16 StandbyProtocolVersion = 13;
constexpr quint16 Vid = 0x1209;
constexpr quint16 Pid = 0x4121;

enum class Packet : quint8 {
    SweepSettings=2, DeviceInfo=5, Ack=7, Nack=10, RequestDeviceInfo=15,
    SetIdle=20, DeviceStatus=25, RequestDeviceStatus=26, Datapoint=27, InitiateSweep=32
};
struct Frame { Packet type; QByteArray payload; };
struct DeviceInfo {
    quint16 protocol=0; quint8 fwMajor=0,fwMinor=0,fwPatch=0,hardware=0,revision=0;
    quint64 minHz=0,maxHz=0; quint32 minIfbw=0,maxIfbw=0; quint16 maxPoints=0;
    qint16 minPowerCdbm=0,maxPowerCdbm=0; quint32 minRbw=0,maxRbw=0;
    quint8 maxAmplitudePoints=0; quint64 maxHarmonicHz=0; quint8 ports=0; quint16 maxDwellUs=0;
    static bool parse(const QByteArray &payload, DeviceInfo *out);
};
struct Point { quint64 frequency=0; qint16 powerCdbm=0; quint16 number=0; QVector<Complex> values; QVector<quint8> stages, sources; };
quint32 crc32(const QByteArray &data);
QByteArray encode(Packet type, const QByteArray &payload = {});
bool decodeOne(QByteArray *buffer, Frame *frame, quint64 *badChecksums=nullptr);
bool parsePoint(const QByteArray &payload, Point *out);
// `standby` asks the device to wait for an InitiateSweep instead of free-running: each trigger
// then produces exactly one sweep that starts at point 0.
QByteArray encodeSweep(quint64 start, quint64 stop, quint16 points, quint32 ifbw, qint16 powerCdbm,
                       bool standby = false);
bool pointToSweep(const Point &point, SweepPoint *out);
}
