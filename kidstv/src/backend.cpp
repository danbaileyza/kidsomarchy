#include "backend.h"

#include "guard.h"

#include <QFile>
#include <QImage>
#include <QQuickWindow>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <pwd.h>
#include <sys/socket.h>

qint64 Backend::serviceUid() {
    const struct passwd *pw = getpwnam("kidsd");
    return pw ? qint64(pw->pw_uid) : -1;
}

Backend::Backend(QString socketPath, qint64 serverUid, Guard *guard, QObject *parent)
    : QObject(parent), m_socketPath(std::move(socketPath)), m_serverUid(serverUid), m_guard(guard) {
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        // Whoever owns the socket file, only the kidsd account may answer,
        // so a kid can't stand in a server of their own.
        struct ucred cred {};
        socklen_t len = sizeof(cred);
        if (m_serverUid < 0 || getsockopt(int(m_socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0
            || qint64(cred.uid) != m_serverUid) {
            m_status = "untrusted";
            m_socket.abort();
            emit changed();
            return;
        }
        request({{"op", "hello"}});
        request({{"op", "tv.shelf"}});
    });
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this] {
        if (m_status == "not_a_kid" || m_status == "untrusted") return;
        m_status = "no_daemon";
        emit changed();
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        while (m_socket.canReadLine()) onLine(QJsonDocument::fromJson(m_socket.readLine()).object());
    });
    refresh();
}

void Backend::refresh() {
    m_socket.abort();
    m_status = "loading";
    emit changed();
    m_socket.connectToServer(m_socketPath);
}

void Backend::request(const QJsonObject &message) {
    m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void Backend::onLine(const QJsonObject &reply) {
    if (!reply.value("ok").toBool()) {
        m_status = reply.value("error").toString() == "not_a_kid" ? "not_a_kid" : "error";
        emit changed();
        return;
    }
    if (reply.contains("kid")) {
        m_kidName = reply.value("name").toString();
    } else if (reply.contains("videos")) {
        m_videos.clear();
        QSet<QString> ids;
        for (const auto &value : reply.value("videos").toArray()) {
            const auto v = value.toObject();
            ids.insert(v.value("id").toString());
            m_videos << QVariantMap{{"id", v.value("id").toString()}, {"title", v.value("title").toString()}};
        }
        m_guard->setApproved(ids);
        m_status = "ready";
    }
    emit changed();
}

bool Backend::saveWindow(QObject *window, const QString &path) const {
    auto *quick = qobject_cast<QQuickWindow *>(window);
    return quick && quick->grabWindow().save(path);
}

QString Backend::pageOrigin() const {
    return QString::fromLatin1(Guard::pageOrigin);
}

QString Backend::playerHtml(const QString &videoId) const {
    static const QRegularExpression idPattern(QStringLiteral("\\A[A-Za-z0-9_-]{11}\\z"));
    bool approved = false;
    for (const auto &v : m_videos)
        if (v.toMap().value("id").toString() == videoId) approved = true;
    if (!approved || !idPattern.match(videoId).hasMatch()) return {};
    QFile file(QStringLiteral(":/player.html"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    m_guard->armPageLoad();
    return QString::fromUtf8(file.readAll()).replace("{{VIDEO}}", videoId)
        .replace("{{ORIGIN}}", pageOrigin().chopped(1));
}

QString Backend::blankHtml() const {
    m_guard->armPageLoad();
    return QStringLiteral("<html><body style='background:#000'></body></html>");
}
