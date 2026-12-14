#pragma once
// libreCAL electronic-calibration module driver: SCPI over the USB CDC serial port, exactly like
// WebVNA's librecal.ts (which drives it through Web Serial). The module also has a vendor bulk
// interface used by the LibreVNA desktop app, but the SCPI channel is the CDC COM port.
#include "link.h"
#include "sweep.h"
#include <QString>
#include <QStringList>
#include <QVector>

constexpr int LIBRECAL_VID = 0x1209;
constexpr int LIBRECAL_PID = 0x4122;

struct LibreCalCoefficients {
    QVector<double> freqs;   // Hz
    QVector<Complex> s11;    // one-port reflection (OPEN/SHORT/LOAD)
    QVector<Complex> s21, s12, s22;  // remaining two-port THROUGH coefficients
};

class LibreCal {
public:
    // `port` is the CDC COM port (e.g. "COM5").
    bool open(const QString &port, QString *error);
    void close();
    bool isOpen() const { return m_link.isOpen(); }
    QString idn() const { return m_idn; }

    // CDC COM ports whose USB ids match the LibreCAL (empty when none is plugged in).
    static QStringList availablePorts();

    bool setPort(int port, const QString &standard, int port2, QString *error);
    // `:PORT? <port>` as the module reports it ("OPEN", "NONE", "THROUGH 2", ...). Empty on error.
    QString portState(int port, QString *error);
    bool reset(QString *error);                 // set all ports to NONE
    double getTemperature(QString *error);       // :TEMP? (degrees Celsius)
    bool listCoefficientSets(QStringList *sets, QString *error);
    bool getCoefficients(const QString &set, const QString &paramName, LibreCalCoefficients *out, QString *error);

    // Coefficient name for a standard on the given port(s): P1_OPEN, P12_THROUGH, ...
    static QString coefficientName(const QString &standard, int port1, int port2);
    // Parse the streamed Touchstone-like rows, honoring their optional `#` unit/format header.
    static bool parseCoefficientLines(const QStringList &lines, const QString &paramName,
                                      LibreCalCoefficients *out, QString *error);
    // `:PORT?` reply vs. the requested state (case/spacing tolerant, extra words accepted).
    static bool portMatches(const QString &reported, const QString &want);

private:
    QString cmd(const QString &command, int timeoutMs, QString *error);
    QByteArray readLineBytes(int timeoutMs, QString *error);
    // One streamed `:COEFF:GET?` block; getCoefficients() retries it once when it comes back empty.
    bool readCoefficientBlock(const QString &set, const QString &paramName,
                              LibreCalCoefficients *out, QString *error);

    SerialLink m_link;
    QString m_idn;
};
