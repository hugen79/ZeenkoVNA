#pragma once
// Device-screen pixel helpers (no GUI, no QtWidgets): both the LiteVNA 0xEE capture
// and the nanoVNA `capture` command return RGB565 big-endian pixels.
#include <QByteArray>

// Expand RGB565 big-endian pixel data to RGB888 (3 bytes per pixel).
// Returns pixelCount*3 bytes; missing input bytes are treated as 0.
QByteArray rgb565beToRgb888(const QByteArray &raw, int pixelCount);

// What a nanoVNA `capture` reply actually contains. A bare `capture` sends raw RGB565 pixels, but
// a firmware that answers with a whole screenshot file (the SD-card dump format, or the compressed
// RLE8 stream behind `capture <arg>`) sends something else entirely. Reading those bytes as
// pixels renders noise *and* leaves the rest of the file queued in the serial buffer, which then
// corrupts the next command's reply - so the caller has to recognise it and resync.
enum class CaptureFormat {
    Pixels,  // raw RGB565, the expected reply
    Bmp,     // "BM": a BMP file or the firmware's packed RLE8 screenshot
    Tiff,    // "II*\0" / "MM\0*": a TIFF file
    Unknown, // neither, and not enough bytes: probably a truncated capture
};

// Classify the first bytes of a capture reply (16 bytes is plenty).
CaptureFormat captureFormat(const QByteArray &prefix);
