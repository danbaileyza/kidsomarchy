#include "home.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QStandardPaths>
#include <QVariantMap>

#include "browserpolicy.h"
#include "models.h"
#include "screentime.h"
#include "settings.h"

#include <pwd.h>
#include <sys/socket.h>

qint64 Home::serviceUid() {
    const struct passwd *pw = getpwnam("kidsd");
    return pw ? qint64(pw->pw_uid) : -1;
}

Home::Home(QString socketPath, qint64 serverUid, Paths paths, QString user, QObject *parent)
    : QObject(parent), m_socketPath(std::move(socketPath)), m_serverUid(serverUid), m_paths(std::move(paths)),
      m_user(std::move(user)) {
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        // Only the kidsd account may answer.
        struct ucred cred {};
        socklen_t len = sizeof(cred);
        if (m_serverUid < 0 || getsockopt(int(m_socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0
            || qint64(cred.uid) != m_serverUid) {
            m_status = "untrusted";
            m_socket.abort();
            emit changed();
            return;
        }
        m_socket.write(QJsonDocument(QJsonObject{{"op", "hello"}, {"id", 1}}).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this] {
        if (m_status == "untrusted" || m_status == "not_a_kid") return;
        m_status = "no_daemon";
        emit changed();
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        while (m_socket.canReadLine()) {
            const auto r = QJsonDocument::fromJson(m_socket.readLine()).object();
            if (!r.value("ok").toBool()) {
                m_status = r.value("error").toString() == "not_a_kid" ? "not_a_kid" : "no_daemon";
                emit changed();
                if (m_status == "not_a_kid") emit notAKid();
                continue;
            }
            m_kidName = r.value("name").toString();
            m_age = r.value("age").toInt();
            const auto ws = r.value("workshop").toObject();
            const auto blocked = ws.value("blocked").toString();
            m_opens = ws.value("opens").toString();
            m_workshop = !ws.value("enabled").toBool() || blocked == "disabled" ? "off"
                       : blocked == "not_configured" ? "not_ready"
                       : blocked == "outside_hours" ? "closed"
                       : blocked == "over_budget" ? "used_up"
                       : "open";
            m_status = "ready";
            loadSites();
            emit changed();
        }
    });
    // Workshop's hours and budget change during the day.
    m_recheck.setInterval(60 * 1000);
    connect(&m_recheck, &QTimer::timeout, this, &Home::hello);
    m_recheck.start();
    // Once the event loop runs, so whoever is listening for the first
    // answer (autostart deciding whether to close) hears it.
    QTimer::singleShot(0, this, &Home::hello);
}

void Home::hello() {
    if (m_status == "not_a_kid" || m_status == "untrusted") return;
    m_socket.abort();
    m_socket.connectToServer(m_socketPath);
}

void Home::loadSites() {
    // Read fresh each time, so sites the parent adds show up within a minute.
    ModelCatalog models;
    Settings settings;
    BrowserPolicy policy;
    QVariantList sites;
    const bool ok = models.load(m_paths.models) && settings.load(m_paths.settings, models) && settings.kid(m_user);
    if (ok && policy.load(m_paths.browser)) {
        for (const auto &site : policy.sitesFor(settings.browserFor(m_user)))
            sites << QVariantMap{{"host", site.host}, {"name", site.name}, {"emoji", site.emoji}};
    }
    m_sites = sites;
    // Screen time left, from the file kidstime keeps (read-only here).
    m_minutesLeft = -1;
    if (ok) {
        const int limit = settings.timeFor(m_user).minutesFor(QDate::currentDate());
        if (limit > 0) {
            TimeLedger ledger(m_paths.time);
            if (ledger.load())
                m_minutesLeft = int(qMax<qint64>(0, (ledger.remainingSeconds(m_user, limit) + 59) / 60));
        }
    }
    if (ok) {
        const auto desktop = settings.desktopFor(m_user);
        loadGames(desktop.games, desktop.gamesSet);
    } else {
        loadGames({}, true);
    }
}

void Home::loadGames(const QStringList &allowed, bool restricted) {
    QVariantList games;
    m_gameCommands.clear();
    QFile file(m_paths.games);
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &v : QJsonDocument::fromJson(file.readAll()).object().value("games").toArray()) {
            const auto g = v.toObject();
            const auto id = g.value("id").toString();
            const auto command = g.value("command").toString();
            if (id.isEmpty() || (restricted && !allowed.contains(id))) continue;
            // Only programs that are installed, found by name on the system's
            // own path, never a path from the file.
            if (command.contains('/') || QStandardPaths::findExecutable(command, {"/usr/bin"}).isEmpty()) continue;
            m_gameCommands.insert(id, command);
            games << QVariantMap{{"id", id}, {"name", g.value("name").toString(id)},
                                 {"emoji", g.value("emoji").toString(QStringLiteral("🎮"))},
                                 {"note", g.value("note").toString()}};
        }
    }
    m_games = games;
}

void Home::openGame(const QString &id) {
    const auto command = m_gameCommands.value(id);
    if (command.isEmpty()) return;
    // Through uwsm, as Omarchy starts apps, so each game gets its own place
    // in the session.
    QProcess::startDetached("uwsm-app", {"--", "/usr/bin/" + command});
}

void Home::openSite(const QString &host) {
    for (const auto &v : m_sites) {
        if (v.toMap().value("host").toString() != host) continue;
        // The host came from the parent's settings and was checked there:
        // a bare site name, no scheme, path or spaces.
        QProcess::startDetached("omarchy-launch-browser", {"https://" + host});
        return;
    }
}

void Home::open(const QString &what) {
    // Fixed programs only; nothing from the kid reaches a command line.
    if (what == "tv") QProcess::startDetached("kidstv", {});
    else if (what == "workshop") QProcess::startDetached("workshop", {});
    else if (what == "browser") QProcess::startDetached("omarchy-launch-browser", {});
    else if (what == "logout") QProcess::startDetached("omarchy-system", {"logout"});
}
