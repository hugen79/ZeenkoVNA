// Unit tests for the ported VNA math (calibration + formats), no hardware needed.
#include "calibration.h"
#include "calibration12.h"
#include "formats.h"
#include "analysis.h"
#include "accumulator.h"
#include "sweepavere.h"
#include "tdr.h"
#include "fft.h"
#include "settings.h"
#include "calslot.h"
#include "export.h"
#include "simulator.h"
#include "dfuusb.h"
#include "units.h"
#include "imaging.h"
#include "nanovna.h"
#include "protocol.h"
#include "librecal.h"
#include "litevna.h"
#include "sweeppass.h"
#include "ecalcapture.h"
#include "librevna/protocol.h"
#include "markerpixmap.h"
#include "smithpick.h"
#include "panelcaps.h"
#include "deviceservice.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <cstdio>
#include <cmath>
#include <limits>

static int g_failures = 0;

static bool near(double a, double b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol;
}
static bool nearC(const Complex &a, const Complex &b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol;
}
static void check(bool ok, const char *msg)
{
    std::printf("%s %s\n", ok ? "ok  :" : "FAIL:", msg);
    if (!ok) ++g_failures;
}

struct SyntheticCalDirection {
    Complex directivity, sourceMatch, reflectionTracking;
    Complex loadMatch, transmissionTracking, isolation;
};

// Generate raw data independently with the reference implementation's documented measurement model.
static SweepPoint measureCal12(const SweepPoint &dut, const SyntheticCalDirection &forward,
                               const SyntheticCalDirection &reverse)
{
    const Complex one{1.0, 0.0};
    const Complex cross = dut.s21 * dut.s12;
    const Complex p = dut.s11 + forward.loadMatch * cross / (one - forward.loadMatch * dut.s22);
    const Complex q = dut.s22 + reverse.loadMatch * cross / (one - reverse.loadMatch * dut.s11);
    return {
        dut.freqHz,
        forward.directivity + forward.reflectionTracking * p / (one - forward.sourceMatch * p),
        forward.isolation + forward.transmissionTracking * dut.s21
            / ((one - forward.sourceMatch * p) * (one - forward.loadMatch * dut.s22)),
        reverse.isolation + reverse.transmissionTracking * dut.s12
            / ((one - reverse.sourceMatch * q) * (one - reverse.loadMatch * dut.s11)),
        reverse.directivity + reverse.reflectionTracking * q / (one - reverse.sourceMatch * q),
    };
}

static bool nearCal12Point(const SweepPoint &a, const SweepPoint &b)
{
    return a.freqHz == b.freqHz && nearC(a.s11, b.s11) && nearC(a.s21, b.s21)
        && nearC(a.s12, b.s12) && nearC(a.s22, b.s22);
}

static void testLibreVnaProtocol()
{
    using namespace LibreVnaProtocol;
    const QByteArray ack = encode(Packet::Ack, {});
    QByteArray corrupt = encode(Packet::DeviceInfo, QByteArray::fromHex("5aff1f00"));
    corrupt[corrupt.size() - 1] = char(corrupt.at(corrupt.size() - 1) ^ 1);
    QByteArray stream = corrupt + ack.left(5);
    Frame frame{};
    quint64 rejected = 0;
    check(!decodeOne(&stream, &frame, &rejected) && rejected == 1 && stream == ack.left(5),
          "librevna: reject one corrupt frame and keep the next partial frame");
    stream += ack.mid(5);
    check(decodeOne(&stream, &frame, &rejected) && frame.type == Packet::Ack && frame.payload.isEmpty()
              && stream.isEmpty() && rejected == 1,
          "librevna: complete the next frame after a fragmented read");

    // 100 MHz, -10 dBm, point 3. Each stage has two receivers and one reference.
    const QByteArray payload = QByteArray::fromHex(
        "00e1f5050000000018fc0300"
        "0000803f000000000000004000000000000000c000008040"
        "000000000000803f000000000000803f0000000000000000"
        "010211212232");
    stream = encode(Packet::Datapoint, payload);
    stream.replace(stream.size() - 4, 4, QByteArray(4, '\0'));
    Point raw;
    SweepPoint sample;
    const SweepPoint expected{100e6, {0.5, 0.0}, {0.0, 0.5}, {0.0, 0.25}, {-0.5, 0.0}};
    check(decodeOne(&stream, &frame, &rejected) && frame.type == Packet::Datapoint && rejected == 1
              && parsePoint(frame.payload, &raw) && raw.number == 3 && raw.powerCdbm == -1000
              && pointToSweep(raw, &sample) && nearCal12Point(sample, expected),
          "librevna: decode distinct S11, S21, S12 and S22 from a two-stage datapoint");

    // DeviceInfo layout changed in protocol 10: up to protocol 9 the revision follows the firmware
    // version, then a status bitmap and three temperatures, so the limits start three bytes later.
    const auto append16 = [](QByteArray &b, quint16 v) { b.append(char(v & 0xff)).append(char(v >> 8)); };
    const auto append32 = [](QByteArray &b, quint32 v) {
        for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xff));
    };
    const auto append64 = [](QByteArray &b, quint64 v) {
        for (int i = 0; i < 8; ++i) b.append(char((v >> (8 * i)) & 0xff));
    };
    const auto limits = [&](QByteArray &b) {
        append64(b, 10'000);            // min Hz
        append64(b, 6'000'000'000);     // max Hz
        append32(b, 2);                 // min IF bandwidth
        append32(b, 100'000);           // max IF bandwidth
        append16(b, 10'001);            // max points
        append16(b, quint16(-4000));    // min power (cdBm)
        append16(b, 0);                 // max power
        append32(b, 1);                 // min RBW
        append32(b, 50'000);            // max RBW
    };

    QByteArray legacy;
    append16(legacy, 8);                       // protocol 8 (LibreVNA v1.2.x)
    legacy.append(char(1)).append(char(2)).append(char(1)).append('D');  // fw 1.2.1, revision D
    legacy.append(char(0x44)).append(char(30)).append(char(31)).append(char(32));
    limits(legacy);
    legacy.append(char(64));                   // max amplitude points
    append64(legacy, 13'000'000'000ull);       // max harmonic
    LibreVnaProtocol::DeviceInfo legacyInfo;
    check(LibreVnaProtocol::DeviceInfo::parse(legacy, &legacyInfo) && legacyInfo.protocol == 8
              && legacyInfo.hardware == 1 && legacyInfo.revision == 'D'
              && legacyInfo.minHz == 10'000 && legacyInfo.maxHz == 6'000'000'000ull
              && legacyInfo.maxPoints == 10'001 && legacyInfo.ports == 2
              && legacyInfo.maxDwellUs == 0,
          "librevna: protocol 8 device info uses the legacy layout");

    QByteArray modern;
    append16(modern, 13);
    modern.append(char(1)).append(char(6)).append(char(5)).append(char(0x01)).append('B');
    limits(modern);
    modern.append(char(64));
    append64(modern, 13'000'000'000ull);
    modern.append(char(2));                    // num_ports (protocol 13)
    LibreVnaProtocol::DeviceInfo modernInfo;
    check(LibreVnaProtocol::DeviceInfo::parse(modern, &modernInfo) && modernInfo.protocol == 13
              && modernInfo.hardware == 0x01 && modernInfo.revision == 'B'
              && modernInfo.maxPoints == 10'001 && modernInfo.ports == 2
              && modernInfo.maxDwellUs == 0,
          "librevna: protocol 13 device info parses without the dwell-time field");

    modern.append(char(0)).append(char(0));   // dwell time (protocol 14)
    LibreVnaProtocol::DeviceInfo withDwell;
    check(LibreVnaProtocol::DeviceInfo::parse(modern, &withDwell) && withDwell.maxDwellUs == 0,
          "librevna: protocol 14 device info accepts the appended dwell time");

    QByteArray truncated = legacy.left(20);
    LibreVnaProtocol::DeviceInfo rejectedInfo;
    check(!LibreVnaProtocol::DeviceInfo::parse(truncated, &rejectedInfo),
          "librevna: a truncated legacy device info is rejected");

    // Standby operation: bit 0 of the configuration byte, everything else unchanged.
    const QByteArray freeRunning = encodeSweep(10e6, 100e6, 201, 1000, -1000);
    const QByteArray standby = encodeSweep(10e6, 100e6, 201, 1000, -1000, true);
    check(quint8(freeRunning.at(24)) == 0b0000'1100,
          "librevna: free-running settings set fixed power and suppress peaks");
    check(quint8(standby.at(24)) == 0b0000'1101,
          "librevna: standby settings add bit 0 of the configuration byte");
    check(standby.size() == freeRunning.size() && standby.mid(0, 24) == freeRunning.mid(0, 24)
              && standby.mid(25) == freeRunning.mid(25),
          "librevna: standby changes nothing but the configuration byte");

    // The trigger is packet type 32 and survives a frame round trip.
    QByteArray trigger = encode(Packet::InitiateSweep, {});
    Frame triggerFrame{};
    quint64 triggerBad = 0;
    check(decodeOne(&trigger, &triggerFrame, &triggerBad) && triggerFrame.type == Packet::InitiateSweep
              && triggerFrame.payload.isEmpty() && trigger.isEmpty() && triggerBad == 0,
          "librevna: the sweep trigger is packet type 32 with an empty payload");
}

// LiteVNA FIFO and LibreVNA free-running datapoints share this pass collector.
// Tag all channels by pass so that an apparently complete but mixed grid fails.
static void testMeasuredSweepPass()
{
    const auto point = [](int pass, int i) {
        const double tag = 10 * pass + i;
        return SweepPoint{1e6 + i, {tag, 1}, {tag, 2}, {tag, 3}, {tag, 4}};
    };
    for (const QVector<int> &indices : {QVector<int>{0, 1, 1, 3, 4}, QVector<int>{1, 2, 3, 4},
                                        QVector<int>{0, 1, 2, 3}, QVector<int>{0, 1, 3, 4, 2}}) {
        MeasuredSweepPass pass(5);
        for (int i : indices)
            pass.append(i, point(1, i));
        check(!pass.complete() && pass.takeComplete().isEmpty(),
              "litevna: no interpolation, endpoint copying or late filling of a missing index");
    }

    MeasuredSweepPass pass(5);
    for (int i : {3, 4})
        pass.append(i, point(1, i));
    for (int i : {0, 1, 2})
        pass.append(i, point(2, i));
    check(pass.preview().size() == 3 && nearCal12Point(pass.preview().first(), point(2, 0))
              && pass.takeComplete().isEmpty(),
          "librevna: a mid-pass probe plus the next prefix is preview only");
    for (int i : {0, 1, 2, 3, 4})
        pass.append(i, point(3, i));
    const auto result = pass.takeComplete();
    bool samePass = result.size() == 5;
    for (int i = 0; i < result.size(); ++i)
        samePass &= nearCal12Point(result[i], point(3, i));
    check(samePass, "binary sweep: a new zero replaces the old prefix on all four channels");

    MeasuredSweepPass corrupt(3);
    corrupt.append(0, point(1, 0));
    corrupt.discard();  // e.g. the next zero failed its checksum
    corrupt.append(1, point(2, 1));
    corrupt.append(2, point(2, 2));
    check(corrupt.takeComplete().isEmpty(),
          "binary sweep: a corrupt record cannot hide the start of another pass");
}

static void testCalibration12()
{
    using namespace calibration12;
    const Complex one{1.0, 0.0};
    const SweepPoint dut{1e9, {0.15, -0.1}, {0.7, 0.2}, {0.2, -0.1}, {-0.1, 0.03}};
    TwelveTermInput ideal;
    ideal.gammas = {{one}, {-one}, {{}}};
    ideal.openP1 = {{dut.freqHz, one, {}, {}, {}}};
    ideal.shortP1 = {{dut.freqHz, -one, {}, {}, {}}};
    ideal.loadP1 = {{dut.freqHz}};
    ideal.openP2 = {{dut.freqHz, {}, {}, {}, one}};
    ideal.shortP2 = {{dut.freqHz, {}, {}, {}, -one}};
    ideal.loadP2 = {{dut.freqHz}};
    ideal.thru = {{dut.freqHz, {}, one, one, {}}};

    const auto idealTerms = TwelveTerm::solve(ideal);
    check(idealTerms.has_value(), "12-term ideal SOLT solves without known thru or isolation");
    if (idealTerms) {
        const auto corrected = idealTerms->apply({dut});
        check(corrected.size() == 1 && nearCal12Point(corrected[0], dut),
              "12-term ideal SOLT preserves all four S-parameters");
    }

    SolveError error;
    TwelveTermInput invalid = ideal;
    invalid.thru.clear();
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::MissingStandard
              && QByteArray(error.standard) == "thru",
          "12-term solver reports a missing standard");
    invalid = ideal;
    invalid.gammas.shrt = ideal.gammas.open;
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::Degenerate && error.index == 0,
          "12-term solver reports indistinguishable reflection standards");
    invalid = ideal;
    invalid.thruTrue = QVector<SweepPoint>{{dut.freqHz}};
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::UnusableThrough && error.index == 0,
          "12-term solver rejects a known thru with zero transmission");

    // Robustness guards ported from the reference implementation's WebVNA hardening pass. A glitched capture must not
    // sail through the magnitude comparisons and leave NaN error terms behind.
    invalid = ideal;
    invalid.openP1[0].s11 = Complex{std::nan(""), 0.0};
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::NonFinite && error.index == 0,
          "12-term solver rejects a non-finite standard measurement");
    invalid = ideal;
    invalid.thru[0].s21 = Complex{0.0, std::numeric_limits<double>::infinity()};
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::NonFinite && error.index == 0,
          "12-term solver rejects a non-finite THROUGH measurement");
    invalid = ideal;
    invalid.thru[0].freqHz += 5.0e6;
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::ThroughGrid && error.index == 0,
          "12-term solver rejects a THROUGH measured on another frequency grid");
    invalid = ideal;
    {
        const SweepPoint dead{ideal.thru[0].freqHz, {}, {1e-6, 0.0}, {1e-6, 0.0}, {}};
        invalid.thru = {dead};
    }
    check(!TwelveTerm::solve(invalid, &error) && error.code == SolveError::Code::UnusableThrough && error.index == 0,
          "12-term solver rejects a THROUGH without usable transmission");

    // Swapped OPEN/SHORT fit exactly, but solve to |source match| = 2: a real reflectometer cannot
    // have that, so the user gets a diagnostic instead of a confidently wrong correction.
    TwelveTermInput swapped;
    swapped.gammas = {{one}, {-one}, {{}}};
    const Complex implausible[3] = {Complex{-1.0, 0.0}, Complex{-1.0 / 3.0, 0.0}, Complex{}};
    swapped.openP1 = {{dut.freqHz, implausible[0], {}, {}, {}}};
    swapped.shortP1 = {{dut.freqHz, implausible[1], {}, {}, {}}};
    swapped.loadP1 = {{dut.freqHz, implausible[2], {}, {}, {}}};
    swapped.openP2 = {{dut.freqHz, {}, {}, {}, implausible[0]}};
    swapped.shortP2 = {{dut.freqHz, {}, {}, {}, implausible[1]}};
    swapped.loadP2 = {{dut.freqHz, {}, {}, {}, implausible[2]}};
    swapped.thru = {{dut.freqHz, {}, one, one, {}}};
    check(!TwelveTerm::solve(swapped, &error) && error.code == SolveError::Code::ImplausibleStandards
              && error.index == 0,
          "12-term solver rejects solved terms with |directivity| or |source match| above 1");

    const auto describeText = [](SolveError value) {
        const SolveErrorText text = describe(value);
        QString joined = text.text;
        for (int i = 0; i < text.args.size(); ++i)
            joined.replace(QStringLiteral("{%1}").arg(i), text.args[i]);
        return joined;
    };
    check(describeText({SolveError::Code::MissingStandard, "thru", -1}).contains(QStringLiteral("thru"))
              && describeText({SolveError::Code::Degenerate, nullptr, 4}).contains(QStringLiteral("point 5"))
              && describeText({SolveError::Code::NonFinite, nullptr, 0}).contains(QStringLiteral("finite"))
              && describeText({SolveError::Code::ThroughGrid, nullptr, 1}).contains(QStringLiteral("grid"))
              && describeText({SolveError::Code::ImplausibleStandards, nullptr, 2}).contains(QStringLiteral("OPEN"))
              && describeText({SolveError::Code::UnusableThrough, nullptr, 3}).contains(QStringLiteral("THROUGH")),
          "12-term solve diagnostics name the standard or point and what to check");

    TwelveTermInput input;
    input.gammasP2.emplace();
    input.thruTrue.emplace();
    input.isolation.emplace();
    QVector<SweepPoint> rawOnGrid, truthOnGrid, rawOffGrid, truthOffGrid;
    const auto forwardAt = [](double t) -> SyntheticCalDirection {
        return {{0.03 + 0.02 * t, 0.01}, {0.12, -0.05}, {0.85, 0.15},
                {-0.03, 0.09}, {0.9, 0.07 + 0.2 * t}, {0.003, -0.001}};
    };
    const auto reverseAt = [](double t) -> SyntheticCalDirection {
        return {{-0.02, 0.04}, {0.05, 0.08 + 0.07 * t}, {0.91, -0.12},
                {-0.04 + 0.2 * t, -0.06}, {0.78, -0.16}, {-0.001, 0.004}};
    };
    const auto directionMatches = [](const Direction &direction, qsizetype i, const SyntheticCalDirection &want) {
        return nearC(direction.directivity.value(i), want.directivity)
            && nearC(direction.sourceMatch.value(i), want.sourceMatch)
            && nearC(direction.reflectionTracking.value(i), want.reflectionTracking)
            && nearC(direction.loadMatch.value(i), want.loadMatch)
            && nearC(direction.transmissionTracking.value(i), want.transmissionTracking)
            && nearC(direction.isolation.value(i), want.isolation);
    };
    for (int i = 0; i < 2; ++i) {
        const double f = (1 + i) * 1e9;
        const Complex open1{0.98, -0.04}, short1{-0.95, 0.08}, load1{0.02, 0.01};
        const Complex open2{0.93, -0.06}, short2{-0.99, 0.02}, load2{0.01, -0.03};
        input.gammas.open << open1;
        input.gammas.shrt << short1;
        input.gammas.load << load1;
        input.gammasP2->open << open2;
        input.gammasP2->shrt << short2;
        input.gammasP2->load << load2;
        const auto measure = [&](const SweepPoint &point) {
            return measureCal12(point, forwardAt(i), reverseAt(i));
        };
        input.openP1 << measure({f, open1, {}, {}, {}});
        input.shortP1 << measure({f, short1, {}, {}, {}});
        input.loadP1 << measure({f, load1, {}, {}, {}});
        input.openP2 << measure({f, {}, {}, {}, open2});
        input.shortP2 << measure({f, {}, {}, {}, short2});
        input.loadP2 << measure({f, {}, {}, {}, load2});
        const SweepPoint thru{f, {0.03, 0.02}, {0.71, -0.23}, {0.69, -0.25}, {-0.01, 0.04}};
        *input.thruTrue << thru;
        input.thru << measure(thru);
        *input.isolation << measure({f});
        truthOnGrid << SweepPoint{f, dut.s11, dut.s21, dut.s12, dut.s22};
        rawOnGrid << measure(truthOnGrid.last());
    }
    truthOffGrid = {{0.5e9, dut.s11, dut.s21, dut.s12, dut.s22},
                    {1.5e9, dut.s11, dut.s21, dut.s12, dut.s22},
                    {2.5e9, dut.s11, dut.s21, dut.s12, dut.s22}};
    rawOffGrid << measureCal12(truthOffGrid[0], forwardAt(0.0), reverseAt(0.0))
               << measureCal12(truthOffGrid[1], forwardAt(0.5), reverseAt(0.5))
               << measureCal12(truthOffGrid[2], forwardAt(1.0), reverseAt(1.0));

    const auto solved = TwelveTerm::solve(input, &error);
    check(solved.has_value() && error.code == SolveError::Code::None,
          "12-term SOLT solves with separate port standards, known thru, and isolation");
    if (!solved)
        return;
    check(solved->freqs == QVector<double>{1e9, 2e9}
              && directionMatches(solved->forward, 0, forwardAt(0.0))
              && directionMatches(solved->forward, 1, forwardAt(1.0))
              && directionMatches(solved->reverse, 0, reverseAt(0.0))
              && directionMatches(solved->reverse, 1, reverseAt(1.0)),
          "12-term SOLT recovers all twelve complex error terms at both frequencies");
    const auto onGrid = solved->apply(rawOnGrid);
    check(onGrid.size() == 2 && nearCal12Point(onGrid[0], truthOnGrid[0]) && nearCal12Point(onGrid[1], truthOnGrid[1]),
          "12-term SOLT corrects a nonreciprocal DUT on the calibration grid");
    const auto offGrid = solved->apply(rawOffGrid);
    check(offGrid.size() == 3 && nearCal12Point(offGrid[0], truthOffGrid[0])
              && nearCal12Point(offGrid[1], truthOffGrid[1]) && nearCal12Point(offGrid[2], truthOffGrid[2]),
          "12-term SOLT interpolates complex terms and clamps below and above the calibration grid");

    CalData cal;
    cal.freqs = solved->freqs;
    cal.kit = idealKit();
    for (const SweepPoint &point : input.openP1)
        cal.open.append(point.s11);
    for (const SweepPoint &point : input.shortP1)
        cal.shrt.append(point.s11);
    for (const SweepPoint &point : input.loadP1)
        cal.load.append(point.s11);
    CalData restoredCal;
    Correction correction;
    QString parseError;
    std::optional<TwelveTerm> restored;
    const QJsonObject saved = calDataToJson(cal, correction, solved);
    check(calDataFromJson(saved, &restoredCal, &correction, &parseError, &restored) && restored
              && nearCal12Point(restored->apply(rawOnGrid).first(), truthOnGrid.first()),
          "12-term calibration slot roundtrip preserves correction");
}

