#pragma once
// Serial (USB CDC) transport for the VNAs. Read methods block up to a timeout.
#include "log.h"
#include <QByteArray>
#include <QSerialPort>
#include <QString>
#include <functional>

class SerialLink {
public:
    ~SerialLink() { close(); }

    bool open(const QString &port, QString *error = nullptr);
    void close();
    bool isOpen() const { return m_port.isOpen(); }
    QString errorString() const { return m_port.errorString(); }
    // True once the link is dead: fatal port error, or the port vanished from the system (Windows
    // often keeps a pulled CDC handle "open" and silent, so the enumeration is what catches it).
    bool linkLost();
    void clearLinkLost() { m_lost = false; m_emptyReads = 0; }

    void send(const QByteArray &bytes) { logTransfer(true, bytes); m_port.write(bytes); }
    void flush();
    // Some CDC devices (LibreCAL) only answer once the host raises these lines.
    void setDtr(bool on);
    void setRts(bool on);  // best-effort discard of pending input

    QByteArray readBytes(int n, int timeoutMs, QString *error = nullptr);
    QByteArray readUntil(const QByteArray &delim, int timeoutMs, QString *error = nullptr);
    void setCancellation(std::function<bool()> cancelled) { m_cancelled = std::move(cancelled); }

private:
    void noteError();  // latches m_lost when the port reports a fatal error
    void noteRead(int got);  // tracks consecutive empty reads (cheap "is it dead?" trigger)

    QSerialPort m_port;
    QString m_portName;     // the COM port we opened, for the "did it vanish?" check
    QByteArray m_rxBuffer;  // bytes read ahead by readUntil but not yet consumed
    bool m_lost = false;
    int m_emptyReads = 0;   // consecutive reads that produced nothing
    std::function<bool()> m_cancelled;
};
