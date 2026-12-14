#pragma once
// One dictionary per UI language (WebVNA src/i18n/<code>.ts). The English text is the key, so a
// missing entry simply falls back to English (WebVNA i18n.ts behaviour). Entries are looked up
// after stripping a leading menu accelerator ('&').
#include <QHash>
#include <QString>

const QHash<QString, QString> &dictZh();
const QHash<QString, QString> &dictEs();
const QHash<QString, QString> &dictFr();
const QHash<QString, QString> &dictPt();
const QHash<QString, QString> &dictRu();
const QHash<QString, QString> &dictJa();
const QHash<QString, QString> &dictKo();
const QHash<QString, QString> &dictDe();
const QHash<QString, QString> &dictUk();
const QHash<QString, QString> &dictPl();
const QHash<QString, QString> &dictNl();
