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
#include <pwd.h>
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
    QCommandLineOption page("page", "With --dev --shot, show this page first: home, sites or games.", "name");
    QCommandLineOption settingsPath("settings", "With --dev, read these settings.", "path");
    QCommandLineOption dataDir("data", "With --dev, read models.json and browser-policy.json from here.", "dir");
    QCommandLineOption devUser("user", "With --dev, the kid's account name to read settings for.", "name");
    cli.addOptions({dev, shot, page, settingsPath, dataDir, devUser});
#endif
    cli.process(app);

    QString socket = QStringLiteral("/run/kidsomarchy/kidsd.sock");
    qint64 serverUid = Home::serviceUid();
    QString shotPath, startPage;
    Home::Paths paths;
    // The kid is whoever runs Home; the account name comes from the system.
    const struct passwd *pw = getpwuid(getuid());
    QString user = pw ? QString::fromLocal8Bit(pw->pw_name) : QString();
#ifdef KIDSOMARCHY_DEV
    if (cli.isSet(dev)) {
        socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/kidsomarchy-dev.sock";
        serverUid = getuid();
        shotPath = cli.value(shot);
        startPage = cli.value(page);
        if (cli.isSet(settingsPath)) paths.settings = cli.value(settingsPath);
        if (cli.isSet(dataDir)) {
            paths.models = cli.value(dataDir) + "/models.json";
            paths.browser = cli.value(dataDir) + "/browser-policy.json";
            paths.games = cli.value(dataDir) + "/games.json";
            paths.time = cli.value(dataDir) + "/usage.json";
        }
        if (cli.isSet(devUser)) user = cli.value(devUser);
    }
#endif

    Theme theme;
    Home home(socket, serverUid, paths, user);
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
    engine.rootContext()->setContextProperty("startPage", startPage);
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
