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
    QCommandLineOption dev("dev", "Talk to a development kidsd (kidsd --dev).");
    QCommandLineOption play("play", "With --dev, start this approved video right away.", "id");
    QCommandLineOption checkEnd("check-end", "With --dev --play, jump near the end, pause once, and save window images to this folder.", "dir");
    cli.addOptions({dev, play, checkEnd});
    cli.process(app);

    QString socket = qEnvironmentVariable("KIDSD_SOCKET", "/run/kidsomarchy/kidsd.sock");
    if (cli.isSet(dev))
        socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/kidsomarchy-dev.sock";

    // Nothing the player does is kept: no cookies, no history, no cache on
    // disk. Every request goes through the guard.
    Guard guard;
    QQuickWebEngineProfile profile;
    profile.setOffTheRecord(true);
    profile.setUrlRequestInterceptor(&guard);

    Theme theme;
    Backend backend(socket, &guard);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("kidsProfile", &profile);
    engine.rootContext()->setContextProperty("debugLog", qEnvironmentVariableIsSet("KIDSTV_DEBUG"));
    engine.rootContext()->setContextProperty("autoPlay", cli.isSet(dev) ? cli.value(play) : QString());
    engine.rootContext()->setContextProperty("checkEndDir", cli.isSet(dev) ? cli.value(checkEnd) : QString());
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    return app.exec();
}
