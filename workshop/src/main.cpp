// workshop — build games and toys with an AI helper. The conversation and
// the API key live in kidsd; files stay in ~/Workshop/<project>; the preview
// shows only the project.

#include "backend.h"
#include "readaloud.h"
#include "preview.h"
#include "theme.h"

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QtWebEngineQuick/QQuickWebEngineDownloadRequest>
#include <QtWebEngineQuick/QQuickWebEngineProfile>
#include <QtWebEngineQuick/QtWebEngineQuick>
#include <unistd.h>

int main(int argc, char *argv[]) {
    PreviewFiles::registerScheme();
    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    app.setApplicationName("workshop");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("workshop");
    app.setWindowIcon(QIcon::fromTheme("workshop"));
    QQuickStyle::setStyle("Material");

    QCommandLineParser cli;
    cli.addHelpOption();
#ifdef KIDSOMARCHY_DEV
    QCommandLineOption dev("dev", "Talk to a development kidsd (kidsd --dev).");
    QCommandLineOption root("root", "With --dev, keep projects here instead of ~/Workshop.", "dir");
    QCommandLineOption project("project", "With --dev, open this project at start.", "name");
    QCommandLineOption say("say", "With --dev, send this message once ready.", "text");
    QCommandLineOption shot("shot", "With --dev, save the window here every 3 seconds.", "file");
    cli.addOptions({dev, root, project, say, shot});
#endif
    cli.process(app);

    QString socket = QStringLiteral("/run/kidsomarchy/kidsd.sock");
    qint64 serverUid = Backend::serviceUid();
    QString workshopRoot = QDir::homePath() + "/Workshop";
#ifdef KIDSOMARCHY_DEV
    if (cli.isSet(dev)) {
        socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/kidsomarchy-dev.sock";
        serverUid = getuid();
        if (cli.isSet(root)) workshopRoot = cli.value(root);
    }
#endif

    // The preview keeps nothing (no cookies, cache or storage on disk), loads
    // only the project's files, and can't download anything.
    PreviewGuard guard;
    PreviewFiles files(workshopRoot);
    QQuickWebEngineProfile profile;
    profile.setOffTheRecord(true);
    profile.setUrlRequestInterceptor(&guard);
    profile.installUrlSchemeHandler(PreviewGuard::scheme, &files);
    QObject::connect(&profile, &QQuickWebEngineProfile::downloadRequested,
                     [](QQuickWebEngineDownloadRequest *download) { download->cancel(); });

    Theme theme;
    Backend backend(socket, serverUid, workshopRoot, &guard);
    // Read replies aloud; on by itself for kids aged 7 and under.
    ReadAloud readAloud;
    QObject::connect(&backend, &Backend::replied, &readAloud, &ReadAloud::replied);
    QObject::connect(&backend, &Backend::changed, &readAloud, [&] {
        static bool decided = false;
        if (decided || backend.age() <= 0) return;
        decided = true;
        readAloud.setAutoRead(backend.age() <= 7);
    });

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("readAloud", &readAloud);
    engine.rootContext()->setContextProperty("previewProfile", &profile);
    QString devProject, devSay, devShot;
#ifdef KIDSOMARCHY_DEV
    if (cli.isSet(dev)) {
        devProject = cli.value(project);
        devSay = cli.value(say);
        devShot = cli.value(shot);
    }
#endif
    engine.rootContext()->setContextProperty("devProject", devProject);
    engine.rootContext()->setContextProperty("devSay", devSay);
    engine.rootContext()->setContextProperty("devShot", devShot);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    return app.exec();
}
