#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QVariantList>

class Guard;

// Asks kidsd which videos this kid may watch, and builds the player page for
// one of them. The shelf comes only from the daemon, which answers from the
// parent's settings for whoever the kernel says is asking.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString kidName READ kidName NOTIFY changed)
    Q_PROPERTY(QVariantList videos READ videos NOTIFY changed)

public:
    Backend(QString socketPath, qint64 serverUid, Guard *guard, QObject *parent = nullptr);

    // The uid of the kidsd system account, or -1 if it doesn't exist.
    static qint64 serviceUid();

    QString status() const { return m_status; } // loading | ready | no_daemon | not_a_kid | untrusted | error
    QString kidName() const { return m_kidName; }
    QVariantList videos() const { return m_videos; }

    Q_INVOKABLE void refresh();
    // The player page for an approved video, or empty if it isn't approved.
    Q_INVOKABLE QString playerHtml(const QString &videoId) const;
    Q_INVOKABLE QString pageOrigin() const;
    // An empty black page, used to drop the player instantly.
    Q_INVOKABLE QString blankHtml() const;
    // Development checks only: save what the window shows (not the screen).
    Q_INVOKABLE bool saveWindow(QObject *window, const QString &path) const;

signals:
    void changed();

private:
    void request(const QJsonObject &message);
    void onLine(const QJsonObject &reply);

    QString m_socketPath;
    qint64 m_serverUid;
    Guard *m_guard;
    QLocalSocket m_socket;
    QString m_status = "loading";
    QString m_kidName;
    QVariantList m_videos;
};
