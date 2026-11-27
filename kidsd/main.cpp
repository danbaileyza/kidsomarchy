// kidsd — the background service kids' apps talk to.
//
// Production runs it as its own system user from systemd/kidsd.service, with
// the API key passed as a systemd credential. `--dev` runs it as you, with
// everything under $XDG_RUNTIME_DIR and ./dev-state, for working on the apps.

#include "server.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QStandardPaths>
#include <unistd.h>

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("kidsd");
    app.setApplicationVersion("0.1.0");

    QCommandLineParser cli;
    cli.setApplicationDescription("Kids Omarchy daemon");
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption dev("dev", "Run unprivileged for development.");
    QCommandLineOption devKid("dev-kid", "In --dev, treat your own account as this kid.", "user");
    QCommandLineOption settings("settings", "Parent settings file.", "path", "/etc/kidsomarchy/settings.json");
    QCommandLineOption models("models", "Model catalog.", "path", "/usr/share/kidsomarchy/models.json");
    QCommandLineOption socket("socket", "Socket to listen on.", "path", "/run/kidsomarchy/kidsd.sock");
    QCommandLineOption state("state", "State directory.", "path", "/var/lib/kidsomarchy");
    QCommandLineOption keyFile("key-file", "File holding the Anthropic API key.", "path");
    QCommandLineOption apiBase("api-base", "API base URL (tests point this at a fake).", "url", "https://api.anthropic.com");
    QCommandLineOption maxTokens("max-tokens", "In --dev, lower max_tokens to test cut-off replies.", "n");
    QCommandLineOption logApi("log-api", "In --dev, log each response's stop_reason and usage.");
    cli.addOptions({dev, devKid, settings, models, socket, state, keyFile, apiBase, maxTokens, logApi});
    cli.process(app);

    ServerConfig config;
    config.settingsPath = cli.value(settings);
    config.modelsPath = cli.value(models);
    config.socketPath = cli.value(socket);
    config.stateDir = cli.value(state);
    config.apiBase = cli.value(apiBase);

    if (cli.isSet(dev)) {
        const auto runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (!cli.isSet(socket)) config.socketPath = runtime + "/kidsomarchy-dev.sock";
        if (!cli.isSet(state)) config.stateDir = "dev-state";
        if (cli.isSet(maxTokens)) config.maxTokens = qBound(256, cli.value(maxTokens).toInt(), 16000);
        config.logApi = cli.isSet(logApi);
        if (cli.isSet(devKid)) {
            config.devUid = getuid();
            config.devKid = cli.value(devKid);
        }
    } else if (cli.isSet(devKid)) {
        qCritical("kidsd: --dev-kid only works with --dev");
        return 2;
    }

    // systemd's ImportCredential puts the key in $CREDENTIALS_DIRECTORY, a
    // directory only this service can read. No key: Workshop stays off.
    auto keyPath = cli.value(keyFile);
    if (keyPath.isEmpty() && !qEnvironmentVariableIsEmpty("CREDENTIALS_DIRECTORY"))
        keyPath = qEnvironmentVariable("CREDENTIALS_DIRECTORY") + "/kidsomarchy.anthropic-key";
    if (!keyPath.isEmpty()) {
        QFile file(keyPath);
        if (file.open(QIODevice::ReadOnly)) config.apiKey = QString::fromUtf8(file.readAll()).trimmed();
        else if (cli.isSet(keyFile)) qWarning().noquote() << "kidsd: cannot read key file" << keyPath << "- Workshop stays off";
    }

    Server server(config);
    QString error;
    if (!server.start(&error)) {
        qCritical().noquote() << "kidsd:" << error;
        return 1;
    }
    qInfo().noquote() << "kidsd: listening on" << config.socketPath;
    return app.exec();
}