// A fake STM32 DfuSe bootloader: enough of the state machine (SET_ADDRESS, ERASE_PAGE, DNLOAD,
// UPLOAD, GETSTATUS) to run the whole flash/erase/verify sequence without hardware. It proves the
// transport-independent protocol code that the Linux (libusb) and Windows paths both use.
class MockDfuTransport : public DfuTransport
{
public:
    static constexpr quint32 kBase = 0x08000000;
    QByteArray flash = QByteArray(4 * 4096, '\xFF');
    int erases = 0;
    bool manifested = false;
    // Transfer counters: the update speed is dominated by how many control transfers the protocol
    // needs, so the tests below pin the count down instead of only checking the flash content.
    int setAddresses = 0;
    int dataDownloads = 0;
    int uploads = 0;
    int statusReads = 0;
    int aborts = 0;
    // A bootloader that reports DNBUSY for a while, with a deliberately huge bwPollTimeout (the
    // STM32F072 does this on some USB ports), and/or stalls the status pipe while busy.
    int busyReads = 0;
    int busyPollMs = 5000;
    int stallReads = 0;
    // Status stalls once the given number of UPLOAD reads has completed (verify path coverage).
    int stallOnStatusAfterUploads = 0;
    int manifestReads = 0;
    // Simulate the legacy STTub30 transient appIDLE (0) status.
    int appIdleReads = 0;            // consume at any GETSTATUS
    int appIdleAfterNextDnload = 0;  // begin consuming with the status after the next DNLOAD
    int appIdlePending = 0;
    // Number of dfuMANIFEST answers after the leave request; >0: that many, then the device stops
    // answering (normal F072 move); -1: keep answering forever (for timeout tests).
    int leaveManifestReplies = 0;
    int leaveStatusError = 0;   // nonzero: a rejected leave reports bStatus while in dfuIDLE
    int transfers() const { return setAddresses + dataDownloads + uploads + erases + statusReads; }

    bool out(quint8 request, quint16 value, const QByteArray &data) override
    {
        stall = false;
        switch (request) {
        case 0x01:  // DNLOAD
            if (appIdleAfterNextDnload > 0) {
                appIdlePending = appIdleAfterNextDnload;
                appIdleAfterNextDnload = 0;
            }
            if (data.isEmpty()) {  // zero-length download: manifest and run
                manifested = true;
                return true;
            }
            if (value == 0) {  // DfuSe command in block 0
                if (quint8(data.at(0)) == 0x21) {  // SET_ADDRESS
                    ++setAddresses;
                    m_address = le32(data);
                    return true;
                }
                if (quint8(data.at(0)) == 0x41) {  // ERASE_PAGE
                    const int off = int(le32(data) - kBase);
                    const int page = 4096;
                    if (off < 0 || off + page > flash.size())
                        return false;
                    flash.replace(off, page, QByteArray(page, '\xFF'));
                    ++erases;
                    return true;
                }
                return false;
            }
            {  // data block at the current pointer
                const int off = int(m_address - kBase);
                if (off < 0 || off + data.size() > flash.size())
                    return false;
                ++dataDownloads;
                flash.replace(off, data.size(), data);
                m_address += quint32(data.size());
                return true;
            }
        case 0x04:  // CLRSTATUS
            return true;
        case 0x06:  // ABORT
            ++aborts;
            return true;
        default:
            return false;
        }
    }

    bool in(quint8 request, quint16 value, int length, QByteArray *data) override
    {
        Q_UNUSED(value);
        stall = false;
        if (request == 0x03) {  // GETSTATUS
            ++statusReads;
            if (stallOnStatusAfterUploads > 0 && uploads >= stallOnStatusAfterUploads) {
                --stallOnStatusAfterUploads;
                stall = true;
                error = QStringLiteral("status pipe stalled during verify");
                return false;
            }
            if (manifested) {
                if (leaveStatusError != 0) {
                    *data = QByteArray(6, '\0');
                    (*data)[0] = char(leaveStatusError);
                    (*data)[4] = 0x02;  // dfuIDLE, but the request was rejected
                    return true;
                }
                if (leaveManifestReplies != 0) {
                    // The F072-style bootloader keeps answering in dfuMANIFEST while the host polls;
                    // the F303 resets straight away (the branch below).
                    if (leaveManifestReplies > 0)
                        --leaveManifestReplies;
                    *data = QByteArray(6, '\0');
                    (*data)[4] = 0x07;  // dfuMANIFEST
                    ++manifestReads;
                    return true;
                }
                // After the manifest download the real device resets, so the handle stops answering.
                error = QStringLiteral("device reset");
                return false;
            }
            if (appIdlePending > 0) {
                --appIdlePending;
                *data = QByteArray(6, '\0');
                (*data)[4] = 0x00;  // STTub30 transient appIDLE
                return true;
            }
            if (appIdleReads > 0) {
                --appIdleReads;
                *data = QByteArray(6, '\0');
                (*data)[4] = 0x00;  // STTub30 transient appIDLE
                return true;
            }
            if (stallReads > 0) {   // a busy bootloader STALLing the status pipe, as some do
                --stallReads;
                stall = true;
                error = QStringLiteral("control pipe stalled");
                return false;
            }
            if (busyReads > 0) {    // still erasing/writing: DNBUSY with the reported poll timeout
                --busyReads;
                *data = QByteArray(6, '\0');
                (*data)[1] = char(busyPollMs & 0xff);
                (*data)[2] = char((busyPollMs >> 8) & 0xff);
                (*data)[3] = char((busyPollMs >> 16) & 0xff);
                (*data)[4] = 0x04;  // dfuDNBUSY
                return true;
            }
            *data = QByteArray(6, '\0');   // no error, no poll delay, dfuIDLE
            (*data)[4] = 0x02;
            return true;
        }
        if (request == 0x02) {  // UPLOAD
            const int off = int(m_address - kBase);
            if (off < 0 || off + length > flash.size())
                return false;
            ++uploads;
            *data = flash.mid(off, length);
            m_address += quint32(length);
            return true;
        }
        return false;
    }

    QString layout() override { return QStringLiteral("@Internal Flash /0x08000000/04*004Kg"); }

private:
    static quint32 le32(const QByteArray &d)
    {
        return quint32(quint8(d.at(1))) | quint32(quint8(d.at(2))) << 8 | quint32(quint8(d.at(3))) << 16
               | quint32(quint8(d.at(4))) << 24;
    }
    quint32 m_address = kBase;
};

// The STTub30/F303 combination needs paced status polls; the same transport on the 128 KB F072
// must stay on the fast path so its large knob of bwPollTimeout does not make updates crawl.
class PacedMockDfuTransport : public MockDfuTransport
{
public:
    explicit PacedMockDfuTransport(bool big) : m_big(big) {}
    bool pacedStatusPolling() const override { return true; }
    QString layout() override
    {
        return m_big ? QStringLiteral("@Internal Flash /0x08000000/128*0002Kg")
                     : QStringLiteral("@Internal Flash /0x08000000/64*0002Kg");
    }

private:
    bool m_big;
};

static void testDisplayDefaults()
{
    // nanoVNA and LiteVNA use the reference implementation's `default_traces()`.
    for (int family = 0; family <= 1; ++family) {
        const AppSettings s = defaultAppSettingsForProfile(family);
        check(s.traces[0].channel == 0 && s.traces[0].fmt == int(Format::LogMag) && s.traces[0].chart == 0,
              "defaults: TR1 is S11 LOGMAG on chart 1");
        check(s.traces[1].channel == 0 && s.traces[1].fmt == int(Format::Swr) && s.traces[1].chart == -1,
              "defaults: TR2 is S11 SWR, switched off");
        check(s.traces[2].channel == 0 && s.traces[2].fmt == int(Format::Smith) && s.traces[2].chart == 1,
              "defaults: TR3 is S11 SMITH on chart 2");
        check(s.traces[3].channel == 1 && s.traces[3].fmt == int(Format::LogMag) && s.traces[3].chart == 0,
              "defaults: TR4 is S21 LOGMAG on chart 1");
        check(s.traces[4].channel == 0 && s.traces[4].fmt == int(Format::Phase) && s.traces[4].chart == -1,
              "defaults: TR5 is S11 PHASE, switched off");
        check(s.traces[5].channel == 0 && s.traces[5].fmt == int(Format::Smith) && s.traces[5].chart == -1,
              "defaults: TR6 is S11 SMITH, switched off");
        check(s.traces[6].channel == 1 && s.traces[6].fmt == int(Format::LogMag) && s.traces[6].chart == -1,
              "defaults: TR7 is S21 LOGMAG, switched off");
        check(s.traces[7].channel == 1 && s.traces[7].fmt == int(Format::Smith) && s.traces[7].chart == -1,
              "defaults: TR8 is S21 SMITH, switched off");
        // LOGMAG starts with a fixed scale (10 dB/div, ref 0 at division 11), like the reference implementation.
        check(!s.traces[0].autoScale && qFuzzyCompare(s.traces[0].perDiv, 10.0)
                  && qFuzzyCompare(s.traces[0].refPos, 11.0),
              "defaults: LOGMAG traces start with the fixed 10 dB/div scale");
    }
    // The LibreVNA profile uses the reference implementation's `libre_vna_traces()`: all four parameters on the
    // rectangular chart, both reflections on the Smith chart.
    {
        const AppSettings s = defaultAppSettingsForProfile(2);
        check(s.traces[0].channel == 0 && s.traces[0].fmt == int(Format::LogMag) && s.traces[0].chart == 0
                  && s.traces[1].channel == 1 && s.traces[1].fmt == int(Format::LogMag) && s.traces[1].chart == 0
                  && s.traces[2].channel == 2 && s.traces[2].fmt == int(Format::LogMag) && s.traces[2].chart == 0
                  && s.traces[3].channel == 3 && s.traces[3].fmt == int(Format::LogMag) && s.traces[3].chart == 0,
              "defaults: LibreVNA shows S11/S21/S12/S22 LOGMAG on chart 1");
        check(s.traces[4].channel == 0 && s.traces[4].fmt == int(Format::Smith) && s.traces[4].chart == 1
                  && s.traces[5].channel == 3 && s.traces[5].fmt == int(Format::Smith) && s.traces[5].chart == 1,
              "defaults: LibreVNA shows S11/S22 SMITH on chart 2");
        check(s.traces[6].chart == -1 && s.traces[7].chart == -1,
              "defaults: the last two LibreVNA traces are switched off");
        check(qFuzzyCompare(s.startMHz, 10.0) && qFuzzyCompare(s.stopMHz, 6000.0),
              "defaults: LibreVNA starts at 10 MHz and stops at 6 GHz");
    }
    check(qFuzzyCompare(defaultAppSettingsForProfile(0).startMHz, 0.1)
              && qFuzzyCompare(defaultAppSettingsForProfile(0).stopMHz, 900.0),
          "defaults: nanoVNA starts at 100 kHz and stops at 900 MHz");
    check(qFuzzyCompare(defaultAppSettingsForProfile(1).startMHz, 10.0)
              && qFuzzyCompare(defaultAppSettingsForProfile(1).stopMHz, 6300.0),
          "defaults: LiteVNA starts at 10 MHz and stops at 6.3 GHz");

    // A chart's kind follows the traces placed in it.
    const QVector<Format> formats{Format::LogMag, Format::Smith, Format::LogMag, Format::Swr};
    const QVector<int> charts{0, 1, 0, -1};
    check(chartKindForSlot(formats, charts, 0) == 1, "chart kind: magnitude traces need a rectangular chart");
    check(chartKindForSlot(formats, charts, 1) == 2, "chart kind: a Smith trace needs a Smith chart");
    check(chartKindForSlot(formats, charts, 2) == 1, "chart kind: an empty chart stays rectangular");
    QVector<int> mixed = charts;
    mixed[1] = 0;   // drop the Smith trace onto the rectangular chart
    check(chartKindForSlot(formats, mixed, 0) == 3,
          "chart kind: a circular trace added to a rectangular chart turns it into an overlay");

    // Profiles still holding an untouched older default set move to their family's current
    // defaults; customised ones are left alone.
    AppSettings legacyLibre = defaultAppSettingsForProfile(1);   // the common set
    legacyLibre.traces[6].channel = 2;
    legacyLibre.traces[6].chart = 0;
    legacyLibre.traces[7].channel = 3;
    legacyLibre.traces[7].chart = 1;
    check(migrateTraceDefaults(&legacyLibre, 2) && legacyLibre.traces[0].channel == 0
              && legacyLibre.traces[1].channel == 1 && legacyLibre.traces[3].channel == 3
              && legacyLibre.traces[4].fmt == int(Format::Smith),
          "defaults: an old LibreVNA default set is moved to the four-parameter set");
    AppSettings commonOnLibre = defaultAppSettingsForProfile(1);
    check(migrateTraceDefaults(&commonOnLibre, 2) && commonOnLibre.traces[1].channel == 1
              && commonOnLibre.traces[1].chart == 0,
          "defaults: a LibreVNA profile holding the common set is moved to the LibreVNA set");
    AppSettings current = defaultAppSettingsForProfile(2);
    check(!migrateTraceDefaults(&current, 2), "defaults: a current default set is left alone");
    AppSettings custom = defaultAppSettingsForProfile(2);
    custom.traces[1].chart = 1;
    check(!migrateTraceDefaults(&custom, 2) && custom.traces[1].chart == 1,
          "defaults: a customised trace setup is never rewritten");
}

static void testEcalCapture(){
    ecal::Settings settings;
    settings.set = QStringLiteral("FACTORY");
    settings.port1 = 1;
    settings.port2 = 2;
    settings.startHz = 10e6;
    settings.stopHz = 100e6;
    settings.points = 21;
    settings.twoPort = true;
    QString error;
    check(ecal::validate(settings, &error) && error.isEmpty(), "ecal: a two-port plan validates");

    ecal::Settings bad = settings;
    bad.port2 = bad.port1;
    check(!ecal::validate(bad, &error) && !error.isEmpty(), "ecal: the same port twice is rejected");
    bad = settings;
    bad.set.clear();
    check(!ecal::validate(bad, &error), "ecal: a capture without a coefficient set is rejected");
    bad = settings;
    bad.stopHz = bad.startHz;
    check(!ecal::validate(bad, &error), "ecal: a zero-span calibration is rejected");
    bad = settings;
    bad.points = 1;
    check(!ecal::validate(bad, &error), "ecal: a single-point calibration is rejected");

    // The module coefficients are resampled onto the VNA grid, clamped at both ends.
    const QVector<double> freqs{100e6, 200e6};
    const QVector<Complex> values{Complex(1.0, 0.0), Complex(0.0, 1.0)};
    check(ecal::interpComplex(freqs, values, 50e6) == values[0], "ecal: interpolation clamps below");
    check(ecal::interpComplex(freqs, values, 300e6) == values[1], "ecal: interpolation clamps above");
    check(nearC(ecal::interpComplex(freqs, values, 150e6), Complex(0.5, 0.5)),
          "ecal: interpolation is linear in the complex plane");
    check(ecal::interpComplex(freqs, QVector<Complex>{Complex(1, 0)}, 150e6) == Complex(),
          "ecal: mismatched interpolation inputs yield zero");

    QVector<SweepPoint> a(2), b(2);
    a[0].s11 = Complex(0.1, 0);
    b[0].s11 = Complex(-0.5, 0);
    a[1].s22 = Complex(0, 0.2);
    b[1].s22 = Complex(0, -0.6);
    check(ecal::sweepsDiffer(a, b, 2e-2), "ecal: a moved relay changes the trace");
    check(!ecal::sweepsDiffer(a, a, 2e-2), "ecal: an unchanged trace is not a relay move");
    check(!std::isfinite(ecal::sweepDifference(a, QVector<SweepPoint>{a.first()})),
          "ecal: traces of different lengths never compare equal");
}

