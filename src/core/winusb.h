#pragma once
// USB bulk transport for the LibreVNA: WinUSB on Windows, libusb-1.0 on Linux and macOS.
#include <QByteArray>
#include <QString>
#include <QStringList>

class WinUsbDevice {
public:
    WinUsbDevice() = default;
    ~WinUsbDevice();
    WinUsbDevice(const WinUsbDevice &) = delete;
    WinUsbDevice &operator=(const WinUsbDevice &) = delete;
    static QStringList findDevices(quint16 vid, quint16 pid);
    bool open(quint16 vid, quint16 pid, const QString &serial, QString *error,
              quint8 outPipe, quint8 inPipe);
    void close();
    QString serial() const { return m_serial; }
    bool write(const QByteArray &data, QString *error);
    QByteArray readChunk(int timeoutMs, QString *error = nullptr);
    void drainUntilSilent(int quietMs, int totalMs);
private:
    bool openPath(const QString &path, quint16 vid, quint16 pid, QString *error);
    void *m_file = nullptr;
    void *m_usb = nullptr;
    quint8 m_outPipe = 0;
    quint8 m_inPipe = 0;
    QString m_serial;
};
