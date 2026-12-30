#include "nanovna.h"
#include "imaging.h"
#include "log.h"
#include <QElapsedTimer>
#include <QRegularExpression>
#include <cmath>

// IF bandwidth menu of the firmware GUI: fixed divisors of the ADC rate
// (AUDIO_ADC_FREQ / AUDIO_SAMPLES_COUNT), see nanovna.h and menu_bandwidth in ui.c.
namespace {
const struct { int max; int divisors[6]; int count; } kIfbwGroups[] = {
    {16000, {1, 2, 8, 24, 80, 256}, 6},
    {8000, {1, 2, 8, 24, 80, 256}, 6},
    {4000, {1, 2, 4, 12, 40, 132}, 6},
    {2000, {1, 2, 6, 20, 66, 200}, 6},
    {1000, {1, 3, 10, 33, 100, 0}, 5},
};
} // namespace

QVector<IfbwChoice> ifbwChoices(int maxBandwidth)
{
    QVector<IfbwChoice> out;
    if (maxBandwidth <= 0)
        return out;
    const auto *best = &kIfbwGroups[sizeof(kIfbwGroups) / sizeof(kIfbwGroups[0]) - 1];
    int bestDelta = std::abs(best->max - maxBandwidth);
    for (const auto &g : kIfbwGroups) {
        const int d = std::abs(g.max - maxBandwidth);
        if (d < bestDelta) {
            bestDelta = d;
            best = &g;
        }
    }
    out.reserve(best->count);
    for (int i = 0; i < best->count; ++i) {
        const int divisor = best->divisors[i];
        out.append(IfbwChoice{int(std::floor(double(best->max) / double(divisor))), divisor - 1});
    }
    return out;
}

QVector<QPair<QString, int>> clockFields(const QDateTime &when)
{
    QVector<QPair<QString, int>> f;
    f << qMakePair(QStringLiteral("y"), when.date().year() % 100)
      << qMakePair(QStringLiteral("m"), when.date().month())
      << qMakePair(QStringLiteral("d"), when.date().day())
      << qMakePair(QStringLiteral("h"), when.time().hour())
      << qMakePair(QStringLiteral("min"), when.time().minute())
      << qMakePair(QStringLiteral("sec"), when.time().second());
    return f;
}

bool NanoVna::isH4(const QString &banner) const
{
    return banner.contains(QRegularExpression(QStringLiteral("NanoVNA-?H\\s*4"), QRegularExpression::CaseInsensitiveOption));
}

int nanoVnaReportedMaxPoints(const QString &infoText, int fallback)
{
    const QRegularExpression re(QStringLiteral("\\bp:(\\d+)\\b"));
    const QRegularExpressionMatch m = re.match(infoText);
    if (!m.hasMatch())
        return fallback;
    const int points = m.captured(1).toInt();
    // A device sweep needs at least two points and the app's largest supported trace is 65535.
    return points >= 2 && points <= 65535 ? points : fallback;
}

bool nanoVnaIsDipStick(const QString &infoText)
{
    return infoText.contains(QStringLiteral("DipStick"), Qt::CaseInsensitive)
           || infoText.contains(QStringLiteral("Dude Tested edition"), Qt::CaseInsensitive);
}