// The marker symbol is a downward triangle: its apex has to touch the curve, not the middle of the
// pixmap (a centred pixmap left the whole glyph straddling the trace, 8 px off at the tip).
static void testMarkerTrianglePlacement()
{
    const QPointF tip{100.0, 200.0};
    const QPointF topLeft = markerTriangleTopLeft(tip.x(), tip.y());

    check(std::abs(topLeft.x() + kMarkerPixmapWidth / 2.0 - tip.x()) < 1e-9,
          "marker triangle: the apex is horizontally centred on the point");
    check(std::abs(topLeft.y() + kMarkerApexFromTop - tip.y()) < 1e-9,
          "marker triangle: the apex sits exactly on the curve");
    check(kMarkerApexFromTop > kMarkerPixmapHeight / 2.0,
          "marker triangle: the apex is below the pixmap centre, so the glyph hangs above the curve");
    check(kMarkerPixmapHeight - kMarkerApexFromTop <= 3.0,
          "marker triangle: only the transparent margin below the apex reaches past the point");
    check(std::abs(kMarkerApexFromTop - (kMarkerPixmapHeight - kMarkerTriangleHeight) / 2.0
                   - kMarkerTriangleHeight) < 1e-9,
          "marker triangle: the apex offset matches the drawn triangle's geometry");
}

// The device screenshot is captured on the worker thread and delivered as a signal, because a
// blocking capture froze the window while the serial timeouts ran out (a device answering with a
// picture file instead of pixels spends ~25 s in pause/echo/read/resume). Verify that whole path on
// the simulator: worker thread, registered metatype and the queued signal.
static void testAsyncScreenshot()
{
    DeviceService service;
    QString error;
    const bool opened = service.openSimulator(int(Dut::Filter), &error);
    check(opened, "screenshot: the simulator opens for the capture test");
    if (!opened)
        return;

    Screenshot shot;
    QString failure;
    int deliveries = 0;
    QEventLoop loop;
    QObject::connect(&service, &DeviceService::screenshotReady, &loop,
                     [&](const Screenshot &s, const QString &err) {
                         shot = s;
                         failure = err;
                         ++deliveries;
                         loop.quit();
                     });
    service.requestScreenshot();
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();

    check(deliveries == 1 && failure.isEmpty(),
          "screenshot: the worker reports back through screenshotReady");
    check(shot.width == 160 && shot.height == 120 && shot.rgb.size() == 160 * 120 * 3,
          "screenshot: the simulator screen arrives with the right size and pixel count");
    service.close();
}

// What the Device panel offers must follow the device that is connected: a real instrument has no
// simulator (and no simulated DUT / Touchstone replay), only the simulator does. A bootloader
// answers on the serial port but has no screen, battery gauge or clock.
static void testDevicePanelCaps()
{
    const DevicePanelCaps off = devicePanelCaps(false, false, false, false);
    check(off.simulator && off.simFile,
          "panel caps: while nothing is connected the simulator can be started");
    check(off.battery && off.screenshot && off.clock,
          "panel caps: while nothing is connected the panel keeps its usual rows");

    const DevicePanelCaps nano = devicePanelCaps(true, false, false, true);
    check(!nano.simulator && !nano.simFile,
          "panel caps: a connected nanoVNA hides the simulator and its file replay");
    check(nano.battery && nano.screenshot && nano.clock,
          "panel caps: a connected nanoVNA keeps battery, screenshot and clock");

    const DevicePanelCaps libre = devicePanelCaps(true, false, true, true);
    check(!libre.simulator,
          "panel caps: a connected LibreVNA hides the simulator too");
    check(!libre.battery && !libre.screenshot && !libre.clock,
          "panel caps: a LibreVNA has no battery gauge, screen or clock");

    const DevicePanelCaps boot = devicePanelCaps(true, false, false, false);
    check(!boot.simulator && !boot.battery && !boot.screenshot && !boot.clock,
          "panel caps: a bootloader hides the screen/battery/clock rows as well");

    const DevicePanelCaps sim = devicePanelCaps(true, true, false, true);
    check(sim.simulator && sim.simFile && sim.screenshot,
          "panel caps: the connected simulator keeps its DUT and the screenshot button");

    // Electronic calibration needs a VNA to sweep through *and* a LibreCAL module to drive. The entry
    // stays visible so the feature can be discovered; only its enabled state follows the hardware.
    const EcalCaps noVna = ecalCaps(false, true);
    check(noVna.visible && !noVna.enabled,
          "panel caps: electronic calibration stays on screen but is disabled without a device");
    const EcalCaps noModule = ecalCaps(true, false);
    check(noModule.visible && !noModule.enabled,
          "panel caps: without a LibreCAL the entry stays visible and is disabled");
    const EcalCaps ready = ecalCaps(true, true);
    check(ready.visible && ready.enabled,
          "panel caps: with a VNA and a LibreCAL the entry is usable");
}

// The Smith chart lets the user pick a marker triangle with the mouse and drag it: the hit box
// follows the same downward-triangle geometry as the rect charts, and a drag snaps to the sweep
// point whose Γ is closest to the cursor.
static void testSmithMarkerPicking()
{
    // Pixel <-> Γ: the map is affine, so the inverse must be exact.
    const QPointF center(100.0, 50.0);
    const double radius = 40.0;
    const auto pixelFor = [&](const Complex &v) {
        return QPointF(center.x() + v.real() * radius, center.y() - v.imag() * radius);
    };
    const Complex gamma{0.5, -0.25};
    const Complex back = smithGammaAt(center, radius, pixelFor(gamma));
    check(std::abs(back.real() - gamma.real()) < 1e-12 && std::abs(back.imag() - gamma.imag()) < 1e-12,
          "smith: the pixel is mapped back to the same reflection coefficient");

    // Dragging snaps to the nearest sample over every solid trace.
    QVector<QVector<Complex>> traces;
    traces << QVector<Complex>{{1.0, 0.0}, {0.0, 0.0}, {-1.0, 0.0}}   // trace 1
           << QVector<Complex>{{0.2, 0.2}, {0.3, 0.1}, {0.4, 0.0}, {0.5, -0.1}};  // trace 2
    const QPointF nearTrace2 = pixelFor(Complex{0.42, -0.02});
    check(smithNearestIndex(center, radius, traces, nearTrace2) == 2,
          "smith: a drag snaps to the closest sample (index 2 of the second trace)");
    const QPointF nearTrace1 = pixelFor(Complex{0.02, 0.01});
    check(smithNearestIndex(center, radius, traces, nearTrace1) == 1,
          "smith: the closest sample wins across traces");
    check(smithNearestIndex(center, radius, {}, nearTrace1) == -1,
          "smith: with no trace there is nothing to drag onto");

    // Marker triangles: the hit box is the glyph above the tip, not a circle around the apex.
    const QPointF tip(200.0, 150.0);
    const QVector<QPointF> tips{tip};
    const QVector<int> numbers{3};
    check(smithMarkerAt(tips, numbers, tip) == 3, "smith: clicking the marker tip selects it");
    check(smithMarkerAt(tips, numbers, QPointF(tip.x(), tip.y() - 10.0)) == 3,
          "smith: clicking the body of the triangle selects it");
    check(smithMarkerAt(tips, numbers, QPointF(tip.x(), tip.y() + 8.0)) == 0,
          "smith: a click below the tip is not a marker hit");
    check(smithMarkerAt(tips, numbers, QPointF(tip.x() + 40.0, tip.y() - 10.0)) == 0,
          "smith: a click beside the triangle is not a marker hit");
}

// Export files are written to be machine readable: Touchstone and CSV require a dot as the decimal
// separator and JSON has no notion of a locale, but a single locale-aware formatter in the path
// would silently write "0,25" on a German/French system. Pin the whole export chain down with a
// German default locale.
static void testExportLocale()
{
    const QLocale saved = QLocale();
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    check(QLocale().toString(1.5) == QStringLiteral("1,5"),
          "locale: the German default really formats with a comma (test precondition)");
    check(QString::number(1.5) == QStringLiteral("1.5"), "locale: QString::number keeps the dot");
    check(QStringLiteral("%1").arg(1.5) == QStringLiteral("1.5"), "locale: QString::arg keeps the dot");

    const SweepPoint point{1.5e6, Complex(0.5, -0.25), Complex(0.75, 0.125), {}, {}};
    const QVector<SweepPoint> data{point};

    // Touchstone: no comma may appear anywhere, and every token must parse with the C locale.
    const QString s1p = touchstoneS1P(data, 50.0, TouchstoneFormat::RI, {QStringLiteral("test")});
    check(!s1p.contains(QLatin1Char(',')), "locale: the .s1p file contains no comma at all");
    bool allNumeric = true;
    for (const QString &line : s1p.split(QLatin1Char('\n'))) {
        if (line.isEmpty() || line.startsWith(QLatin1Char('!')) || line.startsWith(QLatin1Char('#')))
            continue;
        for (const QString &field : line.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            bool ok = false;
            field.toDouble(&ok);
            allNumeric = allNumeric && ok;
        }
    }
    check(allNumeric, "locale: every .s1p number parses with the C locale");
    const QString s2p = touchstoneS2P(data, 50.0, TouchstoneFormat::MA, {}, true);
    check(!s2p.contains(QLatin1Char(',')), "locale: the .s2p file contains no comma either");

    // CSV: the comma is the field separator, so the values themselves must round-trip exactly.
    const QString csv = csvExport(data, false);
    const QStringList rows = csv.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    bool csvOk = rows.size() == 2;
    if (csvOk) {
        const QStringList fields = rows.at(1).split(QLatin1Char(','));
        csvOk = fields.size() == 5;
        if (csvOk) {
            bool ok = false;
            const double hz = fields.at(0).toDouble(&ok);
            const double re = fields.at(1).toDouble(&ok);
            const double im = fields.at(2).toDouble(&ok);
            csvOk = ok && std::abs(hz - 1.5e6) < 1e-6 && std::abs(re - 0.5) < 1e-12
                && std::abs(im + 0.25) < 1e-12;
        }
    }
    check(csvOk, "locale: the CSV uses the comma only as the field separator");

    // Calibration slot: JSON must keep the dot and the roundtrip must return the same values.
    CalData cal;
    cal.freqs = {1.5e6};
    cal.open = {Complex(0.25, -0.125)};
    cal.shrt = {Complex(-0.75, 0.5)};
    cal.load = {Complex(0.01, 0.02)};
    cal.thru = {Complex(0.9, 0.1)};
    cal.thru11 = {Complex(0.05, 0.0)};
    cal.stdOpen = {Complex(1.0, 0.0)};
    cal.stdShort = {Complex(-1.0, 0.0)};
    cal.stdLoad = {Complex(0.0, 0.0)};
    cal.stdThru = {Complex(1.0, 0.0)};
    const Correction corr;
    const QJsonObject slot = calDataToJson(cal, corr);
    const QByteArray slotText = QJsonDocument(slot).toJson(QJsonDocument::Compact);
    check(!slotText.contains("0,25") && slotText.contains("0.25"),
          "locale: the calibration slot JSON keeps the dot");
    CalData back;
    Correction backCorr;
    QString error;
    check(calDataFromJson(slot, &back, &backCorr, &error) && back.freqs.size() == 1
              && std::abs(back.freqs.at(0) - 1.5e6) < 1e-6 && !back.open.isEmpty()
              && std::abs(back.open.at(0).real() - 0.25) < 1e-12
              && std::abs(back.open.at(0).imag() + 0.125) < 1e-12,
          "locale: a calibration slot round-trips its exact values");

    AppSettings settings;
    settings.startMHz = 123.456;
    settings.points = 401;
    const QByteArray settingsText = QJsonDocument(settingsToJson(settings)).toJson(QJsonDocument::Compact);
    check(!settingsText.contains("123,456") && settingsText.contains("123.456"),
          "locale: the settings JSON keeps the dot");
    AppSettings parsed;
    check(settingsFromJson(settingsToJson(settings), &parsed, &error)
              && std::abs(parsed.startMHz - 123.456) < 1e-12 && parsed.points == 401,
          "locale: settings round-trip under a comma locale");

    AppSettings continuity = defaultAppSettingsForProfile(0);
    continuity.startContinuous = true;
    AppSettings continuityBack;
    check(settingsFromJson(settingsToJson(continuity), &continuityBack, &error)
              && continuityBack.startContinuous,
          "settings: continuous after connect round-trips");
    AppSettings libreBase = defaultAppSettingsForProfile(2);
    QJsonObject oldLibre = settingsToJson(libreBase);
    oldLibre.remove(QStringLiteral("startContinuous"));
    AppSettings oldLibreParsed = defaultAppSettingsForProfile(2);
    check(settingsFromJson(oldLibre, &oldLibreParsed, &error) && oldLibreParsed.startContinuous,
          "settings: an older LibreVNA profile defaults to continuous after connect");

    AppSettings segmented = defaultAppSettingsForProfile(0);
    segmented.segmentedSweep = true;
    segmented.segments = {{1.0, 10.0, 21}, {10.0, 20.0, 101}};
    AppSettings segmentedBack;
    check(settingsFromJson(settingsToJson(segmented), &segmentedBack, &error)
              && segmentedBack.segmentedSweep && segmentedBack.segments.size() == 2
              && segmentedBack.segments[0].startMHz == 1.0 && segmentedBack.segments[0].stopMHz == 10.0
              && segmentedBack.segments[0].points == 21
              && segmentedBack.segments[1].startMHz == 10.0
              && segmentedBack.segments[1].points == 101,
          "settings: segmented sweep bands survive the JSON round-trip");
    QJsonObject oldSegmented = settingsToJson(segmented);
    oldSegmented.remove(QStringLiteral("segmentedSweep"));
    AppSettings oldSegmentedParsed = defaultAppSettingsForProfile(0);
    check(settingsFromJson(oldSegmented, &oldSegmentedParsed, &error)
              && !oldSegmentedParsed.segmentedSweep && oldSegmentedParsed.segments.isEmpty(),
          "settings: an older profile has segmented sweep off");

    QLocale::setDefault(saved);
}

// Trace colours live in the settings snapshot: defaults must carry the palette (an empty colour
// used to serialise as an invalid QColor and painted every trace black), and a custom colour must
// survive the JSON round-trip.
static void testTraceColours()
{
    const QStringList palette = traceColorNames();
    check(palette.size() == 8, "trace colours: the palette has eight entries");
    bool shaped = true;
    for (const QString &c : palette)
        shaped = shaped && QRegularExpression(QStringLiteral("^#[0-9a-f]{6}$")).match(c).hasMatch();
    check(shaped, "trace colours: every palette entry is a #rrggbb string");
    check(QSet<QString>(palette.begin(), palette.end()).size() == 8, "trace colours: the eight entries differ");

    for (int family = 0; family <= 2; ++family) {
        const AppSettings s = defaultAppSettingsForProfile(family);
        bool matches = true;
        for (int i = 0; i < 8; ++i)
            matches = matches && s.traces[i].color == palette.at(i);
        check(matches, "trace colours: the default trace set of every family carries the palette");

        AppSettings custom = s;
        custom.traces[2].color = QStringLiteral("#123456");
        QString error;
        AppSettings back;
        check(settingsFromJson(settingsToJson(custom), &back, &error)
                  && back.traces[2].color == QStringLiteral("#123456")
                  && back.traces[3].color == palette.at(3),
              "trace colours: a chosen colour survives the settings round-trip");
    }
}


// Custom segmented sweeps: the planner sorts the bands, validates them, and counts a shared
// boundary sample once. The DeviceService then runs each band separately and joins the results.
static void testSegmentedSweeps()
{
    SweepSegmentPlan plan;
    QString error;
    const QVector<SweepSegment> unordered = {
        {100e6, 200e6, 11}, {10e6, 30e6, 21}, {30e6, 50e6, 11}};
    check(planSweepSegments(unordered, 101, &plan, &error),
          "segments: three bands plan successfully");
    check(plan.segments.size() == 3 && plan.segments[0].startHz == 10e6
              && plan.segments[1].startHz == 30e6 && plan.segments[2].startHz == 100e6,
          "segments: the planner sorts bands by start frequency");
    check(plan.totalPoints == 42 && plan.startHz == 10e6 && plan.stopHz == 200e6,
          "segments: a shared boundary is counted once (21 + 11 + 11 - 1)");
    check(!planSweepSegments({}, 101, &plan, &error) && !error.isEmpty(),
          "segments: an empty list is rejected");
    check(!planSweepSegments({{100e6, 50e6, 11}}, 101, &plan, &error),
          "segments: start must be below stop");
    check(!planSweepSegments({{10e6, 20e6, 1}}, 101, &plan, &error),
          "segments: at least two points per band");
    check(!planSweepSegments({{10e6, 20e6, 102}}, 101, &plan, &error),
          "segments: the device's per-band point limit is enforced");
    check(!planSweepSegments({{10e6, 30e6, 11}, {20e6, 40e6, 11}}, 101, &plan, &error),
          "segments: overlapping bands are rejected");
    QVector<SweepSegment> ten;
    for (int i = 0; i < 10; ++i)
        ten.append({double(i) * 100e6, double(i) * 100e6 + 50e6, 11});
    check(!planSweepSegments(ten, 101, &plan, &error) && !error.isEmpty(),
          "segments: at most nine bands are allowed");
    check(!planSweepSegments({{10e6, 20e6, 40000}, {30e6, 40e6, 40000}}, 65535, &plan, &error),
          "segments: the combined trace size is capped");

    DeviceService service;
    if (!service.openSimulator(int(Dut::Filter), &error)) {
        check(false, "segments: the simulator opens for the sweep test");
        return;
    }
    SweepRequest req;
    req.mode = 3;
    req.avg = 1;
    req.segments = {{1e6, 11e6, 11}, {11e6, 21e6, 11}, {30e6, 40e6, 11}};
    check(planSweepSegments(req.segments, 1001, &plan, &error),
          "segments: the simulator request plans");
    req.startHz = plan.startHz;
    req.stopHz = plan.stopHz;
    req.points = plan.totalPoints;
    const QVector<SweepPoint> points = service.sweep(req, &error);
    check(error.isEmpty() && points.size() == plan.totalPoints && points.size() == 32,
          "segments: DeviceService joins three bands into 32 points");
    bool increasing = points.size() == 32;
    int boundaryCount = 0;
    for (int i = 0; i < points.size(); ++i) {
        if (i > 0 && points[i].freqHz <= points[i - 1].freqHz)
            increasing = false;
        if (std::abs(points[i].freqHz - 11e6) <= 1.0)
            ++boundaryCount;
    }
    check(increasing, "segments: the joined frequency grid is strictly increasing");
    check(!points.isEmpty() && std::abs(points.first().freqHz - 1e6) <= 1.0
              && std::abs(points.last().freqHz - 40e6) <= 1.0,
          "segments: the joined trace spans the first start to the last stop");
    check(boundaryCount == 1, "segments: the shared 11 MHz boundary is measured once");
    service.close();

    // LiteVNA rounds the start/step of every pass to whole Hz. A pass can therefore end above
    // its nominal stop; the next contiguous pass must start from that actual endpoint, not from
    // the nominal boundary, or its early samples are below the previous sample.
    qputenv("ZEENKOVNA_SIM_ROUND_HZ", "1");
    DeviceService rounded;
    if (!rounded.openSimulator(int(Dut::Filter), &error)) {
        check(false, "segments: the rounding simulator opens");
        qunsetenv("ZEENKOVNA_SIM_ROUND_HZ");
        return;
    }
    SweepRequest roundedReq;
    roundedReq.mode = 3;
    roundedReq.avg = 1;
    roundedReq.segments = {{100000000.0, 100123456.0, 101}, {100123456.0, 100123556.0, 101}};
    SweepSegmentPlan roundedPlan;
    check(planSweepSegments(roundedReq.segments, 1001, &roundedPlan, &error),
          "segments: a rounded two-band plan is valid");
    roundedReq.startHz = roundedPlan.startHz;
    roundedReq.stopHz = roundedPlan.stopHz;
    roundedReq.points = roundedPlan.totalPoints;
    const QVector<SweepPoint> joined = rounded.sweep(roundedReq, &error);
    bool joinedIncreasing = joined.size() == roundedPlan.totalPoints;
    for (int i = 1; i < joined.size(); ++i)
        if (joined[i].freqHz <= joined[i - 1].freqHz)
            joinedIncreasing = false;
    check(error.isEmpty() && joinedIncreasing,
          qPrintable(QStringLiteral("segments: a rounded shared boundary still joins monotonically: ") + error));
    rounded.close();
    qunsetenv("ZEENKOVNA_SIM_ROUND_HZ");
}


