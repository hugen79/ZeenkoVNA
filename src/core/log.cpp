#include "log.h"
#include <atomic>
#include <mutex>

namespace {
std::mutex g_sinkMutex;
LogSink g_sink;
std::atomic_bool g_comms{false};
} // namespace

void setLogSink(LogSink sink)
{
    LogSink old;
    {
        const std::lock_guard lock(g_sinkMutex);
        old = std::move(g_sink);
        g_sink = std::move(sink);
    }
}

void logLine(LogLevel level, const QString &text)
{
    LogSink sink;
    {
        const std::lock_guard lock(g_sinkMutex);
        sink = g_sink;
    }
    if (sink)
        sink(level, text);
}

void setCommsMonitor(bool on)
{
    g_comms = on;
}

bool commsMonitor()
{
    return g_comms;
}

QString hexDump(const QByteArray &bytes, int maxBytes)
{
    const int n = std::min(int(bytes.size()), maxBytes);
    QString out;
    out.reserve(n * 3 + 8);
    for (int i = 0; i < n; ++i)
        out += QStringLiteral("%1 ").arg(quint8(bytes[i]), 2, 16, QLatin1Char('0'));
    if (bytes.size() > n)
        out += QStringLiteral("… (%1 bytes)").arg(bytes.size());
    return out.trimmed();
}

void logTransfer(bool tx, const QByteArray &bytes)
{
    if (!g_comms || bytes.isEmpty())
        return;
    logLine(tx ? LogLevel::Tx : LogLevel::Rx,
            (tx ? QStringLiteral("→ ") : QStringLiteral("← ")) + hexDump(bytes));
}
