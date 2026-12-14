#pragma once
// Sweep data and device model shared by both drivers.
#include <complex>
#include <QMetaType>
#include <QString>
#include <QVector>

using Complex = std::complex<double>;

struct SweepPoint {
    double freqHz = 0;
    Complex s11{0, 0};
    Complex s21{0, 0};
    // Reverse parameters are populated only by a true two-port VNA (LibreVNA).
    Complex s12{0, 0};
    Complex s22{0, 0};
};

struct DeviceInfo {
    QString model;        // "NanoVNA-H", "NanoVNA-H4", "LiteVNA", ...
    int fwMajor = 0, fwMinor = 0;
    int maxPoints = 101;
    double minHz = 10e3, maxHz = 2e9;
    // Rated sweep width: what the "Full range" preset reaches. Hand entry may go further
    // (the LiteVNA sweeps above 6.3 GHz on harmonics), exactly like WebVNA's sweepMaxHz.
    double sweepMaxHz = 6.3e9;
    int variant = 0, hardware = 0, protocol = 0;
    bool binary = false;  // true = LiteVNA/NanoVNA-V2 binary protocol; false = nanoVNA v1 text
    double minPowerDbm = -40.0, maxPowerDbm = 0.0;
};

// USB IDs (for port auto-detection and DFU).
constexpr int USB_VID_STM32 = 0x0483;   // nanoVNA-H/H4 CDC + STM32 DFU bootloader
constexpr int USB_PID_NANOVNA = 0x5740; // nanoVNA-H / nanoVNA-H4
constexpr int USB_PID_DFU = 0xdf11;     // STM32 DFU bootloader
constexpr int USB_VID_CYPRESS = 0x04b4; // LiteVNA / NanoVNA V2 family
constexpr int USB_PID_LITEVNA = 0x0008; // LiteVNA, NanoVNA V2/V2Plus/V2Plus4