bool NanoVna::open(const QString &port, QString *error)
{
    if (!m_link.open(port, error))
        return false;

    const QStringList banner = cmd(QStringLiteral("info"), 4000, error);
    if (error && !error->isEmpty() && banner.isEmpty())
        return false;

    const QString text = banner.join(QLatin1Char('\n'));
    const QString model = isH4(text) ? QStringLiteral("NanoVNA-H4") : QStringLiteral("NanoVNA-H");

    int fwMajor = 0, fwMinor = 0, fwPatch = 0;
    const QStringList v = cmd(QStringLiteral("version"), 4000);
    const QRegularExpression re(QStringLiteral("(\\d+)\\.(\\d+)(?:\\.(\\d+))?"));
    const QRegularExpressionMatch m = re.match(v.value(0));
    if (m.hasMatch()) {
        fwMajor = m.captured(1).toInt();
        fwMinor = m.captured(2).toInt();
        fwPatch = m.captured(3).toInt();
    }
    const QString firmwareText = text + QLatin1Char('\n') + v.join(QLatin1Char('\n'));
    const int fallbackMaxPoints = model == QLatin1String("NanoVNA-H4") ? 401 : 101;
    const bool dipstick = nanoVnaIsDipStick(firmwareText);
    const int maxPoints = nanoVnaReportedMaxPoints(firmwareText, fallbackMaxPoints);
    const int ver = fwMajor * 1000000 + fwMinor * 1000 + fwPatch;
    m_method = ver >= 7001 ? ScanMask : ver >= 2000 ? Scan : Sweep;

    // IF bandwidth range: the reply is `<divisor-1> (<Hz>Hz)`, so max = Hz × (index + 1).
    // Older firmware has no `bandwidth` command at all, so the reply is simply empty.
    const QString bwText = cmd(QStringLiteral("bandwidth"), 3000).join(QLatin1Char(' ')).trimmed();
    const QRegularExpression bwRe(QStringLiteral("bandwidth\\s+(\\d+)\\s*\\(\\s*(\\d+)\\s*Hz"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch bm = bwRe.match(bwText);
    if (bm.hasMatch()) {
        const int index = bm.captured(1).toInt();
        const int hz = bm.captured(2).toInt();
        m_maxBandwidth = hz * (index + 1);
        m_ifbw = hz;
    }

    m_info.model = dipstick ? model + QStringLiteral(" (DipStick)") : model;
    m_info.fwMajor = fwMajor;
    m_info.fwMinor = fwMinor;
    m_info.maxPoints = maxPoints;
    m_info.minHz = 10e3;
    m_info.maxHz = 2e9;
    m_info.sweepMaxHz = 1.5e9;  // rated to 1.5 GHz; hand entry tolerates 2 GHz
    m_info.binary = false;
    m_kind = VnaKind::NanoVNA;
    logLine(LogLevel::Info, QStringLiteral("%1 (fw %2.%3.%4, max %5 points, IF bandwidth %6 Hz, method %7)")
                                .arg(m_info.model).arg(fwMajor).arg(fwMinor).arg(fwPatch).arg(m_info.maxPoints)
                                .arg(m_maxBandwidth)
                                .arg(m_method == ScanMask ? QStringLiteral("scan mask")
                                                          : m_method == Scan ? QStringLiteral("scan")
                                                                             : QStringLiteral("sweep")));
    return true;
}

QStringList NanoVna::cmd(const QString &command, int timeoutMs, QString *error)
{
    m_link.flush();
    m_link.send(command.toUtf8() + "\r");
    const QByteArray raw = m_link.readUntil("ch>", timeoutMs, error);
    QStringList lines;
    const QList<QByteArray> parts = raw.split('\n');
    for (const QByteArray &l : parts) {
        QString s = QString::fromUtf8(l).trimmed();
        if (s.isEmpty() || s == command)
            continue;
        lines << s;
    }
    return lines;
}

void NanoVna::setDeviceCal(bool on)
{
    m_deviceCal = on && m_method == ScanMask;   // only the masked scan can ask for calibrated data
}

QVector<Complex> NanoVna::readPairs(const QString &command, QString *error)
{
    const QStringList lines = cmd(command, 15000, error);
    QVector<Complex> out;
    out.reserve(lines.size());
    for (const QString &l : lines) {
        const QStringList p = l.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        bool okRe = false, okIm = false;
        const double re = p.value(0).toDouble(&okRe);
        const double im = p.value(1).toDouble(&okIm);
        // Skip echoes/usage text: some firmwares answer `data 1` with an error message.
        if (!okRe || !okIm)
            continue;
        out.append(Complex(re, im));
    }
    return out;
}

void NanoVna::setPower(int n)
{
    const int v = n == 255 ? 255 : std::clamp(n, 0, 3);
    cmd(QStringLiteral("power %1").arg(v), 3000);
}

QVector<int> NanoVna::ifBandwidthChoices() const
{
    QVector<int> out;
    for (const IfbwChoice &c : ifbwChoices(m_maxBandwidth))
        out.append(c.hz);
    return out;
}

// The firmware menu takes the audio divisor index; without a known range the two-argument
// form asks the firmware to convert Hz, which older firmware simply ignores.
void NanoVna::setIfBandwidth(int hz)
{
    const QVector<IfbwChoice> choices = ifbwChoices(m_maxBandwidth);
    if (choices.isEmpty()) {
        cmd(QStringLiteral("bandwidth %1 1").arg(std::max(1, hz)), 3000);
        m_ifbw = hz;
        return;
    }
    IfbwChoice best = choices.first();
    for (const IfbwChoice &c : choices)
        if (std::abs(c.hz - hz) < std::abs(best.hz - hz))
            best = c;
    cmd(QStringLiteral("bandwidth %1").arg(best.index), 3000);
    m_ifbw = best.hz;
}

bool NanoVna::setClock(qint64 unixSeconds, QString *error)
{
    if (!m_link.isOpen()) {
        if (error)
            *error = QStringLiteral("Device is not open.");
        return false;
    }
    const QDateTime when = QDateTime::fromSecsSinceEpoch(unixSeconds);
    for (const QPair<QString, int> &f : clockFields(when))
        cmd(QStringLiteral("time %1 %2").arg(f.first).arg(f.second), 3000, error);
    return true;
}

bool NanoVna::screenshot(Screenshot *shot, QString *error)
{
    if (!m_link.isOpen()) {
        if (error)
            *error = QStringLiteral("Device is not open.");
        return false;
    }
    const bool h4 = m_info.model.contains(QStringLiteral("H4"));
    const int width = h4 ? 480 : 320;
    const int height = h4 ? 320 : 240;
    const int pixels = width * height;
    m_link.flush();
    m_link.send(QByteArray("capture\r"));
    m_link.readUntil("\n", 4000, error);  // discard the echoed command line
    // Look at the first bytes before committing to a pixel read: a device that answers with a whole
    // screenshot file (its own BMP/TIFF format) sends *more* than a pixel frame, so a fixed-size read
    // would succeed and its header would be painted as noise.
    QString headError;
    const QByteArray head = m_link.readBytes(16, 6000, &headError);
    const CaptureFormat format = captureFormat(head);
    if (format == CaptureFormat::Bmp || format == CaptureFormat::Tiff) {
        // Drop the rest of the file, or it would be read as the answer to the next command.
        m_link.flush();
        if (error)
            *error = format == CaptureFormat::Tiff
                ? QStringLiteral("The device sent a TIFF screenshot instead of raw pixels. "
                                 "Set the screenshot format on the device to BMP and try again.")
                : QStringLiteral("The device sent a compressed screenshot (BMP/RLE8), not raw pixels. "
                                 "Switch its screenshot format back to the uncompressed one.");
        return false;
    }
    const QByteArray raw = head + m_link.readBytes(pixels * 2 - head.size(), 15000, error);
    // Whatever the device sent, drop what is left of it: a truncated or oversized capture would
    // otherwise be read as the answer to the next `scan`/`pause` command.
    m_link.flush();
    if (raw.size() < pixels * 2) {
        if (error && error->isEmpty())
            *error = QStringLiteral("Screenshot incomplete: received %1 of %2 bytes").arg(raw.size()).arg(pixels * 2);
        return false;
    }
    shot->width = width;
    shot->height = height;
    shot->rgb = rgb565beToRgb888(raw, pixels);
    return true;
}

void NanoVna::pause()
{
    cmd(QStringLiteral("pause"), 3000);
}

void NanoVna::resume()
{
    cmd(QStringLiteral("resume"), 3000);
}

double NanoVna::readVbat()
{
    const QStringList lines = cmd(QStringLiteral("vbat"), 4000);
    const QString text = lines.join(QLatin1Char(' ')).trimmed();
    const QRegularExpression re(QStringLiteral("([\\d.]+)\\s*(mV|V)?"));
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch())
        return 0;
    double v = m.captured(1).toDouble();
    const QString unit = m.captured(2).toLower();
    if (unit == QLatin1String("mv") || (unit.isEmpty() && v > 100))
        v /= 1000.0;
    return v;
}

QVector<SweepPoint> NanoVna::sweep(double startHz, double stopHz, int points, QString *error)
{
    QElapsedTimer timer;
    timer.start();
    const int n = std::clamp(points, 2, m_info.maxPoints);
    const qint64 start = qint64(std::llround(startHz));
    const qint64 stop = qint64(std::llround(stopHz));

    QVector<double> freqs;
    QVector<Complex> s11, s21;

    if (m_method == ScanMask) {
        const QStringList fl = cmd(QStringLiteral("scan %1 %2 %3 0b001").arg(start).arg(stop).arg(n), 60000, error);
        freqs.reserve(fl.size());
        for (const QString &s : fl)
            freqs.append(s.toDouble());
        // 0b110 = S11+S21 (device-calibrated); 0b1110 = raw so we apply our own calibration later.
        const QString mask = m_deviceCal ? QStringLiteral("0b110") : QStringLiteral("0b1110");
        const QStringList lines = cmd(QStringLiteral("scan %1 %2 %3 %4").arg(start).arg(stop).arg(n).arg(mask), 60000, error);
        const QRegularExpression ws(QStringLiteral("\\s+"));
        for (const QString &l : lines) {
            const QStringList p = l.split(ws, Qt::SkipEmptyParts);
            s11.append(Complex(p.value(0).toDouble(), p.value(1).toDouble()));
            s21.append(Complex(p.value(2).toDouble(), p.value(3).toDouble()));
        }
    } else {
        cmd(QStringLiteral("%1 %2 %3 %4").arg(m_method == Sweep ? "sweep" : "scan").arg(start).arg(stop).arg(n), 60000, error);
        const QStringList fl = cmd(QStringLiteral("frequencies"), 15000, error);
        freqs.reserve(fl.size());
        for (const QString &s : fl)
            freqs.append(s.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).value(0).toDouble());
        // A 1-port firmware refuses `data 1`, and some builds return no frequency list at all:
        // keep whatever arrived instead of dropping the whole sweep (that used to show nothing).
        QString s11Error, s21Error;
        s11 = readPairs(QStringLiteral("data 0"), &s11Error);
        s21 = readPairs(QStringLiteral("data 1"), &s21Error);
    }

    // Freqs / S11 / S21 may have different lengths (or be missing); use the longest series and
    // fall back to the linear grid / zeroed S-parameters for the gaps.
    const int m = qMax(freqs.size(), qMax(s11.size(), s21.size()));
    QVector<SweepPoint> out;
    out.reserve(m);
    for (int i = 0; i < m; ++i) {
        SweepPoint p;
        p.freqHz = freqs.value(i, start + (stop - start) * i / std::max(1, m - 1));
        p.s11 = s11.value(i, Complex(0, 0));
        p.s21 = s21.value(i, Complex(0, 0));
        out.append(p);
    }
    logLine(LogLevel::Info, QStringLiteral("nanoVNA sweep: %1 freqs, %2 S11, %3 S21 samples")
                                .arg(freqs.size()).arg(s11.size()).arg(s21.size()));
    // The text protocol has no 32-byte FIFO records; count the points it handed us instead
    // (WebVNA nanovna.ts does the same). Without this the header/Device-panel counters stayed
    // at zero for every nanoVNA, regardless of the sweep average.
    m_stats.records += out.size();
    m_stats.lastSweepMs = timer.elapsed();
    if (out.isEmpty() && error && error->isEmpty())
        *error = QStringLiteral("The device returned no sweep data (check the serial protocol in the log).");
    // A prompt-parsing hiccup must not throw away a sweep we actually received.
    if (out.size() > 1 && error)
        error->clear();
    return out;
}
