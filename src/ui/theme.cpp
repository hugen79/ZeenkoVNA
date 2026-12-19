#include "theme.h"
#include <QApplication>
#include <QSettings>
#include <QStyle>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

Theme g_theme = Theme::Auto;
ThemeColors g_colors;

ThemeColors darkColors()
{
    ThemeColors c;
    c.windowBg = QColor(0x1c, 0x1c, 0x21);
    c.barBg = QColor(0x16, 0x16, 0x1a);
    c.panelBg = QColor(0x22, 0x22, 0x28);
    c.fieldBg = QColor(0x26, 0x26, 0x2c);
    c.buttonBg = QColor(0x2e, 0x2e, 0x36);
    c.hoverBg = QColor(0x38, 0x38, 0x40);
    c.border = QColor(0x45, 0x45, 0x4f);
    c.text = QColor(0xd4, 0xd4, 0xd8);
    c.textBright = QColor(0xe6, 0xe6, 0xea);
    c.textDim = QColor(0x90, 0x90, 0x96);
    c.accent = QColor(0x2f, 0x6b, 0xff);
    c.accentText = QColor(0xff, 0xff, 0xff);
    c.headerText = QColor(0x9f, 0xd0, 0xff);
    c.chartBg = QColor(0x16, 0x16, 0x1a);
    c.chartBgAlt = QColor(0x10, 0x10, 0x14);
    c.grid = QColor(0x50, 0x50, 0x58);
    c.gridStrong = QColor(0x80, 0x80, 0x88);
    c.axis = QColor(0x90, 0x90, 0x96);
    c.axisTick = QColor(0x70, 0x70, 0x76);
    c.chartText = QColor(0xc0, 0xc0, 0xc4);
    c.chartLabel = QColor(0xd4, 0xd4, 0xd8);
    c.legendBg = QColor(0x22, 0x22, 0x26);
    c.hoverBoxBg = QColor(28, 28, 34, 235);
    c.pass = QColor(0x58, 0xd6, 0x8d);
    c.warn = QColor(0xff, 0xcc, 0x66);
    c.fail = QColor(0xff, 0x6b, 0x6b);
    c.chipBg = QColor(24, 24, 30, 90);
    c.windowBorder = QColor(0x4c, 0x4c, 0x58);
    return c;
}

ThemeColors lightColors()
{
    ThemeColors c;
    c.windowBg = QColor(0xec, 0xee, 0xf3);
    c.barBg = QColor(0xff, 0xff, 0xff);
    c.panelBg = QColor(0xff, 0xff, 0xff);
    c.fieldBg = QColor(0xff, 0xff, 0xff);
    c.buttonBg = QColor(0xee, 0xf0, 0xf4);
    c.hoverBg = QColor(0xe2, 0xe5, 0xec);
    c.border = QColor(0xc6, 0xc9, 0xd2);
    c.text = QColor(0x24, 0x24, 0x2b);
    c.textBright = QColor(0x10, 0x10, 0x14);
    c.textDim = QColor(0x64, 0x64, 0x6f);
    c.accent = QColor(0x2f, 0x6b, 0xff);
    c.accentText = QColor(0xff, 0xff, 0xff);
    c.headerText = QColor(0x1c, 0x5f, 0xb8);
    c.chartBg = QColor(0xff, 0xff, 0xff);
    c.chartBgAlt = QColor(0xff, 0xff, 0xff);
    c.grid = QColor(0xd2, 0xd5, 0xdd);
    c.gridStrong = QColor(0x9a, 0x9e, 0xa8);
    c.axis = QColor(0x6a, 0x6a, 0x76);
    c.axisTick = QColor(0x9a, 0x9a, 0xa4);
    c.chartText = QColor(0x3a, 0x3a, 0x44);
    c.chartLabel = QColor(0x2a, 0x2a, 0x33);
    c.legendBg = QColor(0xf1, 0xf2, 0xf6);
    c.hoverBoxBg = QColor(255, 255, 255, 240);
    c.pass = QColor(0x1f, 0x8f, 0x4d);
    c.warn = QColor(0xa8, 0x6b, 0x00);
    c.fail = QColor(0xc2, 0x3b, 0x32);
    c.chipBg = QColor(255, 255, 255, 200);
    c.windowBorder = QColor(0xc3, 0xc6, 0xcf);
    return c;
}

// "Auto theme": follow the Windows app theme (AppsUseLightTheme); anything else means dark.
bool systemUsesLightTheme()
{
#ifdef Q_OS_WIN
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ,
                      &key) == ERROR_SUCCESS) {
        DWORD value = 0, size = sizeof(value), type = 0;
        const LSTATUS st = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                            reinterpret_cast<LPBYTE>(&value), &size);
        RegCloseKey(key);
        if (st == ERROR_SUCCESS && type == REG_DWORD)
            return value != 0;
    }
#endif
    // Fallback: a light system palette means light chrome.
