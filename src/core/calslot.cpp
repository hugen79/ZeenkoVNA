#include "calslot.h"
#include <QJsonArray>
#include <cmath>
#include <utility>

namespace {

QJsonArray complexArr(const QVector<Complex> &v)
{
    QJsonArray a;
    for (const Complex &c : v) {
        a.append(c.real());
        a.append(c.imag());
    }
    return a;
}

QVector<Complex> readComplex(const QJsonValue &value, bool &valid)
{
    if (value.isUndefined())
        return {};
    const QJsonArray array = value.toArray();
    if (!value.isArray() || array.size() % 2 != 0) {
        valid = false;
        return {};
    }
    QVector<Complex> out;
    out.reserve(array.size() / 2);
    for (qsizetype i = 0; i < array.size(); i += 2) {
        const QJsonValue real = array[i];
        const QJsonValue imag = array[i + 1];
        if (!real.isDouble() || !imag.isDouble()
            || !std::isfinite(real.toDouble()) || !std::isfinite(imag.toDouble())) {
            valid = false;
            return {};
        }
        out.append(Complex(real.toDouble(), imag.toDouble()));
    }
    return out;
}

QJsonObject stdToJson(const CalStandard &s)
{
    QJsonObject o;
    o["c0"] = s.c0; o["c1"] = s.c1; o["c2"] = s.c2; o["c3"] = s.c3;
    o["l0"] = s.l0; o["l1"] = s.l1; o["l2"] = s.l2; o["l3"] = s.l3;
    o["r"] = s.r; o["lPh"] = s.lPh; o["cParallel"] = s.cParallel;
    o["cFirst"] = s.cFirst; o["delayPs"] = s.delayPs; o["loss"] = s.loss;
    return o;
}

CalStandard stdFromJson(const QJsonObject &o)
{
    CalStandard s;
    s.c0 = o["c0"].toDouble(); s.c1 = o["c1"].toDouble(); s.c2 = o["c2"].toDouble(); s.c3 = o["c3"].toDouble();
    s.l0 = o["l0"].toDouble(); s.l1 = o["l1"].toDouble(); s.l2 = o["l2"].toDouble(); s.l3 = o["l3"].toDouble();
    s.r = o["r"].toDouble(50.0); s.lPh = o["lPh"].toDouble(); s.cParallel = o["cParallel"].toDouble();
    s.cFirst = o["cFirst"].toBool(true); s.delayPs = o["delayPs"].toDouble(); s.loss = o["loss"].toDouble();
    return s;
}

} // namespace

QJsonObject calDataToJson(const CalData &cal, const Correction &corr,
                          const std::optional<calibration12::TwelveTerm> &full)
{
    QJsonObject o;
    o["version"] = 1;
    o["name"] = cal.name;
    o["enhanced"] = cal.enhancedResponse;

    QJsonArray f;
    for (double x : cal.freqs)
        f.append(x);
    o["freqs"] = f;

    QJsonObject kit;
    kit["name"] = cal.kit.name;
    kit["open"] = stdToJson(cal.kit.open);
    kit["short"] = stdToJson(cal.kit.shrt);
    kit["load"] = stdToJson(cal.kit.load);
    kit["thru"] = stdToJson(cal.kit.thru);
    o["kit"] = kit;

    o["open"] = complexArr(cal.open);
    o["short"] = complexArr(cal.shrt);
    o["load"] = complexArr(cal.load);
    o["isolation"] = complexArr(cal.isolation);
    o["thru"] = complexArr(cal.thru);
    o["thru11"] = complexArr(cal.thru11);
    o["stdOpen"] = complexArr(cal.stdOpen);
    o["stdShort"] = complexArr(cal.stdShort);
    o["stdLoad"] = complexArr(cal.stdLoad);
    o["stdThru"] = complexArr(cal.stdThru);

    QJsonObject c;
    c["s11Delay"] = corr.s11Delay;
    c["s21Delay"] = corr.s21Delay;
    c["s21OffsetDb"] = corr.s21OffsetDb;
    c["s12Delay"] = corr.s12Delay;
    c["s12OffsetDb"] = corr.s12OffsetDb;
    c["s11DcLossDb"] = corr.s11DcLossDb;
    c["s11LossDb"] = corr.s11LossDb;
    c["s11LossFreq"] = corr.s11LossFreq;
    c["s22Delay"] = corr.s22Delay;
    c["s22DcLossDb"] = corr.s22DcLossDb;
    c["s22LossDb"] = corr.s22LossDb;
    c["s22LossFreq"] = corr.s22LossFreq;
    o["correction"] = c;
    if (full) {
        const calibration12::TwelveTerm &terms = *full;
        QJsonObject f;
        QJsonArray freqs;
        for (double x : terms.freqs) freqs.append(x);
        f["freqs"] = freqs;
        auto directionJson = [](const calibration12::Direction &d) {
            QJsonObject out;
            auto arr = [](const QVector<Complex> &values) { return complexArr(values); };
            out["directivity"] = arr(d.directivity); out["sourceMatch"] = arr(d.sourceMatch);
            out["reflectionTracking"] = arr(d.reflectionTracking); out["loadMatch"] = arr(d.loadMatch);
            out["transmissionTracking"] = arr(d.transmissionTracking); out["isolation"] = arr(d.isolation);
            return out;
        };
        f["forward"] = directionJson(terms.forward);
        f["reverse"] = directionJson(terms.reverse);
        o["twelveTerm"] = f;
    }
    return o;
}

