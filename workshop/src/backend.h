#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <functional>

class PreviewGuard;

// Workshop's side of the conversation. kidsd holds the conversation and the
// API key; this sends what the kid typed, runs the file tools the model asks
// for (as the kid, inside ~/Workshop/<project>), and sends back the results.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString kidName READ kidName NOTIFY changed)
    Q_PROPERTY(int age READ age NOTIFY changed)
    Q_PROPERTY(QStringList projects READ projects NOTIFY changed)
    Q_PROPERTY(QString project READ project NOTIFY changed)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString previewUrl READ previewUrl NOTIFY previewChanged)
    Q_PROPERTY(double energy READ energy NOTIFY changed) // share of today's budget left, 0..1
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY changed)
    Q_PROPERTY(QString opens READ opens NOTIFY changed) // when Workshop opens each day, HH:mm

public:
    Backend(QString socketPath, qint64 serverUid, QString workshopRoot, PreviewGuard *guard, QObject *parent = nullptr);

    static qint64 serviceUid();

    // loading | ready | closed | used_up | disabled | not_configured | no_daemon | not_a_kid | untrusted | error
    QString status() const { return m_status; }
    QString kidName() const { return m_kidName; }
    int age() const { return m_age; }
    QStringList projects() const { return m_projects; }
    QString project() const { return m_project; }
    QVariantList messages() const { return m_messages; }
    bool busy() const { return m_busy; }
    QString previewUrl() const { return m_previewUrl; }
    double energy() const { return m_energy; }
    QString opens() const { return m_opens; }
    bool canRetry() const { return !m_retryResults.isEmpty(); }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void newProject(const QString &name = {});
    Q_INVOKABLE void openProject(const QString &name);
    Q_INVOKABLE void say(const QString &text);
    Q_INVOKABLE void freshChat();
    // Sends the last batch of tool results again, after sending it failed.
    // The tools aren't run twice: the files are already written.
    Q_INVOKABLE void retry();
    Q_INVOKABLE bool allowNavigation(const QUrl &url) const;
    Q_INVOKABLE QString lockdownScript() const;
    Q_INVOKABLE bool saveWindow(QObject *window, const QString &path) const; // development checks

    // Drops Markdown bold markers around words. Public for tests.
    static QString withoutBold(QString text);

    // Runs one tool call from the model. Public for tests.
    static QJsonObject runTool(const QString &workshopRoot, const QString &project, const QJsonObject &call,
                               QString *showPath);

signals:
    void changed();
    void previewChanged();
    // Workshop said something new (for reading aloud).
    void replied(const QString &text);

private:
    void send(QJsonObject message, std::function<void(const QJsonObject &)> done);
    void onReply(const QJsonObject &reply);
    void handleWorkshop(const QJsonObject &reply, const QString &project, const QJsonArray &sent);
    void sendResults(const QJsonArray &results);
    void addMessage(const QString &role, const QString &text);
    void loadProjects();
    void applyAvailability(const QJsonObject &workshop);
    void setPreview(const QString &path);

    QString m_socketPath;
    qint64 m_serverUid;
    QString m_root;
    PreviewGuard *m_guard;
    QLocalSocket m_socket;
    int m_nextId = 1;
    QHash<int, std::function<void(const QJsonObject &)>> m_pending;

    QString m_status = "loading";
    QString m_kidName;
    int m_age = 0;
    QStringList m_projects;
    QString m_project;
    QVariantList m_messages;
    bool m_busy = false;
    QString m_previewUrl;
    int m_previewToken = 0;
    double m_energy = 1;
    QJsonArray m_retryResults; // for m_project
    QString m_opens;
    QTimer m_recheck;
};
