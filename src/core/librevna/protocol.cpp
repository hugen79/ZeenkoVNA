#include "protocol.h"
#include <QtEndian>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace LibreVnaProtocol {
namespace {
quint16 u16(const QByteArray &b,int p){ return p+2<=b.size()?qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(b.constData()+p)):0; }
quint32 u32(const QByteArray &b,int p){ return p+4<=b.size()?qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(b.constData()+p)):0; }
quint64 u64(const QByteArray &b,int p){ return p+8<=b.size()?qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(b.constData()+p)):0; }
float f32(const QByteArray &b,int p){ quint32 x=u32(b,p); float f; std::memcpy(&f,&x,4); return f; }
void put16(QByteArray &b, quint16 x){ x=qToLittleEndian(x); b.append(reinterpret_cast<const char*>(&x),2); }
void put32(QByteArray &b, quint32 x){ x=qToLittleEndian(x); b.append(reinterpret_cast<const char*>(&x),4); }
void put64(QByteArray &b, quint64 x){ x=qToLittleEndian(x); b.append(reinterpret_cast<const char*>(&x),8); }
}
quint32 crc32(const QByteArray &data)
{
    quint32 crc=0xffffffffu;
    for (unsigned char byte : data) { crc ^= byte; for(int i=0;i<8;++i) crc=(crc>>1) ^ ((crc&1)?0xedb88320u:0); }
    return ~crc;
}
QByteArray encode(Packet type,const QByteArray &payload)
{
    QByteArray out; out.reserve(8+payload.size()); out.append(char(Header)); put16(out,quint16(8+payload.size())); out.append(char(type)); out+=payload; put32(out,crc32(out)); return out;
}
bool decodeOne(QByteArray *buffer,Frame *frame,quint64 *badChecksums)
{
    if(!buffer||!frame) return false;
    for(;;){
        const int start=buffer->indexOf(char(Header)); if(start<0){buffer->clear();return false;}
        if(start>0) buffer->remove(0,start);
        if(buffer->size()<4) return false;
        const quint16 size=u16(*buffer,1);
        if(size<8||size>8192){buffer->remove(0,1);continue;}
        if(buffer->size()<size) return false;
        const auto type = Packet(quint8(buffer->at(3)));
        const quint32 stored = u32(*buffer, size - 4);
        const bool uncheckedDatapoint = stored == 0 && type == Packet::Datapoint;
        if (!uncheckedDatapoint && stored != crc32(buffer->left(size - 4))) {
            if (badChecksums)
                ++*badChecksums;
            // The complete frame has arrived. A header byte inside its payload is data.
            buffer->remove(0, size);
            continue;
        }
        frame->type = type;
        frame->payload = buffer->mid(4, size - 8);
        buffer->remove(0, size);
        return true;
    }
}
bool DeviceInfo::parse(const QByteArray &p,DeviceInfo *o)
{
    if(!o) return false;
    if (p.size() < 2) return false;
    const quint16 protocol = u16(p, 0);
    if (p.size() < (protocol <= LegacyProtocolVersion ? 57 : 54)) return false;
    o->protocol=protocol;
    o->fwMajor=quint8(p[2]); o->fwMinor=quint8(p[3]); o->fwPatch=quint8(p[4]);
    if (o->protocol <= LegacyProtocolVersion) {
        // Firmware up to protocol 9 has no hardware_version: the revision byte follows the
        // firmware version, then a status bitmap, the three temperatures and only then the
        // limits, so everything sits three bytes later than in protocol 10+.
        if (p.size() < 57) return false;
        o->hardware = 1;  // only the LibreVNA 1.0 existed back then
        o->revision = quint8(p[5]);
        o->minHz=u64(p,10); o->maxHz=u64(p,18); o->minIfbw=u32(p,26); o->maxIfbw=u32(p,30); o->maxPoints=u16(p,34);
        o->minPowerCdbm=qint16(u16(p,36)); o->maxPowerCdbm=qint16(u16(p,38)); o->minRbw=u32(p,40); o->maxRbw=u32(p,44);
        o->maxAmplitudePoints=quint8(p[48]); o->maxHarmonicHz=u64(p,49); o->ports=2; o->maxDwellUs=0;
        return true;
    }
    if(p.size()<54) return false;
    o->hardware=quint8(p[5]); o->revision=quint8(p[6]);
    o->minHz=u64(p,7); o->maxHz=u64(p,15); o->minIfbw=u32(p,23); o->maxIfbw=u32(p,27); o->maxPoints=u16(p,31);
    o->minPowerCdbm=qint16(u16(p,33)); o->maxPowerCdbm=qint16(u16(p,35)); o->minRbw=u32(p,37); o->maxRbw=u32(p,41); o->maxAmplitudePoints=quint8(p[45]); o->maxHarmonicHz=u64(p,46);
    // num_ports only arrived in protocol 13 and the dwell time in 14; older packets end before them.
    o->ports=p.size()>54?quint8(p[54]):2; o->maxDwellUs=p.size()>=57?u16(p,55):0;
    return true;
}
bool parsePoint(const QByteArray &p,Point *o)
{
    if (!o || p.size() < 12 || (p.size() - 12) % 9 != 0)
        return false;
    o->frequency=u64(p,0); o->powerCdbm=qint16(u16(p,8)); o->number=u16(p,10);
    const int n=(p.size()-12)/9; if(n<3) return false;
    const int re=12,im=re+4*n,desc=im+4*n;
    o->values.clear();o->stages.clear();o->sources.clear();
    for(int i=0;i<n;++i){o->values<<Complex(f32(p,re+4*i),f32(p,im+4*i));quint8 d=quint8(p[desc+i]);o->stages<<quint8(d>>5);o->sources<<quint8(d&0x1f);}
    return true;
}
QByteArray encodeSweep(quint64 start,quint64 stop,quint16 points,quint32 ifbw,qint16 power,bool standby)
{
    QByteArray payload;
    payload.reserve(31);
    put64(payload, start);
    put64(payload, stop);
    put16(payload, points);
    put32(payload, ifbw);
    put16(payload, quint16(power));
    quint8 flags1 = (1 << 3) | (1 << 2);   // Fixed power, suppress peaks
    if (standby)
        flags1 |= 1 << 0;                   // standby operation: wait for InitiateSweep
    payload.append(char(flags1));
    put16(payload, 1 | (1 << 6));              // Two stages, with port 2 driven in stage 1
    put16(payload, quint16(power));
    put16(payload, 0);                        // No additional dwell
    return payload;
}
bool pointToSweep(const Point &point, SweepPoint *out)
{
    if (!out || point.stages.size() != point.values.size() || point.sources.size() != point.values.size())
        return false;
    const auto ratio = [&](int stage, quint8 receiver, Complex &value) {
        const Complex *signal = nullptr;
        const Complex *reference = nullptr;
        for (qsizetype i = 0; i < point.values.size(); ++i) {
            if (point.stages[i] != stage)
                continue;
            if (!signal && point.sources[i] == receiver)
                signal = &point.values[i];
            if (!reference && (point.sources[i] & 0x10))
                reference = &point.values[i];
        }
        if (!signal || !reference || !(std::abs(*reference) > 1e-20))
            return false;
        value = *signal / *reference;
        return std::isfinite(value.real()) && std::isfinite(value.imag());
    };
    SweepPoint result{double(point.frequency)};
    if (!ratio(0, 0x01, result.s11) || !ratio(0, 0x02, result.s21)
        || !ratio(1, 0x01, result.s12) || !ratio(1, 0x02, result.s22))
        return false;
    *out = result;
    return true;
}
}
