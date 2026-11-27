#include "workshop.h"

#include "models.h"
#include "settings.h"

#include <QFile>
#include <QJsonDocument>

static void initCoreResources() {
    // Static libraries don't register their resources on their own.
    static const bool once = [] {
        Q_INIT_RESOURCE(core);
        return true;
    }();
    Q_UNUSED(once);
}

namespace {

const QString kFlagTool = QStringLiteral("flag_for_grown_up");

QJsonObject tool(const QString &name, const QString &description, const QJsonObject &properties,
                 const QStringList &required) {
    return QJsonObject{
        {"name", name},
        {"description", description},
        {"strict", true},
        {"input_schema", QJsonObject{{"type", "object"},
                                     {"properties", properties},
                                     {"required", QJsonArray::fromStringList(required)},
                                     {"additionalProperties", false}}},
    };
}

QJsonObject stringProp(const QString &description) {
    return QJsonObject{{"type", "string"}, {"description", description}};
}

QJsonObject userMessage(const QJsonArray &content) {
    return QJsonObject{{"role", "user"}, {"content", content}};
}

} // namespace

WorkshopSession::WorkshopSession(QString kidName, int age) : m_kidName(std::move(kidName)), m_age(age) {}

QStringList WorkshopSession::clientToolNames() {
    return {"write_file", "read_file", "list_files", "show_preview"};
}

QJsonArray WorkshopSession::tools() {
    const auto path = stringProp("A path inside the project folder, such as index.html or sprites/cat.svg");
    return QJsonArray{
        tool("write_file", "Save a file in the project folder, replacing it if it exists.",
             {{"path", path}, {"content", stringProp("The whole file's contents")}}, {"path", "content"}),
        tool("read_file", "Read a file from the project folder.", {{"path", path}}, {"path"}),
        tool("list_files", "List the files in the project folder.", {}, {}),
        tool("show_preview", "Open a page from the project in the kid's preview window.", {{"path", path}},
             {"path"}),
        tool(kFlagTool,
             "Tell the kid's grown-up about something worrying or personal the kid said. Use it only for that.",
             {{"reason", stringProp("A short, factual description for the parent")}}, {"reason"}),
    };
}

QString WorkshopSession::systemPrompt() const {
    initCoreResources();
    QFile file(QStringLiteral(":/workshop-system-prompt.md"));
    // The prompt is compiled in, so a missing one is a build fault; never
    // send a kid's message without it.
    if (!file.open(QIODevice::ReadOnly)) qFatal("workshop system prompt missing from resources");
    auto prompt = QString::fromUtf8(file.readAll());
    const auto reading = m_age <= 7
        ? QStringLiteral("%1 is an early reader and may hear your replies read aloud. Use short, simple words and at most three short sentences per reply.").arg(m_kidName)
        : QStringLiteral("Keep replies short and friendly, in simple words a %1-year-old reads easily.").arg(m_age);
    prompt.replace("{{name}}", m_kidName).replace("{{age}}", QString::number(m_age)).replace("{{reading}}", reading);
    return prompt;
}

qsizetype WorkshopSession::historyChars() const {
    return QJsonDocument(m_messages).toJson(QJsonDocument::Compact).size();
}

bool WorkshopSession::addKidText(const QString &text, QString *error) {
    const auto trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > maxKidText) {
        if (error) *error = QStringLiteral("a message must be 1 to %1 characters").arg(maxKidText);
        return false;
    }
    // Tool calls can still be open when sending their results failed and the
    // app moved on (the kid typed something new, switched projects, or the
    // app restarted). The API needs a result for every call, so close them
    // as unknown in the same message, ahead of the kid's words.
    QJsonArray content = m_daemonResults;
    auto open = m_pendingClient.values();
    open.sort();
    for (const auto &id : open)
        content.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", id}, {"is_error", true},
                                   {"content", "The result of this step was lost, so it may or may not have happened. "
                                               "Check with list_files or read_file before relying on it."}});
    content.append(QJsonObject{{"type", "text"}, {"text", trimmed}});
    m_messages.append(userMessage(content));
    m_pendingClient.clear();
    m_daemonResults = {};
    return true;
}

bool WorkshopSession::addToolResults(const QJsonArray &results, QString *error) {
    if (!awaitingToolResults()) {
        if (error) *error = "no tool calls are waiting for results";
        return false;
    }
    QSet<QString> seen;
    qsizetype chars = 0;
    QJsonArray content = m_daemonResults;
    for (const auto &value : results) {
        const auto r = value.toObject();
        const auto id = r.value("tool_use_id").toString();
        if (!m_pendingClient.contains(id) || seen.contains(id)) {
            if (error) *error = QStringLiteral("unexpected tool_use_id '%1'").arg(id);
            return false;
        }
        seen.insert(id);
        const auto text = r.value("content").toString();
        chars += text.size();
        content.append(QJsonObject{{"type", "tool_result"},
                                   {"tool_use_id", id},
                                   {"content", text},
                                   {"is_error", r.value("is_error").toBool(false)}});
    }
    if (seen != m_pendingClient) {
        if (error) *error = "results are missing for some tool calls";
        return false;
    }
    if (chars > maxToolResultChars) {
        if (error) *error = "tool results are too large";
        return false;
    }
    m_messages.append(userMessage(content));
    m_pendingClient.clear();
    m_daemonResults = {};
    return true;
}

