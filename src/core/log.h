#pragma once
// Process-wide log sink. The core drivers and the serial link report events here; the UI
// installs a callback (MainWindow) and shows them in the log dock (WebVNA LogPanel).
#include <QByteArray>
#include <QString>
#include <functional>

enum class LogLevel { Info, Warn, Error, Tx, Rx };

using LogSink = std::function<void(LogLevel, const QString &)>;

void setLogSink(LogSink sink);
void logLine(LogLevel level, const QString &text);
// Comms monitor: when on, every serial transfer is logged as a hex dump.
void setCommsMonitor(bool on);
bool commsMonitor();
// Log one serial transfer ("→ 20 44 01" / "← 32"); ignored unless the monitor is on.
void logTransfer(bool tx, const QByteArray &bytes);
// "20 44 01 …" (truncated for long transfers).
QString hexDump(const QByteArray &bytes, int maxBytes = 48);
