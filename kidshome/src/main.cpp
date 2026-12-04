// kidshome — the home screen a kid sees after logging in: their name, and
// big buttons for Kids TV, Workshop and the browser.

#include "home.h"
#include "theme.h"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QImage>
#include <QStandardPaths>
#include <unistd.h>

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("kidshome");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("kidshome");
    app.setWindowIcon(QIcon::fromTheme("kidshome"));
    QQuickStyle::setStyle("Material");

    QCommandLineParser cli;
    cli.addHelpOption();
    // Started for every account at login; in a grown-up's account it closes
    // without showing anything.
    QCommandLineOption autostart("autostart", "Close quietly unless this is a kid's account.");
    cli.addOption(autostart);
#ifdef KIDSOMARCHY_DEV
    QCommandLineOption dev("dev", "Talk to a development kidsd (kidsd --dev).");
    QCommandLineOption shot("shot", "With --dev, save the window here once ready, then quit.", "file");
    cli.addOptions({dev, shot});
#endif
    cli.process(app);

    QString socket = QStringLiteral("/run/kidsomarchy/kidsd.sock");
    qint64 serverUid = Home::serviceUid();
    QString shotPath;
#ifdef KIDSOMARCHY_DEV
    if (cli.isSet(dev)) {
        socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/kidsomarchy-dev.sock";
        serverUid = getuid();
        shotPath = cli.value(shot);
    }
#endif

    Theme theme;
    Home home(socket, serverUid);
    if (cli.isSet(autostart)) {
        // Decide before any window shows: a grown-up never sees it, and
        // without kidsd there's nothing to offer.
        QObject::connect(&home, &Home::changed, &app, [&] {
            if (home.status() == "not_a_kid" || home.status() == "no_daemon" || home.status() == "untrusted") app.quit();
        });
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("home", &home);
    engine.rootContext()->setContextProperty("waitForKid", cli.isSet(autostart));
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    if (!shotPath.isEmpty()) {
        // Development check: picture of the window once it's ready.
        QObject::connect(&home, &Home::changed, &app, [&] {
            if (home.status() != "ready") return;
            QTimer::singleShot(800, &app, [&] {
                if (auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) w->grabWindow().save(shotPath);
                app.quit();
            });
        });
    }
    return app.exec();
}