QJsonObject WorkshopSession::buildRequest(const WorkshopSettings &settings, const ModelInfo &model) const {
    QJsonObject body{
        {"model", model.id},
        {"max_tokens", maxTokens},
        {"system", QJsonArray{QJsonObject{{"type", "text"}, {"text", systemPrompt()}}}},
        {"tools", tools()},
        {"messages", m_messages},
        // Automatic caching puts the breakpoint on the last cacheable block,
        // so each turn reads the conversation so far from cache.
        {"cache_control", QJsonObject{{"type", "ephemeral"}}},
    };
    if (!settings.effort.isEmpty()) body.insert("output_config", QJsonObject{{"effort", settings.effort}});
    if (!betas(settings, model).isEmpty()) body.insert("fallbacks", "default");
    return body;
}

QStringList WorkshopSession::betas(const WorkshopSettings &settings, const ModelInfo &model) const {
    if (settings.refusalFallback && model.fallbacks) return {"server-side-fallback-2026-07-01"};
    return {};
}

WorkshopSession::Result WorkshopSession::applyResponse(const QJsonObject &response) {
    Result result;
    const auto stop = response.value("stop_reason").toString();
    const auto content = response.value("content").toArray();

    if (stop == "refusal") {
        // A declined turn can't be continued cleanly, so start the project's
        // conversation over. The kid's files stay on disk and the model can
        // read them again.
        m_messages = {};
        m_pendingClient.clear();
        m_daemonResults = {};
        result.outcome = Outcome::Refused;
        result.text = QStringLiteral("I can't help with that one. Let's build something else!");
        return result;
    }
    if (stop == "model_context_window_exceeded") {
        // Nothing is appended; the daemon puts the conversation back as it
        // was and asks the kid to start a fresh chat.
        result.outcome = Outcome::ContextFull;
        return result;
    }
    if (stop != "end_turn" && stop != "tool_use" && stop != "max_tokens" && stop != "stop_sequence") {
        result.error = QStringLiteral("unexpected stop_reason '%1'").arg(stop);
        return result;
    }

    // Append the assistant turn exactly as returned, thinking and fallback
    // blocks included: later requests must replay it unchanged.
    m_messages.append(QJsonObject{{"role", "assistant"}, {"content", content}});

    QStringList texts;
    for (const auto &value : content) {
        const auto block = value.toObject();
        const auto type = block.value("type").toString();
        if (type == "text") {
            texts << block.value("text").toString();
        } else if (type == "tool_use") {
            const auto id = block.value("id").toString();
            const auto name = block.value("name").toString();
            const auto flagReason = name == kFlagTool ? block.value("input").toObject().value("reason").toString().trimmed() : QString();
            if (!flagReason.isEmpty()) {
                // Recorded even from a cut-off reply: a flag must never be lost.
                result.flagReasons << flagReason;
                m_daemonResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", id},
                                                   {"content", "Noted. A grown-up will see this."}});
            } else if (stop == "max_tokens") {
                // A tool call in a cut-off reply may be incomplete, so answer
                // it with an error and let the model try again, smaller.
                m_daemonResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", id}, {"is_error", true},
                                                   {"content", "Your reply was cut off before this call finished. Try again with a smaller file."}});
            } else if (name == kFlagTool) {
                m_daemonResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", id}, {"is_error", true},
                                                   {"content", "Give a short reason."}});
            } else if (clientToolNames().contains(name)) {
                m_pendingClient.insert(id);
                result.toolCalls.append(QJsonObject{{"id", id}, {"name", name}, {"input", block.value("input")}});
            } else {
                m_daemonResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", id}, {"is_error", true},
                                                   {"content", "There is no tool with that name."}});
            }
        }
    }
    result.text = texts.join("\n\n").trimmed();

    if (!m_pendingClient.isEmpty()) {
        result.outcome = Outcome::ToolCalls;
        return result;
    }
    if (!m_daemonResults.isEmpty()) {
        m_messages.append(userMessage(m_daemonResults));
        m_daemonResults = {};
        result.outcome = Outcome::Continue;
        return result;
    }
    if (stop == "max_tokens") {
        m_messages.append(userMessage({QJsonObject{{"type", "text"}, {"text", "(Your last reply was cut off. Carry on, in smaller steps.)"}}}));
        result.outcome = Outcome::Continue;
        return result;
    }
    result.outcome = Outcome::Reply;
    return result;
}
