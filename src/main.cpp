#include "ui/i18n.h"
#include "ui/mainwindow.h"
#include "ui/theme.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QSettings>
#include <QComboBox>
#include <QEvent>
#include <QIcon>

// Numeric fields are keyboard-only: swallow wheel events so scrolling over a
// spin box never changes its value. Combo boxes only take the wheel while they
// have focus, so scrolling a settings panel cannot silently change a selection.
class SpinWheelGuard : public QObject
{
protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() == QEvent::Wheel) {
            if (qobject_cast<QAbstractSpinBox *>(o))
                return true;
            if (auto *cb = qobject_cast<QComboBox *>(o); cb && !cb->hasFocus())
                return true;
        }
        return QObject::eventFilter(o, e);
    }
};

#ifndef APP_VERSION
#define APP_VERSION "1.2.3"
#endif


int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("ZeenkoVNA");
    // ZEENKOVNA_PROFILE=<name> runs the program against an isolated settings/profile store
    // ("ZeenkoVNA-<name>" in the registry and in %APPDATA%). Debugging then cannot touch the user's
    // real session, and two profiles can run side by side.
    const QString profile = qEnvironmentVariable("ZEENKOVNA_PROFILE");
    if (!profile.isEmpty())
        app.setApplicationName(QStringLiteral("ZeenkoVNA-") + profile);
    app.setOrganizationName("ZeenKo");
    app.setApplicationVersion(APP_VERSION);

    // Window / taskbar icon, built from the PNG set in res/zeenkovna.qrc so Windows picks a crisp
    // size instead of scaling one bitmap.
    QIcon appIcon;
    for (int px : {16, 24, 32, 48, 64, 128, 256})
        appIcon.addFile(QStringLiteral(":/icons/zeenkovna-%1.png").arg(px), QSize(px, px));
    app.setWindowIcon(appIcon);

    // UI theme + language persist between runs (WebVNA keeps them in localStorage; here QSettings).
    QSettings settings;
    setTheme(themeFromName(settings.value(QStringLiteral("ui/theme"), QStringLiteral("auto")).toString()));
    // Language is shared across device families; the family-specific settings JSON is loaded
    // later by MainWindow after connect/restore.
    const QString langChoice = settings.value(QStringLiteral("ui/lang"), QStringLiteral("auto")).toString();
    setLanguage(langChoice == QLatin1String("auto") ? systemLanguage() : languageFromCode(langChoice));

    SpinWheelGuard spinGuard;
    app.installEventFilter(&spinGuard);

    MainWindow win;
    win.show();
    // --sim: connect the built-in simulator and run one sweep right after start-up
    // (handy for screenshots and for trying the UI without hardware).
    if (app.arguments().contains(QStringLiteral("--sim"))) {
        QMetaObject::invokeMethod(&win, "connectSimulator", Qt::QueuedConnection);
        QMetaObject::invokeMethod(&win, "sweepOnce", Qt::QueuedConnection);
    }
    // --run: also start the continuous sweep (with --sim it makes a self-running demo). The link
    // opens asynchronously, so this arms the sweep instead of starting it here.
    if (app.arguments().contains(QStringLiteral("--run")))
        QMetaObject::invokeMethod(&win, "armContinuous", Qt::QueuedConnection);
    // ZEENKOVNA_AUTOCONNECT=<port|auto>: open a device without clicking (measurement runs).
    if (!qEnvironmentVariable("ZEENKOVNA_AUTOCONNECT").trimmed().isEmpty())
        QMetaObject::invokeMethod(&win, "autoConnect", Qt::QueuedConnection);

    return app.exec();
}
