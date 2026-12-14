#pragma once
// Named calibration slots: serialise a full calibration (measured standards,
// cal kit and port-extension correction) so several setups can be saved/loaded.
#include "calibration.h"
#include "calibration12.h"
#include <QJsonObject>
#include <QString>

QJsonObject calDataToJson(const CalData &cal, const Correction &corr,
                          const std::optional<calibration12::TwelveTerm> &full = std::nullopt);
bool calDataFromJson(const QJsonObject &o, CalData *cal, Correction *corr, QString *error,
                     std::optional<calibration12::TwelveTerm> *full = nullptr);