// Normal sweeps larger than the instrument's per-pass limit are split automatically. Verify the
// planner and all three normal modes (linear, logarithmic, zero span) on the simulator.
static void testAutoSplicedNormalSweeps()
{
    SweepSegmentPlan plan;
    QString error;
    check(planAutoSplice(10e6, 20e6, 2001, 101, &plan, &error),
          "auto-splice: a 2001-point range splits into device-sized passes");
    check(plan.segments.size() == 20 && plan.totalPoints == 2001
              && plan.startHz == 10e6 && plan.stopHz == 20e6,
          "auto-splice: 2001 points at 101 per pass uses 20 passes");
    bool bounded = true;
    int sum = 0;
    for (int i = 0; i < plan.segments.size(); ++i) {
        bounded = bounded && plan.segments[i].points >= 2 && plan.segments[i].points <= 101;
        sum += plan.segments[i].points;
        if (i > 0)
            bounded = bounded && plan.segments[i].startHz == plan.segments[i - 1].stopHz;
    }
    check(bounded && sum - (plan.segments.size() - 1) == 2001,
          "auto-splice: every pass respects the device limit and shares its boundary");
    check(planAutoSplice(1e6, 2e6, 102, 101, &plan, &error)
              && plan.segments.size() == 2 && plan.segments[0].points == 101
              && plan.segments[1].points == 2
              && plan.segments[0].stopHz == plan.segments[1].startHz,
          "auto-splice: the last short pass still has at least two points");
    check(!planAutoSplice(1e6, 1e6, 2001, 101, &plan, &error),
          "auto-splice: a zero-width range is rejected");
    check(!planAutoSplice(1e6, 2e6, 70000, 1001, &plan, &error),
          "auto-splice: a trace larger than the app limit is rejected");

    DeviceService service;
    if (!service.openSimulator(int(Dut::Filter), &error)) {
        check(false, "auto-splice: the simulator opens");
        return;
    }
    SweepRequest req;
    req.avg = 1;
    req.startHz = 10e6;
    req.stopHz = 20e6;
    req.points = 2001;
    req.mode = 0;
    QVector<SweepPoint> points = service.sweep(req, &error);
    bool increasing = points.size() == 2001;
    for (int i = 1; i < points.size(); ++i)
        if (points[i].freqHz <= points[i - 1].freqHz)
            increasing = false;
    check(error.isEmpty() && points.size() == 2001 && increasing
              && std::abs(points.first().freqHz - 10e6) <= 1.0
              && std::abs(points.last().freqHz - 20e6) <= 1.0,
          "auto-splice: normal linear 2001 points arrives as one increasing trace");

    req.mode = 1;
    req.startHz = 1e6;
    req.stopHz = 10e6;
    req.points = 2001;
    points = service.sweep(req, &error);
    increasing = points.size() == 2001;
    for (int i = 1; i < points.size(); ++i)
        if (points[i].freqHz <= points[i - 1].freqHz)
            increasing = false;
    check(error.isEmpty() && points.size() == 2001 && increasing
              && std::abs(points.first().freqHz - 1e6) <= 1.0
              && std::abs(points.last().freqHz - 10e6) <= 1.0,
          "auto-splice: normal logarithmic 2001 points arrives as one increasing trace");

    req.mode = 2;
    req.cwHz = 5e6;
    req.startHz = req.stopHz = 5e6;
    req.points = 2001;
    points = service.sweep(req, &error);
    bool allAtCw = points.size() == 2001;
    for (const SweepPoint &p : points)
        if (std::abs(p.freqHz - 5e6) > 1.0)
            allAtCw = false;
    check(error.isEmpty() && allAtCw,
          "auto-splice: normal zero-span 2001 samples keeps every sample");

    // The final CW group must never be one point: drivers clamp a sweep to at least two points.
    req.points = 1002;   // simulator max 1001, so the old 1001 + 1 split would fail
    points = service.sweep(req, &error);
    bool allAtCw1002 = points.size() == 1002;
    for (const SweepPoint &p : points)
        if (std::abs(p.freqHz - 5e6) > 1.0)
            allAtCw1002 = false;
    check(error.isEmpty() && allAtCw1002,
          "auto-splice: zero-span sweep with a remainder of one still returns all samples");
    service.close();
}

// The NanoVNA info banner reports the firmware's real per-pass limit in `[p:NNN, ...]`.
// Stock H4 says 401; DipStick says 201 even though the board is still an H4. The app must not
// keep the old board-based assumption in that case.
static void testNanoVnaFirmwareLimits()
{
    const QString stockH4 = QStringLiteral(
        "Board: NanoVNA-H 4\n"
        "Version: 1.2.52 [p:401, IF:12k, ADC:384k, Lcd:480x320]");
    const QString stockH = QStringLiteral(
        "Board: NanoVNA-H\n"
        "Version: 1.2.52 [p:101, IF:12k, ADC:192k, Lcd:320x240]");
    const QString dipStick = QStringLiteral(
        "Board: NanoVNA-H 4\n"
        "Dude Tested edition DT-1.17 (portrait screens)\n"
        "  Support DipStick: https://buymeacoffee.com/hamradiodude\n"
        "Version: 1.2.52 [p:201, IF:12k, ADC:384k, Lcd:480x320]");
    check(nanoVnaReportedMaxPoints(stockH4, 401) == 401
              && nanoVnaReportedMaxPoints(stockH, 101) == 101
              && !nanoVnaIsDipStick(stockH4),
          "nanovna: stock info keeps the board maximum");
    check(nanoVnaReportedMaxPoints(dipStick, 401) == 201 && nanoVnaIsDipStick(dipStick),
          "nanovna: DipStick H4 info is identified as 201 points");
    check(nanoVnaReportedMaxPoints(QStringLiteral("Version: 1.2.52"), 401) == 401,
          "nanovna: older info without a p field falls back to the board maximum");
    check(nanoVnaReportedMaxPoints(QStringLiteral("Version: 1.2.52 [p:1, IF:12k]"), 401) == 401,
          "nanovna: an invalid p field falls back to the board maximum");
}

