#include "i18n.h"
#include "lang_dicts.h"
#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QLocale>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QWidget>
#include <functional>

namespace {

Lang g_lang = Lang::En;

const QVector<LangDef> &langTable()
{
    static const QVector<LangDef> list = {
        {Lang::En, "en", "English"},   {Lang::Zh, "zh", "中文"},     {Lang::Es, "es", "Español"},
        {Lang::Fr, "fr", "Français"},  {Lang::Pt, "pt", "Português"}, {Lang::Ru, "ru", "Русский"},
        {Lang::Ja, "ja", "日本語"},     {Lang::Ko, "ko", "한국어"},    {Lang::De, "de", "Deutsch"},
        {Lang::Pl, "pl", "Polski"},     {Lang::Uk, "uk", "Українська"}, {Lang::Nl, "nl", "Nederlands"},
    };
    return list;
}

const QHash<QString, QString> &emptyDict()
{
    static const QHash<QString, QString> d;
    return d;
}

QString translated(const QString &en)
{
    if (g_lang == Lang::En)
        return en;
    const QHash<QString, QString> &d = dictionary(g_lang);
    if (d.contains(en))
        return d.value(en);
    // Menu titles carry an "&" accelerator: try without it.
    if (en.contains(QLatin1Char('&'))) {
        QString plain = en;
        plain.remove(QLatin1Char('&'));
        if (d.contains(plain))
            return d.value(plain);
    }
    return en;
}

QString trimAccel(const QString &s)
{
    QString out = s;
    out.remove(QLatin1Char('&'));
    return out;
}

// Re-apply one textual property, remembering the English source in `enText`.
//
// The tricky part is telling "the app changed this text" (dynamic labels such as
// Connect/Disconnect) from "this is still our own translation of the previous language". Comparing
// against the *English* source only works for the first switch: after en -> zh the text is Chinese,
// so a zh -> de switch would mistake it for a new source and freeze the widget in Chinese. Hence we
// also remember what we last applied (`appliedText`): as long as the widget still shows that, the
// source stays the stored English one.
void applyText(QObject *o, const QString &current, const std::function<void(const QString &)> &setter)
{
    if (current.isEmpty())
        return;
    const QString en = o->property("enText").toString();
    const QString applied = o->property("appliedText").toString();
    if (en.isEmpty()) {
        o->setProperty("enText", current);
    } else if (current != en && !applied.isEmpty() && current != applied) {
        // The application replaced the text itself: that new text is the English source now.
        o->setProperty("enText", current);
    }
    const QString want = translated(o->property("enText").toString());
    if (current != want)
        setter(want);
    o->setProperty("appliedText", want);
}

// Tooltips go through the same "English source" mechanism (`enTip`), so a language switch also
// updates the hover hints. Dynamic tooltips (built with numbers) simply never match a dictionary
// entry and stay as they are.
void applyTip(QWidget *w, const std::function<void(const QString &)> &setter)
{
    const QString tip = w->toolTip();
    if (tip.isEmpty())
        return;
    const QString en = w->property("enTip").toString();
    const QString applied = w->property("appliedTip").toString();
    if (en.isEmpty())
        w->setProperty("enTip", tip);
    else if (tip != en && !applied.isEmpty() && tip != applied)
        w->setProperty("enTip", tip);
    const QString want = translated(w->property("enTip").toString());
    if (tip != want)
        setter(want);
    w->setProperty("appliedTip", want);
}

} // namespace

const QVector<LangDef> &languages()
{
    return langTable();
}

Lang language()
{
    return g_lang;
}

void setLanguage(Lang lang)
{
    g_lang = lang;
}

QString languageCode(Lang lang)
{
    for (const LangDef &d : langTable())
        if (d.id == lang)
            return QString::fromLatin1(d.code);
    return QStringLiteral("en");
}

Lang languageFromCode(const QString &code)
{
    // Locale names come in several shapes: "zh", "zh_CN" (QLocale), "zh-CN" (Win32/BCP 47),
    // "zh-Hans-CN" (script subtag). Compare the primary subtag only.
    QString c = code.trimmed().toLower();
    c.replace(QLatin1Char('_'), QLatin1Char('-'));
    if (c.isEmpty())
        return Lang::En;
    const QString primary = c.section(QLatin1Char('-'), 0, 0);
    for (const LangDef &d : langTable())
        if (primary == QLatin1String(d.code))
            return d.id;
    return Lang::En;
}

// WebVNA detectBrowserLang(): the browser/OS language, English when nothing matches. The OS
// preferred UI languages are the closest equivalent of navigator.language (QLocale::system().name()
// alone reports "zh_CN" and would be missed by a naive comparison).
Lang systemLanguage()
{
    const QStringList ui = QLocale::system().uiLanguages();
    for (const QString &name : ui) {
        const Lang l = languageFromCode(name);
        if (l != Lang::En)
            return l;
    }
    if (!ui.isEmpty())
        return Lang::En;   // the OS really is English
    return languageFromCode(QLocale::system().name());
}

