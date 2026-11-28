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
constexpr int kMaxSessionsPerKid = 20;   // older idle projects are forgotten
constexpr int kMaxConnectionsPerUid = 8;

QJsonObject error(const QString &code, const QString &kidText = {}) {
    QJsonObject o{{"ok", false}, {"error", code}};
    if (!kidText.isEmpty()) o.insert("text", kidText);
    return o;
}

bool validProject(const QString &project) {
    // \A and \z: unlike ^ and $, they don't let a trailing newline through.
    static const QRegularExpression pattern(QStringLiteral("\\A[a-z0-9][a-z0-9-]{0,39}\\z"));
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

Server::~Server() {
    // Open sockets outlive this object's members during destruction; stop
    // them reaching back into a half-destroyed server.
    for (auto *socket : m_server.findChildren<QLocalSocket *>()) socket->disconnect(this);
    m_server.close();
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
        if (kid.isEmpty() || m_connections.value(uid) >= kMaxConnectionsPerUid) {
            send(socket, error(kid.isEmpty() ? "not_a_kid" : "too_many_connections"));
            socket->disconnectFromServer();
            continue;
        }
        ++m_connections[uid];
        connect(socket, &QObject::destroyed, this, [this, uid] {
            if (--m_connections[uid] <= 0) m_connections.remove(uid);
        });
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, kid] {
            while (socket->canReadLine()) {
                const auto line = socket->readLine(kMaxLine);
                if (!line.endsWith('\n')) {
                    // Longer than any real request: drop the connection
                    // rather than buffer it.
                    send(socket, error("too_large"));
                    socket->disconnectFromServer();
                    return;
                }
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
                                 // Why not, so the app can say so before the kid types.
                                 {"blocked", workshopBlocked(kid)},
                                 {"opens", ws.start.toString("HH:mm")},
                                 {"spent_today_usd", m_ledger.spentToday(kid)},
                                 {"daily_budget_usd", ws.dailyBudgetUsd},
                                 {"model", ws.model}}},
    };
}

QJsonObject Server::shelf(const QString &kid) const {
    if (!m_settings.kid(kid)) return error("not_a_kid");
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
        m_lastUsed.remove(key);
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

    const bool isNew = !m_sessions.contains(key);
    const auto session = sessionFor(kid, key);
    const auto before = session->state();
    auto reject = [&](const QString &code, const QString &message) {
        if (isNew) {
            m_sessions.remove(key);
            m_lastUsed.remove(key);
        }
        respond(error(code, message));
    };

    QString e;
    if (op == "workshop.say") {
        if (session->historyChars() > kMaxHistoryChars)
            return reject("project_full", "This chat is very long. Start a fresh chat to keep building!");
        const auto text = request.value("text").toString();
        if (!session->addKidText(text, &e)) return reject("bad_request", e);
        transcript(kid, project, "kid", text.trimmed());
    } else {
        const auto results = request.value("results").toArray();
        if (session->historyChars() + QJsonDocument(results).toJson(QJsonDocument::Compact).size() > kMaxHistoryChars)
            return reject("project_full", "This chat is very long. Start a fresh chat to keep building!");
        if (!session->addToolResults(results, &e)) return reject("bad_request", e);
        // The parent sees what the app sent back, briefly: what the kid's
        // computer told the model is part of the conversation too.
        QStringList summary;
        for (const auto &r : results) {
            const auto content = r.toObject().value("content").toString();
            summary << (content.size() > 300 ? content.left(300) + "..." : content);
        }
        transcript(kid, project, "tool_results", summary.join("\n---\n"));
    }
    m_busy.insert(kid);
    runWorkshop(Turn{kid, key, project, before, {}, 0}, respond);
}

std::shared_ptr<WorkshopSession> Server::sessionFor(const QString &kid, const QString &key) {
    m_lastUsed[key] = QDateTime::currentMSecsSinceEpoch();
    auto &session = m_sessions[key];
    if (session) return session;

    // Keep at most kMaxSessionsPerKid projects in memory; forget the least
    // recently used. Their files are on the kid's disk; only the chat goes.
    const auto prefix = kid + "/";
    QStringList mine;
    for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it)
        if (it.key().startsWith(prefix) && it.key() != key) mine << it.key();
    while (mine.size() >= kMaxSessionsPerKid) {
        const auto oldest = *std::min_element(mine.cbegin(), mine.cend(), [this](const QString &a, const QString &b) {
            return m_lastUsed.value(a) < m_lastUsed.value(b);
        });
        m_sessions.remove(oldest);
        m_lastUsed.remove(oldest);
        mine.removeOne(oldest);
    }

    const auto *k = m_settings.kid(kid);
    session = std::make_shared<WorkshopSession>(k->name, k->age);
    session->maxTokens = m_config.maxTokens;
    return session;
}