#ifdef Q_OS_WIN
    // QApplication::palette() is not reliable here: applying our style sheet changes it, so the
    // "auto" theme flipped back and forth depending on when it was queried. Read the OS setting.
    QSettings personalize(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
        QSettings::NativeFormat);
    return personalize.value(QStringLiteral("AppsUseLightTheme"), 1).toInt() != 0;
#else
    return QApplication::palette().color(QPalette::Window).lightness() > 128;
#endif
}

QString styleSheet(const ThemeColors &c)
{
    const QString qss = QStringLiteral(R"QSS(
QWidget { background-color: @windowBg@; color: @text@; }
QMainWindow { background-color: @windowBg@; }
QMenuBar { background-color: @barBg@; color: @text@; }
QMenuBar::item:selected { background-color: @hoverBg@; }
QMenu { background-color: @panelBg@; color: @text@; border: 1px solid @border@; }
QMenu::item:selected { background-color: @accent@; color: @accentText@; }
QToolBar { background-color: @windowBg@; border: none; spacing: 4px; padding: 3px; }
QLabel { background: transparent; color: @text@; }
QPushButton {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 4px 10px;
    color: @textBright@;
}
QPushButton:hover { background-color: @hoverBg@; }
QPushButton:pressed { background-color: @accent@; color: @accentText@; }
QPushButton:checked { background-color: @accent@; color: @accentText@; }
QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: @fieldBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 2px 6px;
    color: @textBright@;
}
QComboBox QAbstractItemView { background-color: @fieldBg@; color: @textBright@; selection-background-color: @accent@; }
QCheckBox { background: transparent; color: @text@; }
QTableWidget {
    background-color: @fieldBg@;
    color: @text@;
    gridline-color: @border@;
    border: 1px solid @border@;
}
QHeaderView::section {
    background-color: @panelBg@;
    color: @headerText@;
    border: none;
    border-bottom: 1px solid @border@;
    padding: 3px 6px;
    font-weight: bold;
}
QTableWidget::item:selected { background-color: @accent@; color: @accentText@; }
QScrollArea { background: transparent; border: none; }
QSplitter::handle { background-color: @border@; }
QStatusBar { background-color: @barBg@; color: @textDim@; border-top: 1px solid @border@; }
QStatusBar::item { border: none; }
QPlainTextEdit#logView { background-color: @barBg@; color: @text@; font-family: Consolas, monospace;
    font-size: 11px; border: 1px solid @border@; }
QPushButton#bigButton {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 6px;
    padding: 12px 14px;
    text-align: left;
    font-size: 15px;
    font-weight: bold;
    color: @textBright@;
}
QPushButton#bigButton:hover { background-color: @hoverBg@; }
QPushButton#bigButton:pressed { background-color: @accent@; color: @accentText@; }
QPushButton#bigButton:checked { background-color: @accent@; color: @accentText@; }
QPushButton#sectionHeader {
    background: transparent;
    border: none;
    color: @headerText@;
    font-weight: bold;
    text-align: left;
    padding: 4px 2px;
}
QPushButton#sectionHeader:hover { color: @textBright@; }
QWidget#sectionContent { background: transparent; }
QLabel#subHeader { color: @headerText@; font-weight: bold; }
QLabel#groupHead { color: @headerText@; font-weight: bold; padding-top: 6px; }
QLabel#dimLabel { color: @textDim@; }
QLabel#warnLabel { color: @warn@; }
/* Firmware-update result in the serial bootloader window: green success / red failure. */
QLabel#dimLabel[flashResult="ok"] { color: @pass@; font-weight: bold; }
QLabel#dimLabel[flashResult="fail"] { color: @fail@; font-weight: bold; }
QLabel#markerSummary {
    background-color: @fieldBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 4px 6px;
    color: @textBright@;
    font-family: Consolas, "DejaVu Sans Mono", monospace;
    font-size: 11px;
}
QLabel#panelTitleBar { background: transparent; color: @textBright@; font-weight: 700; font-size: 12px; }
QWidget#panelTitleBar { background: @windowBg@; border-bottom: 1px solid @border@; }
QLabel#labelStrong { color: @text@; font-weight: bold; }
QToolButton#panelTitleClose { background: transparent; border: none; color: @textDim@; padding: 0px 7px; }
QToolButton#panelTitleClose:hover { background: #c42b1c; color: #ffffff; }
QToolButton#logoBtn { color: @textBright@; font-size: 14px; font-weight: 700; padding: 2px 10px; border: none; background: transparent; }
QToolButton#logoBtn:hover { color: @accent@; }
QToolButton#winBtn { background: transparent; border: none; color: @text@; font-size: 13px; padding: 0px 9px; }
QToolButton#winBtn:hover { background: @hoverBg@; color: @textBright@; }
QToolButton#winClose { background: transparent; border: none; color: @text@; font-size: 13px; padding: 0px 9px; }
QToolButton#winClose:hover { background: #c42b1c; color: #ffffff; }
QToolButton#chartTool {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 1px 5px;
    color: @text@;
    font-size: 11px;
    min-width: 16px;
}
QToolButton#chartTool:hover { background-color: @hoverBg@; color: @textBright@; }
QToolButton#chartTool:pressed { background-color: @accent@; color: @accentText@; }
QToolButton#chartTool:checked { background-color: @accent@; color: @accentText@; }
/* Readout panel bar buttons (↗ fill / ⧉ float / ✕ close) use the chart tool look, so the two
   areas read as one interface. */
