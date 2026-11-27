#include "server.h"

#include "identity.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTime>

namespace {

constexpr qsizetype kMaxLine = 2 * 1024 * 1024;
constexpr int kMaxRoundsPerTurn = 8; // API calls one kid action may cause
// A project's conversation stops growing at about 150K tokens, which bounds
// what one API call can cost (about $1 on Opus 5.5 with nothing cached).
constexpr qsizetype kMaxHistoryChars = 600000;

QJsonObject error(const QString &code, const QString &kidText = {}) {
    QJsonObject o{{"ok", false}, {"error", code}};
    if (!kidText.isEmpty()) o.insert("text", kidText);
    return o;
}

bool validProject(const QString &project) {
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,39}$"));
    return pattern.match(project).hasMatch();
}

void send(QLocalSocket *socket, const QJsonObject &message) {
    socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

} // namespace

Server::Server(ServerConfig config, QObject *parent)
    : QObject(parent), m_config(std::move(config)), m_ledger(m_config.stateDir + "/ledger.json") {
    if (!m_config.apiKey.isEmpty())
        m_client = std::make_unique<AnthropicClient>(m_config.apiKey, m_config.apiBase);
}

bool Server::start(QString *errorOut) {
    if (!m_models.load(m_config.modelsPath, errorOut)) return false;
    if (!reloadSettings(errorOut)) return false;
    QDir().mkpath(m_config.stateDir + "/transcripts");

    // The parent edits settings with kidsctl, which replaces the file; watch
    // the directory too so the rename is noticed. A bad file keeps the last
    // good settings rather than taking every kid's apps down.
    m_watcher.addPath(m_config.settingsPath);
    m_watcher.addPath(QFileInfo(m_config.settingsPath).absolutePath());
    auto reload = [this] {
        QString e;
        if (!reloadSettings(&e)) qWarning().noquote() << "kidsd: keeping previous settings:" << e;
        if (!m_watcher.files().contains(m_config.settingsPath) && QFile::exists(m_config.settingsPath))
            m_watcher.addPath(m_config.settingsPath);
    };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, reload);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, reload);

    QLocalServer::removeServer(m_config.socketPath);
    // Any local account may connect; what it gets is decided per caller from
    // SO_PEERCRED, and an account that isn't a kid gets nothing.
    m_server.setSocketOptions(QLocalServer::WorldAccessOption);
    if (!m_server.listen(m_config.socketPath)) {
        if (errorOut) *errorOut = m_server.errorString();
        return false;
    }
    connect(&m_server, &QLocalServer::newConnection, this, &Server::onConnection);
    return true;
}

bool Server::reloadSettings(QString *errorOut) {
    Settings next;
    if (!next.load(m_config.settingsPath, m_models, errorOut)) return false;
    m_settings = next;
    return true;
}

void Server::onConnection() {
    while (auto *socket = m_server.nextPendingConnection()) {
        const auto uid = Identity::peerUid(socket->socketDescriptor());
        const auto kid = Identity::resolveKid(uid, m_settings, Identity::systemUserName, m_config.devUid, m_config.devKid);
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        if (kid.isEmpty()) {
            send(socket, error("not_a_kid"));
            socket->disconnectFromServer();
            continue;
        }
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, kid] {
            while (socket->canReadLine()) {
                const auto line = socket->readLine(kMaxLine);
                const auto doc = QJsonDocument::fromJson(line);
                if (!doc.isObject()) {
                    send(socket, error("bad_request"));
                    continue;
                }
                handle(socket, kid, doc.object());
            }
            if (socket->bytesAvailable() > kMaxLine) {
                send(socket, error("too_large"));
                socket->disconnectFromServer();
            }
        });
    }
}

void Server::handle(QLocalSocket *socket, const QString &kid, const QJsonObject &request) {
    const auto op = request.value("op").toString();
    const auto id = request.value("id");
    QPointer<QLocalSocket> guard(socket);
    Respond respond = [guard, id](QJsonObject reply) {
        if (!guard) return;
        if (!reply.contains("ok")) reply.insert("ok", true);
        reply.insert("id", id);
        send(guard, reply);
    };

    if (op == "hello") return respond(hello(kid));
    if (op == "tv.shelf") return respond(shelf(kid));
    if (op == "workshop.say" || op == "workshop.tool_results" || op == "workshop.reset")
        return workshopTurn(kid, request, respond);
    respond(error("unknown_op"));
}

QJsonObject Server::hello(const QString &kid) const {
    const auto *k = m_settings.kid(kid);
    if (!k) return error("not_a_kid");
    const auto ws = m_settings.workshopFor(kid);
    return QJsonObject{
        {"kid", kid},
        {"name", k->name},
        {"age", k->age},
        {"workshop", QJsonObject{{"enabled", ws.enabled},
                                 {"available", workshopBlocked(kid).isEmpty()},
                                 {"spent_today_usd", m_ledger.spentToday(kid)},
                                 {"daily_budget_usd", ws.dailyBudgetUsd},
                                 {"model", ws.model}}},
    };
}

QJsonObject Server::shelf(const QString &kid) const {
    QJsonArray videos;
    for (const auto &v : m_settings.videosFor(kid)) videos.append(QJsonObject{{"id", v.id}, {"title", v.title}});
    return QJsonObject{{"videos", videos}};
}

QString Server::workshopBlocked(const QString &kid) const {
    const auto ws = m_settings.workshopFor(kid);
    if (!ws.enabled) return QStringLiteral("disabled");
    if (!m_client) return QStringLiteral("not_configured");
    if (!ws.withinHours(QTime::currentTime())) return QStringLiteral("outside_hours");
    if (m_ledger.spentToday(kid) >= ws.dailyBudgetUsd) return QStringLiteral("over_budget");
    return {};
}

