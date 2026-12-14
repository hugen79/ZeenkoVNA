#pragma once
// LiteVNA / NanoVNA V2 binary protocol constants (docs/01-PROTOCOL.md).
#include <cstdint>
#include <QByteArray>
#include <QVector>

namespace Op {
constexpr quint8 NOP = 0x00, INDICATE = 0x0d;
constexpr quint8 READ = 0x10, READ2 = 0x11, READ4 = 0x12, READ8 = 0x13, READFIFO = 0x18;
constexpr quint8 WRITE = 0x20, WRITE2 = 0x21, WRITE4 = 0x22, WRITE8 = 0x23, WRITEFIFO = 0x28;
}

namespace Reg {
constexpr quint8 SWEEP_START = 0x00,     // u64 Hz
                 SWEEP_STEP = 0x10,      // u64 Hz
                 SWEEP_POINTS = 0x20,    // u16
                 VALUES_PER_FREQ = 0x22, // u16
                 DATA_MODE = 0x26,       // u8
                 VALUES_FIFO = 0x30,     // FIFO of 32-byte records
                 AVERAGE = 0x40,         // u8 1..80
                 POWER_LF = 0x41,        // u8
                 POWER_HF = 0x42,        // u8 0..3
                 CHANNELS = 0x44,        // u8: 0 S11+S21, 1 S11, 2 S21
                 UNIX_TIME = 0x58,       // u32 RTC
                 VBAT_MV = 0x5c,         // u16
                 SERIAL = 0xd0,          // 3×u32
                 CAPTURE = 0xee,         // WRITE -> screenshot
                 VARIANT = 0xf0, PROTOCOL = 0xf1, HW_REV = 0xf2,
                 FW_MAJOR = 0xf3, FW_MINOR = 0xf4;
}

constexpr int DATA_MODE_USB = 0, DATA_MODE_RAW = 1, DATA_MODE_EXIT = 2, DATA_MODE_DEVICE_CAL = 3;
constexpr int CHANNELS_BOTH = 0, CHANNELS_S11 = 1, CHANNELS_S21 = 2;

// Little-endian byte representation of an unsigned value.
inline QByteArray leValue(quint64 value, int nBytes)
{
    QByteArray out(nBytes, 0);
    for (int i = 0; i < nBytes; ++i) {
        out[i] = char(value & 0xff);
        value >>= 8;
    }
    return out;
}

// Byte 31 of each FIFO record: CRC over the first 31 bytes.
inline quint8 fifoChecksum(const quint8 *rec)
{
    quint8 c = 0x46;
    for (int i = 0; i < 31; ++i)
        c = quint8((c ^ ((c << 1) | 1)) ^ rec[i]);
    return c;
}

// True if a register write must never be sent (DFU / flash / raw mode).
inline bool isForbiddenWrite(quint8 addr, quint8 op, quint8 value = 0)
{
    if (op == Op::WRITEFIFO)
        return true;
    if (addr >= 0xe0 && addr <= 0xef && addr != Reg::CAPTURE)
        return true;
    if (addr == Reg::DATA_MODE && value == DATA_MODE_RAW)
        return true;
    return false;
}