int main()
{
    char appName[] = "tst_core";
    int argc = 1;
    char *argv[] = {appName, nullptr};
    QCoreApplication app(argc, argv);
    testCalibration12();
    testMarkerTrianglePlacement();
    testSmithMarkerPicking();
    testLibreVnaProtocol();
    testMeasuredSweepPass();
    testDisplayDefaults();
    testEcalCapture();
    testAsyncScreenshot();
    testSegmentedSweeps();
    testAutoSplicedNormalSweeps();
    testNanoVnaFirmwareLimits();
    testDevicePanelCaps();
    testExportLocale();
    testTraceColours();
    {
        const LiteVna lite;
        QString error;
        check(!lite.validateSweep(10e6, 10e6 + 0.1, 2, &error) && !error.isEmpty(),
              "litevna: reject distinct endpoints that round to the same Hz");
        check(!lite.validateSweep(10e6, 10e6 + 2, 10, &error),
              "litevna: reject a frequency step that rounds to zero");
        check(lite.validateSweep(10e6, 10e6, 10, nullptr), "litevna: allow intentional zero span");
        check(lite.validateSweep(10e6, 10e6 + 9, 10, nullptr), "litevna: allow a one-Hz step");
    }
    const CalKit &kit = idealKit();

    // 1. ideal standards
    check(nearC(kitGamma(kit, Std::Open, 1e9), Complex(1, 0)), "ideal open Γ = 1");
    check(nearC(kitGamma(kit, Std::Short, 1e9), Complex(-1, 0)), "ideal short Γ = -1");
    check(nearC(kitGamma(kit, Std::Load, 1e9), Complex(0, 0)), "ideal load Γ = 0");

    // 2. ideal SOL: perfect measurements → e00=0, e11=0, T=1
    QVector<double> freqs{1e9, 2e9};
    QVector<Complex> open{Complex(1, 0), Complex(1, 0)};
    QVector<Complex> shrt{Complex(-1, 0), Complex(-1, 0)};
    QVector<Complex> load{Complex(0, 0), Complex(0, 0)};
    ErrorTerms t = computeErrorTerms([] {
        CalData cal;
        cal.freqs = {1e9, 2e9};
        cal.kit = idealKit();
        cal.open = {Complex(1, 0), Complex(1, 0)};
        cal.shrt = {Complex(-1, 0), Complex(-1, 0)};
        cal.load = {Complex(0, 0), Complex(0, 0)};
        return cal;
    }());
    check(t.valid, "SOL valid");
    check(nearC(t.e00[0], Complex(0, 0)), "SOL e00 = 0");
    check(nearC(t.e11[0], Complex(0, 0)), "SOL e11 = 0");
    check(nearC(t.T[0], Complex(1, 0)), "SOL T = 1");

    // 3. correctS11 round-trip
    Complex e00(0.05, -0.02), e11(0.1, 0.08), T(0.9, 0.05);
    Complex truth(0.3, -0.4);
    Complex meas = e00 + T * truth / (Complex(1, 0) - e11 * truth);
    check(nearC(correctS11(meas, e00, e11, T), truth), "correctS11 round-trip");

    // 4. applyCalibration corrects S11
    QVector<SweepPoint> raw;
    SweepPoint p;
    p.freqHz = 1e9; p.s11 = meas; p.s21 = Complex(0, 0);
    raw.append(p);
    ErrorTerms t2;
    t2.freqs = {1e9}; t2.e00 = {e00}; t2.e11 = {e11}; t2.T = {T}; t2.valid = true;
    QVector<SweepPoint> out = applyCalibration(raw, t2);
    check(nearC(out[0].s11, truth), "applyCalibration corrects S11");

    // 5. formats
    check(near(swr(Complex(0, 0)), 1.0), "swr(0) = 1");
    check(near(swr(Complex(1.0 / 3.0, 0)), 2.0), "swr(1/3) = 2");
    check(near(formatValue(Format::LogMag, Complex(1, 0), 1e9, true), 0.0), "logmag(1) = 0 dB");
    check(near(formatValue(Format::LogMag, Complex(0.1, 0), 1e9, true), -20.0), "logmag(0.1) = -20 dB");
    check(near(formatValue(Format::Phase, Complex(0, 1), 1e9, true), 90.0), "phase(j) = 90°");
    check(near(formatValue(Format::R, Complex(0, 0), 1e9, true), 50.0), "impedance R at Γ=0 is 50 Ω");

    // 5b. Port extension: the delay must be measured on the calibrated reflection. The UI used to
    // feed the raw sweep to portExtensionMeasure(), so with a calibration applied the measured delay
    // was wrong and the extended trace looked like the uncalibrated measurement. The error terms
    // bias a short extension strongly (12 dB return loss, 1/5 of a turn across the sweep), which is
    // exactly the case where the raw-based measurement goes wrong.
    {
        const double pi = std::acos(-1.0);
        const double roundTrip = 0.2e-9;         // extension, round trip (0.1 ns one way)
        const Complex e00(0.3, -0.2), e11(0.4, 0.2), T(0.8, 0.1);
        ErrorTerms te;
        te.valid = true;
        QVector<SweepPoint> raw;
        QVector<double> freqs;
        QVector<Complex> rawRefl;
        for (int i = 0; i < 101; ++i) {
            const double hz = 1e9 + i * 10e6;
            const double ang = -2.0 * pi * hz * roundTrip;
            const Complex g(std::cos(ang), std::sin(ang));   // open at the far end of the extension
            const Complex m = e00 + T * g / (Complex(1, 0) - e11 * g);
            SweepPoint p;
            p.freqHz = hz;
            p.s11 = m;
            p.s21 = Complex(0, 0);
            raw.append(p);
            rawRefl << m;
            freqs << hz;
            te.freqs << hz;
            te.e00 << e00;
            te.e11 << e11;
            te.T << T;
        }
        const PortExtension fromRaw = portExtensionMeasure(rawRefl, freqs);
        const QVector<SweepPoint> calibrated = applyCalibration(raw, te, Correction());
        QVector<Complex> calRefl;
        for (const SweepPoint &p : calibrated)
            calRefl << p.s11;
        const PortExtension fromCal = portExtensionMeasure(calRefl, freqs);
        check(near(fromCal.delay, roundTrip, 1e-15), "port extension from calibrated data = 2 x one-way delay");
        check(std::abs(fromRaw.delay - roundTrip) > 0.05 * roundTrip,
              "port extension from raw data is wrong (measured before the calibration)");
    }

    // 5c. Reverse-transmission (S12) port extension is independent of S21 and is applied
    // to the reverse parameter only.
    {
        SweepPoint raw;
        raw.freqHz = 1e9;
        raw.s11 = Complex(0.1, 0.0);
        raw.s21 = Complex(0.2, 0.0);
        raw.s12 = Complex(0.3, 0.0);
        raw.s22 = Complex(0.4, 0.0);
        Correction corr;
        corr.s12Delay = 0.25e-9;   // 90 degrees at 1 GHz
        corr.s12OffsetDb = 6.0;
        const SweepPoint out = applyCalibration({raw}, ErrorTerms(), corr).value(0);
        const double factor = std::pow(10.0, 6.0 / 20.0);
        check(nearC(out.s12, Complex(0.0, 0.3 * factor), 1e-9),
              "S12 port extension applies delay and offset to S12");
        check(nearC(out.s11, raw.s11, 1e-12) && nearC(out.s21, raw.s21, 1e-12)
                  && nearC(out.s22, raw.s22, 1e-12),
              "S12 port extension leaves the other S-parameters alone");
    }

    // 5c. A LiteVNA FIFO record whose checksum happens to be 0 is a valid measurement (1 in 256
    // records). Treating a zero checksum as "empty slot" dropped such a record on every sweep, and
    // the interpolated point showed up as a single-point notch that WebVNA did not have.
    {
        quint8 rec[32];
        for (int i = 0; i < 32; ++i)
            rec[i] = quint8(i * 7 + 3);
        int found = -1;
        for (int v = 0; v < 256 && found < 0; ++v) {
            rec[26] = quint8(v);
            rec[31] = 0;
            if (fifoChecksum(rec) == 0)
                found = v;
        }
        check(found >= 0, "a FIFO record can legitimately have checksum 0");
        check(fifoChecksum(rec) == rec[31], "checksum 0 matches: the record is valid, not empty");
    }

    // 6. simulator driver returns a full, finite sweep over the requested span
    {
        SimulatorVna sim;
        QString err;
        check(sim.open(QString(), &err), "simulator opens");
        const QVector<SweepPoint> d = sim.sweep(1e6, 100e6, 101, &err);
        check(d.size() == 101, "simulator returns 101 points");
        bool finite = true;
        for (const SweepPoint &p : d)
            if (!std::isfinite(std::abs(p.s11)) || !std::isfinite(std::abs(p.s21)))
                finite = false;
        check(finite, "simulator samples are finite");
        check(near(d.first().freqHz, 1e6) && near(d.last().freqHz, 100e6), "simulator frequency span");
    }

    // 7. marker search + nearest index
    {
        const QVector<double> v{0.0, 1.0, 0.5, 2.0, 0.0};
        check(searchIndex(v, SearchMode::Max) == 3, "search max");
        check(searchIndex(v, SearchMode::Min) == 0, "search min");
        check(searchIndex(v, SearchMode::PeakLeft, 4) == 3, "search peak left");
        check(searchIndex(v, SearchMode::PeakRight, 0) == 1, "search peak right");
        check(searchIndex(v, SearchMode::PeakNext, 3) == 1, "search next lower peak");
        const QVector<double> ramp{0.0, 1.0, 2.0, 3.0, 4.0};
        check(searchIndex(ramp, SearchMode::TargetRight, 0, 2.2) == 2,
              "search target right finds the nearest crossing");
        check(searchIndex(ramp, SearchMode::TargetLeft, 4, 2.2) == 2,
              "search target left finds the nearest crossing");
        QVector<SweepPoint> d;
        for (int i = 0; i < 5; ++i) {
            SweepPoint p;
            p.freqHz = double(i) * 1e6;
            d << p;
        }
        check(nearestIndex(d, 2.1e6) == 2, "nearest index");
        check(nearestIndex(d, -1e6) == 0 && nearestIndex(d, 9e6) == 4,
              "nearest index clamps outside the sweep range");
        check(nearestIndex(d, 2.5e6) == 2, "nearest index midpoint prefers lower sample");
    }

    // 7b. Smith-chart marker readout formats (WebVNA display.ts zText / SMITH_READOUTS).
    //     Γ = 0.2 − j0.4  ->  Z = 50 − j50 Ω,  Y = 10 + j10 mS,  C = 15.9 pF at 100 MHz.
    {
        check(smithReadouts().size() == 8, "8 Smith readout formats");
        SweepPoint p;
        p.freqHz = 100e6;
        p.s11 = Complex(0.2, -0.4);
        check(markerZText(p, true, SmithReadout::Rx) == QStringLiteral("50.00 − j50.00 Ω"),
              "smith readout R + jX");
        check(markerZText(p, true, SmithReadout::Lin).startsWith(QStringLiteral("0.4472 ∠ -63.43")),
              "smith readout lin ∠");
        check(markerZText(p, true, SmithReadout::Log).startsWith(QStringLiteral("-6.99 dB ∠ -63.43")),
              "smith readout log ∠");
        check(markerZText(p, true, SmithReadout::ReIm) == QStringLiteral("0.2000 − j0.4000"),
              "smith readout Re + Im");
        check(markerZText(p, true, SmithReadout::Gb).contains(QStringLiteral("mS")),
              "smith readout G + jB");
        check(markerZText(p, true, SmithReadout::RpXp).startsWith(QStringLiteral("100.00 ∥ −j100.00")),
              "smith readout Rp + jXp");
        check(markerZText(p, true, SmithReadout::RpLc).contains(QStringLiteral("pF")),
              "smith readout Rp + L/C");
        check(markerZText(p, true).startsWith(QStringLiteral("50.00 − j50.00 Ω ("))
                  && markerZText(p, true).contains(QStringLiteral("pF")),
              "smith readout default is R + L/C");
        // Channel 2 reads out S21 through the 2-port impedance formula: Z = 100(1−S21)/S21.
        p.s21 = Complex(0.2, -0.4);
        check(markerZText(p, false, SmithReadout::Rx) == QStringLiteral("0.00 + j200.00 Ω"),
              "smith readout uses S21 for channel 2");
    }

    // 6b. Per-trace boxcar smoothing works on the complex S-parameters.
    {
        QVector<SweepPoint> d;
        for (int i = 0; i < 9; ++i) {
            SweepPoint p; p.freqHz = 1e6 * (i + 1);
            p.s11 = Complex(i == 4 ? 9.0 : 0.0, 0.0);
            d << p;
        }
        const QVector<SweepPoint> sm = smoothSweep(d, 5);
        check(sm.size() == d.size() && near(sm[4].s11.real(), 9.0 / 5.0),
              "smoothing: five-point boxcar spreads an impulse");
        const QVector<SweepPoint> odd = smoothSweep(d, 4);
        check(odd.size() == d.size() && near(odd[4].s11.real(), 9.0 / 3.0),
              "smoothing: even widths are rounded down to an odd window");
        check(smoothSweep(d, 1)[4].s11.real() == 9.0, "smoothing: width 1 is a passthrough");
        check(smoothSweep({}, 5).isEmpty(), "smoothing: empty input stays empty");
    }

    // 6c. Bandwidth crossing and reactance-zero resonance helpers used by marker tracking.
    {
        QVector<SweepPoint> d;
        QVector<double> v;
        for (int i = 0; i < 11; ++i) {
            SweepPoint p; p.freqHz = 100e6 + i * 1e6;
            p.s11 = Complex(0.6, 0.0);
            d << p;
            v << -std::abs(i - 5);
        }
        const BandwidthCrossings bw = bandwidthCrossings(v, d, false, 3.0);
        check(bw.ok && std::abs(bw.lowerHz - 102e6) < 1e-3 && std::abs(bw.upperHz - 108e6) < 1e-3,
              "bandwidth: interpolated -3 dB crossings");
        const BandwidthCrossings none = bandwidthCrossings({}, {}, false, 3.0);
        check(!none.ok, "bandwidth: empty trace has no crossings");
        QVector<SweepPoint> r;
        for (int i = 0; i < 11; ++i) {
            SweepPoint p; p.freqHz = 50e6 + i * 10e6;
            const double x = (i - 5) * 5.0;
            p.s11 = Complex((x > 0 ? 20.0 : 20.0), x);
            r << p;
        }
        // Build a real reflection coefficient whose impedance reactance crosses zero at 100 MHz.
        for (int i = 0; i < r.size(); ++i) {
            const double f = 50e6 + i * 10e6;
            const Complex z = Complex(50.0, (f - 100e6) / 1e6 * 10.0);
            r[i].s11 = (z - Complex(50, 0)) / (z + Complex(50, 0));
        }
        check(std::abs(resonanceFrequency(r, 0, 100e6) - 100e6) < 1e-3,
              "resonance: X=0 crossing frequency");
    }

    // 6d. Calibration residual directivity: an ideal load corrects back to the ideal reflection.
    {
        CalData cal;
        cal.kit = idealKit();
        for (int i = 0; i < 31; ++i) {
            const double f = 1e6 + i * 1e6;
            cal.freqs << f;
            cal.open << kitGamma(cal.kit, Std::Open, f);
            cal.shrt << kitGamma(cal.kit, Std::Short, f);
            cal.load << kitGamma(cal.kit, Std::Load, f);
        }
        const ErrorTerms terms = computeErrorTerms(cal);
        const double residual = residualDirectivityDb(cal, terms);
        check(terms.valid && std::isfinite(residual) && residual < -100.0,
              "calibration: ideal load residual directivity is very low");
        CalData empty = cal;
        empty.load.clear();
        empty.stdLoad.clear();
        check(std::isnan(residualDirectivityDb(empty, terms)),
              "calibration: missing load standard has no residual-directivity value");
    }

    // 7a. Display accumulation: running average, exponential, min/max hold and grid reset.
    {
        auto point = [](double f, double s11, double s21) {
            SweepPoint p; p.freqHz = f; p.s11 = Complex(s11, 0); p.s21 = Complex(s21, 0); return p;
        };
        QVector<SweepPoint> f1{point(1e6, -10, 1), point(2e6, -20, 2)};
        QVector<SweepPoint> f2{point(1e6, -20, 2), point(2e6, -40, 1)};
        SweepAccumulator acc;
        acc.setMode(SweepAccumulator::Mode::Average);
        acc.setDepth(2);
        const auto a1 = acc.process(f1);
        check(a1.size() == 2 && near(a1[0].s11.real(), -10), "accumulator: first frame passes through");
        const auto a2 = acc.process(f2);
        check(near(a2[0].s11.real(), -15), "accumulator: average of two frames");
        // After depth is reached, the average becomes exponential with weight 1/depth.
        const auto a3 = acc.process(f1);
        check(near(a3[0].s11.real(), -12.5), "accumulator: average becomes exponential after depth");

        acc.setMode(SweepAccumulator::Mode::Exponential);
        acc.setDepth(2);
        acc.process(f1);
        const auto e2 = acc.process(f2);
        check(near(e2[0].s11.real(), -15), "accumulator: exponential step");
        acc.setMode(SweepAccumulator::Mode::MinHold);
        acc.process(f1);
        const auto m2 = acc.process(f2);
        check(near(m2[0].s11.real(), -10) && near(m2[1].s11.real(), -20), "accumulator: min hold by magnitude");
        acc.setMode(SweepAccumulator::Mode::MaxHold);
        acc.process(f1);
        const auto x2 = acc.process(f2);
        check(near(x2[0].s11.real(), -20) && near(x2[1].s11.real(), -40), "accumulator: max hold by magnitude");
        const QVector<SweepPoint> f3{point(3e6, -30, 3), point(4e6, -50, 4)};
        const auto r = acc.process(f3);
        check(r.size() == 2 && acc.samples() == 1 && near(r[0].s11.real(), -30),
              "accumulator: changed frequency grid resets the state");
        acc.setMode(SweepAccumulator::Mode::Off);
        const auto off = acc.process(f2);
        check(off.size() == 2 && near(off[0].s11.real(), -20), "accumulator: off passes frames through");
    }

    // 7a. Truncated sweep averaging (outlier rejection).
    {
        auto point = [](double f, double s11, double s21) {
            SweepPoint p; p.freqHz = f; p.s11 = Complex(s11, 0); p.s21 = Complex(s21, 0); return p;
        };
        QVector<QVector<SweepPoint>> passes;
        for (int n = 0; n < 5; ++n) {
            const double s11 = n == 4 ? 10.0 : 0.0;
            const double s21 = n == 4 ? 21.0 : 1.0;
            passes << QVector<SweepPoint>{point(100e6, s11, s21), point(200e6, s11, s21)};
        }
        const QVector<SweepPoint> plain = averageSweeps(passes, 0);
        check(plain.size() == 2 && near(plain[0].s11.real(), 2.0) && near(plain[0].s21.real(), 5.0),
              "sweep average: plain mean");
        const QVector<SweepPoint> trimmed = averageSweeps(passes, 1);
        check(trimmed.size() == 2 && near(trimmed[0].s11.real(), 0.0) && near(trimmed[0].s21.real(), 1.0),
              "sweep average: discard the farthest sample");
        check(averageSweeps({}, 0).isEmpty(), "sweep average: empty input");
    }

    // 7b. Radix-2 FFT: forward/inverse round-trip and a known sinusoid.
    {
        QVector<Complex> x(8);
        x[0] = Complex(1.0, 0.0);
        const QVector<Complex> X = fft(x);
        bool allOne = X.size() == 8;
        for (const Complex &v : X)
            allOne = allOne && std::abs(v - Complex(1.0, 0.0)) < 1e-12;
        check(allOne, "fft: impulse transforms to a flat spectrum");
        const QVector<Complex> back = fft(X, true);
        check(back.size() == x.size() && std::abs(back[0] - x[0]) < 1e-12,
              "fft: inverse round-trip");
        QVector<Complex> sine(8);
        for (int i = 0; i < 8; ++i)
            sine[i] = Complex(std::cos(2.0 * 3.14159265358979323846 * i / 8.0), 0.0);
        const QVector<Complex> S = fft(sine);
        check(S.size() == 8 && std::abs(S[1].real() - 4.0) < 1e-9
                  && std::abs(S[7].real() - 4.0) < 1e-9,
              "fft: real cosine splits into two conjugate bins");
    }

    // 8. TDR: a short gives an impulse at t = 0
    //    WebVNA mode ids: 0 = low-pass impulse, 1 = low-pass step, 2 = band-pass
    {
        QVector<SweepPoint> d;
        for (int i = 0; i < 101; ++i) {
            SweepPoint p;
            p.freqHz = 1e6 + i * 10e6;
            p.s11 = Complex(-1, 0);
            d << p;
        }
        TdrOptions o;
        o.mode = 2;  // band-pass impulse: magnitude, N points on a one-sided axis
        o.window = 0;
        const QVector<TdrPoint> t = computeTdr(d, o);
        check(t.size() >= 101 && (t.size() & (t.size() - 1)) == 0, "TDR uses an FFT-sized point grid");
        check(near(t.first().t, 0.0) && near(t.first().dist, 0.0), "TDR starts at t=0, distance 0");
        check(std::abs(t.first().value) > 0.5, "short TDR impulse at t=0");

        o.mode = 0;  // low-pass impulse: Hermitian spectrum, bidirectional time axis
        const QVector<TdrPoint> tl = computeTdr(d, o);
        check(tl.size() > 202, "lowpass TDR is zero-padded beyond 2N points");
        check(near(tl[tl.size() / 2].t, 0.0), "lowpass TDR centred at t=0");

        o.mode = 1;  // low-pass step: cumulative, settles at the DC reflection coefficient
        const QVector<TdrPoint> ts = computeTdr(d, o);
        check(ts.size() > 202, "lowpass step TDR is zero-padded beyond 2N points");
        check(near(ts[ts.size() / 2].t, 0.0), "lowpass step centred at t=0");
        check(near(ts.last().value, -1.0, 0.05), "lowpass step ends at the DC reflection");

        // Zero padding keeps the same physical time range but gives a finer time grid and
        // exposes the spatial resolution / largest-discontinuity metadata.
        TdrOptions base;
        base.mode = 2;
        base.window = 0;
        base.padFactor = 1;
        const TdrResult r1 = computeTdrResult(d, base);
        base.padFactor = 4;
        const TdrResult r4 = computeTdrResult(d, base);
        check(r4.points.size() > r1.points.size(), "TDR zero padding increases the time-axis sample count");
        check(r1.resolution > 0 && r1.maxDistance > 0, "TDR reports resolution and unambiguous range");
        check(std::abs(r4.maxDistance - r1.maxDistance) < r1.maxDistance * 0.01, "TDR zero padding preserves the time range");
        check(tdrPointForDataIndex(base, 100, 101, int(r4.points.size())) < r4.points.size(),
              "TDR marker mapping stays inside a zero-padded result");
        check(tdrDataIndexForPoint(base, tdrPointForDataIndex(base, 50, 101, int(r4.points.size())), 101,
                                   int(r4.points.size())) == 50,
              "TDR marker mapping round-trips");

        // Every TDR window is usable and produces a finite time-domain trace.
        for (int w = 0; w <= 6; ++w) {
            TdrOptions wo;
            wo.mode = 2;
            wo.window = w;
            wo.padFactor = 1;
            const TdrResult wr = computeTdrResult(d, wo);
            bool finite = !wr.points.isEmpty();
            for (int i = 0; finite && i < wr.points.size(); i += std::max(1, int(wr.points.size() / 8)))
                finite = std::isfinite(wr.points[i].value) && std::isfinite(wr.points[i].t);
            check(finite, "TDR window types produce a finite result");
        }

        // A 10 m reflection (inside the ~15.7 m unambiguous range) must dominate the
        // largest-discontinuity read-out after the connector bins.
        {
            QVector<SweepPoint> refl;
            const int count = 1001;
            const double f0 = 50e3, f1 = 6.3e9, vf = 0.66, distance = 10.0;
            const double t0 = 2.0 * distance / (299792458.0 * vf);
            for (int i = 0; i < count; ++i) {
                SweepPoint p;
                p.freqHz = f0 + (f1 - f0) * i / (count - 1);
                p.s11 = Complex(0.2, 0.0) + std::polar(0.7, -2.0 * 3.14159265358979323846 * p.freqHz * t0);
                refl << p;
            }
            TdrOptions to;
            to.mode = 2;
            to.window = 0;
            to.padFactor = 4;
            to.vf = vf;
            const TdrResult tr = computeTdrResult(refl, to);
            check(tr.largestIndex >= 0 && std::abs(tr.largestDistance - distance) < 0.05,
                  "TDR largest discontinuity finds a 10 m reflection");
            check(tr.largestIndex > 3 && tr.largestMagnitude > 0.5,
                  "TDR largest discontinuity ignores the connector bins");
        }

        // The same transform can use the reverse reflection S22 on a two-port.
        {
            QVector<SweepPoint> refl2;
            const int count = 1001;
            const double f0 = 50e3, f1 = 6.3e9, vf = 0.66, distance = 10.0;
            const double t0 = 2.0 * distance / (299792458.0 * vf);
            for (int i = 0; i < count; ++i) {
                SweepPoint p;
                p.freqHz = f0 + (f1 - f0) * i / (count - 1);
                p.s11 = Complex(0.0, 0.0);
                p.s22 = Complex(0.2, 0.0) + std::polar(0.7, -2.0 * 3.14159265358979323846 * p.freqHz * t0);
                refl2 << p;
            }
            TdrOptions to;
            to.mode = 2;
            to.window = 0;
            to.padFactor = 4;
            to.vf = vf;
            to.channel = 3;
            const TdrResult tr = computeTdrResult(refl2, to);
            check(tr.largestIndex >= 0 && std::abs(tr.largestDistance - distance) < 0.05
                      && std::abs(tr.largestMagnitude - 0.7) < 0.02,
                  "TDR channel 3 measures S22");
        }

        // Window coherent gain must not attenuate the impulse peak. A 0.7 reflection
        // must read ~0.7 for every window and every TDR mode.
        {
            QVector<SweepPoint> refl;
            const int count = 1001;
            const double f0 = 50e3, f1 = 6.3e9, vf = 0.66, distance = 5.0;
            const double t0 = 2.0 * distance / (299792458.0 * vf);
            for (int i = 0; i < count; ++i) {
                SweepPoint p;
                p.freqHz = f0 + (f1 - f0) * i / (count - 1);
                p.s11 = Complex(0.2, 0.0) + std::polar(0.7, -2.0 * 3.14159265358979323846 * p.freqHz * t0);
                refl << p;
            }
            for (int mode = 0; mode <= 2; ++mode) {
                for (int w = 0; w <= 6; ++w) {
                    TdrOptions to;
                    to.mode = mode;
                    to.window = w;
                    to.padFactor = 4;
                    to.vf = vf;
                    const TdrResult tr = computeTdrResult(refl, to);
                    check(tr.largestIndex >= 0 && std::abs(tr.largestDistance - distance) < 0.05
                              && std::abs(tr.largestMagnitude - 0.7) < 0.02,
                          "TDR window coherent-gain correction preserves the reflection peak");
                }
            }
        }
    }

    // 9. Simulator device: open, battery, averaging, sweep
    {
        SimulatorVna sim;
        QString err;
        check(sim.open(QString(), &err), "simulator opens");
        check(sim.readVbat() > 0.0, "simulator battery > 0");
        sim.setAverage(10);
        check(sim.sweep(1e6, 100e6, 11, &err).size() == 11, "simulator sweep after averaging");
        check(sim.info().maxPoints > 0, "simulator reports max points");
        // File DUT: sweep reproduces the imported S-parameters (via the error model)
        QVector<SweepPoint> file;
        for (int i = 0; i < 21; ++i) {
            SweepPoint p;
            p.freqHz = 1e6 + i * 5e6;
            p.s11 = Complex(0.5, 0.0);
            p.s21 = Complex(0.8, 0.0);
            file << p;
        }
        sim.setFileData(file);
        sim.setDut(Dut::File);
        const QVector<SweepPoint> fs = sim.sweep(1e6, 100e6, 21, &err);
        check(fs.size() == 21, "file DUT sweep size");
        check(fs.first().freqHz == 1e6 && fs.last().freqHz == 100e6, "file DUT sweep range");

        // A real .s1p/.s2p capture can have more than the simulator's default 1001 points. The
        // imported file must keep its own point count so it is replayed verbatim, not interpolated
        // down to the default simulator ceiling.
        QVector<SweepPoint> big;
        for (int i = 0; i < 2001; ++i) {
            SweepPoint p;
            p.freqHz = 1e6 + i * 5e3;
            p.s11 = Complex(0.9 - i / 2500.0, 0.1);
            p.s21 = Complex(0.2, 0.8 - i / 2500.0);
            big << p;
        }
        sim.setFileData(big);
        sim.setDut(Dut::File);
        check(sim.info().maxPoints == 2001, "file DUT raises the simulator point limit");
        const QVector<SweepPoint> bigOut = sim.sweep(big.first().freqHz, big.last().freqHz, 2001, &err);
        check(bigOut.size() == 2001 && std::abs(bigOut.last().s11.real() - big.last().s11.real()) < 1e-12,
              "file DUT replays all 2001 points without interpolating");
        sim.setDut(Dut::Antenna);
        check(sim.info().maxPoints == 1001, "leaving file DUT restores the 1001-point simulator limit");

        // Screenshot: synthetic RGB image from the simulator
        Screenshot shot;
        check(sim.screenshot(&shot, &err), "simulator screenshot");
        check(shot.width > 0 && shot.height > 0, "screenshot dimensions");
        check(shot.rgb.size() == shot.width * shot.height * 3, "screenshot RGB size");
        check(sim.setClock(1700000000, &err), "simulator set clock");
        check(sim.clock() == 1700000000, "simulator clock stored");
    }

    // 10. Bandwidth / resonance analysis
    {
        QVector<SweepPoint> bw;
        for (int i = 0; i < 101; ++i) {
            SweepPoint p;
            p.freqHz = 100e6 + i * 1e6;
            const double dd = std::abs(p.freqHz - 150e6);
            p.s11 = Complex(dd < 10e6 ? 0.1 : 0.6, 0.0);
            bw << p;
        }
        const SwrBand br = swrBand(bw, 2.0);
        check(br.ok, "SWR band found");
        check(std::abs(br.bw - 20e6) < 3e6, "SWR band ~20 MHz");
        check(br.bestSwr < 1.3 && br.pct > 0, "SWR best match + percentage");

        // Series resonance: R + j(wL - 1/(wC)), R = 50 Ω, fres = 100 MHz.
        const double pi2 = 3.14159265358979323846;
        const double fres = 100e6, R0 = 50.0, L = 100e-9;
        const double C = 1.0 / (std::pow(2.0 * pi2 * fres, 2.0) * L);
        QVector<SweepPoint> res;
        for (int i = 0; i < 401; ++i) {
            SweepPoint p;
            p.freqHz = 50e6 + i * 0.25e6;
            const double w = 2.0 * pi2 * p.freqHz;
            const Complex z(R0, w * L - 1.0 / (w * C));
            p.s11 = (z - 50.0) / (z + 50.0);
            res << p;
        }
        const QVector<Resonance> rr = resonances(res, 8);
        check(!rr.isEmpty(), "resonance detected");
        check(!rr.isEmpty() && std::abs(rr.first().f - fres) < 2e6, "series resonance at 100 MHz");
        check(!rr.isEmpty() && rr.first().series && std::abs(rr.first().r - R0) < 2.0, "series resonance R ~ 50 Ω");

        // L/C match: 100 Ω at 100 MHz -> series 79.6 nH + shunt 15.9 pF
        const MatchResult m1 = matchLc(Complex(100.0, 0.0), 100e6);
        check(m1.ok, "match LC ok");
        check(std::abs(m1.seriesL * 1e9 - 79.577) < 0.5, "series L ~79.6 nH");
        check(std::abs(m1.shuntC * 1e12 - 15.915) < 0.1, "shunt C ~15.9 pF");
        // 25 Ω at 100 MHz -> series 39.8 nH + shunt 31.8 pF
        const MatchResult m2 = matchLc(Complex(25.0, 0.0), 100e6);
        check(std::abs(m2.seriesL * 1e9 - 39.789) < 0.5, "series L ~39.8 nH");
        check(std::abs(m2.shuntC * 1e12 - 31.831) < 0.2, "shunt C ~31.8 pF");
    }

    // 11. Settings JSON round-trip
    {
        AppSettings a;
        a.startMHz = 1.5;
        a.stopMHz = 250.0;
        a.points = 401;
        a.mode = 1;
        a.avg = 4;
        a.avgDiscard = 2;
        a.searchBwLevel = 6.0;
        a.searchTarget = -3.5;
        a.accumMode = 4;
        a.accumDepth = 16;
        a.slotKind[0] = 1;
        a.slotKind[1] = 2;
        a.traces[0].channel = 1;
        a.traces[0].fmt = 3;
        a.traces[0].chart = 0;
        a.traces[0].color = QStringLiteral("#ff0000");
        a.traces[0].smoothing = 21;
        a.traces[0].perDiv = 5.0;
        a.traces[0].ref = -3.0;
        a.traces[0].refPos = 9.0;
        a.markerHz[2] = 100e6;
        a.markerOn[2] = true;
        a.markerTrace[2] = 3;
        a.markerTracking[2] = 1;
        a.deltaRef = 2;
        a.measureMode = 4;
        a.measureReverse = true;
        a.measureVf = 0.82;
        a.measureSwrLimit = 3.0;
        a.measureCable = 3;
        a.measureLength = 12.5;
        a.filterType = 2;
        a.filterAutoMarkers = true;
        a.tsFormat = 2;
        a.filePrefix = QStringLiteral("sweep1");
        a.limitEnabled = true;
        a.limitTrace = 1;
        a.limitUpper = {LimitPoint{100e6, 0.0}, LimitPoint{200e6, -10.0}};
        a.limitLower = {LimitPoint{100e6, -5.0}};
        a.displayLayout = 7;
        a.calApply = false;
        a.enhancedResponse = true;
        a.deviceCal = true;
        const QJsonObject o = settingsToJson(a);
        AppSettings b;
        QString err;
        check(settingsFromJson(o, &b, &err), "settings JSON parses");
        check(b.displayLayout == 7 && !b.calApply && b.enhancedResponse && b.deviceCal,
              "display layout and calibration flags round-trip");
        check(near(b.startMHz, 1.5) && near(b.stopMHz, 250.0), "settings range round-trips");
        check(b.points == 401 && b.mode == 1 && b.avg == 4, "settings sweep round-trips");
        check(b.avgDiscard == 2, "averaging outlier discard round-trips");
        check(std::abs(b.searchBwLevel - 6.0) < 1e-9 && std::abs(b.searchTarget + 3.5) < 1e-9,
              "bandwidth level and target round-trip");
        check(b.accumMode == 4 && b.accumDepth == 16, "display accumulation round-trips");
        check(b.traces[0].channel == 1 && b.traces[0].chart == 0, "trace mapping round-trips");
        check(b.traces[0].smoothing == 21, "per-trace smoothing round-trips");
        check(std::abs(b.traces[0].ref - (-3.0)) < 1e-9 && std::abs(b.traces[0].refPos - 9.0) < 1e-9, "trace scale round-trips");
        check(near(b.markerHz[2], 100e6) && b.markerOn[2], "marker round-trips");
        check(b.markerTrace[2] == 3 && b.markerTracking[2] == 1 && b.deltaRef == 2, "marker tracking/Δ round-trips");
        check(b.measureMode == 4 && std::abs(b.measureVf - 0.82) < 1e-9, "measure mode/VF round-trips");
        check(std::abs(b.measureSwrLimit - 3.0) < 1e-9 && b.measureCable == 3
                  && std::abs(b.measureLength - 12.5) < 1e-9,
              "measure SWR limit, cable preset and known length round-trip");
        check(b.filterType == 2 && b.filterAutoMarkers, "filter type and auto markers round-trip");
        check(b.measureReverse, "reverse analysis direction round-trips");
        check(b.tsFormat == 2 && b.filePrefix == QStringLiteral("sweep1"), "export format/prefix round-trips");
        check(b.limitEnabled && b.limitTrace == 1 && b.limitUpper.size() == 2 && b.limitLower.size() == 1
                  && std::abs(b.limitUpper[1].value + 10.0) < 1e-9,
              "limit test round-trips");
        check(b.displayLayout == 7 && !b.calApply && b.enhancedResponse && b.deviceCal,
              "display layout and calibration options round-trip");
    }

    // 12. Calibration slot JSON round-trip
    {
        CalData c;
        c.name = QStringLiteral("test");
        c.freqs = {1e6, 2e6, 3e6};
        c.enhancedResponse = true;
        c.kit.name = QStringLiteral("k");
        c.kit.open.c0 = 1.5;
        c.kit.open.delayPs = 29.2;
        c.open = {Complex(0.1, 0.2), Complex(0.3, 0.4), Complex(0.5, 0.6)};
        c.shrt = {Complex(-0.1, 0.2), Complex(-0.3, 0.4), Complex(-0.5, 0.6)};
        c.load = {Complex(0.01, 0.02), Complex(0.03, 0.04), Complex(0.05, 0.06)};
        c.thru = {Complex(0.9, 0.0), Complex(0.8, 0.0), Complex(0.7, 0.0)};
        c.stdOpen = {Complex(1.0, 0.0), Complex(1.0, 0.0), Complex(1.0, 0.0)};
        c.stdShort = {Complex(-1.0, 0.0), Complex(-1.0, 0.0), Complex(-1.0, 0.0)};
        c.stdLoad = {Complex(0.0, 0.0), Complex(0.0, 0.0), Complex(0.0, 0.0)};
        Correction corr;
        corr.s11Delay = 1e-9;
        corr.s11LossDb = 2.5;
        corr.s12Delay = 0.75e-9;
        corr.s12OffsetDb = -3.0;
        const QJsonObject o = calDataToJson(c, corr);
        CalData c2;
        Correction corr2;
        QString err;
        check(calDataFromJson(o, &c2, &corr2, &err), "cal slot parses");
        check(c2.freqs.size() == 3 && near(c2.freqs[1], 2e6), "cal slot freqs");
        check(std::abs(c2.kit.open.c0 - 1.5) < 1e-12 && near(c2.kit.open.delayPs, 29.2), "cal slot kit");
        check(c2.open.size() == 3 && near(c2.open[0].real(), 0.1) && near(c2.open[0].imag(), 0.2), "cal slot open data");
        check(std::abs(corr2.s11Delay - 1e-9) < 1e-18 && near(corr2.s11LossDb, 2.5), "cal slot correction");
        check(std::abs(corr2.s12Delay - 0.75e-9) < 1e-18 && near(corr2.s12OffsetDb, -3.0),
              "cal slot S12 correction round-trips");

        QJsonObject malformed = o;
        QJsonArray shortOpen;
        shortOpen.append(0.1); shortOpen.append(0.2);
        malformed["open"] = shortOpen;
        CalData rejected;
        Correction rejectedCorr;
        check(!calDataFromJson(malformed, &rejected, &rejectedCorr, &err),
              "cal slot rejects mismatched vector lengths");
        QJsonArray invalidPair = o.value("open").toArray();
        invalidPair[1] = QStringLiteral("invalid");
        malformed["open"] = invalidPair;
        check(!calDataFromJson(malformed, &c2, &corr2, &err) && c2.open == c.open && corr2.s11Delay == corr.s11Delay,
              "cal slot rejects a non-numeric coefficient without replacing the loaded calibration");
        invalidPair = o.value("open").toArray();
        invalidPair.append(0.0);
        malformed["open"] = invalidPair;
        check(!calDataFromJson(malformed, &c2, &corr2, &err) && c2.open == c.open,
              "cal slot rejects a dangling complex component");

        CalData malformedTerms = c;
        malformedTerms.open = {Complex(0.1, 0.2)};
        check(!computeErrorTerms(malformedTerms).valid, "calibration rejects mismatched vectors");
    }

    // 13. Scale tools: 1-2-5 step sequence for scale/div zoom
    {
        check(near(stepScale(10.0, 1), 20.0), "stepScale 10 up = 20");
        check(near(stepScale(20.0, 1), 50.0), "stepScale 20 up = 50");
        check(near(stepScale(50.0, 1), 100.0), "stepScale 50 up = 100");
        check(near(stepScale(10.0, -1), 5.0), "stepScale 10 down = 5");
        check(near(stepScale(20.0, -1), 10.0), "stepScale 20 down = 10");
        check(near(stepScale(5.0, -1), 2.0), "stepScale 5 down = 2");
        check(near(stepScale(2.0, -1), 1.0), "stepScale 2 down = 1");
        check(near(stepScale(1.0, -1), 0.5), "stepScale 1 down = 0.5");
        check(near(stepScale(0.01, 1), 0.02), "stepScale 0.01 up = 0.02");
        check(near(stepScale(0.0, 1), 10.0) && near(stepScale(-1.0, -1), 1.0), "stepScale degenerate inputs");

        // Auto scale: a 1-2-5 scale/div with the bottom snapped down (WebVNA autoScale()).
        const AutoScale a1 = autoScaleFor(-60.0, 0.0);
        check(near(a1.perDiv, 5.0) && near(a1.ref, -60.0), "autoScale -60..0 dB -> 5 dB/div from -60");
        check(a1.ref + 12.0 * a1.perDiv >= 0.0, "autoScale top covers the data");
        const AutoScale a2 = autoScaleFor(1.0, 2.9);
        check(near(a2.perDiv, 0.2) && near(a2.ref, 1.0), "autoScale SWR 1..2.9 -> 0.2/div from 1");
        const QVector<double> swrVals{1.2, 2.5, 4.0, 9.0};
        const AutoScale a3 = autoScaleValues(swrVals, 12, 1.0, 30.0);
        check(a3.perDiv > 0.0 && a3.ref <= 1.0 + 1e-9, "autoScaleValues clamps the SWR floor");
        check(near(autoScaleValues({4.9, 5.0, 5.1}).perDiv, 0.02), "autoScale narrow span");
        check(near(autoScaleValues({}).perDiv, 1.0), "autoScale empty data");
        const QVector<double> withNaN{std::numeric_limits<double>::quiet_NaN(), -10.0, 10.0};
        const AutoScale a4 = autoScaleValues(withNaN);
        check(near(a4.perDiv, 2.0) && near(a4.ref, -10.0), "autoScale ignores NaN");
    }

    // 14. Device helpers: RGB565 screenshot pixels, nanoVNA IF bandwidth menu, RTC fields
    {
        QByteArray px;
        px.append(char(0xF8)); px.append(char(0x00));   // red
        px.append(char(0x07)); px.append(char(0xE0));   // green
        px.append(char(0x00)); px.append(char(0x1F));   // blue
        px.append(char(0xFF)); px.append(char(0xFF));   // white
        const QByteArray rgb = rgb565beToRgb888(px, 4);
        check(rgb.size() == 12, "RGB565 expansion size");
        check(quint8(rgb[0]) == 255 && quint8(rgb[1]) == 0 && quint8(rgb[2]) == 0, "RGB565 red");
        check(quint8(rgb[3]) == 0 && quint8(rgb[4]) == 255 && quint8(rgb[5]) == 0, "RGB565 green");
        check(quint8(rgb[6]) == 0 && quint8(rgb[7]) == 0 && quint8(rgb[8]) == 255, "RGB565 blue");
        check(quint8(rgb[9]) == 255 && quint8(rgb[10]) == 255 && quint8(rgb[11]) == 255, "RGB565 white");
        check(rgb565beToRgb888(px, 0).isEmpty(), "RGB565 zero pixels");

        // A `capture` reply that is a whole picture file (device screenshot format = BMP/RLE8/TIFF)
        // must be recognised before its bytes are expanded as pixels: that rendered noise and left
        // the rest of the file in the serial buffer, which then broke the next command.
        check(captureFormat(QByteArray("BM", 2)) == CaptureFormat::Bmp,
              "capture format: BMP/RLE8 reply is recognised");
        check(captureFormat(QByteArray("\x42\x4D\xE0\x01", 4)) == CaptureFormat::Bmp,
              "capture format: the firmware's packed RLE8 header is recognised");
        check(captureFormat(QByteArray("II*\0", 4)) == CaptureFormat::Tiff,
              "capture format: little-endian TIFF reply is recognised");
        check(captureFormat(QByteArray("MM\0*", 4)) == CaptureFormat::Tiff,
              "capture format: big-endian TIFF reply is recognised");
        check(captureFormat(px) == CaptureFormat::Pixels,
              "capture format: raw RGB565 pixels stay pixels (red first)");
        check(captureFormat(QByteArray()) == CaptureFormat::Unknown,
              "capture format: an empty reply is neither pixels nor a file");

        const QVector<IfbwChoice> bw = ifbwChoices(16000);
        check(bw.size() == 6, "IFBW 16 kHz menu has 6 entries");
        check(bw[0].hz == 16000 && bw[0].index == 0, "IFBW first entry 16 kHz");
        check(bw[1].hz == 8000 && bw[1].index == 1, "IFBW second entry 8 kHz");
        check(bw[5].hz == 62 && bw[5].index == 255, "IFBW last entry ~62 Hz, divisor 256");
        check(ifbwChoices(2000).size() == 6 && ifbwChoices(2000)[2].hz == 333, "IFBW 2 kHz menu scaled");
        check(ifbwChoices(0).isEmpty(), "IFBW without a reported range is empty");

        const QVector<QPair<QString, int>> f = clockFields(QDateTime(QDate(2026, 11, 29), QTime(9, 55, 37)));
        check(f.size() == 6, "clock field count");
        check(f[0].first == "y" && f[0].second == 26 && f[1].second == 11 && f[2].second == 29, "clock date fields");
        check(f[3].second == 9 && f[4].first == "min" && f[4].second == 55 && f[5].first == "sec" && f[5].second == 37,
              "clock time fields");
    }

    // 15. Measure analyses: filter, crystal, cable, LC resonator, L-network solutions
    {
        const double pi2 = 3.14159265358979323846;

        // Linear-in-dB bandpass around 145 MHz: 0.5 dB per MHz away from the peak.
        QVector<SweepPoint> filt;
        for (int i = 0; i <= 600; ++i) {
            SweepPoint p;
            p.freqHz = 145e6 + (i - 300) * 0.5e6;
            const double x = std::abs(p.freqHz - 145e6) / 1e6;
            p.s21 = std::polar(std::pow(10.0, (-0.5 * x) / 20.0), 0.0);
            filt << p;
        }
        const FilterResult fr = filterAnalysis(filt);
        check(fr.ok && fr.type == FilterType::Bandpass, "filter: bandpass detected");
        check(std::abs(fr.peakHz - 145e6) < 1.0, "filter: peak at 145 MHz");
        check(std::abs(fr.bw3 - 12e6) < 1e6, "filter: -3 dB bandwidth 12 MHz");
        check(std::abs(fr.centerHz - 145e6) < 0.5e6, "filter: centre from the -3 dB edges");
        check(std::abs(fr.q - 145.0 / 12.0) < 0.3, "filter: Q ~12");
        check(std::abs(fr.shapeFactor - 10.0) < 0.5, "filter: 60/6 dB shape factor ~10");
        check(!(fr.passbandRipple >= 0) || fr.passbandRipple <= 4.0,
              "filter: passband ripple is measured inside the -3 dB band");
        check(fr.stopbandRejection > 0 && fr.stopbandRejection < 10.0,
              "filter: stopband rejection is reported");

        // A single-pole low-pass (only a -3 dB upper edge) must be typed as lowpass.
        QVector<SweepPoint> lp;
        for (int i = 0; i <= 300; ++i) {
            SweepPoint p;
            p.freqHz = double(i) * 1e6;
            p.s21 = Complex(1.0 / std::sqrt(1.0 + std::pow(p.freqHz / 20e6, 2.0)), 0.0);
            lp << p;
        }
        const FilterResult lpr = filterAnalysis(lp);
        check(lpr.ok && lpr.type == FilterType::Lowpass, "filter: low-pass detected");
        check(lpr.cutoffs.size() == 5 && std::abs(lpr.cutoffs[0].highHz - 20e6) < 0.2e6,
              "filter: low-pass -3 dB cutoff at the expected frequency");
        check(std::isfinite(lpr.rolloffHighDecade) && lpr.rolloffHighDecade > 17.0
                  && lpr.rolloffHighDecade < 23.0,
              "filter: low-pass roll-off is about 20 dB/decade");

        QVector<SweepPoint> hp;
        for (int i = 0; i <= 100; ++i) {
            SweepPoint p;
            p.freqHz = double(i + 1) * 1e6;
            p.s21 = Complex(1.0 / std::sqrt(1.0 + std::pow(20e6 / p.freqHz, 2.0)), 0.0);
            hp << p;
        }
        const FilterResult hpr = filterAnalysis(hp);
        check(hpr.ok && hpr.type == FilterType::Highpass, "filter: high-pass detected");
        check(hpr.cutoffs.size() == 5 && std::abs(hpr.cutoffs[0].lowHz - 20e6) < 1.0e6,
              "filter: high-pass -3 dB cutoff at the expected frequency");
        check(std::isfinite(hpr.rolloffLowDecade) && hpr.rolloffLowDecade > 17.0
                  && hpr.rolloffLowDecade < 23.0,
              "filter: high-pass roll-off is about 20 dB/decade");

        QVector<SweepPoint> notch;
        for (int i = 0; i <= 200; ++i) {
            SweepPoint p;
            p.freqHz = 50e6 + double(i) * 0.5e6;
            const double d = (p.freqHz - 100e6) / 5e6;
            p.s21 = Complex(1.0 - 0.999 * std::exp(-d * d), 0.0);
            notch << p;
        }
        const FilterResult bsr = filterAnalysis(notch);
        check(bsr.ok && bsr.type == FilterType::Bandstop, "filter: band-stop detected");
        check(std::isfinite(bsr.notchHz) && std::abs(bsr.notchHz - 100e6) < 1e6,
              "filter: band-stop notch at the expected frequency");
        check(bsr.cutoffs.size() == 5 && std::isfinite(bsr.cutoffs[0].lowHz)
                  && std::isfinite(bsr.cutoffs[0].highHz) && bsr.cutoffs[0].highHz > bsr.cutoffs[0].lowHz,
              "filter: band-stop has a finite -3 dB notch width");

        // Crystal (simulator DUT): series resonance fs ~10 MHz, parallel resonance above it.
        {
            SimulatorVna sim;
            QString err;
            sim.open(QString(), &err);
            sim.setDut(Dut::Crystal);
            const QVector<SweepPoint> xtal = sim.sweep(9.6e6, 10.4e6, 401, &err);
            const CrystalResult cr = crystalAnalysis(xtal);
            check(cr.ok, "crystal: analysed");
            check(std::abs(cr.fs - 10e6) < 50e3, "crystal: fs ~10 MHz");
            check(cr.rm > 0 && cr.lm > 0 && cr.cm > 0, "crystal: motional parameters positive");
            check(std::isfinite(cr.fp) && cr.fp > cr.fs, "crystal: fp above fs");
            check(cr.q > 10.0, "crystal: Q > 10");

            // Cable (simulator DUT): 3 m of VF 0.66 line.
            sim.setDut(Dut::Cable);
            const QVector<SweepPoint> cable = sim.sweep(1e6, 100e6, 101, &err);
            const CableResult cab = cableAnalysis(cable, 0.66);
            check(cab.ok, "cable: analysed");
            check(std::abs(cab.physicalLength - 3.0) < 0.35, "cable: 3 m length");
            check(cab.delay > 0 && std::isfinite(cab.lossPer100m), "cable: delay and loss/100m");
            check(!commonCables().isEmpty() && commonCables().first().name == QStringLiteral("RG-58 C/U"),
                  "cable catalogue: common types available");
            check(std::abs(cableLossEstimate(commonCables().first(), 10.0, 100e6) - 1.6) < 0.01,
                  "cable catalogue: matched loss per 100 m");
            check(std::abs(cableVelocityFactor(3.0, 2.0 * cab.delay) - 0.66) < 0.05,
                  "cable tools: implied velocity factor from a known length");
        }

        // Antenna summary from a constant 0.1 reflection (VSWR 1.222, Z ~61 Ω).
        {
            QVector<SweepPoint> ant;
            for (int i = 0; i <= 100; ++i) {
                SweepPoint p;
                p.freqHz = 100e6 + i * 1e6;
                p.s11 = Complex(0.1, 0.0);
                ant << p;
            }
            const AntennaResult ar = antennaAnalysis(ant, 2.0);
            check(ar.ok && std::abs(ar.minSwr - 1.2222) < 0.01 && std::abs(ar.minSwrHz - 100e6) < 1e-3,
                  "antenna: minimum SWR and frequency");
            check(ar.bandwidth > 0 && ar.q > 0 && std::abs(ar.zAtMinSwr.real() - 61.111) < 0.1,
                  "antenna: bandwidth, loaded Q and feedpoint impedance");
        }

        // Series LC in a 50 Ω through: f0 = 10 MHz, L = 10 µH, R = 5 Ω.
        {
            const double f0 = 10e6, L = 10e-6, R = 5.0;
            const double C = 1.0 / (std::pow(2.0 * pi2 * f0, 2.0) * L);
            QVector<SweepPoint> lc;
            for (int i = 0; i <= 400; ++i) {
                SweepPoint p;
                p.freqHz = 8e6 + i * 0.01e6;
                const double w = 2.0 * pi2 * p.freqHz;
                const Complex z(R, w * L - 1.0 / (w * C));
                p.s21 = Complex(2.0 * 50.0, 0.0) / (z + Complex(2.0 * 50.0, 0.0));
                lc << p;
            }
            const LcResonatorResult lr = lcResonator(lc, false);
            check(lr.ok && std::abs(lr.f0 - f0) < 0.05e6, "LC resonator: 10 MHz");
            check(std::abs(lr.l * 1e6 - 10.0) < 1.0, "LC resonator: L ~10 µH");
            check(std::abs(lr.c * 1e12 - C * 1e12) / (C * 1e12) < 0.15, "LC resonator: C matches the circuit");
        }

        // L-network solutions: two topologies, two elements each.
        {
            const QVector<LcSolution> s100 = lcMatchSolutions(Complex(100.0, 0.0), 100e6);
            check(s100.size() == 2, "L-match: 100 Ω -> two shunt-first solutions");
            check(!s100.isEmpty() && s100[0].load != QStringLiteral("—") && s100[0].series != QStringLiteral("—"),
                  "L-match: shunt + series elements named");
            const QVector<LcSolution> s25 = lcMatchSolutions(Complex(25.0, 0.0), 100e6);
            check(s25.size() == 2 && s25[0].source != QStringLiteral("—"), "L-match: 25 Ω -> two series-first solutions");
            check(lcMatchSolutions(Complex(0.0, 0.0), 100e6).isEmpty(), "L-match: no solution for R = 0");
            check(!s100.isEmpty() && s100[0].loadedQ > 0 && std::abs(s100[0].fractionalBandwidth - 1.0 / s100[0].loadedQ) < 1e-9,
                  "L-match: loaded Q and fractional bandwidth");
            const double qwave = quarterWaveImpedance(Complex(100.0, 0.0), 50.0);
            check(std::isfinite(qwave) && std::abs(qwave - std::sqrt(5000.0)) < 1e-9,
                  "matching: quarter-wave transformer impedance");
            check(!std::isfinite(quarterWaveImpedance(Complex(100.0, 50.0), 50.0)),
                  "matching: quarter-wave requires a nearly real load");
        }
    }

    // 16. Touchstone export formats: RI / MA / DB (WebVNA Files → Touchstone format)
    {
        QVector<SweepPoint> d;
        SweepPoint p;
        p.freqHz = 1e9;
        p.s11 = Complex(0.0, 1.0);   // 1 ∠ 90°
        p.s21 = Complex(0.1, 0.0);   // 0.1 ∠ 0° = -20 dB
        d << p;
        auto lastTokens = [](const QString &text) {
            QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            return lines.isEmpty() ? QStringList() : lines.last().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        };
        const QString ri = touchstoneS1P(d, 50.0, TouchstoneFormat::RI);
        check(ri.contains(QStringLiteral("# Hz S RI R 50")), "touchstone RI header");
        const QStringList riTok = lastTokens(ri);
        check(riTok.size() == 3 && std::abs(riTok[0].toDouble() - 1e9) < 1e-3 && std::abs(riTok[1].toDouble() - 0.0) < 1e-12
                  && std::abs(riTok[2].toDouble() - 1.0) < 1e-12,
              "touchstone RI values");
        const QString ma = touchstoneS1P(d, 50.0, TouchstoneFormat::MA);
        check(ma.contains(QStringLiteral("# Hz S MA R 50")), "touchstone MA header");
        const QStringList maTok = lastTokens(ma);
        check(maTok.size() == 3 && std::abs(maTok[1].toDouble() - 1.0) < 1e-9 && std::abs(maTok[2].toDouble() - 90.0) < 1e-9,
              "touchstone MA values (1 ∠ 90°)");
        const QString db = touchstoneS2P(d, 50.0, TouchstoneFormat::DB);
        check(db.contains(QStringLiteral("# Hz S DB R 50")), "touchstone DB header");
        const QStringList dbTok = lastTokens(db);
        check(dbTok.size() == 9, "s2p has nine columns");
        check(std::abs(dbTok[3].toDouble() - (-20.0)) < 1e-9, "s2p DB: S21 = -20 dB");
        // S22 = 0 has no dB value; the writer floors the magnitude at 1e-15 like WebVNA (-300 dB).
        check(std::abs(dbTok[5].toDouble() - (-20.0)) < 1e-9 && std::abs(dbTok[7].toDouble() + 300.0) < 1e-6,
              "s2p: S12 mirrors S21, S22 floored at -300 dB");
        d[0].s12 = {0.2, -0.1};
        d[0].s22 = {-0.4, 0.3};
        for (TouchstoneFormat fmt : {TouchstoneFormat::RI, TouchstoneFormat::MA, TouchstoneFormat::DB}) {
            QVector<SweepPoint> parsed;
            QString error;
            bool reverse = false;
            const QString text = touchstoneS2P(d, 50.0, fmt, {QStringLiteral("Hardware: LibreVNA")}, true);
            check(parseTouchstone(text, &parsed, &error, &reverse) && reverse && parsed.size() == 1
                      && nearCal12Point(parsed.first(), d.first()),
                  "s2p: measured reverse values survive a Touchstone roundtrip");
        }
        check(csvExport(d, true).contains(QStringLiteral("S12 Re,S12 Im,S22 Re,S22 Im")),
              "csv: two-port export includes reverse columns");
        QVector<SweepPoint> narrow{d.first(), d.first()};
        narrow[1].freqHz += 0.125;
        QVector<SweepPoint> parsed;
        QString error;
        check(parseTouchstone(touchstoneS2P(narrow), &parsed, &error) && parsed.size() == 2
                  && parsed[0].freqHz == narrow[0].freqHz && parsed[1].freqHz == narrow[1].freqHz,
              "touchstone: fractional Hz points survive export and import");
        const QString multiline = touchstoneS2P(narrow, 50.0, TouchstoneFormat::RI,
                                                  {QStringLiteral("Device\r\n# MHz S MA R 50\n100 1 0")});
        check(!multiline.contains(QStringLiteral("\n# MHz"))
                  && parseTouchstone(multiline, &parsed, &error) && parsed.size() == 2,
              "touchstone: newlines in metadata cannot introduce data or format lines");
        narrow[1].freqHz = narrow[0].freqHz;
        check(parseTouchstone(touchstoneS1P(narrow), &parsed, &error) && parsed.size() == 2,
              "touchstone: preserve repeated samples in a zero-span capture");
        narrow.append(p);
        narrow[2].freqHz += 1;
        check(!parseTouchstone(touchstoneS1P(narrow), &parsed, &error) && parsed.isEmpty(),
              "touchstone: reject duplicate points inside a nonzero-span sweep");
        const QString unorderedText =
            QStringLiteral("# Hz S RI R 50\n200 0.2 0.0\n100 0.1 0.0\n300 0.3 0.0\n");
        check(parseTouchstone(unorderedText, &parsed, &error) && parsed.size() == 3
                  && parsed[0].freqHz == 100 && parsed[1].freqHz == 200 && parsed[2].freqHz == 300,
              "touchstone: unordered frequencies are sorted");
        const QString badNumber = QStringLiteral("# Hz S RI R 50\n100 0.1 0.0\n200 x 0.0\n");
        check(!parseTouchstone(badNumber, &parsed, &error) && parsed.isEmpty(),
              "touchstone: reject non-numeric data");
        const QString mixedPairs =
            QStringLiteral("# Hz S RI R 50\n100 0.1 0.0\n200 0.2 0.0 0.3 0.0\n");
        check(!parseTouchstone(mixedPairs, &parsed, &error) && parsed.isEmpty(),
              "touchstone: reject inconsistent parameter counts");
        const QString badParameter = QStringLiteral("# Hz Z RI R 50\n100 0.1 0.0\n");
        check(!parseTouchstone(badParameter, &parsed, &error) && parsed.isEmpty(),
              "touchstone: reject non-S parameter files");
        const QString badMag = QStringLiteral("# Hz S MA R 50\n100 -0.2 90\n");
        check(!parseTouchstone(badMag, &parsed, &error) && parsed.isEmpty(),
              "touchstone: reject negative MA magnitude");
    }

    // 17. Limit test: piecewise-linear limit lines and the pass/fail rule
    {
        const QVector<LimitPoint> upper{{100e6, 0.0}, {200e6, -10.0}};
        check(std::isnan(limitAt(upper, 50e6)), "limitAt outside the line is NaN");
        check(std::abs(limitAt(upper, 150e6) - (-5.0)) < 1e-9, "limitAt interpolates");
        check(std::abs(limitAt(QVector<LimitPoint>{{100e6, -3.0}}, 500e6) + 3.0) < 1e-9, "limitAt single point is flat");
        check(std::isnan(limitAt(QVector<LimitPoint>(), 100e6)), "limitAt with no points is NaN");

        const QVector<double> freqs{100e6, 132e6, 180e6, 200e6};
        const QVector<double> ok{-2.0, -6.0, -9.0, -12.0};
        const LimitOutcome o1 = evalLimit(ok, freqs, upper, {});
        check(o1.pass && o1.failed == 0, "limit: trace below the upper line passes");
        const QVector<double> bad{-2.0, -6.0, -9.0, -8.0};  // -8 dB at 200 MHz vs a -10 dB limit
        const LimitOutcome o2 = evalLimit(bad, freqs, upper, {});
        check(!o2.pass && o2.failed == 1, "limit: one sample above the line fails");
        check(std::abs(o2.worst - 2.0) < 1e-9, "limit: worst violation 2 dB");
        check(std::abs(o2.worstMargin + 2.0) < 1e-9, "limit: failing worst margin is negative");
        check(o1.pass && o1.worstMargin > 0, "limit: passing worst margin is positive");
        const QVector<LimitPoint> lower{{100e6, -5.0}, {200e6, -15.0}};
        const QVector<double> deep{-2.0, -6.0, -9.0, -20.0};  // -20 dB at 200 MHz vs a -15 dB floor
        const LimitOutcome o3 = evalLimit(deep, freqs, {}, lower);
        check(!o3.pass && o3.failed == 1 && std::abs(o3.worst - 5.0) < 1e-9, "limit: sample below the lower line fails");
        const LimitOutcome invalid = evalLimit({std::numeric_limits<double>::quiet_NaN()}, {100e6}, upper, {});
        check(!invalid.pass && invalid.invalid == 1 && invalid.tested == 0,
              "limit: invalid samples cannot produce a passing result");
    }

    // 22. calibration grid vs sweep grid: interpolated / out of range
    {
        auto sweep = [](int n, double lo, double hi) {
            QVector<SweepPoint> v;
            for (int i = 0; i < n; ++i) {
                SweepPoint p;
                p.freqHz = lo + (hi - lo) * i / double(n - 1);
                p.s11 = Complex(0.1, 0.0);
                p.s21 = Complex(0.9, 0.0);
                v << p;
            }
            return v;
        };
        ErrorTerms t;
        t.valid = true;
        const QVector<SweepPoint> grid = sweep(11, 10e6, 20e6);
        for (const SweepPoint &p : grid)
            t.freqs << p.freqHz;
        for (int i = 0; i < t.freqs.size(); ++i) {
            t.e00 << Complex(0.0, 0.0);
            t.e11 << Complex(0.0, 0.0);
            t.T << Complex(1.0, 0.0);
        }
        check(!calInterpolates(grid, t), "cal grid matches the sweep: no interpolation");
        check(!calOutOfRange(grid, t), "cal grid covers the sweep: in range");
        check(calInterpolates(sweep(11, 12e6, 22e6), t), "same point count, other frequencies: interpolated");
        check(calInterpolates(sweep(21, 10e6, 20e6), t), "different point count: interpolated");
        check(calOutOfRange(sweep(11, 5e6, 15e6), t), "sweep reaching below the cal range: out of range");
        check(calOutOfRange(sweep(11, 15e6, 25e6), t), "sweep reaching above the cal range: out of range");
        check(!calInterpolates(QVector<SweepPoint>(), t), "no sweep data: not interpolated");
        check(!calOutOfRange(grid, ErrorTerms()), "no calibration: not out of range");
        // unity error terms must pass the data through unchanged, interpolated or not
        const QVector<SweepPoint> shifted = sweep(5, 12e6, 18e6);
        const QVector<SweepPoint> out = applyCalibration(shifted, t);
        check(out.size() == shifted.size() && nearC(out[2].s11, shifted[2].s11, 1e-9),
              "applyCalibration with unity terms keeps the data (interpolated grid)");
    }

    // 23. simulator: an imported Touchstone file is replayed verbatim (no fixture error/noise)
    {
        SimulatorVna sim;
        sim.open(QString(), nullptr);
        QVector<SweepPoint> file;
        for (int i = 0; i < 5; ++i) {
            SweepPoint p;
            p.freqHz = 100e6 + 10e6 * i;
            p.s11 = Complex(0.5, -0.2);
            p.s21 = Complex(0.0, 0.0);
            file << p;
        }
        sim.setFileData(file);
        sim.setDut(Dut::File);
        const QVector<SweepPoint> out = sim.sweep(100e6, 140e6, 5, nullptr);
        check(out.size() == 5, "simulator file mode returns every requested point");
        bool exact = out.size() == 5;
        for (int i = 0; exact && i < 5; ++i)
            exact = nearC(out[i].s11, Complex(0.5, -0.2), 1e-12) && nearC(out[i].s21, Complex(0, 0), 1e-12);
        check(exact, "simulator file mode replays the stored S-parameters unchanged");
        file[2].freqHz = 123e6;
        file[2].s12 = {0.1, -0.3};
        file[2].s22 = {0.2, 0.4};
        sim.setFileData(file, true);
        const auto originalGrid = sim.sweep(100e6, 140e6, 5, nullptr);
        check(originalGrid.size() == 5 && nearCal12Point(originalGrid[2], file[2]),
              "simulator preserves a nonuniform imported grid and both reverse parameters");
        // a built-in DUT must still go through the uncalibrated fixture model
        sim.setDut(Dut::Load);
        const QVector<SweepPoint> builtIn = sim.sweep(100e6, 140e6, 5, nullptr);
        check(!builtIn.isEmpty() && !nearC(builtIn[0].s11, Complex(0, 0), 1e-3),
              "simulator built-in DUT keeps the fixture error model");
    }

    // 24. DFU: enumerating the bootloader must work (and be harmless) without a device attached
    {
        const QList<DfuDevice> devs = findDfuDevices();
        bool sane = true;
        for (const DfuDevice &d : devs) {
            sane = sane && !d.instanceId.isEmpty() && !d.service.isEmpty() && !d.description.isEmpty();
            std::printf("     dfu device: %s / %s\n", qPrintable(d.instanceId), qPrintable(d.label()));
        }
        check(sane, "dfu: enumeration returns well-formed entries (0 devices is fine)");
        if (devs.isEmpty()) {
            QString err;
            const auto t = openDfu(DfuDevice{}, &err);
            check(!t && !err.isEmpty(), "dfu: opening a missing device reports an error instead of crashing");
        }
    }

    // 25. DfuSe protocol against a mock bootloader (the code the Linux libusb transport drives)
    {
        MockDfuTransport mock;
        DfuSe dfu(mock);
        check(dfu.flash().size() == 4 * 4096 && dfu.flash().base == MockDfuTransport::kBase,
              "dfu: DfuSe layout string parsed (4 x 4 KB at 0x08000000)");

        FirmwareImage img;
        FirmwareSegment seg;
        seg.address = MockDfuTransport::kBase;
        seg.data = QByteArray(5000, '\x5A');   // 5000 B: spans two pages and three 2048-byte chunks
        img.segments << seg;

        // Write + verify without the restart first, so the flash can be read back afterwards (a real
        // device stops answering once it restarts, which the mock now models).
        check(dfu.write(img, true, false), qPrintable("dfu: erase + write + verify: " + dfu.error()));
        check(!mock.manifested, "dfu: write(restart=false) leaves the device in DFU mode");
        check(mock.erases == 2, "dfu: only the pages the image covers are erased");
        check(mock.flash.mid(0, seg.data.size()) == seg.data, "dfu: the image bytes land in flash");
        check(mock.flash.at(5000) == '\xFF', "dfu: bytes past the image are left untouched");
        // Speed: a chunk must not cost a SET_ADDRESS round trip of its own. 5000 B = three chunks,
        // so one address command for the write pass and one for the verify pass - the same scheme
        // the reference implementation uses (sequential block numbers 2,3,4,...).
        check(mock.setAddresses == 2,
              qPrintable(QStringLiteral("dfu: one SET_ADDRESS per pass, not per chunk (got %1)")
                             .arg(mock.setAddresses)));
        check(mock.dataDownloads == 3,
              qPrintable(QStringLiteral("dfu: three data blocks for 5000 bytes (got %1)").arg(mock.dataDownloads)));
        check(mock.uploads == 3,
              qPrintable(QStringLiteral("dfu: the verify pass reads the three blocks back (got %1)")
                             .arg(mock.uploads)));
        // Total control transfers for this image: 2 erase commands + 2 SET_ADDRESS + 3 data blocks
        // + 3 uploads + 15 status reads = 25. It was 34 before the address command was hoisted out
        // of the per-chunk loop, i.e. ~26 % fewer round trips on a tiny image and ~40 % on a real
        // 64-chunk firmware; a regression here means the update got slower again.
        check(mock.transfers() <= 26,
              qPrintable(QStringLiteral("dfu: 5000 bytes need at most 26 control transfers (got %1)")
                             .arg(mock.transfers())));

        QByteArray back;
        check(dfu.readFlash(&back) && back.mid(0, seg.data.size()) == seg.data,
              "dfu: readFlash returns what was written");

        check(dfu.leave(MockDfuTransport::kBase) && mock.manifested,
              "dfu: leave() sends the zero-length manifest download");
        check(dfu.restarted(), "dfu: the restart is confirmed once the bootloader stops answering");

        // And the update itself must restart the device: leaving the bootloader in DFU mode is what
        // made the user power-cycle the unit by hand after every update.
        MockDfuTransport autoMock;
        DfuSe autoDfu(autoMock);
        check(autoDfu.write(img, false) && autoMock.manifested && autoDfu.restarted(),
              "dfu: a default update restarts the device when it is done");
    }

    // 25b. DfuSe fast polling (dfu-util ":fast"): do not sleep the bwPollTimeout the bootloader
    // reports, retry a stalled status request, and wait for a busy bootloader instead of aborting
    // its erase (an ABORT during an STM32F072 page erase leaves it stuck in dfuDNBUSY).
    {
        MockDfuTransport busy;
        busy.busyReads = 5;
        busy.busyPollMs = 60000;   // sleeping this would take six seconds per status wait
        busy.stallReads = 1;
        DfuSe fast(busy);
        FirmwareImage img;
        FirmwareSegment seg;
        seg.address = MockDfuTransport::kBase;
        seg.data = QByteArray(300, '\x5A');
        img.segments << seg;
        QElapsedTimer timer;
        timer.start();
        const bool ok = fast.write(img, false, false);
        check(ok, qPrintable(QStringLiteral("dfu: write survives busy status and a stalled request: ")
                             + fast.error()));
        check(timer.elapsed() < 1000,
              "dfu: the device-reported poll timeout is not slept (fast polling)");
        check(busy.aborts == 0, "dfu: a busy bootloader is waited for, not aborted");
    }

    // 25b1. Verification uses the UPLOAD path, which must have the same transient-stall tolerance
    // as download(); otherwise a single stalled GETSTATUS makes a good write look like a failure.
    {
        MockDfuTransport stalledVerify;
        stalledVerify.stallOnStatusAfterUploads = 1;
        DfuSe dfu(stalledVerify);
        FirmwareImage img;
        FirmwareSegment seg;
        seg.address = MockDfuTransport::kBase;
        seg.data = QByteArray(4096, '\x5A');
        img.segments << seg;
        check(dfu.write(img, true, false),
              qPrintable(QStringLiteral("dfu: verify retries a stalled status: ") + dfu.error()));
        check(stalledVerify.uploads >= 2,
              "dfu: the verify pass actually issued second UPLOAD after the stall");
    }

    // 25b2. The legacy STTub30 driver can report appIDLE when a 256 KB F303 bootloader is polled
    // again immediately after dfuDNBUSY. A paced status loop (as in tinySA-app) fixes that; the
    // F072 H (128 KB) keeps the fast path so its large poll timeouts do not slow the update (the
    // transient 0 it can still report is retried, covered just below).
    {
        PacedMockDfuTransport big(true);
        big.busyReads = 2;
        big.busyPollMs = 8;
        DfuSe dfu(big);
        FirmwareImage img;
        FirmwareSegment seg;
        seg.address = MockDfuTransport::kBase;
        seg.data = QByteArray(300, '\x5A');
        img.segments << seg;
        QElapsedTimer timer;
        timer.start();
        check(dfu.write(img, false, false),
              qPrintable(QStringLiteral("dfu: paced STTub30/F303 write succeeds: ") + dfu.error()));
        check(timer.elapsed() >= 12,
              "dfu: STTub30/F303 waits the reported bwPollTimeout between busy polls");

        PacedMockDfuTransport small(false);
        small.busyReads = 2;
        small.busyPollMs = 60000;
        DfuSe fast(small);
        timer.restart();
        check(fast.write(img, false, false),
              qPrintable(QStringLiteral("dfu: fast F072 write still succeeds: ") + fast.error()));
        check(timer.elapsed() < 1000,
              "dfu: the 128 KB F072 keeps fast polling even through STTub30");
    }

    // 25b3. STTub30 on the 128 KB F072 H can report appIDLE (0) on a success status as well.
    // It must be retried in both the idle and download loops, without aborting an active operation
    // or waiting the bootloader's huge bwPollTimeout.
    {
        PacedMockDfuTransport small(false);
        small.appIdleAfterNextDnload = 3;
        DfuSe dfu(small);
        FirmwareImage img;
        FirmwareSegment seg;
        seg.address = MockDfuTransport::kBase;
        seg.data = QByteArray(300, '\x5A');
        img.segments << seg;
        QElapsedTimer timer;
        timer.start();
        check(dfu.write(img, false, false),
              qPrintable(QStringLiteral("dfu: STTub30/F072 write retries transient appIDLE: ")
                         + dfu.error()));
        check(timer.elapsed() < 1000,
              "dfu: STTub30/F072 appIDLE retries do not wait the huge reported poll timeout (download)");

        PacedMockDfuTransport idleMock(false);
        idleMock.appIdleReads = 2;
        DfuSe idleDfu(idleMock);
        check(idleDfu.write(img, false, false) && idleMock.aborts == 0,
              "dfu: STTub30/F072 retries transient appIDLE in idle without aborting");
    }

    // 25c. DfuSe leave(): keep polling through dfuMANIFEST until the device stops answering.
    // The F072 bootloader only finishes manifestation/jumps while the host keeps polling it;
    // stopping at the first response can leave the H in DFU until a power cycle.
    {
        MockDfuTransport mock;
        mock.leaveManifestReplies = 3;
        DfuSe dfu(mock);
        check(dfu.leave(MockDfuTransport::kBase) && dfu.restarted(),
              "dfu: leave() keeps polling dfuMANIFEST until the bootloader jumps");
        check(mock.manifestReads == 3,
              qPrintable(QStringLiteral("dfu: leave() polled dfuMANIFEST until the device disappeared (got %1)")
                             .arg(mock.manifestReads)));

        MockDfuTransport rejected;
        rejected.leaveStatusError = 1;
        DfuSe rejectedDfu(rejected);
        check(!rejectedDfu.leave(MockDfuTransport::kBase) && !rejectedDfu.error().isEmpty(),
              "dfu: leave() fails when the bootloader reports a rejected request in bStatus");
    }

    // 24. Factory defaults: the constructor and "Reset all settings" must agree on them
    {
        const AppSettings d = defaultAppSettings();
        check(d.startMHz == 10.0 && d.stopMHz == 6300.0 && d.points == 201 && d.cwMHz == 435.0,
              "defaults: LiteVNA 10-6300 MHz, 201 points, CW 435 MHz");
        const AppSettings nano = defaultAppSettingsForProfile(0);
        const AppSettings libre = defaultAppSettingsForProfile(2);
        check(nano.startMHz == 0.1 && nano.stopMHz == 900.0, "defaults: nanoVNA 0.1-900 MHz");
        check(libre.startMHz == 10.0 && libre.stopMHz == 6000.0, "defaults: LibreVNA 10-6000 MHz");
        check(!nano.startContinuous && !d.startContinuous && libre.startContinuous,
              "defaults: continuous after connect off for nanoVNA/LiteVNA, on for LibreVNA");
        check(!nano.segmentedSweep && !d.segmentedSweep && !libre.segmentedSweep
                  && nano.segments.isEmpty() && d.segments.isEmpty() && libre.segments.isEmpty(),
              "defaults: segmented sweep starts off with no bands");
        check(d.slotKind[0] == 1 && d.slotKind[1] == 2 && d.slotKind[2] == 0 && d.slotKind[3] == 0,
              "defaults: C1 rectangular + C2 Smith, C3/C4 off");
        check(d.traces[0].channel == 0 && d.traces[0].fmt == int(Format::LogMag) && d.traces[0].chart == 0
                  && d.traces[1].fmt == int(Format::Swr) && d.traces[1].chart == -1
                  && d.traces[2].fmt == int(Format::Smith) && d.traces[2].chart == 1
                  && d.traces[3].channel == 1 && d.traces[3].chart == 0,
              "defaults: TR1 S11 LOGMAG C1, TR2 S11 SWR off, TR3 S11 SMITH C2, TR4 S21 LOGMAG C1");
        check(d.markerOn[0] && !d.markerOn[1] && d.markerHz[0] == 455e6,
              "defaults: M1 on at 455 MHz, M2 off");
        check(d.measureVf == 0.66 && d.langCode == QLatin1String("auto") && d.filePrefix == QLatin1String("ZeenkoVNA"),
              "defaults: velocity factor 0.66, language ''auto'' (follow the system), file prefix");
    }

    // 25. LibreCAL `:PORT?` confirmation (the reference implementation port_matches)
    {
        check(LibreCal::portMatches("OPEN", "OPEN"), "librecal: exact state matches");
        check(LibreCal::portMatches("open", "OPEN"), "librecal: case-insensitive match");
        check(LibreCal::portMatches("P1 OPEN", "OPEN"), "librecal: extra words are accepted");
        check(!LibreCal::portMatches("SHORT", "OPEN"), "librecal: a different standard is rejected");
        check(LibreCal::portMatches("THROUGH 2", "THROUGH 2"), "librecal: through matches its pair");
        check(LibreCal::portMatches("THROUGH 2", "THROUGH"), "librecal: through matches without a pair");
        check(!LibreCal::portMatches("THROUGH 3", "THROUGH 2"), "librecal: wrong through pair is rejected");
    }

    // 26. LibreCAL Touchstone option-line units and data formats
    {
        LibreCalCoefficients coeff;
        QString err;
        check(LibreCal::parseCoefficientLines(
                  {QStringLiteral("# MHz S MA R 50.0"), QStringLiteral("100 0.5 90"), QStringLiteral("END")},
                  QStringLiteral("P1_OPEN"), &coeff, &err),
              "librecal: parse MA option line");
        check(coeff.freqs.size() == 1 && near(coeff.freqs[0], 1e8, 1e-6)
                  && nearC(coeff.s11[0], Complex(0, 0.5), 1e-12),
              "librecal: MA degrees and MHz units are honored");
        check(LibreCal::parseCoefficientLines(
                  {QStringLiteral("# Hz S DB R 50"), QStringLiteral("100000000 -6.0206 0")},
                  QStringLiteral("P1_OPEN"), &coeff, &err)
                  && nearC(coeff.s11[0], Complex(0.5, 0), 1e-6),
              "librecal: DB magnitudes are converted from dB");
        check(!LibreCal::parseCoefficientLines(
                  {QStringLiteral("# S"), QStringLiteral("0.1 0.9 0")},
                  QStringLiteral("P1_OPEN"), &coeff, &err),
              "librecal: incomplete option line is rejected");
        check(LibreCal::parseCoefficientLines(
                  {QStringLiteral("0.1 0.9 0")}, QStringLiteral("P1_OPEN"), &coeff, &err)
                  && near(coeff.freqs[0], 1e8),
              "librecal: headerless legacy data defaults to GHz RI");
        check(LibreCal::parseCoefficientLines(
                  {QStringLiteral("# MHz S RI R 50"), QStringLiteral("100 1 0 .5 0 .2 -.3 -.1 .4 ! through")},
                  QStringLiteral("P12_THROUGH"), &coeff, &err) && err.isEmpty()
                  && nearC(coeff.s12.value(0), Complex(0.2, -0.3)) && nearC(coeff.s22.value(0), Complex(-0.1, 0.4)),
              "librecal: through rows retain the four distinct coefficients");
        check(!LibreCal::parseCoefficientLines(
                  {QStringLiteral("0.1 1 0"), QStringLiteral("0.1 0.8 0")},
                  QStringLiteral("P1_OPEN"), &coeff, &err) && !err.isEmpty()
                  && nearC(coeff.s12.value(0), Complex(0.2, -0.3)),
              "librecal: duplicate frequencies fail without overwriting the last valid coefficients");
        check(!LibreCal::parseCoefficientLines(
                  {QStringLiteral("0.1 1 0 .5 0 .2 0 .1 0"), QStringLiteral("0.2 1 0 .5 0")},
                  QStringLiteral("P12_THROUGH"), &coeff, &err),
              "librecal: mixed-width through rows are rejected");
    }

    // 27. Device-family settings profiles and versioned migration
    {
        DeviceSettingsProfiles profiles = DeviceSettingsProfiles::fresh();
        check(profiles.active == 1 && profiles.current(defaultAppSettings()).stopMHz == 6300.0,
              "profiles: fresh store selects LiteVNA defaults");
        AppSettings general = defaultAppSettings();
        general.langCode = QStringLiteral("zh");
        profiles.store(0, defaultAppSettingsForProfile(0));
        AppSettings nano = profiles.forProfile(0, general);
        nano.stopMHz = 435.0;
        profiles.store(0, nano);
        profiles.store(1, defaultAppSettingsForProfile(1));
        profiles.store(2, defaultAppSettingsForProfile(2));
        const QByteArray encoded = profiles.toJson();
        DeviceSettingsProfiles restored = DeviceSettingsProfiles::load(encoded, general);
        check(restored.forProfile(0, general).stopMHz == 435.0
                  && restored.forProfile(1, general).stopMHz == 6300.0
                  && restored.forProfile(2, general).stopMHz == 6000.0,
              "profiles: range settings are isolated by VNA family");
        check(restored.profiles[0].points == defaultAppSettingsForProfile(0).points
                  && restored.active == 2,
              "profiles: active family and point count round-trip");
        check(restored.forProfile(0, general).langCode == QStringLiteral("zh"),
              "profiles: shared language overlays each family");
        check(!restored.forProfile(0, general).startContinuous
                  && !restored.forProfile(1, general).startContinuous
                  && restored.forProfile(2, general).startContinuous,
              "profiles: continuous after connect defaults per VNA family");
        const QByteArray old = QJsonDocument(settingsToJson(nano)).toJson();
        DeviceSettingsProfiles migrated = DeviceSettingsProfiles::load(old, general);
        check(migrated.active == 1 && migrated.profiles.contains(1)
                  && migrated.profiles[1].stopMHz == nano.stopMHz,
              "profiles: single-profile settings migrate to LiteVNA");
        restored.reset(0, general);
        check(restored.forProfile(0, general).stopMHz == 900.0
                  && restored.forProfile(1, general).stopMHz == 6300.0
                  && restored.profiles.contains(2),
              "profiles: resetting one family leaves the others unchanged");
        restored.profiles[0].displayLayout = 0;
        restored.profiles[1].displayLayout = 7;
        const auto again = DeviceSettingsProfiles::load(restored.toJson(), general);
        check(again.profiles[0].displayLayout == 0 && again.profiles[1].displayLayout == 7,
              "profiles: layout choice round-trips per family");
    }

    std::printf(g_failures ? "=== FAILED (%d) ===\n" : "=== ALL PASS ===\n", g_failures);

    return g_failures ? 1 : 0;
}
