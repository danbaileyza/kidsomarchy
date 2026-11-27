#pragma once

#include "anthropic.h"
#include "ledger.h"
#include "models.h"
#include "settings.h"
#include "workshop.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <memory>

class QLocalSocket;

struct ServerConfig {
    QString settingsPath;
    QString modelsPath;
    QString socketPath;
    QString stateDir;
    QString apiKey;  // empty: Workshop reports it isn't set up
    QString apiBase = QStringLiteral("https://api.anthropic.com");
    qint64 devUid = -1;
    QString devKid;
    int maxTokens = 16000;
    bool logApi = false; // --dev only: log stop_reason and usage of each response
};

// kidsd: answers kids' apps on a local socket. It knows who each caller is
// from the kernel, applies the parent's settings for that kid, keeps
// Workshop's conversations and spending, and is the only thing holding the
// API key.
class Server : public QObject {
    Q_OBJECT
public:
    explicit Server(ServerConfig config, QObject *parent = nullptr);
    bool start(QString *error);

private:
    using Respond = std::function<void(const QJsonObject &)>;

    void onConnection();
    void handle(QLocalSocket *socket, const QString &kid, const QJsonObject &request);
    bool reloadSettings(QString *error);

    QJsonObject hello(const QString &kid) const;
    QJsonObject shelf(const QString &kid) const;
    void workshopTurn(const QString &kid, const QJsonObject &request, Respond respond);
    void runWorkshop(const QString &kid, const QString &key, int round, Respond respond);
    QString workshopBlocked(const QString &kid) const;

    void transcript(const QString &kid, const QString &project, const QString &role, const QString &text,
                    const QString &flag = {});

    ServerConfig m_config;
    ModelCatalog m_models;
    Settings m_settings;
    mutable Ledger m_ledger; // spentToday() rolls the day over
    QLocalServer m_server;
    QFileSystemWatcher m_watcher;
    std::unique_ptr<AnthropicClient> m_client;
    QHash<QString, std::shared_ptr<WorkshopSession>> m_sessions; // "<kid>/<project>"
    QSet<QString> m_busy; // kids with a Workshop request in flight
};
