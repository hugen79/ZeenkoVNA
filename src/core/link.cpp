#include "link.h"
#include "log.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QSerialPortInfo>
#include <QThread>

bool SerialLink::open(const QString &port, QString *error)
{
    m_lost = false;
    m_emptyReads = 0;
    m_portName = port;
    m_port.setPortName(port);
    m_port.setBaudRate(115200);
    m_port.setDataBits(QSerialPort::Data8);
    m_port.setParity(QSerialPort::NoParity);
    m_port.setStopBits(QSerialPort::OneStop);
    m_port.setFlowControl(QSerialPort::NoFlowControl);
    if (!m_port.open(QIODevice::ReadWrite)) {
        if (error)
            *error = QString("Cannot open %1: %2").arg(port, m_port.errorString());
        return false;
    }
    return true;
}

void SerialLink::close()
{
    if (m_port.isOpen())
        m_port.close();
}

// A pulled cable shows up as ResourceError / DeviceNotFoundError (or the port quietly closing).
void SerialLink::noteError()
{
    if (m_lost)
        return;
    const QSerialPort::SerialPortError e = m_port.error();
    if (e == QSerialPort::ResourceError || e == QSerialPort::DeviceNotFoundError || e == QSerialPort::PermissionError)
        m_lost = true;
}

void SerialLink::noteRead(int got)
{
    if (got > 0) {
        m_emptyReads = 0;
        return;
    }
    if (m_emptyReads < 1000)
        ++m_emptyReads;
}

// Dead-link detection. Cheap while data flows; once several reads in a row produced nothing it asks
// the system whether the COM port still exists, which is the only reliable "unplugged" signal on
// Windows (the handle stays valid and `error()` may stay NoError).
bool SerialLink::linkLost()
{
    if (m_lost)
        return true;
    noteError();
    if (m_lost)
        return true;
    if (m_emptyReads < 3 || m_portName.isEmpty())
        return false;
    static qint64 lastProbe = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastProbe < 500)
        return false;  // don't enumerate the USB tree on every failed read
    lastProbe = now;
    for (const QSerialPortInfo &info : QSerialPortInfo::availablePorts())
        if (info.portName().compare(m_portName, Qt::CaseInsensitive) == 0)
            return false;  // still plugged in, just slow
    m_lost = true;
    return true;
}

void SerialLink::flush()
{
    m_port.readAll();
    m_rxBuffer.clear();
    noteError();
}

void SerialLink::setDtr(bool on)
{
    m_port.setDataTerminalReady(on);
}

void SerialLink::setRts(bool on)
{
    m_port.setRequestToSend(on);
}

QByteArray SerialLink::readBytes(int n, int timeoutMs, QString *error)
{
    QByteArray out;
    out.reserve(n);
    // Any bytes already buffered by readUntil belong to this read (e.g. the binary screenshot
    // data that arrived together with the echoed command line).
    if (!m_rxBuffer.isEmpty()) {
        const int take = qMin(n, m_rxBuffer.size());
        out += m_rxBuffer.left(take);
        m_rxBuffer.remove(0, take);
    }
    QElapsedTimer t;
    t.start();
    while (out.size() < n) {
        if (QThread::currentThread()->isInterruptionRequested() || (m_cancelled && m_cancelled())) {
            if (error) *error = QStringLiteral("Operation cancelled.");
            return out;
        }
        out += m_port.read(n - out.size());
        if (out.size() >= n) break;
        const int left = timeoutMs - int(t.elapsed());
        if (left <= 0)
            break;
        m_port.waitForReadyRead(qMin(left, 100));
        noteError();
        if (m_lost || !m_port.isOpen()) break;
    }
    if (out.size() < n && error)
        *error = QString("Timeout: received %1 of %2 bytes").arg(out.size()).arg(n);
    noteRead(int(out.size()));
    if (out.size() < n)
        noteError();  // short read: could mean the port died on us
    logTransfer(false, out);
    return out;
}

QByteArray SerialLink::readUntil(const QByteArray &delim, int timeoutMs, QString *error)
{
    QElapsedTimer t;
    t.start();
    for (;;) {
        if (QThread::currentThread()->isInterruptionRequested() || (m_cancelled && m_cancelled())) {
            if (error) *error = QStringLiteral("Operation cancelled.");
            return {};
        }
        m_rxBuffer += m_port.readAll();
        // A previous call may already have read past this line into m_rxBuffer.
        const int pos = m_rxBuffer.indexOf(delim);
        if (pos >= 0) {
            QByteArray out = m_rxBuffer.left(pos);
            m_rxBuffer.remove(0, pos + delim.size());
            noteRead(int(out.size()));
            logTransfer(false, out);
            return out;
        }
        const int left = timeoutMs - int(t.elapsed());
        if (left <= 0)
            break;
        if (m_rxBuffer.size() > (1 << 20)) {
            // A reply that never terminates (garbage on the line, wrong baud rate) must not grow
            // this buffer without bound; the reference implementation caps a streamed line for the same reason.
            if (error)
                *error = "Response is too long (no line terminator).";
            noteError();
            return {};
        }
        m_port.waitForReadyRead(qMin(left, 100));
        noteError();
        if (m_lost || !m_port.isOpen()) break;
    }
    if (error)
        *error = "Timeout waiting for the device prompt.";
    noteRead(0);
    noteError();
    logTransfer(false, m_rxBuffer);
    return {};
}
