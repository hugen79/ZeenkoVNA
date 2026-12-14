#pragma once
// Trace export: Touchstone .s1p/.s2p and CSV.
#include "sweep.h"
#include <QString>
#include <QStringList>

// Touchstone data format of the export (WebVNA Files → Touchstone format).
enum class TouchstoneFormat { RI, MA, DB };

QString touchstoneS1P(const QVector<SweepPoint> &data, double z0 = 50.0, TouchstoneFormat fmt = TouchstoneFormat::RI,
                     const QStringList &metadata = {});
QString touchstoneS2P(const QVector<SweepPoint> &data, double z0 = 50.0, TouchstoneFormat fmt = TouchstoneFormat::RI,
                     const QStringList &metadata = {}, bool reverseMeasured = false);
QString csvExport(const QVector<SweepPoint> &data, bool reverseMeasured = false);
