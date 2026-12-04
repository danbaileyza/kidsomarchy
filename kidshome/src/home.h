#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QTimer>

// Kids Home: what a kid sees when they log in. Asks kidsd who the kid is and
// whether Workshop is open, and starts the kid's apps. Holds no state of its
// own and sends kidsd nothing but "hello".
class Home : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed) // loading | ready | not_a_kid | no_daemon | untrusted
    Q_PROPERTY(QString kidName READ kidName NOTIFY changed)
    Q_PROPERTY(int age READ age NOTIFY changed)
    Q_PROPERTY(QString workshop READ workshop NOTIFY changed) // open | closed | used_up | not_ready | off
    Q_PROPERTY(QString opens READ opens NOTIFY changed)

public:
    Home(QString socketPath, qint64 serverUid, QObject *parent = nullptr);

    static qint64 serviceUid();

    QString status() const { return m_status; }
    QString kidName() const { return m_kidName; }
    int age() const { return m_age; }
    QString workshop() const { return m_workshop; }
    QString opens() const { return m_opens; }

    // One of: tv, workshop, browser, logout. Anything else is ignored.
    Q_INVOKABLE void open(const QString &what);

signals:
    void changed();
    void notAKid(); // the parent's own account: autostart closes quietly

private:
    void hello();

    QString m_socketPath;
    qint64 m_serverUid;
    QLocalSocket m_socket;
    QTimer m_recheck;
    QString m_status = "loading";
    QString m_kidName;
    int m_age = 0;
    QString m_workshop = "off";
    QString m_opens;
};
