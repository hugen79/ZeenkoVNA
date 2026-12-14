#pragma once
// Light / dark theme, like WebVNA's Toolbar theme select ("Auto theme" / "Light" / "Dark").
// One colour table drives both the application style sheet and the chart painters, so switching
// the theme needs no widget-specific code: everything re-reads themeColors().
#include <QColor>
#include <QString>

class QWidget;

enum class Theme { Auto, Light, Dark };

struct ThemeColors {
    QColor windowBg;      // main window background
    QColor barBg;         // header bar / status bar / log
    QColor panelBg;       // menus, popups, legend boxes
    QColor fieldBg;       // inputs and tables
    QColor buttonBg;      // buttons
    QColor hoverBg;       // hovered button / list row
    QColor border;        // separators, input borders
    QColor text;          // normal text
    QColor textBright;    // emphasised text
    QColor textDim;       // hints, secondary text
    QColor accent;        // selection, checked button
    QColor accentText;    // text on an accent background
    QColor headerText;    // panel section headers
    QColor chartBg;       // rectangular plot background
    QColor chartBgAlt;    // Smith pane background
    QColor grid;          // chart grid
    QColor gridStrong;    // chart outer boundary / reference lines
    QColor axis;          // axis base line
    QColor axisTick;      // axis ticks
    QColor chartText;     // tick labels
    QColor chartLabel;    // axis titles
    QColor legendBg;      // chart legend box
    QColor hoverBoxBg;    // hover readout box
    QColor pass;          // limit test pass / calibrated
    QColor warn;          // attention: interpolated cal, device cal, incomplete
    QColor fail;          // limit test fail
    QColor chipBg;        // small chip over the chart (C1 … C8)
    QColor windowBorder;  // 1 px edge line of a floating window
};

// Colours of the theme currently in effect (Auto resolved against the operating system).
// A trace/consumer colour drawn as *text* on the window or chart surface: unchanged on dark, a bit
// darker on light so yellow and green traces stay readable on white.
QColor onSurface(const QColor &c);

const ThemeColors &themeColors();
Theme theme();                 // the user's choice
bool darkThemeActive();        // what the choice resolves to right now
void setTheme(Theme t);        // resolve, rebuild and install the application style sheet
void applyThemeStyleSheet();   // (re)install the style sheet for the current theme
QString themeName(Theme t);    // "Auto theme" / "Light" / "Dark" (English source text)
Theme themeFromName(const QString &name);   // "auto" / "light" / "dark" (QSettings value)
QString themeSettingName(Theme t);          // inverse of themeFromName()
