#include "librecal.h"
#include "log.h"
#include <QRegularExpression>
#include <QSerialPortInfo>
#include <QThread>
#include <QtMath>
#include <cmath>
#include <utility>

namespace {
enum class CoeffFormat { Ri, Ma, Db };
bool parseCoeffOption(const QString &line, double *scale, CoeffFormat *format, QString *error)
{
    bool gotScale = false;
    bool gotFormat = false;
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    const QStringList tokens = line.mid(1).toUpper().split(whitespace, Qt::SkipEmptyParts);
    for (const QString &token : tokens) {
        if (token == QLatin1String("HZ")) { *scale = 1.0; gotScale = true; }
        else if (token == QLatin1String("KHZ")) { *scale = 1e3; gotScale = true; }
        else if (token == QLatin1String("MHZ")) { *scale = 1e6; gotScale = true; }
        else if (token == QLatin1String("GHZ")) { *scale = 1e9; gotScale = true; }
        else if (token == QLatin1String("RI")) { *format = CoeffFormat::Ri; gotFormat = true; }
        else if (token == QLatin1String("MA")) { *format = CoeffFormat::Ma; gotFormat = true; }
        else if (token == QLatin1String("DB")) { *format = CoeffFormat::Db; gotFormat = true; }
    }
    if (gotScale && gotFormat)
        return true;
    if (error)
        *error = QStringLiteral("Unsupported LibreCAL option line: %1").arg(line);
    return false;
}

Complex coeffPair(double magnitude, double angle, CoeffFormat format)
{
    if (format == CoeffFormat::Ri)
        return {magnitude, angle};
    if (format == CoeffFormat::Db)
        magnitude = std::pow(10.0, magnitude / 20.0);
    return std::polar(magnitude, qDegreesToRadians(angle));
}
}

QString LibreCal::coefficientName(const QString &standard, int port1, int port2)
{
    if (standard == QLatin1String("THROUGH"))
        return QStringLiteral("P%1%2_THROUGH").arg(port1).arg(port2);
    return QStringLiteral("P%1_%2").arg(port1).arg(standard);
}

QStringList LibreCal::availablePorts()
{
    QStringList out;
    for (const QSerialPortInfo &p : QSerialPortInfo::availablePorts())
        if (p.vendorIdentifier() == LIBRECAL_VID && p.productIdentifier() == LIBRECAL_PID)
            out << p.portName();
    out.sort();
    return out;
}

bool LibreCal::open(const QString &port, QString *error)
{
    if (!m_link.open(port, error))
        return false;
    // The CDC stack usually only talks once the host asserts these lines, and may need a beat
    // to boot after the port opens.
    m_link.setDtr(true);
    m_link.setRts(true);
    m_link.flush();
    QThread::msleep(200);

    QString idn = cmd(QStringLiteral("*IDN?"), 4000, error);
    if (idn.isEmpty()) {
        // One retry after a longer settle — the first command right after enumeration can be lost.
        QThread::msleep(500);
        m_link.flush();
        idn = cmd(QStringLiteral("*IDN?"), 4000, error);
    }
    if (idn.isEmpty()) {
        if (error && error->isEmpty())
            *error = QStringLiteral("no answer to *IDN?");
        m_link.close();
        return false;
    }
    if (!idn.startsWith(QLatin1String("LibreCAL"), Qt::CaseInsensitive)) {
        if (error)
            *error = QStringLiteral("Not a LibreCAL device (*IDN? = \"%1\").").arg(idn);
        m_link.close();
        return false;
    }
    m_idn = idn;
    logLine(LogLevel::Info, QStringLiteral("LibreCAL connected: %1").arg(idn));
    return true;
}

void LibreCal::close()
{
    m_link.close();
}

QByteArray LibreCal::readLineBytes(int timeoutMs, QString *error)
{
    return m_link.readUntil(QByteArrayLiteral("\n"), timeoutMs, error);
}

// One SCPI command and its response line (WebVNA librecal.ts `cmd`): flush, send, read one line,
// skip the echo, treat "ERROR" as a failure.
QString LibreCal::cmd(const QString &command, int timeoutMs, QString *error)
{
    if (!m_link.isOpen()) {
        if (error)
            *error = QStringLiteral("LibreCAL is not connected.");
        return QString();
    }
    m_link.flush();
    m_link.send((command + QStringLiteral("\r\n")).toLatin1());
    QString line = QString::fromLatin1(readLineBytes(timeoutMs, error)).trimmed();
    if (line == command)
        line = QString::fromLatin1(readLineBytes(timeoutMs, error)).trimmed();
    logLine(LogLevel::Info, QStringLiteral("LibreCAL cmd \"%1\" -> \"%2\"%3")
                                .arg(command, line.left(60),
                                     (error && !error->isEmpty())
                                         ? QStringLiteral("  [%1]").arg(*error)
                                         : QString()));
    if (line == QLatin1String("ERROR")) {
        if (error)
            *error = QStringLiteral("LibreCAL returned ERROR for \"%1\".").arg(command);
        return QString();
    }
    return line;
}

