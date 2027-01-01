#include "referencefile.h"
#include "measurement.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <cmath>
#include <utility>

namespace refdata {
namespace {

// Enough for 65535 compact rows of nine full-precision doubles.
constexpr qint64 kMaxBytes = 16 * 1024 * 1024;
constexpr double kMinTransmission = 1e-12; // same floor as deembedding.cpp
const QString kFormat = QStringLiteral("ZeenkoVNA.Reference");

bool fail(QString *error, const QString &reason)
{
    if (error)
        *error = reason;
    return false;
}

QString kindName(Kind kind)
{
    switch (kind) {
    case Kind::TwoThru: return QStringLiteral("twoThru");
    case Kind::Through: return QStringLiteral("through");
    case Kind::ForwardThrough: return QStringLiteral("forwardThrough");
    }
    return {};
}

QJsonArray channels(Kind kind)
{
    QJsonArray names{"S11", "S21"};
    if (kind != Kind::ForwardThrough)
        names << "S12" << "S22";
    return names;
}

bool validIdentity(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral(
        "\\A(?:(?:sim|session)/[A-Za-z0-9_.-]+|device/[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)?)\\z"));
    return id.size() <= 1024 && pattern.match(id).hasMatch();
}

bool validGrid(const QVector<SweepPoint> &data)
{
    if (data.size() < 2 || data.size() > kMaxSweepPoints)
        return false;
    double previous = -1;
    for (const SweepPoint &p : data) {
        if (!std::isfinite(p.freqHz) || p.freqHz < 0 || p.freqHz <= previous)
            return false;
        previous = p.freqHz;
    }
    return true;
}

bool validate(const Snapshot &s, QString *error)
{
    static const QRegularExpression hex(QStringLiteral("\\A[0-9a-fA-F]{64}\\z"));
    if (kindName(s.kind).isEmpty() || !validIdentity(s.identity) || !hex.match(s.plane).hasMatch())
        return fail(error, QStringLiteral("Invalid reference type, source or plane."));
    const auto time = QDateTime::fromString(s.capturedUtc, Qt::ISODateWithMs);
    if (!time.isValid() || time.timeSpec() != Qt::UTC
        || (s.capturedUtc != time.toString(Qt::ISODateWithMs) && s.capturedUtc != time.toString(Qt::ISODate)))
        return fail(error, QStringLiteral("Invalid reference capture time (UTC)."));
    if (!validGrid(s.data))
        return fail(error, QStringLiteral("Reference needs 2 to 65535 strictly increasing frequencies."));
    const MeasuredChannels measured{true, s.kind != Kind::ForwardThrough};
    for (const SweepPoint &p : s.data) {
        if (!measured.valid(p))
            return fail(error, QStringLiteral("Invalid measured reference data."));
        if (std::abs(p.s21) <= kMinTransmission || (measured.reverse && std::abs(p.s12) <= kMinTransmission))
            return fail(error, QStringLiteral("Reference transmission is zero or too small."));
    }
    return true;
}

// Digest the compact document without the digest field. This detects accidental
// changes to metadata as well as samples; it does not authenticate the source.
QString digest(const QJsonObject &body)
{
    const QByteArray bytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

} // namespace

bool save(const QString &path, const Snapshot &s, QString *error)
{
    if (error)
        error->clear();
    if (path.trimmed().isEmpty())
        return fail(error, QStringLiteral("Missing reference file name."));
    if (!validate(s, error))
        return false;

    // Each row: Hz, then real/imaginary pairs in the declared measured order.
    QJsonArray rows;
    for (const SweepPoint &p : s.data) {
        QJsonArray row{p.freqHz, p.s11.real(), p.s11.imag(), p.s21.real(), p.s21.imag()};
        if (s.kind != Kind::ForwardThrough)
            row << p.s12.real() << p.s12.imag() << p.s22.real() << p.s22.imag();
        rows.append(row);
    }
    QJsonObject body{{"format", kFormat}, {"version", 1}, {"kind", kindName(s.kind)},
                     {"identity", s.identity}, {"plane", s.plane}, {"capturedUtc", s.capturedUtc},
                     {"referenceOhms", 50}, {"measured", channels(s.kind)}, {"pointsHzRI", rows}};
    body.insert("sha256", digest(body));
    const QByteArray bytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (bytes.size() > kMaxBytes)
        return fail(error, QStringLiteral("Reference file is too large."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return fail(error, file.errorString());
    return true;
}

bool load(const QString &path, Snapshot *out, QString *error)
{
    if (error)
        error->clear();
    if (!out || path.trimmed().isEmpty() || !QFileInfo(path).isFile())
        return fail(error, QStringLiteral("Missing reference file or destination."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, file.errorString());
    const qint64 size = file.size();
    if (size <= 0 || size > kMaxBytes)
        return fail(error, QStringLiteral("Reference file is empty or too large."));
    const QByteArray bytes = file.read(size + 1);
    if (bytes.size() != size || file.error() != QFile::NoError)
        return fail(error, QStringLiteral("Could not read the complete reference file."));

    auto body = QJsonDocument::fromJson(bytes).object();
    const QString checksum = body.take("sha256").toString();
    if (body.size() != 9 || body.value("format") != kFormat || body.value("version") != 1
        || body.value("referenceOhms") != 50)
        return fail(error, QStringLiteral("Unsupported reference file format, version or impedance."));

    Snapshot s;
    const QString kind = body.value("kind").toString();
    if (kind == kindName(Kind::ForwardThrough))
        s.kind = Kind::ForwardThrough;
    else if (kind == kindName(Kind::Through))
        s.kind = Kind::Through;
    else if (kind != kindName(Kind::TwoThru))
        return fail(error, QStringLiteral("Unknown reference type."));
    if (body.value("measured").toArray() != channels(s.kind))
        return fail(error, QStringLiteral("Unexpected measured reference channels."));
    s.identity = body.value("identity").toString();
    s.plane = body.value("plane").toString();
    s.capturedUtc = body.value("capturedUtc").toString();
    const auto rows = body.value("pointsHzRI").toArray();
    if (rows.size() < 2 || rows.size() > kMaxSweepPoints)
        return fail(error, QStringLiteral("Invalid reference point count."));
    s.data.reserve(rows.size());
    const bool forward = s.kind == Kind::ForwardThrough;
    for (const QJsonValue &value : rows) {
        const auto row = value.toArray();
        if (row.size() != (forward ? 5 : 9))
            return fail(error, QStringLiteral("Incomplete or unexpected reference channels."));
        // Never coerce missing, null or non-numeric fields into a measured zero.
        const auto number = [&](int i) { return row.at(i).toDouble(qQNaN()); };
        SweepPoint p;
        p.freqHz = number(0);
        p.s11 = {number(1), number(2)};
        p.s21 = {number(3), number(4)};
        if (!forward) {
            p.s12 = {number(5), number(6)};
            p.s22 = {number(7), number(8)};
        }
        s.data.append(p);
    }
    if (!validate(s, error))
        return false;
    if (checksum != digest(body))
        return fail(error, QStringLiteral("Reference file checksum mismatch."));
    *out = std::move(s);
    return true;
}

bool compatible(const Snapshot &s, const QString &identity, const QString &plane,
                const QVector<SweepPoint> &current, QString *error)
{
    if (error)
        error->clear();
    if (!validate(s, error))
        return false;
    const bool bothAnonymous = identity.startsWith("session/") && s.identity.startsWith("session/");
    if (!validIdentity(identity) || (!bothAnonymous && identity != s.identity))
        return fail(error, QStringLiteral("Reference source does not match this device."));
    if (plane.compare(s.plane, Qt::CaseInsensitive) != 0)
        return fail(error, QStringLiteral("Reference plane does not match this sweep."));
    if (!validGrid(current) || current.first().freqHz < s.data.first().freqHz
        || current.last().freqHz > s.data.last().freqHz)
        return fail(error, QStringLiteral("Invalid sweep grid or frequencies outside the reference range."));
    return true;
}

} // namespace refdata
