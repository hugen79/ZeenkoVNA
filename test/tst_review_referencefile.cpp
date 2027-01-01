#include "core/referencefile.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <limits>

using namespace refdata;

#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr << error; return 1; } } while (false)

static QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// Recompute the checksum so malformed-field tests exercise schema validation.
static QByteArray checkedJson(QJsonObject body)
{
    body.remove("sha256");
    const auto bytes = QJsonDocument(body).toJson(QJsonDocument::Compact);
    body.insert("sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

int main()
{
    QString error;
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString path = dir.filePath("ref.json");
    const QString plane(64, 'a');
    const QString device = "device/2/414243";
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const Snapshot fixture{Kind::TwoThru, device, plane, "2026-03-04T05:06:07.123Z",
        {{1e6, {}, {0.8765432101234567, -0.12}, {0.87, -0.12}, {0.01, 0.02}},
         {2.5e6, {0.01, -0.02}, {0.79, -0.24}, {0.8, -0.25}, {-0.01, 0.01}}}};
    Snapshot out;
    CHECK(!load(path, &out, &error) && !error.isEmpty());
    CHECK(!save({}, fixture, nullptr));
    CHECK(!save(dir.path(), fixture, &error) && !error.isEmpty());
    for (Kind kind : {Kind::ForwardThrough, Kind::Through, Kind::TwoThru}) {
        auto s = fixture;
        s.kind = kind;
        const bool forward = kind == Kind::ForwardThrough;
        if (forward) {
            s.identity = "sim/1";
            s.capturedUtc = "2026-03-04T05:06:07Z";
            s.data[0].s12 = {nan, inf}; // ignored: never measured
        }
        CHECK(save(path, s, &error) && error.isEmpty());
        CHECK(!load(path, nullptr, nullptr));
        CHECK(load(path, &out, &error) && error.isEmpty());
        CHECK(out.kind == kind && out.identity == s.identity && out.plane == plane);
        CHECK(out.capturedUtc == s.capturedUtc && out.data.size() == s.data.size());
        const auto body = QJsonDocument::fromJson(readFile(path)).object();
        CHECK(body.value("referenceOhms") == 50);
        CHECK(body.value("measured").toArray() == (forward ? QJsonArray{"S11", "S21"}
                                                            : QJsonArray{"S11", "S21", "S12", "S22"}));
        for (int i = 0; i < s.data.size(); ++i) {
            CHECK(body.value("pointsHzRI").toArray().at(i).toArray().size() == (forward ? 5 : 9));
            const auto &a = s.data.at(i), &b = out.data.at(i);
            CHECK(b.freqHz == a.freqHz && b.s11 == a.s11 && b.s21 == a.s21);
            CHECK(b.s12 == (forward ? Complex{} : a.s12) && b.s22 == (forward ? Complex{} : a.s22));
        }
    }

    const auto original = readFile(path);
    const auto invalidSave = [&](auto change) {
        auto s = fixture;
        change(s);
        return !save(path, s, &error) && !error.isEmpty() && readFile(path) == original;
    };
    for (const char *id : {"", "replay/3", "session/", "device/ ", "sim/", "other/1"})
        CHECK(invalidSave([&](auto &s) { s.identity = id; }));
    CHECK(invalidSave([](auto &s) { s.kind = Kind(99); }));
    CHECK(invalidSave([](auto &s) { s.plane.chop(1); }));
    CHECK(invalidSave([](auto &s) { s.plane[0] = 'g'; }));
    CHECK(invalidSave([](auto &s) { s.capturedUtc.clear(); }));
    CHECK(invalidSave([](auto &s) { s.capturedUtc.chop(1); }));
    CHECK(invalidSave([](auto &s) { s.data.resize(1); }));
    CHECK(invalidSave([](auto &s) { s.data.resize(kMaxSweepPoints + 1); }));
    CHECK(invalidSave([](auto &s) { s.data[0].freqHz = -1; }));
    CHECK(invalidSave([](auto &s) { s.data[1].freqHz = 1e6; }));
    CHECK(invalidSave([&](auto &s) { s.data[1].freqHz = inf; }));
    CHECK(invalidSave([&](auto &s) { s.data[0].s22 = {0, nan}; }));
    CHECK(invalidSave([](auto &s) { s.kind = Kind::Through; s.data[1].s12 = {}; }));
    CHECK(invalidSave([](auto &s) { s.kind = Kind::ForwardThrough; s.data[0].s21 = {}; }));

    const auto rejected = [&](const QByteArray &bytes) {
        return writeFile(path, bytes) && !load(path, &out, &error) && !error.isEmpty()
            && out.identity == device && out.kind == Kind::TwoThru && out.data.size() == 2
            && out.data.first().s21 == fixture.data.first().s21;
    };
    CHECK(rejected({}));
    CHECK(rejected(original.chopped(1)));
    const auto body = QJsonDocument::fromJson(original).object();
    CHECK(checkedJson(body) == original);
    auto damaged = body;
    damaged.insert("identity", "device/2/444546");
    CHECK(rejected(QJsonDocument(damaged).toJson())); // valid change, stale checksum
    damaged = body;
    damaged.remove("sha256");
    CHECK(rejected(QJsonDocument(damaged).toJson()));
    const auto badField = [&](const QString &key, const QJsonValue &value) {
        auto changed = body;
        changed.insert(key, value);
        return rejected(checkedJson(changed));
    };
    CHECK(badField("version", 2));
    CHECK(badField("version", "1"));
    CHECK(badField("referenceOhms", 75));
    CHECK(badField("kind", "unknown"));
    CHECK(badField("kind", "forwardThrough"));
    CHECK(badField("measured", QJsonArray{"S11", "S12", "S21", "S22"}));
    CHECK(badField("identity", "replay/42"));
    CHECK(badField("plane", QJsonValue::Null));
    CHECK(badField("capturedUtc", "2026-02-30T12:00:00Z"));
    auto rows = body.value("pointsHzRI").toArray();
    auto row = rows.at(0).toArray();
    CHECK(badField("pointsHzRI", QJsonArray{row}));
    CHECK(badField("pointsHzRI", QJsonArray{row, row}));
    row[1] = QJsonValue::Null; // was a legitimate zero
    rows[0] = row;
    CHECK(badField("pointsHzRI", rows));
    row[1] = "0";
    rows[0] = row;
    CHECK(badField("pointsHzRI", rows));
    row[1] = 0;
    row.removeLast();
    rows[0] = row;
    CHECK(badField("pointsHzRI", rows));
    QFile oversized(path);
    CHECK(oversized.open(QIODevice::WriteOnly) && oversized.resize(16 * 1024 * 1024 + 1));
    oversized.close();
    CHECK(!load(path, &out, &error));

    const QVector<SweepPoint> grid{{1.1e6}, {1.25e6}, {2.4e6}};
    CHECK(compatible(fixture, device, plane, fixture.data, nullptr));
    CHECK(compatible(fixture, device, plane, grid, &error) && error.isEmpty());
    CHECK(!compatible(fixture, device, QString(64, 'b'), grid, &error));
    for (const char *id : {"device/2/444546", "sim/2", "session/1", "replay/1", ""})
        CHECK(!compatible(fixture, id, plane, grid, &error) && !error.isEmpty());
    CHECK(!compatible(fixture, device, plane, {}, &error));
    CHECK(!compatible(fixture, device, plane, {{0.9e6}, {2e6}}, &error));
    CHECK(!compatible(fixture, device, plane, {{1e6}, {2.6e6}}, &error));
    CHECK(!compatible(fixture, device, plane, {{1e6}, {nan}, {2e6}}, &error));
    CHECK(!compatible(fixture, device, plane, {{2e6}, {1e6}}, &error));
    auto session = fixture;
    session.identity = "session/1";
    CHECK(compatible(session, "session/22", plane, grid, &error));
    CHECK(!compatible(session, "session/", plane, grid, &error));
    CHECK(!compatible(session, device, plane, grid, &error));
    CHECK(!compatible(session, "sim/1", plane, grid, &error));
    session.identity = "sim/1";
    CHECK(!compatible(session, "sim/2", plane, grid, &error));

    auto largest = fixture;
    largest.data.fill(fixture.data.first(), kMaxSweepPoints);
    for (int i = 0; i < kMaxSweepPoints; ++i)
        largest.data[i].freqHz = 1e6 + i;
    CHECK(save(path, largest, &error) && load(path, &out, &error));
    CHECK(out.data.size() == kMaxSweepPoints && out.data.last().freqHz == largest.data.last().freqHz);
    qInfo() << "Reference file checks passed";
    return 0;
}
