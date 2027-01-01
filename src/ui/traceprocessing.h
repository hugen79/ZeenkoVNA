#pragma once

#include "core/formats.h"
#include "core/tracepipeline.h"
#include <algorithm>
#include <cmath>
#include <limits>

// Math operates on displayed scalar values. Division and normalization in logarithmic
// magnitude formats mean ratios of the underlying linear magnitudes (subtract dB).
// Other rectangular formats use ordinary scalar arithmetic. Circular formats do not
// have a scalar trace and are deliberately unsupported here.
// Memory samples must have exactly the same frequency grid; we never silently pair
// points by index across different sweeps or extrapolate. Invalid results are NaN.
inline QVector<double> processedTraceValues(const QVector<SweepPoint> &data, int channel,
                                            Format fmt, int smoothing, int math,
                                            const QVector<SweepPoint> *memory = nullptr,
                                            const QVector<TraceMathOperation> *pipeline = nullptr)
{
    if (pipeline && !pipeline->isEmpty())
        return evaluateTraceMathPipeline(data, channel, fmt, smoothing, memory, *pipeline);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    QVector<double> values(data.size(), nan);
    if (formatDef(fmt).circular || math < 0 || math > 5)
        return values;
    const QVector<SweepPoint> smoothData = smoothSweep(data, smoothing);
    values = traceValues(smoothData, channel, fmt);
    // Unprocessed data can legitimately be infinite (e.g. SWR at |Gamma| >= 1).
    // Consumers that cannot draw infinity can mask it separately.
    if (math == 0)
        return values;
    const bool logMagnitude = fmt == Format::LogMag || fmt == Format::S21Gain;
    if (math >= 1 && math <= 3) {
        if (!memory || memory->size() != data.size())
            return QVector<double>(data.size(), nan);
        for (int i = 0; i < data.size(); ++i)
            if (!std::isfinite(data[i].freqHz) || !std::isfinite((*memory)[i].freqHz)
                || data[i].freqHz != (*memory)[i].freqHz)
                return QVector<double>(data.size(), nan);
        const QVector<SweepPoint> smoothMemory = smoothSweep(*memory, smoothing);
        const QVector<double> mem = traceValues(smoothMemory, channel, fmt);
        for (int i = 0; i < values.size(); ++i) {
            if (!std::isfinite(values[i]) || !std::isfinite(mem[i])) {
                values[i] = nan;
            } else if (math == 1) {
                values[i] = logMagnitude ? (std::abs(channelValue(smoothMemory[i], channel)) > 0.0
                                                ? values[i] - mem[i] : nan)
                                          : (mem[i] != 0.0 ? values[i] / mem[i] : nan);
            } else if (math == 2) {
                values[i] += mem[i];
            } else {
                values[i] -= mem[i];
            }
        }
    } else if (math == 4 || math == 5) {
        double base = nan;
        if (math == 4) {
            if (!values.isEmpty() && (!logMagnitude || std::abs(channelValue(smoothData.first(), channel)) > 0.0))
                base = values.first();
        } else {
            for (double value : values) {
                if (!std::isfinite(value)) continue;
                const double candidate = logMagnitude ? value : std::abs(value);
                if (!std::isfinite(base) || candidate > base) base = candidate;
            }
        }
        if (math == 5 && logMagnitude) {
            bool nonzero = false;
            for (const SweepPoint &point : smoothData)
                nonzero |= std::abs(channelValue(point, channel)) > 0.0;
            if (!nonzero) base = nan;
        }
        for (double &value : values) {
            if (!std::isfinite(value) || !std::isfinite(base)) value = nan;
            else if (logMagnitude) value -= base;
            else value = base != 0.0 ? value / base : nan;
        }
    }
    for (double &value : values)
        if (!std::isfinite(value)) value = nan;
    return values;
}
