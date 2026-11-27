#include "backend.h"

#include "preview.h"
#include "projectfiles.h"

#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QQuickWindow>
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
                const auto ws = r.value("workshop").toObject();
                const double budget = ws.value("daily_budget_usd").toDouble();
                m_energy = budget > 0 ? qBound(0.0, 1.0 - ws.value("spent_today_usd").toDouble() / budget, 1.0) : 0;
                m_status = !ws.value("enabled").toBool() ? "disabled" : "ready";
            }
            emit changed();
        });
    });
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
    send({{"op", "workshop.reset"}, {"project", m_project}}, [this](const QJsonObject &) {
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
    m_busy = true;
    emit changed();
    send({{"op", "workshop.say"}, {"project", m_project}, {"text", text.trimmed()}},
         [this](const QJsonObject &r) { handleWorkshop(r); });
}

void Backend::handleWorkshop(const QJsonObject &r) {
    const double budget = r.value("daily_budget_usd").toDouble();
    if (budget > 0) m_energy = qBound(0.0, 1.0 - r.value("spent_today_usd").toDouble() / budget, 1.0);

    if (!r.value("ok").toBool()) {
        m_busy = false;
        const auto text = r.value("text").toString();
        addMessage("note", text.isEmpty() ? tr("Something went wrong. Try again in a minute.") : text);
        if (r.value("error").toString() == "over_budget") m_energy = 0;
        emit changed();
        return;
    }
    addMessage("workshop", r.value("text").toString());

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

    send({{"op", "workshop.tool_results"}, {"project", m_project}, {"results", results}},
         [this](const QJsonObject &next) { handleWorkshop(next); });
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
