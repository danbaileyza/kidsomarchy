#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QTimer>
#include <QVariantList>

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
    // [{host, name, emoji}]: the websites this kid can open from Home.
    Q_PROPERTY(QVariantList sites READ sites NOTIFY changed)

public:
    // Where the parent's settings and Kids Omarchy's data live. Both are
    // readable by every account; the kid is whoever is running Home.
    struct Paths {
        QString settings = QStringLiteral("/etc/kidsomarchy/settings.json");
        QString models = QStringLiteral("/usr/share/kidsomarchy/models.json");
        QString browser = QStringLiteral("/usr/share/kidsomarchy/browser-policy.json");
    };

    Home(QString socketPath, qint64 serverUid, Paths paths, QString user, QObject *parent = nullptr);

    static qint64 serviceUid();

    QString status() const { return m_status; }
    QString kidName() const { return m_kidName; }
    int age() const { return m_age; }
    QString workshop() const { return m_workshop; }
    QString opens() const { return m_opens; }
    QVariantList sites() const { return m_sites; }

    // One of: tv, workshop, browser, logout. Anything else is ignored.
    Q_INVOKABLE void open(const QString &what);
    // Opens a website in the browser, only if it's one of this kid's sites.
    Q_INVOKABLE void openSite(const QString &host);

signals:
    void changed();
    void notAKid(); // the parent's own account: autostart closes quietly

private:
    void hello();
    void loadSites();

    QString m_socketPath;
    qint64 m_serverUid;
    QLocalSocket m_socket;
    QTimer m_recheck;
    QString m_status = "loading";
    QString m_kidName;
    int m_age = 0;
    QString m_workshop = "off";
    QString m_opens;
    Paths m_paths;
    QString m_user;
    QVariantList m_sites;
};
