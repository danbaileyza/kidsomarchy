#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

struct ModelInfo;
struct WorkshopSettings;

// One kid's conversation about one Workshop project.
//
// The daemon owns the whole conversation: the system prompt, the tools, the
// model and the history. The Workshop app only sends what the kid typed and
// the results of tool calls the daemon handed it. So a kid's process can't
// forge earlier turns or slip in instructions of its own, and history is
// only ever appended to, never edited.
class WorkshopSession {
public:
    enum class Outcome { Reply, ToolCalls, Continue, Refused, ContextFull, Error };

    struct Result {
        Outcome outcome = Outcome::Error;
        QString text;          // what to show or read to the kid
        QJsonArray toolCalls;  // {id, name, input} for the Workshop app to run
        QStringList flagReasons; // each time the model asked to tell a grown-up
        QString error;
    };

    WorkshopSession(QString kidName, int age);

    static constexpr int maxKidText = 2000;
    static constexpr int maxToolResultChars = 100000;
    static QStringList clientToolNames();

    bool awaitingToolResults() const { return !m_pendingClient.isEmpty(); }

    // Everything a kid action can change, so a failed action can be undone
    // and the project stays usable (and its tool calls retryable).
    struct State {
        QJsonArray messages;
        QSet<QString> pendingClient;
        QJsonArray daemonResults;
    };
    State state() const { return {m_messages, m_pendingClient, m_daemonResults}; }
    void restore(const State &s) {
        m_messages = s.messages;
        m_pendingClient = s.pendingClient;
        m_daemonResults = s.daemonResults;
    }

    // A new message from the kid. Refused while tool calls are outstanding,
    // because the API needs their results before the next user text.
    bool addKidText(const QString &text, QString *error);

    // Results for exactly the tool calls the daemon issued: no missing ids,
    // no extra ids, no repeats.
    bool addToolResults(const QJsonArray &results, QString *error);

    // The Messages API request body for the next turn, and the beta headers
    // it needs.
    QJsonObject buildRequest(const WorkshopSettings &settings, const ModelInfo &model) const;
    QStringList betas(const WorkshopSettings &settings, const ModelInfo &model) const;

    // Takes the API's response, appends it to history, and says what happens
    // next. `Continue` means the daemon must send another request right away
    // (it answered its own tool call, or the reply was cut off).
    Result applyResponse(const QJsonObject &response);

    QJsonArray messages() const { return m_messages; }
    qsizetype historyChars() const;
    QString systemPrompt() const;

    static QJsonArray tools();

private:
    QString m_kidName;
    int m_age;
public:
    int maxTokens = 16000; // lowered only by kidsd --dev --max-tokens
private:
    QJsonArray m_messages;
    QSet<QString> m_pendingClient;
    QJsonArray m_daemonResults; // results for the daemon's own tools, sent with the client's
};
