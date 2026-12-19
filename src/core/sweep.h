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

// One custom band of a segmented sweep. The planner sorts the bands by frequency and validates
// them; contiguous bands share their boundary sample, so it is measured only once.
struct SweepSegment {
    double startHz = 0.0;
    double stopHz = 0.0;
    int points = 101;
};

constexpr int kMaxSweepSegments = 9;
constexpr int kDefaultSweepSegmentPoints = 101;
// The app's displays, markers and exports are bounded by this trace size (the sweep panel's
// maximum point field and nanoVnaReportedMaxPoints assume the same limit).
constexpr int kMaxSweepPoints = 65535;

struct SweepSegmentPlan {
    QVector<SweepSegment> segments;   // sorted by start frequency
    int totalPoints = 0;
    double startHz = 0.0;
    double stopHz = 0.0;
};

// Validate and prepare a segmented sweep. maxPointsPerSegment is the device's per-sweep limit.
// Bands may be entered in any order; they are sorted here. Overlapping bands are rejected (shared
// endpoints are allowed and their duplicate boundary sample is counted once).
bool planSweepSegments(const QVector<SweepSegment> &segments, int maxPointsPerSegment,
                       SweepSegmentPlan *plan, QString *error);

// Automatic normal-mode splicing: split one linear start/stop range into contiguous passes no
// larger than the device's per-pass limit. The passes share their boundary frequencies (skipped
// once when joining), so the result has exactly totalPoints. Unlike the custom segment list this
// has no nine-band limit; it is internal and the UI only shows a "spliced sweep" hint.
bool planAutoSplice(double startHz, double stopHz, int totalPoints, int maxPointsPerSegment,
                    SweepSegmentPlan *plan, QString *error);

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