void Server::runWorkshop(Turn turn, Respond respond) {
    const auto session = m_sessions.value(turn.key);
    auto finish = [this, kid = turn.kid, respond](const QJsonObject &reply) {
        m_busy.remove(kid);
        respond(reply);
    };
    // Anything that stops a kid action partway puts the conversation back as
    // it was, so the project still works and the kid (or app) can retry.
    auto undo = [this, turn, session, finish](const QString &code, const QString &message) {
        if (session) session->restore(turn.before);
        finish(error(code, message));
    };

    if (!session) return finish(error("reset"));
    if (!m_settings.kid(turn.kid)) return undo("not_a_kid", {});
    if (turn.round >= kMaxRoundsPerTurn) return undo("too_many_rounds", "That got complicated. Try a smaller step!");
    // Every API call is checked, not just the first: the hours window, the
    // switch and the budget can all change while a kid action is running.
    if (const auto blocked = workshopBlocked(turn.kid); !blocked.isEmpty())
        return undo(blocked, blocked == "over_budget" ? "That's all the building for today. Come back tomorrow!"
                                                      : "Workshop is closed right now.");

    const auto ws = m_settings.workshopFor(turn.kid);
    const auto *model = m_models.find(ws.model);
    const auto body = session->buildRequest(ws, *model);
    m_client->createMessage(body, session->betas(ws, *model), [=, this](const AnthropicClient::Reply &reply) mutable {
        if (!reply.error.isEmpty()) {
            qWarning().noquote() << "kidsd: API error for" << turn.kid << reply.error;
            return undo("upstream", "Something went wrong. Try again in a minute.");
        }
        if (m_config.logApi)
            qInfo().noquote() << "kidsd: api" << reply.body.value("model").toString()
                              << reply.body.value("stop_reason").toString()
                              << QJsonDocument(reply.body.value("usage").toObject()).toJson(QJsonDocument::Compact);
        m_ledger.add(turn.kid, m_models.cost(reply.body.value("usage").toObject(), reply.body.value("model").toString()));

        const auto result = session->applyResponse(reply.body);
        for (const auto &reason : result.flagReasons) {
            transcript(turn.kid, turn.project, "flag", reason, reason);
            qWarning().noquote() << "kidsd: flagged for a grown-up:" << turn.kid << reason;
        }
        if (result.outcome == WorkshopSession::Outcome::Refused) {
            transcript(turn.kid, turn.project, "refused", result.text, "refused");
            return finish(QJsonObject{{"outcome", "refused"}, {"text", result.text},
                                      {"spent_today_usd", m_ledger.spentToday(turn.kid)}, {"daily_budget_usd", ws.dailyBudgetUsd}});
        }
        if (result.outcome == WorkshopSession::Outcome::ContextFull)
            return undo("project_full", "This chat is very long. Start a fresh chat to keep building!");
        if (result.outcome == WorkshopSession::Outcome::Error) {
            qWarning().noquote() << "kidsd:" << result.error;
            return undo("upstream", "Something went wrong. Try again in a minute.");
        }

        if (!result.text.isEmpty()) {
            transcript(turn.kid, turn.project, "workshop", result.text);
            turn.texts << result.text;
        }
        if (result.outcome == WorkshopSession::Outcome::Continue) {
            ++turn.round;
            return runWorkshop(turn, respond);
        }

        // Text from every API call in this kid action, not just the last:
        // a "talk to a grown-up" that came with a flag must reach the kid.
        QJsonObject out{{"text", turn.texts.join("\n\n")},
                        {"spent_today_usd", m_ledger.spentToday(turn.kid)}, {"daily_budget_usd", ws.dailyBudgetUsd}};
        out.insert("outcome", result.outcome == WorkshopSession::Outcome::ToolCalls ? "tool_calls" : "reply");
        if (result.outcome == WorkshopSession::Outcome::ToolCalls) out.insert("tool_calls", result.toolCalls);
        finish(out);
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
