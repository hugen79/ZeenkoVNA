#include "dfufile.h"
#include <QFile>
#include <QRegularExpression>
#include <QtEndian>
#include <algorithm>
#include <limits>

int FirmwareImage::size() const
{
    int n = 0;
    for (const FirmwareSegment &s : segments)
        n += int(s.data.size());
    return n;
}

bool FirmwareImage::validateSegments(QString *error) const
{
    if (segments.isEmpty()) {
        *error = "empty firmware image";
        return false;
    }
    // Check half-open intervals in address order, without reordering the caller's writes.
    QList<std::pair<quint64, quint64>> ranges;
    quint64 total = 0;
    for (const FirmwareSegment &seg : segments) {
        const quint64 end = quint64(seg.address) + seg.data.size();
        total += seg.data.size();
        if (seg.data.isEmpty() || end > (quint64(1) << 32) || total > std::numeric_limits<int>::max()) {
            *error = "invalid firmware segment length or address";
            return false;
        }
        ranges.append({seg.address, end});
    }
    std::sort(ranges.begin(), ranges.end());
    for (qsizetype i = 1; i < ranges.size(); ++i) {
        if (ranges[i].first < ranges[i - 1].second) {
            *error = QString("overlapping firmware segments at 0x%1").arg(ranges[i].first, 8, 16, QChar('0'));
            return false;
        }
    }
    return true;
}

static quint32 le32(const char *p)
{
    return quint32(quint8(p[0])) | quint32(quint8(p[1])) << 8 | quint32(quint8(p[2])) << 16
           | quint32(quint8(p[3])) << 24;
}

bool readFirmware(const QString &path, FirmwareImage *image, QString *error, quint32 baseAddress)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = f.errorString();
        return false;
    }
    const QByteArray data = f.readAll();
    *image = FirmwareImage{};
    const QString ext = path.section('.', -1).toLower();
    if (ext == "hex")
        return parseIntelHex(data, image, error);
    if (ext == "dfu")
        return parseDfuSe(data, image, error);
    if (data.isEmpty()) {
        *error = "the file is empty";
        return false;
    }
    image->segments.append(FirmwareSegment{baseAddress, data});
    return true;
}

// Intel HEX: data (00), end (01), extended segment (02) and linear (04) address;
// start addresses (03, 05) are ignored. Contiguous records merge into one segment.
bool parseIntelHex(const QByteArray &text, FirmwareImage *image, QString *error)
{
    if (!image || !error) return false;
    FirmwareImage parsed;
    quint32 upper = 0;
    int lineNo = 0;
    bool eof = false;
    for (const QByteArray &raw : text.split('\n')) {
        ++lineNo;
        const QByteArray line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (eof) {
            *error = QString("record after HEX EOF on line %1").arg(lineNo);
            return false;
        }
        if (line[0] != ':' || line.size() < 11 || (line.size() - 1) % 2 != 0) {
            *error = QString("bad HEX record on line %1").arg(lineNo);
            return false;
        }
        for (int i = 1; i < line.size(); ++i) {
            const char c = line[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                *error = QString("bad HEX digit on line %1").arg(lineNo);
                return false;
            }
        }
        const QByteArray rec = QByteArray::fromHex(line.mid(1));
        if (line[0] != ':' || rec.size() < 5 || rec.size() != 5 + quint8(rec[0])) {
            *error = QString("bad HEX record on line %1").arg(lineNo);
            return false;
        }
        quint8 sum = 0;
        for (char c : rec)
            sum += quint8(c);
        if (sum != 0) {
            *error = QString("HEX checksum error on line %1").arg(lineNo);
            return false;
        }
        const int n = quint8(rec[0]), type = quint8(rec[3]);
        const quint32 offset = quint32(quint8(rec[1])) << 8 | quint8(rec[2]);
        const QByteArray payload = rec.mid(4, n);
        if ((type == 1 && (n != 0 || offset != 0))
            || ((type == 2 || type == 4) && (n != 2 || offset != 0))
            || ((type == 3 || type == 5) && (n != 4 || offset != 0)) || type > 5
            || (type == 0 && (quint64(offset) + n > 0x10000ull
                              || quint64(upper) + offset + n > 0x100000000ull))) {
            *error = QString("invalid HEX record on line %1").arg(lineNo);
            return false;
        }
        if (type == 0) {
            const quint32 addr = upper + offset;
            if (!n) continue;
            auto &segs = parsed.segments;
            for (const FirmwareSegment &s : segs) {
                if (quint64(addr) < quint64(s.address) + s.data.size()
                    && quint64(s.address) < quint64(addr) + n) {
                    *error = QString("overlapping HEX data on line %1").arg(lineNo);
                    return false;
                }
            }
            if (!segs.isEmpty() && quint64(segs.last().address) + segs.last().data.size() == addr)
                segs.last().data += payload;
            else
                segs.append(FirmwareSegment{addr, payload});
        } else if (type == 1) {
            eof = true;
        } else if (type == 2 && n == 2) {
            upper = (quint32(quint8(payload[0])) << 8 | quint8(payload[1])) << 4;
        } else if (type == 4 && n == 2) {
            upper = (quint32(quint8(payload[0])) << 8 | quint8(payload[1])) << 16;
        }
    }
    if (!eof) {
        *error = "missing HEX EOF record";
        return false;
    }
    if (parsed.segments.isEmpty()) {
        *error = "no data in the HEX file";
        return false;
    }
    *image = std::move(parsed);
    return true;
}

