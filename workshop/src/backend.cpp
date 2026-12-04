#include "backend.h"

#include "preview.h"
#include "projectfiles.h"

#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QUrl>

#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>

namespace {

// kidsd refuses a batch of tool results over 100K characters, so one large
// file read mustn't take the whole batch.
constexpr qsizetype kMaxReadChars = 60000;

} // namespace

qint64 Backend::serviceUid() {
    const struct passwd *pw = getpwnam("kidsd");
    return pw ? qint64(pw->pw_uid) : -1;
}

Backend::Backend(QString socketPath, qint64 serverUid, QString workshopRoot, PreviewGuard *guard, QObject *parent)
    : QObject(parent), m_socketPath(std::move(socketPath)), m_serverUid(serverUid), m_root(std::move(workshopRoot)),
      m_guard(guard) {
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        // Only the kidsd account may answer; a kid can't stand in a server
        // of their own.
        struct ucred cred {};
        socklen_t len = sizeof(cred);
        if (m_serverUid < 0 || getsockopt(int(m_socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0
            || qint64(cred.uid) != m_serverUid) {
            m_status = "untrusted";
            m_socket.abort();
            emit changed();
            return;
        }
        send({{"op", "hello"}}, [this](const QJsonObject &r) {
            if (!r.value("ok").toBool()) {
                m_status = r.value("error").toString() == "not_a_kid" ? "not_a_kid" : "error";
            } else {
                m_kidName = r.value("name").toString();
                m_age = r.value("age").toInt();
                applyAvailability(r.value("workshop").toObject());
            }
            emit changed();
        });
    });
    // Opening hours and the budget change while the app is open, so ask
    // again every minute; the status then says "closed" before the kid types.
    m_recheck.setInterval(60 * 1000);
    connect(&m_recheck, &QTimer::timeout, this, [this] {
        if (m_busy || m_socket.state() != QLocalSocket::ConnectedState || m_status == "untrusted") return;
        send({{"op", "hello"}}, [this](const QJsonObject &r) {
            if (!r.value("ok").toBool() || m_busy) return;
            applyAvailability(r.value("workshop").toObject());
            emit changed();
        });
    });
    m_recheck.start();
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this] {
        if (m_status == "not_a_kid" || m_status == "untrusted") return;
        m_status = "no_daemon";
        m_busy = false;
        emit changed();
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        while (m_socket.canReadLine()) onReply(QJsonDocument::fromJson(m_socket.readLine()).object());
    });
    loadProjects();
    refresh();
}

void Backend::applyAvailability(const QJsonObject &ws) {
    const double budget = ws.value("daily_budget_usd").toDouble();
    m_energy = budget > 0 ? qBound(0.0, 1.0 - ws.value("spent_today_usd").toDouble() / budget, 1.0) : 0;
    m_opens = ws.value("opens").toString();
    const auto blocked = ws.value("blocked").toString();
    m_status = !ws.value("enabled").toBool() || blocked == "disabled" ? "disabled"
             : blocked == "outside_hours" ? "closed"
             : blocked == "over_budget" ? "used_up"
             : blocked == "not_configured" ? "not_configured"
             : "ready";
}

void Backend::refresh() {
    m_socket.abort();
    m_pending.clear();
    m_status = "loading";
    emit changed();
    m_socket.connectToServer(m_socketPath);
}

