#include "imaging.h"

QByteArray rgb565beToRgb888(const QByteArray &raw, int pixelCount)
{
    if (pixelCount <= 0)
        return {};
    QByteArray out(pixelCount * 3, '\0');
    const uchar *src = reinterpret_cast<const uchar *>(raw.constData());
    uchar *dst = reinterpret_cast<uchar *>(out.data());
    for (int i = 0; i < pixelCount; ++i) {
        const int o = i * 2;
        const unsigned v = (o + 1 < raw.size()) ? ((unsigned(src[o]) << 8) | src[o + 1]) : 0u;
        dst[i * 3 + 0] = uchar(((v >> 11) & 0x1f) * 255 / 31);
        dst[i * 3 + 1] = uchar(((v >> 5) & 0x3f) * 255 / 63);
        dst[i * 3 + 2] = uchar((v & 0x1f) * 255 / 31);
    }
    return out;
}

CaptureFormat captureFormat(const QByteArray &prefix)
{
    // "BM" is the BMP magic; the firmware's RLE8 capture starts with the same two bytes (its header
    // is a packed {magic, width, height, bpp, compression} struct). Both are image files, not pixels.
    if (prefix.size() >= 2 && prefix[0] == 'B' && prefix[1] == 'M')
        return CaptureFormat::Bmp;
    // TIFF: "II*\0" (little endian) or "MM\0*" (big endian).
    if (prefix.size() >= 4) {
        const uchar *p = reinterpret_cast<const uchar *>(prefix.constData());
        if ((p[0] == 'I' && p[1] == 'I' && p[2] == 0x2a && p[3] == 0x00)
            || (p[0] == 'M' && p[1] == 'M' && p[2] == 0x00 && p[3] == 0x2a))
            return CaptureFormat::Tiff;
    }
    return prefix.isEmpty() ? CaptureFormat::Unknown : CaptureFormat::Pixels;
}