// Compare a `:PORT?` reply with the requested state: case/spacing tolerant, and accepting extra
// words such as a port prefix (the reference implementation's port_matches()).
bool LibreCal::portMatches(const QString &reported, const QString &want)
{
    const QString r = reported.toUpper();
    const QString w = want.toUpper();
    if (w.startsWith(QLatin1String("THROUGH"))) {
        const QString dest = w.mid(7).trimmed();
        return r.contains(QLatin1String("THROUGH")) && (dest.isEmpty() || r.contains(dest));
    }
    const QStringList tokens = r.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    return tokens.contains(w);
}

// The relay is mechanical: a firmware that accepted the command can still report the previous
// standard for a moment. Read the state back and repeat once, so a lost command becomes an error
// instead of a silently wrong calibration (the reference implementation's LibreCal::set_port).
bool LibreCal::setPort(int port, const QString &standard, int port2, QString *error)
{
    const QString std = standard.toUpper();
    QString c = QStringLiteral(":PORT %1 %2").arg(port).arg(std);
    if (std == QLatin1String("THROUGH") && port2 > 0)
        c += QStringLiteral(" %1").arg(port2);
    QString want = std;
    if (std == QLatin1String("THROUGH"))
        want = port2 > 0 ? QStringLiteral("THROUGH %1").arg(port2) : QStringLiteral("THROUGH");

    if (cmd(c, 8000, error).isEmpty() && error && !error->isEmpty())
        return false;  // relay switching can take longer than the default 4 s

    for (int attempt = 0; attempt < 2; ++attempt) {
        QString readError;
        const QString reported = portState(port, &readError);
        if (reported.isEmpty()) {
            // No verification available (old firmware answers ERROR): keep going.
            if (error)
                error->clear();
            return true;
        }
        if (portMatches(reported, want)) {
            if (error)
                error->clear();
            return true;
        }
        if (attempt == 0) {
            QThread::msleep(150);
            cmd(c, 8000, error);
        } else {
            if (error)
                *error = QStringLiteral("LibreCAL port %1 reports \"%2\" after setting %3.")
                             .arg(port).arg(reported, want);
            return false;
        }
    }
    return true;
}

QString LibreCal::portState(int port, QString *error)
{
    return cmd(QStringLiteral(":PORT? %1").arg(port), 4000, error);
}

bool LibreCal::reset(QString *error)
{
    for (int p = 1; p <= 4; ++p) {
        cmd(QStringLiteral(":PORT %1 NONE").arg(p), 4000, error);
        if (error && !error->isEmpty())
            return false;
    }
    return true;
}

double LibreCal::getTemperature(QString *error)
{
    return cmd(QStringLiteral(":TEMP?"), 4000, error).toDouble();
}

bool LibreCal::listCoefficientSets(QStringList *sets, QString *error)
{
    const QString resp = cmd(QStringLiteral(":COEFFicient:LIST?"), 4000, error);
    if (error && !error->isEmpty())
        return false;
    *sets = resp.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    return true;
}