QToolButton#panelBarBtn {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 0px 4px;
    color: @text@;
    font-size: 11px;
    min-width: 16px;
}
QToolButton#panelBarBtn:hover { background-color: @hoverBg@; color: @textBright@; }
QToolButton#panelBarBtn:pressed { background-color: @accent@; color: @accentText@; }
/* The analysis readout uses the chart canvas colour, so it matches the plot area above it. */
QPlainTextEdit#measureView { background-color: @chartBg@; color: @chartText@; border: none; }
QComboBox#chartScale { background-color: @buttonBg@; border: 1px solid @border@; border-radius: 3px; font-size: 11px; padding: 0px 2px; color: @text@; }
QToolButton#panelTool {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 2px 5px;
    color: @text@;
    font-size: 11px;
}
QToolButton#panelTool:hover { background-color: @hoverBg@; }
QToolButton#panelTool:pressed { background-color: @accent@; color: @accentText@; }
QToolButton#panelTool:checked { background-color: @accent@; color: @accentText@; }
QLineEdit { background-color: @fieldBg@; border: 1px solid @border@; border-radius: 3px; padding: 2px 6px; color: @textBright@; }
QLineEdit:focus { border: 1px solid @accent@; }
QLabel#chartNo { color: @textDim@; }
QLabel#chartTitle { color: @headerText@; font-weight: bold; background: transparent; }
QLabel#headerInfo { color: @textDim@; }
QComboBox#headerCombo {
    background-color: @buttonBg@;
    border: 1px solid @border@;
    border-radius: 3px;
    padding: 0px 4px;
    color: @text@;
    font-size: 11px;
    min-height: 16px;
}
QComboBox#headerCombo QAbstractItemView { background-color: @fieldBg@; color: @textBright@; selection-background-color: @accent@; }
)QSS");

    QString out = qss;
    const struct { const char *token; QColor color; } map[] = {
        {"@windowBg@", c.windowBg}, {"@barBg@", c.barBg},       {"@panelBg@", c.panelBg},
        {"@fieldBg@", c.fieldBg},   {"@buttonBg@", c.buttonBg}, {"@hoverBg@", c.hoverBg},
        {"@border@", c.border},     {"@text@", c.text},         {"@textBright@", c.textBright},
        {"@textDim@", c.textDim},   {"@accent@", c.accent},     {"@accentText@", c.accentText},
        {"@headerText@", c.headerText}, {"@chartBg@", c.chartBg}, {"@chartText@", c.chartText},
        {"@warn@", c.warn},         {"@pass@", c.pass},         {"@fail@", c.fail},
    };
    for (const auto &m : map)
        out.replace(QLatin1String(m.token), m.color.name());
    return out;
}

bool resolvedDark()
{
    if (g_theme == Theme::Dark)
        return true;
    if (g_theme == Theme::Light)
        return false;
    return !systemUsesLightTheme();
}

} // namespace

QColor onSurface(const QColor &c)
{
    return darkThemeActive() ? c : c.darker(145);
}

const ThemeColors &themeColors()
{
    return g_colors;
}

Theme theme()
{
    return g_theme;
}

bool darkThemeActive()
{
    return resolvedDark();
}

QString themeName(Theme t)
{
    switch (t) {
    case Theme::Light:
        return QStringLiteral("Light");
    case Theme::Dark:
        return QStringLiteral("Dark");
    case Theme::Auto:
        break;
    }
    return QStringLiteral("Auto theme");
}

void applyThemeStyleSheet()
{
    g_colors = resolvedDark() ? darkColors() : lightColors();
    if (!qApp)
        return;
    qApp->setStyleSheet(styleSheet(g_colors));
    // Top level windows that draw our own chrome (side panels, popup dialogs) do not always pick
    // the application sheet up, so hand it to them explicitly - otherwise a light panel appears
    // next to a dark main window under the "auto" theme.
    for (QWidget *w : qApp->topLevelWidgets())
        if (w && w->property("vnaChrome").toBool())
            w->setStyleSheet(qApp->styleSheet());
}void setTheme(Theme t)
{
    g_theme = t;
    applyThemeStyleSheet();
}

Theme themeFromName(const QString &name)
{
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("light"))
        return Theme::Light;
    if (n == QLatin1String("dark"))
        return Theme::Dark;
    return Theme::Auto;
}

QString themeSettingName(Theme t)
{
    switch (t) {
    case Theme::Light:
        return QStringLiteral("light");
    case Theme::Dark:
        return QStringLiteral("dark");
    case Theme::Auto:
        break;
    }
    return QStringLiteral("auto");
}