quint32 dfuCrc(const QByteArray &data)
{
    static quint32 table[256];
    if (!table[1])
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    quint32 crc = 0xffffffffu;
    for (qsizetype i = 0; i < data.size() - 4; ++i)
        crc = table[(crc ^ quint8(data[i])) & 0xff] ^ (crc >> 8);
    return crc;
}

// DfuSe file: "DfuSe" prefix (11 bytes), targets ("Target" + 268 bytes) with address
// elements, and the 16-byte DFU suffix ending in "UFD", length and CRC.
bool parseDfuSe(const QByteArray &file, FirmwareImage *image, QString *error)
{
    if (!image || !error) return false;
    constexpr int prefix = 11, targetHeader = 274, suffix = 16;
    const char *p = file.constData();
    const qsizetype n = file.size();
    if (n < prefix + targetHeader + suffix || !file.startsWith("DfuSe") || p[5] != 1) {
        *error = "not a DfuSe file";
        return false;
    }
    // ST and dfuse-pack releases differ on whether dwImageSize includes the suffix.
    const qsizetype end = n - suffix;
    const qint64 imageSize = le32(p + 6);
    if (imageSize != n && imageSize != end) {
        *error = "incorrect DfuSe image size";
        return false;
    }
    if (file.mid(end + 8, 3) != "UFD" || p[end + 11] != suffix || le32(p + n - 4) != dfuCrc(file)) {
        *error = "DfuSe file suffix or CRC is wrong";
        return false;
    }
    // The transports open STM32 DFU (0483:df11), alternate setting 0 only. Never flatten
    // targets for other memories into an internal-flash write. FFFF is the DFU wildcard.
    const quint16 pid = qFromLittleEndian<quint16>(p + end + 2);
    const quint16 vid = qFromLittleEndian<quint16>(p + end + 4);
    if ((pid != 0xdf11 && pid != 0xffff) || (vid != 0x0483 && vid != 0xffff)
        || p[10] != 1 || file.mid(prefix, 6) != "Target" || p[prefix + 6] != 0) {
        *error = "unsupported DfuSe device or target (expected STM32 internal flash, alternate setting 0)";
        return false;
    }
    qsizetype at = prefix + targetHeader;
    const quint32 elements = le32(p + prefix + 270);
    if (qint64(le32(p + prefix + 266)) != end - at || !elements || qint64(elements) > (end - at) / 9) {
        *error = "bad DfuSe target size or element count";
        return false;
    }
    FirmwareImage parsed;
    for (quint32 e = 0; e < elements; ++e) {
        if (end - at < 8) {
            *error = "bad DfuSe element";
            return false;
        }
        const quint32 addr = le32(p + at), size = le32(p + at + 4);
        at += 8;
        if (!size || qint64(size) > end - at) {
            *error = "bad DfuSe element size";
            return false;
        }
        parsed.segments.append(FirmwareSegment{addr, file.mid(at, size)});
        at += size;
    }
    if (at != end) {
        *error = "unexpected bytes after DfuSe elements";
        return false;
    }
    if (!parsed.validateSegments(error)) return false;
    *image = std::move(parsed);
    return true;
}

int FlashLayout::size() const
{
    int n = 0;
    for (auto [count, bytes] : sectors)
        n += count * bytes;
    return n;
}

quint32 FlashLayout::pageStart(quint32 address) const
{
    quint32 at = base;
    for (auto [count, bytes] : sectors) {
        const quint32 end = at + quint32(count) * quint32(bytes);
        if (address >= at && address < end)
            return at + (address - at) / quint32(bytes) * quint32(bytes);
        at = end;
    }
    return address;
}

int FlashLayout::pageSize(quint32 address) const
{
    quint32 at = base;
    for (auto [count, bytes] : sectors) {
        const quint32 end = at + quint32(count) * quint32(bytes);
        if (address >= at && address < end)
            return bytes;
        at = end;
    }
    return 0;
}

// "@Internal Flash  /0x08000000/064*0002Kg" or with several groups "/04*016Kg,01*064Kg".
FlashLayout parseFlashLayout(const QString &s, bool *ok)
{
    if (ok) *ok = false;
    FlashLayout layout;
    static const QRegularExpression head(R"(\A\s*@Internal\s+Flash\s*/\s*0x([0-9a-f]{1,8})\s*/([^/]+)\z)",
                                         QRegularExpression::CaseInsensitiveOption);
    // DfuSe attribute 'g' means readable, erasable and writable. A malformed group cannot
    // simply be skipped: doing so shifts all subsequent erase addresses.
    static const QRegularExpression group(R"(\A\s*(\d+)\s*\*\s*(\d+)\s*([BKM]?)\s*g\s*\z)");
    const auto m = head.match(s);
    if (!m.hasMatch() || m.captured(1).toUInt(nullptr, 16) != layout.base) return {};
    int remaining = std::numeric_limits<int>::max();
    for (const QString &g : m.captured(2).split(',')) {
        const auto gm = group.match(g);
        if (!gm.hasMatch()) return {};
        const QString unit = gm.captured(3);
        const int mult = unit == "K" ? 1024 : unit == "M" ? 1024 * 1024 : 1;
        const int count = gm.captured(1).toInt(), size = gm.captured(2).toInt();
        if (count <= 0 || size <= 0 || size > remaining / count / mult) return {};
        remaining -= count * size * mult;
        layout.sectors.append({count, size * mult});
    }
    if (ok) *ok = true;
    return layout;
}