bool calDataFromJson(const QJsonObject &o, CalData *calOut, Correction *corrOut, QString *error,
                     std::optional<calibration12::TwelveTerm> *full)
{
    if (!calOut || !corrOut) {
        if (error)
            *error = QStringLiteral("Missing calibration output target.");
        return false;
    }
    if (!o.value("freqs").isArray() || !o.value("kit").isObject()) {
        if (error)
            *error = QStringLiteral("Not a calibration slot file.");
        return false;
    }
    CalData decodedCal;
    Correction decodedCorrection;
    auto *cal = &decodedCal;
    auto *corr = &decodedCorrection;
    cal->name = o["name"].toString();
    cal->enhancedResponse = o["enhanced"].toBool(false);
    const QJsonArray f = o["freqs"].toArray();
    cal->freqs.clear();
    for (const auto &v : f)
        cal->freqs << v.toDouble();

    const QJsonObject kit = o["kit"].toObject();
    cal->kit.name = kit["name"].toString();
    cal->kit.open = stdFromJson(kit["open"].toObject());
    cal->kit.shrt = stdFromJson(kit["short"].toObject());
    cal->kit.load = stdFromJson(kit["load"].toObject());
    cal->kit.thru = stdFromJson(kit["thru"].toObject());

    bool valid = true;
    cal->open = readComplex(o.value("open"), valid);
    cal->shrt = readComplex(o.value("short"), valid);
    cal->load = readComplex(o.value("load"), valid);
    cal->isolation = readComplex(o.value("isolation"), valid);
    cal->thru = readComplex(o.value("thru"), valid);
    cal->thru11 = readComplex(o.value("thru11"), valid);
    cal->stdOpen = readComplex(o.value("stdOpen"), valid);
    cal->stdShort = readComplex(o.value("stdShort"), valid);
    cal->stdLoad = readComplex(o.value("stdLoad"), valid);
    cal->stdThru = readComplex(o.value("stdThru"), valid);
    if (!valid) {
        if (error)
            *error = QStringLiteral("Invalid complex coefficient in calibration slot.");
        return false;
    }

    if (!calDataIsWellFormed(*cal, error))
        return false;

    const QJsonObject c = o["correction"].toObject();
    corr->s11Delay = c["s11Delay"].toDouble();
    corr->s21Delay = c["s21Delay"].toDouble();
    corr->s21OffsetDb = c["s21OffsetDb"].toDouble();
    corr->s12Delay = c["s12Delay"].toDouble();
    corr->s12OffsetDb = c["s12OffsetDb"].toDouble();
    corr->s11DcLossDb = c["s11DcLossDb"].toDouble();
    corr->s11LossDb = c["s11LossDb"].toDouble();
    corr->s11LossFreq = c["s11LossFreq"].toDouble();
    corr->s22Delay = c["s22Delay"].toDouble();
    corr->s22DcLossDb = c["s22DcLossDb"].toDouble();
    corr->s22LossDb = c["s22LossDb"].toDouble();
    corr->s22LossFreq = c["s22LossFreq"].toDouble();
    if (error)
        error->clear();
    if (full) {
        const QJsonValue savedValue = o.value(QStringLiteral("twelveTerm"));
        if (savedValue.isUndefined()) {
            full->reset();
        } else {
            const QJsonObject saved = savedValue.toObject();
            auto readDirection = [&valid](const QJsonObject &obj) {
                calibration12::Direction d;
                d.directivity = readComplex(obj.value("directivity"), valid);
                d.sourceMatch = readComplex(obj.value("sourceMatch"), valid);
                d.reflectionTracking = readComplex(obj.value("reflectionTracking"), valid);
                d.loadMatch = readComplex(obj.value("loadMatch"), valid);
                d.transmissionTracking = readComplex(obj.value("transmissionTracking"), valid);
                d.isolation = readComplex(obj.value("isolation"), valid);
                return d;
            };
            calibration12::TwelveTerm terms;
            const QJsonArray freqs = saved.value("freqs").toArray();
            for (const QJsonValue &f : freqs) terms.freqs << f.toDouble();
            terms.forward = readDirection(saved.value("forward").toObject());
            terms.reverse = readDirection(saved.value("reverse").toObject());
            const auto directionValid = [&](const calibration12::Direction &direction) {
                for (const auto *values : {&direction.directivity, &direction.sourceMatch,
                                           &direction.reflectionTracking, &direction.loadMatch,
                                           &direction.transmissionTracking, &direction.isolation}) {
                    if (values->size() != terms.freqs.size())
                        return false;
                    for (Complex value : *values)
                        if (!std::isfinite(value.real()) || !std::isfinite(value.imag()))
                            return false;
                }
                for (Complex value : direction.transmissionTracking)
                    if (value == Complex{})
                        return false;
                return true;
            };
            if (!valid || terms.freqs != cal->freqs || !directionValid(terms.forward) || !directionValid(terms.reverse)) {
                if (error)
                    *error = QStringLiteral("Invalid twelve-term calibration data.");
                return false;
            }
            *full = std::move(terms);
        }
    }
    *calOut = std::move(decodedCal);
    *corrOut = decodedCorrection;
    return true;
}
