#pragma once

#include "sweep.h"

namespace refdata {

enum class Kind { TwoThru, Through, ForwardThrough };

struct Snapshot {
    Kind kind = Kind::TwoThru;
    QString identity;    // calibration identity at capture, never a replay
    QString plane;       // 64 hexadecimal characters, independent of connection revision
    QString capturedUtc; // ISO 8601 UTC, with or without milliseconds
    QVector<SweepPoint> data; // 50 ohm; ForwardThrough stores S11/S21 only
};

bool save(const QString &path, const Snapshot &s, QString *error);
// On failure the caller's snapshot is unchanged.
bool load(const QString &path, Snapshot *out, QString *error);

// Checks source, reference plane and frequency coverage, not interpolation or
// de-embedding. Two session/ identities require explicit user confirmation by
// the caller, even when the connection counters happen to match.
bool compatible(const Snapshot &s, const QString &identity, const QString &plane,
                const QVector<SweepPoint> &current, QString *error);

} // namespace refdata