void Server::workshopTurn(const QString &kid, const QJsonObject &request, Respond respond) {
    if (!m_settings.kid(kid)) return respond(error("not_a_kid")); // removed since connecting
    const auto op = request.value("op").toString();
    const auto project = request.value("project").toString();
    if (!validProject(project)) return respond(error("bad_project"));
    const auto key = kid + "/" + project;

    // One Workshop request per kid at a time, across all their projects, so
    // parallel requests can't each pass the budget check before any is paid.
    if (op == "workshop.reset") {
        if (m_busy.contains(kid)) return respond(error("busy"));
        m_sessions.remove(key);
        return respond({});
    }
    if (m_busy.contains(kid)) return respond(error("busy", "Still working on the last one..."));

    if (const auto blocked = workshopBlocked(kid); !blocked.isEmpty()) {
        static const QHash<QString, QString> kidText{
            {"disabled", "Workshop is turned off right now."},
            {"not_configured", "Workshop isn't set up yet. Ask a grown-up."},
            {"outside_hours", "Workshop is closed right now. It opens again later!"},
            {"over_budget", "That's all the building for today. Come back tomorrow!"},
        };
        return respond(error(blocked, kidText.value(blocked)));
    }

    auto &session = m_sessions[key];
    if (!session) {
        const auto *k = m_settings.kid(kid);
        session = std::make_shared<WorkshopSession>(k->name, k->age);
        session->maxTokens = m_config.maxTokens;
    }

    if (op == "workshop.say" && session->historyChars() > kMaxHistoryChars)
        return respond(error("project_full", "This chat is very long. Start a fresh chat to keep building!"));

    QString e;
    if (op == "workshop.say") {
        const auto text = request.value("text").toString();
        if (!session->addKidText(text, &e)) return respond(error("bad_request", e));
        transcript(kid, project, "kid", text.trimmed());
    } else if (!session->addToolResults(request.value("results").toArray(), &e)) {
        return respond(error("bad_request", e));
    }
    m_busy.insert(kid);
    runWorkshop(kid, key, 0, respond);
}

void Server::runWorkshop(const QString &kid, const QString &key, int round, Respond respond) {
    const auto project = key.section('/', 1);
    auto finish = [this, kid, respond](QJsonObject reply) {
        m_busy.remove(kid);
        respond(reply);
    };
    const auto session = m_sessions.value(key);
    if (!session) return finish(error("reset"));
    if (round >= kMaxRoundsPerTurn) return finish(error("too_many_rounds", "That got complicated. Try a smaller step!"));
    if (const auto blocked = workshopBlocked(kid); blocked == "over_budget")
        return finish(error(blocked, "That's all the building for today. Come back tomorrow!"));

    const auto ws = m_settings.workshopFor(kid);
    const auto *model = m_models.find(ws.model);
    const auto body = session->buildRequest(ws, *model);
    m_client->createMessage(body, session->betas(ws, *model), [=, this](const AnthropicClient::Reply &reply) {
        if (!reply.error.isEmpty()) {
            qWarning().noquote() << "kidsd: API error for" << kid << reply.error;
            return finish(error("upstream", "Something went wrong. Try again in a minute."));
        }
        if (m_config.logApi)
            qInfo().noquote() << "kidsd: api" << reply.body.value("model").toString()
                              << reply.body.value("stop_reason").toString()
                              << QJsonDocument(reply.body.value("usage").toObject()).toJson(QJsonDocument::Compact);
        m_ledger.add(kid, m_models.cost(reply.body.value("usage").toObject(), reply.body.value("model").toString()));

        const auto result = session->applyResponse(reply.body);
        if (!result.text.isEmpty()) transcript(kid, project, "workshop", result.text);
        if (!result.flagReason.isEmpty()) {
            transcript(kid, project, "flag", result.flagReason, result.flagReason);
            qWarning().noquote() << "kidsd: flagged for a grown-up:" << kid << result.flagReason;
        }

        const auto ledgerNow = m_ledger.spentToday(kid);
        QJsonObject out{{"text", result.text}, {"spent_today_usd", ledgerNow}, {"daily_budget_usd", ws.dailyBudgetUsd}};
        switch (result.outcome) {
        case WorkshopSession::Outcome::Reply:
            out.insert("outcome", "reply");
            return finish(out);
        case WorkshopSession::Outcome::ToolCalls:
            out.insert("outcome", "tool_calls");
            out.insert("tool_calls", result.toolCalls);
            return finish(out);
        case WorkshopSession::Outcome::Refused:
            transcript(kid, project, "refused", result.text, "refused");
            out.insert("outcome", "refused");
            return finish(out);
        case WorkshopSession::Outcome::Continue:
            return runWorkshop(kid, key, round + 1, respond);
        case WorkshopSession::Outcome::Error:
            qWarning().noquote() << "kidsd:" << result.error;
            return finish(error("upstream", "Something went wrong. Try again in a minute."));
        }
    });
}

void Server::transcript(const QString &kid, const QString &project, const QString &role, const QString &text,
                        const QString &flag) {
    // One JSON line per message, per kid per day, for the parent to read.
    const auto dir = m_config.stateDir + "/transcripts/" + kid;
    QDir().mkpath(dir);
    QFile file(dir + "/" + QDate::currentDate().toString(Qt::ISODate) + ".jsonl");
    if (!file.open(QIODevice::Append)) return;
    QJsonObject line{{"time", QDateTime::currentDateTime().toString(Qt::ISODate)},
                     {"project", project}, {"role", role}, {"text", text}};
    if (!flag.isEmpty()) line.insert("flag", flag);
    file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
}