void Backend::send(QJsonObject message, std::function<void(const QJsonObject &)> done) {
    const int id = m_nextId++;
    message.insert("id", id);
    m_pending.insert(id, std::move(done));
    m_socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void Backend::onReply(const QJsonObject &reply) {
    const int id = reply.value("id").toInt();
    auto done = m_pending.take(id);
    if (done) done(reply);
}

void Backend::loadProjects() {
    QStringList names;
    for (const auto &info : QDir(m_root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time)) {
        if (info.isSymLink() || !ProjectFiles::validProject(info.fileName())) continue;
        names << info.fileName();
    }
    m_projects = names;
}

void Backend::newProject(const QString &requested) {
    QString name = requested.trimmed().toLower().replace(' ', '-');
    if (name.isEmpty() || !ProjectFiles::validProject(name)) {
        int n = 1;
        do name = QStringLiteral("project-%1").arg(n++);
        while (QFileInfo::exists(m_root + "/" + name));
    }
    ProjectFiles files(m_root, name); // creates the folder
    loadProjects();
    openProject(name);
}

void Backend::openProject(const QString &name) {
    if (!ProjectFiles::validProject(name) || m_busy) return;
    m_project = name;
    m_messages.clear();
    // A failed batch belongs to the project it came from; if the kid comes
    // back and types, kidsd closes those tool calls itself.
    m_retryResults = {};
    m_guard->setProject(name);
    ProjectFiles files(m_root, name);
    QString error;
    const auto list = files.list(&error);
    const bool hasIndex = std::any_of(list.cbegin(), list.cend(), [](const QString &f) { return f.startsWith("index.html ("); });
    setPreview(hasIndex ? QStringLiteral("index.html") : QString());
    emit changed();
}

void Backend::freshChat() {
    if (m_project.isEmpty() || m_busy) return;
    m_busy = true;
    emit changed();
    const auto project = m_project;
    send({{"op", "workshop.reset"}, {"project", project}}, [this, project](const QJsonObject &r) {
        m_busy = false;
        if (project != m_project) return emit changed();
        if (!r.value("ok").toBool()) {
            addMessage("note", tr("Workshop is still busy. Try again in a moment."));
            return emit changed();
        }
        m_retryResults = {};
        m_messages.clear();
        addMessage("note", tr("Fresh chat! Your files are still here."));
    });
}

void Backend::addMessage(const QString &role, const QString &text) {
    if (text.trimmed().isEmpty()) return;
    m_messages << QVariantMap{{"role", role}, {"text", text}};
    emit changed();
}

void Backend::say(const QString &text) {
    if (m_project.isEmpty() || m_busy || text.trimmed().isEmpty()) return;
    addMessage("kid", text.trimmed());
    m_retryResults = {}; // kidsd closes the unsent tool calls before this message
    m_busy = true;
    emit changed();
    const auto project = m_project;
    send({{"op", "workshop.say"}, {"project", project}, {"text", text.trimmed()}},
         [this, project](const QJsonObject &r) { handleWorkshop(r, project, {}); });
}

void Backend::retry() {
    if (m_busy || m_retryResults.isEmpty()) return;
    const auto results = m_retryResults;
    m_retryResults = {};
    m_busy = true;
    emit changed();
    sendResults(results);
}

void Backend::sendResults(const QJsonArray &results) {
    const auto project = m_project;
    send({{"op", "workshop.tool_results"}, {"project", project}, {"results", results}},
         [this, project, results](const QJsonObject &next) { handleWorkshop(next, project, results); });
}

void Backend::handleWorkshop(const QJsonObject &r, const QString &project, const QJsonArray &sent) {
    const double budget = r.value("daily_budget_usd").toDouble();
    if (budget > 0) m_energy = qBound(0.0, 1.0 - r.value("spent_today_usd").toDouble() / budget, 1.0);
    // Projects can't be switched while busy, but be sure a late reply never
    // lands in another project's chat or files.
    if (project != m_project) {
        m_busy = false;
        return emit changed();
    }

    if (!r.value("ok").toBool()) {
        m_busy = false;
        const auto code = r.value("error").toString();
        const auto text = r.value("text").toString();
        addMessage("note", text.isEmpty() ? tr("Something went wrong. Try again in a minute.") : text);
        if (code == "over_budget") m_energy = 0;
        // kidsd put the conversation back to just before these results, so
        // the same batch can go again. Not when kidsd refused the batch
        // itself, or no longer has the conversation.
        if (!sent.isEmpty() && code != "bad_request" && code != "reset" && code != "project_full") m_retryResults = sent;
        emit changed();
        return;
    }
    const auto reply = withoutBold(r.value("text").toString());
    addMessage("workshop", reply);
    if (!reply.trimmed().isEmpty()) emit replied(reply);

    if (r.value("outcome").toString() != "tool_calls") {
        m_busy = false;
        emit changed();
        return;
    }

    // Run every tool call, then send all the results back in one go.
    QJsonArray results;
    qsizetype budgetChars = 90000;
    QString show;
    for (const auto &value : r.value("tool_calls").toArray()) {
        auto result = runTool(m_root, m_project, value.toObject(), &show);
        auto content = result.value("content").toString();
        if (content.size() > budgetChars) {
            content = content.left(qMax<qsizetype>(0, budgetChars)) + "\n(cut short: too much at once)";
            result.insert("content", content);
        }
        budgetChars -= content.size();
        results.append(result);
    }
    if (!show.isEmpty()) setPreview(show);
    else if (!m_previewUrl.isEmpty()) setPreview(QUrl(m_previewUrl).path().mid(1)); // reload after edits

    sendResults(results);
}

QString Backend::withoutBold(QString text) {
    // The chat shows plain text. The prompt asks for no Markdown, but bold
    // still slips through sometimes. Only markers hugging words go
    // ("**Star Catcher**"), so code like "score ** 2" is left alone.
    static const QRegularExpression bold(QStringLiteral("\\*\\*(?=\\S)([^*\\n]*?\\S)\\*\\*"));
    return text.replace(bold, QStringLiteral("\\1"));
}

QJsonObject Backend::runTool(const QString &root, const QString &project, const QJsonObject &call, QString *showPath) {
    const auto id = call.value("id").toString();
    const auto name = call.value("name").toString();
    const auto input = call.value("input").toObject();
    const auto path = input.value("path").toString();
    auto result = [&id](const QString &text, bool isError = false) {
        return QJsonObject{{"tool_use_id", id}, {"content", text}, {"is_error", isError}};
    };

    ProjectFiles files(root, project);
    if (!files.isOpen()) return result(files.error(), true);
    QString error;
    if (name == "write_file") {
        if (!files.write(path, input.value("content").toString().toUtf8(), &error)) return result(error, true);
        return result(QStringLiteral("Saved %1.").arg(path));
    }
    if (name == "read_file") {
        QByteArray data;
        if (!files.read(path, kMaxReadChars, &data, &error)) return result(error, true);
        return result(QString::fromUtf8(data));
    }
    if (name == "list_files") {
        const auto list = files.list(&error);
        if (!error.isEmpty()) return result(error, true);
        return result(list.isEmpty() ? QStringLiteral("(the project is empty)") : list.join('\n'));
    }
    if (name == "show_preview") {
        QString why;
        if (!ProjectFiles::validPath(path, &why)) return result(why, true);
        QByteArray unused;
        if (!files.read(path, ProjectFiles::maxFileBytes, &unused, &error)) return result(error, true);
        *showPath = path;
        return result(QStringLiteral("Showing %1 in the preview.").arg(path));
    }
    return result(QStringLiteral("Workshop has no tool called '%1'.").arg(name), true);
}

void Backend::setPreview(const QString &path) {
    // A changing fragment makes the view reload the page after edits.
    m_previewUrl = path.isEmpty() ? QString()
                                  : QStringLiteral("%1://%2/%3#%4").arg(PreviewGuard::scheme, m_project, path).arg(++m_previewToken);
    emit previewChanged();
}

bool Backend::allowNavigation(const QUrl &url) const {
    return PreviewGuard::allowNavigation(url, m_project);
}

bool Backend::saveWindow(QObject *window, const QString &path) const {
    auto *quick = qobject_cast<QQuickWindow *>(window);
    return quick && quick->grabWindow().save(path);
}

QString Backend::lockdownScript() const {
    return QString::fromUtf8(kPreviewLockdownScript);
}