bool LibreCal::parseCoefficientLines(const QStringList &lines, const QString &paramName,
                                     LibreCalCoefficients *out, QString *error)
{
    if (!out) {
        if (error)
            *error = QStringLiteral("Missing LibreCAL coefficient output target.");
        return false;
    }
    LibreCalCoefficients parsed;
    qsizetype columns = 0;
    const auto invalidRow = [&](qsizetype lineNumber) {
        if (error)
            *error = QStringLiteral("Invalid LibreCAL coefficient row %1 for %2.").arg(lineNumber).arg(paramName);
        return false;
    };
    double scale = 1e9;
    CoeffFormat format = CoeffFormat::Ri;
    static const QRegularExpression separators(QStringLiteral("[\\s,]+"));
    for (qsizetype row = 0; row < lines.size(); ++row) {
        QString line = lines[row];
        const qsizetype comment = line.indexOf(QLatin1Char('!'));
        if (comment >= 0)
            line.truncate(comment);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("START")) || line.startsWith(QLatin1String("OPTION")))
            continue;
        if (line == QLatin1String("END"))
            break;
        if (line.startsWith(QLatin1Char('#'))) {
            if (columns != 0)
                return invalidRow(row + 1);
            if (!parseCoeffOption(line, &scale, &format, error))
                return false;
            continue;
        }
        const QStringList parts = line.split(separators, Qt::SkipEmptyParts);
        if (parts.size() < 3 || parts.size() > 9 || parts.size() % 2 == 0
            || (columns != 0 && parts.size() != columns))
            return invalidRow(row + 1);
        columns = parts.size();
        double values[9]{};
        for (qsizetype i = 0; i < columns; ++i) {
            bool ok = false;
            values[i] = parts[i].toDouble(&ok);
            if (!ok || !std::isfinite(values[i]))
                return invalidRow(row + 1);
        }
        const double hz = values[0] * scale;
        if (!std::isfinite(hz) || hz < 0 || (!parsed.freqs.isEmpty() && hz <= parsed.freqs.last()))
            return invalidRow(row + 1);
        QVector<Complex> *parameters[] = {&parsed.s11, &parsed.s21, &parsed.s12, &parsed.s22};
        for (qsizetype i = 1; i < columns; i += 2) {
            if (format == CoeffFormat::Ma && values[i] < 0)
                return invalidRow(row + 1);
            const Complex value = coeffPair(values[i], values[i + 1], format);
            if (!std::isfinite(value.real()) || !std::isfinite(value.imag()))
                return invalidRow(row + 1);
            parameters[i / 2]->append(value);
        }
        parsed.freqs.append(hz);
    }
    if (parsed.freqs.isEmpty()) {
        if (error)
            *error = QStringLiteral("No coefficient data returned for %1.").arg(paramName);
        return false;
    }
    *out = std::move(parsed);
    if (error)
        error->clear();
    return true;
}

// Read a coefficient set by name (e.g. "P1_OPEN", "P12_THROUGH"). The reply is multi-line,
// touchstone-like: comments/START/OPTION lines are ignored and "END" terminates it (WebVNA
// librecal.ts `getCoefficients`). A whole block is occasionally dropped by the module, so one
// quiet retry is worth it; an explicit ERROR reply is not retried (the reference implementation's get_coefficients).
bool LibreCal::getCoefficients(const QString &set, const QString &paramName, LibreCalCoefficients *out, QString *error)
{
    QString lastError;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0)
            QThread::msleep(150);
        QString err;
        if (readCoefficientBlock(set, paramName, out, &err)) {
            if (error)
                error->clear();
            return true;
        }
        if (err.contains(QLatin1String("returned ERROR"))) {
            if (error)
                *error = err;
            return false;  // the module rejected the request; repeating cannot help
        }
        lastError = err;
    }
    if (error)
        *error = lastError;
    return false;
}

bool LibreCal::readCoefficientBlock(const QString &set, const QString &paramName,
                                    LibreCalCoefficients *out, QString *error)
{
    const QString command = QStringLiteral(":COEFF:GET? %1 %2").arg(set, paramName);
    m_link.flush();
    m_link.send((command + QStringLiteral("\r\n")).toLatin1());
    logLine(LogLevel::Info, QStringLiteral("LibreCAL: reading %1 from set %2 ...").arg(paramName, set));

    QStringList lines;
    int readCount = 0;
    for (;;) {
        QString err;
        const QString line = QString::fromLatin1(readLineBytes(30000, &err)).trimmed();
        if (!err.isEmpty()) {
            logLine(LogLevel::Warn, QStringLiteral("LibreCAL: stream stopped after %1 points for %2 (%3)")
                                        .arg(readCount).arg(paramName).arg(err));
            if (error)
                *error = err;
            return false;
        }
        if (line == QLatin1String("END")) {
            m_link.flush();
            break;
        }
        if (line == QLatin1String("ERROR")) {
            if (error)
                *error = QStringLiteral("LibreCAL returned ERROR for \"%1\".").arg(paramName);
            return false;
        }
        if (line.isEmpty() || line.compare(command, Qt::CaseInsensitive) == 0)
            continue;
        lines << line;
        if (!line.startsWith(QLatin1Char('!'))
            && !line.startsWith(QLatin1Char('#')) && !line.startsWith(QLatin1String("START"))
            && !line.startsWith(QLatin1String("OPTION")))
            ++readCount;
    }

    if (!parseCoefficientLines(lines, paramName, out, error))
        return false;
    logLine(LogLevel::Info, QStringLiteral("LibreCAL: read %1 points for %2").arg(out->freqs.size()).arg(paramName));
    return true;
}