QStringList languageLabels()
{
    QStringList out;
    for (const LangDef &d : langTable())
        out << QString::fromUtf8(d.native);
    return out;
}

const QHash<QString, QString> &dictionary(Lang lang)
{
    switch (lang) {
    case Lang::Zh: return dictZh();
    case Lang::Es: return dictEs();
    case Lang::Fr: return dictFr();
    case Lang::Pt: return dictPt();
    case Lang::Ru: return dictRu();
    case Lang::Ja: return dictJa();
    case Lang::Ko: return dictKo();
    case Lang::De: return dictDe();
    case Lang::Pl: return dictPl();
    case Lang::Uk: return dictUk();
    case Lang::Nl: return dictNl();
    default: return emptyDict();
    }
}

QString trx(const QString &en)
{
    return translated(en);
}

QString trArgs(const QString &en, const QStringList &args)
{
    QString s = translated(en);
    // Fill the highest placeholder first: "{1}" is a substring of "{10}", so replacing upwards
    // would turn "{10}" into "<arg1>0" in any string with ten or more arguments.
    for (int i = args.size() - 1; i >= 0; --i)
        s.replace(QStringLiteral("{%1}").arg(i), args[i]);
    return s;
}

void retranslateWidgets(QWidget *root)
{
    if (!root)
        return;
    for (QAbstractButton *b : root->findChildren<QAbstractButton *>())
        applyText(b, b->text(), [b](const QString &s) { b->setText(s); });
    for (QLabel *l : root->findChildren<QLabel *>())
        applyText(l, l->text(), [l](const QString &s) { l->setText(s); });
    for (QDockWidget *d : root->findChildren<QDockWidget *>())
        applyText(d, d->windowTitle(), [d](const QString &s) { d->setWindowTitle(s); });
    const auto translateCombo = [](QComboBox *c) {
        // Native language names must not be translated; such combos set `noTranslate`.
        if (c->property("noTranslate").toBool())
            return;
        // The English source of every item is remembered, together with the text last applied.
        // An item whose text is neither of those was replaced by the application (a refreshed
        // device list, a repopulated trace list, ...) and its current text is the new source.
        // Matching by index alone was not enough: a combo that had one placeholder and then one
        // real entry kept the placeholder's text, so a found DFU device showed up as
        // "No DFU device found".
        QStringList en = c->property("enItems").toStringList();
        QStringList applied = c->property("appliedItems").toStringList();
        if (en.size() != c->count() || applied.size() != c->count()) {
            en.clear();
            applied.clear();
        }
        for (int i = 0; i < c->count(); ++i) {
            const QString current = c->itemText(i);
            if (i >= en.size()) {
                en.append(current);
                applied.append(QString());
            } else if (current != en[i] && current != applied[i]) {
                en[i] = current;
                applied[i].clear();
            }
            const QString want = translated(en[i]);
            if (current != want)
                c->setItemText(i, want);
            applied[i] = want;
        }
        c->setProperty("enItems", en);
        c->setProperty("appliedItems", applied);
    };
    for (QComboBox *c : root->findChildren<QComboBox *>())
        translateCombo(c);
    for (QTableWidget *t : root->findChildren<QTableWidget *>()) {
        for (int col = 0; col < t->columnCount(); ++col) {
            if (QTableWidgetItem *h = t->horizontalHeaderItem(col)) {
                // The table headers are ours: keep the English source and always re-translate it
                // (re-capturing the current text would freeze the header in the old language).
                if (h->data(Qt::UserRole + 1).toString().isEmpty())
                    h->setData(Qt::UserRole + 1, trimAccel(h->text()));
                const QString want = translated(h->data(Qt::UserRole + 1).toString());
                if (trimAccel(h->text()) != want)
                    h->setText(want);
            }
        }
    }
    for (QWidget *w : root->findChildren<QWidget *>())
        applyTip(w, [w](const QString &s) { w->setToolTip(s); });
    // Window titles too: the section panels are QDialogs whose OS title is the English panel name
    // (the frameless title bar has its own label, but the taskbar / window list shows this one).
    for (QWidget *w : root->findChildren<QWidget *>()) {
        const QString t = w->windowTitle();
        if (!t.isEmpty())
            applyText(w, t, [w](const QString &s) { w->setWindowTitle(s); });
    }
    // A lazily created dialog is retranslated as its own root, and findChildren() never returns the
    // root: handle its title and, for a combo box, its items explicitly.
    if (!root->windowTitle().isEmpty())
        applyText(root, root->windowTitle(), [root](const QString &s) { root->setWindowTitle(s); });
    if (auto *self = qobject_cast<QComboBox *>(root))
        translateCombo(self);
    applyTip(root, [root](const QString &s) { root->setToolTip(s); });
    for (QAction *a : root->findChildren<QAction *>())
        applyText(a, a->text(), [a](const QString &s) { a->setText(s); });
}
