// kidstv — a video shelf that plays only what a grown-up approved, and never
// shows YouTube's recommendations, autoplay or comments.

#include "backend.h"
#include "guard.h"
#include "theme.h"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QtWebEngineQuick/QQuickWebEngineProfile>
#include <QtWebEngineQuick/QtWebEngineQuick>
#include <unistd.h>

int main(int argc, char *argv[]) {
    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    app.setApplicationName("kidstv");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("kidstv");
    app.setWindowIcon(QIcon::fromTheme("kidstv"));
    QQuickStyle::setStyle("Material");

    QCommandLineParser cli;
    cli.addHelpOption();
#ifdef KIDSOMARCHY_DEV
    // Development builds only (bin/build). A packaged build has none of
    // these, so a kid can't point Kids TV at a server of their own.
    QCommandLineOption dev("dev", "Talk to a development kidsd (kidsd --dev).");
    QCommandLineOption play("play", "With --dev, start this approved video right away.", "id");
    QCommandLineOption checkEnd("check-end", "With --dev --play, jump near the end, pause once, and save window images to this folder.", "dir");
    cli.addOptions({dev, play, checkEnd});
#endif
    cli.process(app);

    QString socket = QStringLiteral("/run/kidsomarchy/kidsd.sock");
    // The only account allowed to answer: the kidsd service, checked with
    // SO_PEERCRED once connected.
    qint64 serverUid = Backend::serviceUid();
    QString autoPlay, checkEndDir;
#ifdef KIDSOMARCHY_DEV
    if (cli.isSet(dev)) {
        socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/kidsomarchy-dev.sock";
        serverUid = getuid();
        autoPlay = cli.value(play);
        checkEndDir = cli.value(checkEnd);
    }
#endif

    // Nothing the player does is kept: no cookies, no history, no cache on
    // disk. Every request goes through the guard.
    Guard guard;
    QQuickWebEngineProfile profile;
    profile.setOffTheRecord(true);
    profile.setUrlRequestInterceptor(&guard);

    Theme theme;
    Backend backend(socket, serverUid, &guard);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("kidsProfile", &profile);
    engine.rootContext()->setContextProperty("debugLog", qEnvironmentVariableIsSet("KIDSTV_DEBUG"));
    engine.rootContext()->setContextProperty("autoPlay", autoPlay);
    engine.rootContext()->setContextProperty("checkEndDir", checkEndDir);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    return app.exec();
}
