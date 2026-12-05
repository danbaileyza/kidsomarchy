// Tests for the shared core: settings, models and prices, the spending
// ledger, identity, and the Workshop conversation. Then one end-to-end run of
// the daemon against a fake API server, so nothing reaches the real API.

#include "browserpolicy.h"
#include "identity.h"
#include "ledger.h"
#include "models.h"
#include "server.h"
#include "programs.h"
#include "setup.h"
#include "settings.h"
#include "workshop.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <fcntl.h>
#include <pwd.h>
#include <sys/file.h>
#include <unistd.h>

namespace {

QJsonObject parse(const char *json) { return QJsonDocument::fromJson(json).object(); }

ModelCatalog catalog() {
    ModelCatalog m;
    QString error;
    if (!m.load(QStringLiteral(SOURCE_ROOT "/data/models.json"), &error)) qFatal("%s", qPrintable(error));
    return m;
}

const char *kSettings = R"({
  "kids": [
    {"user": "jamie", "name": "Jamie", "age": 7},
    {"user": "sam", "name": "Sam", "age": 9, "workshop": {"model": "claude-sonnet-5-5", "daily_budget_usd": 2}}
  ],
  "workshop": {"enabled": true, "daily_budget_usd": 1},
  "tv": {"videos": [
    {"id": "aqz-KE-bpKQ", "title": "Bunny"},
    {"id": "abcdefghijk", "title": "Only Sam", "kids": ["sam"]}
  ]}
})";

// A tiny HTTP server standing in for the Messages API. It records each
// request and answers with the next canned response.
class FakeApi : public QObject {
public:
    QTcpServer server;
    QList<QJsonObject> responses;
    QList<QJsonObject> requests;
    QList<QByteArray> betaHeaders;

    FakeApi() {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            auto *s = server.nextPendingConnection();
            auto buffer = std::make_shared<QByteArray>();
            connect(s, &QTcpSocket::readyRead, this, [this, s, buffer] {
                buffer->append(s->readAll());
                const auto headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) return;
                const auto headers = buffer->left(headerEnd);
                qsizetype length = 0;
                QByteArray beta;
                for (const auto &line : headers.split('\n')) {
                    const auto lower = line.toLower();
                    if (lower.startsWith("content-length:")) length = line.mid(15).trimmed().toLongLong();
                    if (lower.startsWith("anthropic-beta:")) beta = line.mid(15).trimmed();
                }
                if (buffer->size() < headerEnd + 4 + length) return;
                requests << QJsonDocument::fromJson(buffer->mid(headerEnd + 4, length)).object();
                betaHeaders << beta;
                auto next = responses.isEmpty() ? QJsonObject{} : responses.takeFirst();
                const int status = next.value("__status").toInt(200);
                next.remove("__status");
                const auto body = QJsonDocument(next).toJson();
                s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                         + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                s->disconnectFromHost();
            });
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
};

} // namespace

class CoreTests : public QObject {
    Q_OBJECT

private slots:
    void modelsDefaultIsOpus() {
        const auto m = catalog();
        QCOMPARE(m.defaultModel(), QStringLiteral("claude-opus-5-5"));
        QVERIFY(m.find("claude-opus-5-5")->selectable);
        QVERIFY(!m.find("claude-opus-4-8")->selectable);
    }

    void costUsesModelPrices() {
        const auto m = catalog();
        const auto usage = parse(R"({"input_tokens": 1000000, "output_tokens": 1000000})");
        QCOMPARE(m.cost(usage, "claude-opus-5-5"), 24.0);
        QCOMPARE(m.cost(usage, "claude-sonnet-5-5"), 12.0);
        // An unknown model is priced at the most expensive known rates.
        QVERIFY(m.cost(usage, "claude-mystery") >= 30.0);
    }

    void costSumsFallbackIterations() {
        const auto m = catalog();
        const auto usage = parse(R"({"input_tokens": 10, "output_tokens": 10, "iterations": [
            {"model": "claude-opus-5-5", "input_tokens": 1000000, "output_tokens": 0},
            {"model": "claude-opus-4-8", "input_tokens": 1000000, "output_tokens": 0}]})");
        QCOMPARE(m.cost(usage, "claude-opus-4-8"), 9.0);
        // Iterations of an unexpected shape never make a turn free.
        const auto odd = parse(R"({"input_tokens": 1000000, "output_tokens": 0, "iterations": [{"type": "message"}]})");
        QCOMPARE(m.cost(odd, "claude-opus-5-5"), 4.0);
    }

    void settingsMergeKidOverrides() {
        const auto m = catalog();
        Settings s;
        QString error;
        QVERIFY2(s.loadJson(parse(kSettings), m, &error), qPrintable(error));
        QCOMPARE(s.workshopFor("jamie").model, QStringLiteral("claude-opus-5-5"));
        QCOMPARE(s.workshopFor("jamie").effort, QStringLiteral("medium"));
        QCOMPARE(s.workshopFor("sam").model, QStringLiteral("claude-sonnet-5-5"));
        QCOMPARE(s.workshopFor("sam").dailyBudgetUsd, 2.0);
        QCOMPARE(s.videosFor("jamie").size(), 1);
        // A kid's model override keeps the machine-wide effort when the model has it.
        auto root = parse(kSettings);
        auto ws = root.value("workshop").toObject();
        ws.insert("effort", "high");
        root.insert("workshop", ws);
        QVERIFY(s.loadJson(root, m, &error));
        QCOMPARE(s.workshopFor("sam").effort, QStringLiteral("high"));
        QCOMPARE(s.videosFor("sam").size(), 2);
    }

    void settingsRejectUnknownModel() {
        const auto m = catalog();
        Settings s;
        QString error;
        auto root = parse(kSettings);
        root.insert("workshop", QJsonObject{{"model", "gpt-9"}});
        QVERIFY(!s.loadJson(root, m, &error));
        QVERIFY(error.contains("not an allowed model"));
        // A fallback-only model can't be picked either.
        root.insert("workshop", QJsonObject{{"model", "claude-opus-4-8"}});
        QVERIFY(!s.loadJson(root, m, &error));
    }

    void settingsRejectBadKid() {
        const auto m = catalog();
        Settings s;
        QString error;
        const auto in1 = parse(R"({"kids": [{"user": "Bad Name", "age": 7}]})");

        QVERIFY(!s.loadJson(in1, m, &error));
        const auto in2 = parse(R"({"kids": [{"user": "jamie", "age": 7}, {"user": "jamie", "age": 9}]})");

        QVERIFY(!s.loadJson(in2, m, &error));
        QVERIFY(!s.loadJson(QJsonObject{{"kids", QJsonArray{QJsonObject{{"user", "jamie\n"}, {"age", 7}}}}}, m, &error));
        const auto in3 = parse(R"({"kids": [{"user": "sam", "age": 9, "workshop": {"effort": "turbo"}}]})");

        QVERIFY(!s.loadJson(in3, m, &error));
        QVERIFY(error.contains("sam"));
    }

    void hoursWindow() {
        WorkshopSettings ws;
        ws.start = QTime(15, 0);
        ws.end = QTime(19, 0);
        QVERIFY(ws.withinHours(QTime(16, 0)));
        QVERIFY(!ws.withinHours(QTime(19, 0)));
        QVERIFY(!ws.withinHours(QTime(8, 0)));
        ws.start = QTime(21, 0);
        ws.end = QTime(1, 0);
        QVERIFY(ws.withinHours(QTime(23, 0)));
        QVERIFY(ws.withinHours(QTime(0, 30)));
        QVERIFY(!ws.withinHours(QTime(12, 0)));
        ws.start = ws.end = QTime(0, 0);
        QVERIFY(ws.withinHours(QTime(23, 59, 30)));
    }

    void ledgerPersistsAndRollsOver() {
        QTemporaryDir dir;
        const auto path = dir.filePath("ledger.json");
        const QDate today(2026, 11, 27);
        {
            Ledger l(path);
            l.add("jamie", 0.25, today);
            l.add("jamie", 0.25, today);
        }
        Ledger reloaded(path);
        QCOMPARE(reloaded.spentToday("jamie", today), 0.5);
        QCOMPARE(reloaded.spentToday("sam", today), 0.0);
        QCOMPARE(reloaded.spentToday("jamie", today.addDays(1)), 0.0);
        // A clock stepping back a day doesn't hand out a fresh budget.
        Ledger l2(dir.filePath("ledger2.json"));
        l2.add("sam", 0.75, today);
        QCOMPARE(l2.spentToday("sam", today.addDays(-1)), 0.75);
    }

    void identityOnlyResolvesKids() {
        const auto m = catalog();
        Settings s;
        s.loadJson(parse(kSettings), m);
        auto lookup = [](uid_t uid) { return uid == 1001 ? QStringLiteral("jamie") : QStringLiteral("dad"); };
        QCOMPARE(Identity::resolveKid(1001, s, lookup), QStringLiteral("jamie"));
        QCOMPARE(Identity::resolveKid(1002, s, lookup), QString());
        QCOMPARE(Identity::resolveKid(0, s, [](uid_t) { return QStringLiteral("jamie"); }), QString());
        QCOMPARE(Identity::resolveKid(-1, s, lookup), QString());
        QCOMPARE(Identity::resolveKid(1002, s, lookup, 1002, "sam"), QStringLiteral("sam"));
    }

    void requestShape() {
        const auto m = catalog();
        Settings s;
        s.loadJson(parse(kSettings), m);
        WorkshopSession w("Jamie", 7);
        QVERIFY(w.addKidText("make a cat game", nullptr));
        const auto ws = s.workshopFor("jamie");
        const auto body = w.buildRequest(ws, *m.find(ws.model));
        QCOMPARE(body.value("model").toString(), QStringLiteral("claude-opus-5-5"));
        QCOMPARE(body.value("output_config").toObject().value("effort").toString(), QStringLiteral("medium"));
        QCOMPARE(body.value("fallbacks").toString(), QStringLiteral("default"));
        QVERIFY(!body.contains("thinking")); // Opus 5.5: omitted means adaptive
        QCOMPARE(w.betas(ws, *m.find(ws.model)), QStringList{"server-side-fallback-2026-07-01"});
        const auto system = body.value("system").toArray().first().toObject().value("text").toString();
        QVERIFY(system.contains("Jamie"));
        QVERIFY(system.contains("You are an AI"));
        QVERIFY(system.contains("three short sentences")); // age 7 reading level
        for (const auto &t : body.value("tools").toArray()) QVERIFY(t.toObject().value("strict").toBool());

        auto noFallback = ws;
        noFallback.refusalFallback = false;
        QVERIFY(!w.buildRequest(noFallback, *m.find(ws.model)).contains("fallbacks"));
    }

    void toolResultsMustMatchIssuedCalls() {
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("make a maze", nullptr));
        const auto r = w.applyResponse(parse(R"({"stop_reason": "tool_use", "content": [
            {"type": "text", "text": "Building!"},
            {"type": "tool_use", "id": "t1", "name": "write_file", "input": {"path": "index.html", "content": "<p>hi</p>"}},
            {"type": "tool_use", "id": "t2", "name": "show_preview", "input": {"path": "index.html"}}]})"));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::ToolCalls);
        QCOMPARE(r.toolCalls.size(), 2);
        QString error;
        QVERIFY(!w.addToolResults(QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "ok"}}}, &error));
        QVERIFY(!w.addToolResults(QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "ok"}},
                                             QJsonObject{{"tool_use_id", "evil"}, {"content", "ok"}}}, &error));
        QVERIFY(w.addToolResults(QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "ok"}},
                                            QJsonObject{{"tool_use_id", "t2"}, {"content", "shown"}}}, &error));
        QCOMPARE(w.messages().size(), 3);
        QCOMPARE(w.messages().last().toObject().value("content").toArray().size(), 2);
    }

    void kidTextClosesLostToolCalls() {
        // Review finding: if sending tool results failed and the app moved
        // on, the chat was stuck until a fresh chat. Now the kid's next
        // message closes the open calls as lost, in the same turn.
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("make a maze", nullptr));
        w.applyResponse(parse(R"({"stop_reason": "tool_use", "content": [
            {"type": "tool_use", "id": "t2", "name": "show_preview", "input": {"path": "index.html"}},
            {"type": "tool_use", "id": "t1", "name": "write_file", "input": {"path": "index.html", "content": "x"}}]})"));
        QVERIFY(w.awaitingToolResults());
        QVERIFY(w.addKidText("hello?", nullptr));
        QVERIFY(!w.awaitingToolResults());
        const auto content = w.messages().last().toObject().value("content").toArray();
        QCOMPARE(content.size(), 3);
        QCOMPARE(content[0].toObject().value("tool_use_id").toString(), QStringLiteral("t1"));
        QVERIFY(content[0].toObject().value("is_error").toBool());
        QCOMPARE(content[1].toObject().value("tool_use_id").toString(), QStringLiteral("t2"));
        QCOMPARE(content[2].toObject().value("text").toString(), QStringLiteral("hello?"));
    }

    void flagToolIsAnsweredByDaemon() {
        WorkshopSession w("Jamie", 7);
        QVERIFY(w.addKidText("someone at school is mean to me", nullptr));
        const auto r = w.applyResponse(parse(R"({"stop_reason": "tool_use", "content": [
            {"type": "text", "text": "Sorry to hear that. Please tell a grown-up you trust."},
            {"type": "tool_use", "id": "f1", "name": "flag_for_grown_up", "input": {"reason": "says a classmate is mean to her"}}]})"));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::Continue);
        QCOMPARE(r.flagReasons, QStringList{"says a classmate is mean to her"});
        QVERIFY(!w.awaitingToolResults());
        const auto last = w.messages().last().toObject();
        QCOMPARE(last.value("role").toString(), QStringLiteral("user"));
        QCOMPARE(last.value("content").toArray().first().toObject().value("tool_use_id").toString(), QStringLiteral("f1"));
    }

    void emptyToolResultsRefused() {
        // Review finding: with nothing pending, an empty result list used to
        // pass and send a malformed request.
        WorkshopSession w("Sam", 9);
        QString error;
        QVERIFY(!w.addToolResults(QJsonArray{}, &error));
        QVERIFY(w.messages().isEmpty());
        QVERIFY(w.addKidText("hi", nullptr));
        QVERIFY(!w.addToolResults(QJsonArray{}, &error));
    }

    void flagsSurviveCutOffAndRepeat() {
        WorkshopSession w("Jamie", 7);
        QVERIFY(w.addKidText("hi", nullptr));
        const auto in = parse(R"({"stop_reason": "max_tokens", "content": [
            {"type": "tool_use", "id": "f1", "name": "flag_for_grown_up", "input": {"reason": "first"}},
            {"type": "tool_use", "id": "f2", "name": "flag_for_grown_up", "input": {"reason": "second"}},
            {"type": "tool_use", "id": "f3", "name": "flag_for_grown_up", "input": {}}]})");
        const auto r = w.applyResponse(in);
        QCOMPARE(r.flagReasons, (QStringList{"first", "second"}));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::Continue);
        QCOMPARE(w.messages().last().toObject().value("content").toArray().size(), 3);
    }

    void contextFullAppendsNothing() {
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("hi", nullptr));
        const auto before = w.messages();
        const auto r = w.applyResponse(parse(R"({"stop_reason": "model_context_window_exceeded", "content": []})"));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::ContextFull);
        QCOMPARE(w.messages(), before);
    }

    void stateRestores() {
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("make a maze", nullptr));
        w.applyResponse(parse(R"({"stop_reason": "tool_use", "content": [
            {"type": "tool_use", "id": "t1", "name": "list_files", "input": {}}]})"));
        const auto saved = w.state();
        QVERIFY(w.addToolResults(QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "x"}}}, nullptr));
        QVERIFY(!w.awaitingToolResults());
        w.restore(saved);
        QVERIFY(w.awaitingToolResults());
        QVERIFY(w.addToolResults(QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "x"}}}, nullptr));
    }

    void refusalStartsOver() {
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("something not ok", nullptr));
        const auto r = w.applyResponse(parse(R"({"stop_reason": "refusal", "content": []})"));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::Refused);
        QVERIFY(w.messages().isEmpty());
        QVERIFY(w.addKidText("a space game then", nullptr));
    }

    void cutOffToolCallGetsErrorResult() {
        WorkshopSession w("Sam", 9);
        QVERIFY(w.addKidText("a huge game", nullptr));
        const auto r = w.applyResponse(parse(R"({"stop_reason": "max_tokens", "content": [
            {"type": "tool_use", "id": "t1", "name": "write_file", "input": {"path": "index.html"}}]})"));
        QCOMPARE(r.outcome, WorkshopSession::Outcome::Continue);
        const auto result = w.messages().last().toObject().value("content").toArray().first().toObject();
        QVERIFY(result.value("is_error").toBool());
    }

    void browserExtensionIdMatchesChromium() {
        // The id this machine's Chromium gives Omarchy's copy-url extension,
        // read from a real profile's Preferences.
        QCOMPARE(BrowserPolicy::unpackedExtensionId("/usr/share/omarchy/default/chromium/extensions/copy-url"),
                 QStringLiteral("bgpiichlckmfanooecilcjemknkcpngb"));
        QCOMPARE(BrowserPolicy::unpackedExtensionId("/usr/share/omarchy/default/chromium/extensions/yt-dlp"),
                 QStringLiteral("dedjgknigfeelejglamclffonmophnfl"));
    }

    void browserBlocklistByDefault() {
        BrowserPolicy policy;
        QString error;
        QVERIFY2(policy.load(QStringLiteral(SOURCE_ROOT "/data/browser-policy.json"), &error), qPrintable(error));
        const auto json = policy.render(BrowserSettings{}, &error);
        const auto blocked = json.value("URLBlocklist").toVariant().toStringList();
        QVERIFY(blocked.contains("youtube.com"));
        QVERIFY(blocked.contains("googlevideo.com"));
        QVERIFY(blocked.contains("tiktok.com"));
        QVERIFY(!blocked.contains("*"));
        QVERIFY(!json.contains("URLAllowlist"));
        QCOMPARE(json.value("ForceYouTubeRestrict").toInt(), 2);
        // Review finding: an allowed extension's id could be copied into a
        // homemade one. No exceptions to the extension block now.
        QVERIFY(!json.contains("ExtensionInstallAllowlist"));
        QCOMPARE(json.value("ExtensionInstallBlocklist").toVariant().toStringList(), QStringList{"*"});
        // Review findings: developer tools, downloads, guest windows and proxies.
        QCOMPARE(json.value("DeveloperToolsAvailability").toInt(), 2);
        QCOMPARE(json.value("DownloadRestrictions").toInt(), 3);
        QCOMPARE(json.value("BrowserGuestModeEnabled").toBool(true), false);
        QCOMPARE(json.value("ProxySettings").toObject().value("ProxyMode").toString(), QStringLiteral("direct"));
    }

    void browserAllowlistMode() {
        BrowserPolicy policy;
        policy.load(QStringLiteral(SOURCE_ROOT "/data/browser-policy.json"));
        BrowserSettings s;
        QString error;
        const auto in4 = parse(R"({"mode": "allowlist", "allow": ["nasa.gov"]})");

        QVERIFY(BrowserSettings::parse(in4, s, &error));
        const auto json = policy.render(s, &error);
        const auto blocked = json.value("URLBlocklist").toVariant().toStringList();
        const auto allowed = json.value("URLAllowlist").toVariant().toStringList();
        QCOMPARE(blocked.first(), QStringLiteral("*"));
        QVERIFY(blocked.contains("youtube.com"));
        QVERIFY(allowed.contains("pbskids.org"));
        QVERIFY(allowed.contains("nasa.gov"));
    }

    void browserRejectsBadInput() {
        BrowserPolicy policy;
        policy.load(QStringLiteral(SOURCE_ROOT "/data/browser-policy.json"));
        BrowserSettings s;
        QString error;
        const auto in5 = parse(R"({"mode": "open"})");

        QVERIFY(!BrowserSettings::parse(in5, s, &error));
        // An ordinary string: moc misreads "//" inside a raw string as a comment.
        const auto in6 = parse("{\"allow\": [\"https://nasa.gov/x\"]}");

        QVERIFY(!BrowserSettings::parse(in6, s, &error));
        const auto in7 = parse(R"({"extra_block": ["*"]})");

        QVERIFY(!BrowserSettings::parse(in7, s, &error));
        // Review finding: a list given as one string used to count as an
        // empty list, which blocked nothing.
        BrowserSettings before = s;
        QVERIFY(!BrowserSettings::parse(parse(R"({"block_groups": "youtube"})"), s, &error));
        QVERIFY(error.contains("block_groups"));
        QCOMPARE(s.blockGroups, before.blockGroups);
        QVERIFY(!BrowserSettings::parse(parse(R"({"block_groups": ["youtube", 7]})"), s, &error));
        QVERIFY(!BrowserSettings::parse(parse(R"({"allow": {"nasa.gov": true}})"), s, &error));
        QVERIFY(!BrowserSettings::parse(parse(R"({"extra_block": null})"), s, &error));
        QVERIFY(!BrowserSettings::validHost("nasa.gov\n"));
        QVERIFY(BrowserSettings::validHost("nasa.gov"));
        const auto in8 = parse(R"({"block_groups": ["nope"]})");

        QVERIFY(BrowserSettings::parse(in8, s, &error));
        QVERIFY(policy.render(s, &error).isEmpty());
        QVERIFY(error.contains("nope"));
    }

    void sitesForKidsHome() {
        BrowserPolicy policy;
        QVERIFY(policy.load(QStringLiteral(SOURCE_ROOT "/data/browser-policy.json")));
        BrowserSettings s;
        s.allow = {"nasa.gov", "pbskids.org"};
        const auto sites = policy.sitesFor(s);
        QCOMPARE(sites.first().host, QStringLiteral("pbskids.org"));
        QCOMPARE(sites.first().name, QStringLiteral("PBS Kids"));
        // pbskids.org is listed once, and an added site shows its address.
        QCOMPARE(std::count_if(sites.cbegin(), sites.cend(), [](const Site &x) { return x.host == "pbskids.org"; }), 1);
        QCOMPARE(sites.last().host, QStringLiteral("nasa.gov"));
        QCOMPARE(sites.last().name, QStringLiteral("nasa.gov"));
        // Every starter site has a name.
        for (const auto &site : sites)
            if (site.host != "nasa.gov") QVERIFY2(site.name != site.host, qPrintable(site.host));
    }

    void browserPerKidOverride() {
        const auto m = catalog();
        Settings s;
        auto root = parse(kSettings);
        root.insert("browser", QJsonObject{{"mode", "blocklist"}});
        auto kids = root.value("kids").toArray();
        auto jamie = kids[0].toObject();
        jamie.insert("browser", QJsonObject{{"mode", "allowlist"}});
        kids[0] = jamie;
        root.insert("kids", kids);
        QString error;
        QVERIFY2(s.loadJson(root, m, &error), qPrintable(error));
        QCOMPARE(s.browserFor("jamie").mode, QStringLiteral("allowlist"));
        QCOMPARE(s.browserFor("sam").mode, QStringLiteral("blocklist"));
    }

    void daemonEndToEnd() {
        QTemporaryDir dir;
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        settings.write(kSettings);
        settings.close();

        FakeApi api;
        api.responses << parse(R"({"model": "claude-opus-5-5", "stop_reason": "tool_use",
            "usage": {"input_tokens": 1000, "output_tokens": 500},
            "content": [{"type": "text", "text": "Here is your cat game!"},
                        {"type": "tool_use", "id": "t1", "name": "write_file", "input": {"path": "index.html", "content": "<canvas></canvas>"}}]})")
                      << parse(R"({"model": "claude-opus-5-5", "stop_reason": "end_turn",
            "usage": {"input_tokens": 1200, "output_tokens": 50},
            "content": [{"type": "text", "text": "Done! Want the cat to jump?"}]})");

        ServerConfig config;
        config.settingsPath = settings.fileName();
        config.modelsPath = QStringLiteral(SOURCE_ROOT "/data/models.json");
        config.socketPath = dir.filePath("kidsd.sock");
        config.stateDir = dir.filePath("state");
        config.apiKey = "test-key";
        config.apiBase = api.url();
        config.devUid = getuid();
        config.devKid = "jamie";
        Server server(config);
        QString error;
        QVERIFY2(server.start(&error), qPrintable(error));

        QLocalSocket client;
        client.connectToServer(config.socketPath);
        QVERIFY(client.waitForConnected(2000));
        auto call = [&](const QJsonObject &request) -> QJsonObject {
            client.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
            if (!QTest::qWaitFor([&] { return client.canReadLine(); }, 5000)) return {{"timeout", true}};
            return QJsonDocument::fromJson(client.readLine()).object();
        };

        const auto hello = call({{"op", "hello"}});
        QCOMPARE(hello.value("kid").toString(), QStringLiteral("jamie"));
        QVERIFY(hello.value("workshop").toObject().value("available").toBool());
        QCOMPARE(hello.value("workshop").toObject().value("blocked").toString(), QString());

        QCOMPARE(call({{"op", "tv.shelf"}}).value("videos").toArray().size(), 1);

        const auto first = call({{"op", "workshop.say"}, {"project", "cat-game"}, {"text", "make a cat game"}});
        QCOMPARE(first.value("outcome").toString(), QStringLiteral("tool_calls"));
        QCOMPARE(first.value("tool_calls").toArray().first().toObject().value("name").toString(), QStringLiteral("write_file"));

        const auto second = call({{"op", "workshop.tool_results"}, {"project", "cat-game"},
                                  {"results", QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "saved"}}}}});
        QCOMPARE(second.value("outcome").toString(), QStringLiteral("reply"));
        QCOMPARE(second.value("text").toString(), QStringLiteral("Done! Want the cat to jump?"));

        // The daemon, not the client, chose the model and the system prompt.
        QCOMPARE(api.requests.size(), 2);
        QCOMPARE(api.requests[0].value("model").toString(), QStringLiteral("claude-opus-5-5"));
        QCOMPARE(api.betaHeaders[0], QByteArray("server-side-fallback-2026-07-01"));
        QCOMPARE(api.requests[1].value("messages").toArray().size(), 3);

        // 1000*4 + 500*20 + 1200*4 + 50*20 = 19800 millionths of a dollar.
        QCOMPARE(qRound(second.value("spent_today_usd").toDouble() * 1e6), 19800);

        // Transcripts are kept for the parent.
        QFile log(config.stateDir + "/transcripts/jamie/" + QDate::currentDate().toString(Qt::ISODate) + ".jsonl");
        QVERIFY(log.open(QIODevice::ReadOnly));
        // kid, workshop, tool_results, workshop
        QCOMPARE(log.readAll().count('\n'), 4);
    }

    void programsDeniedPerKid() {
        // yt-dlp must be unreadable as well as unrunnable for a kid, since
        // it's a Python zip app. These uids needn't exist for an ACL entry.
        QTemporaryDir dir;
        const auto path = dir.filePath("yt-dlp");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/usr/bin/env python3\n");
        f.close();
        QVERIFY(f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup
                                 | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther));
        QString error;
        // An administrator's own entry, which kidsctl must leave alone.
        QVERIFY2(denyUsers(path, {60009}, {}, &error), qPrintable(error));
        QVERIFY2(denyUsers(path, {60001, 60002}, {}, &error), qPrintable(error));
        auto sorted = [&] {
            auto d = deniedUsers(path, &error);
            std::sort(d.begin(), d.end());
            return d;
        };
        QCOMPARE(sorted(), (QList<uid_t>{60001, 60002, 60009}));
        // Everyone else keeps the usual 0755.
        const auto groupOther = QFile::ReadOther | QFile::ExeOther | QFile::ReadGroup | QFile::ExeGroup;
        QCOMPARE(QFileInfo(path).permissions() & groupOther, groupOther);
        // A kid taken out of the settings gets access back; others stay.
        QVERIFY2(denyUsers(path, {60002}, {60001}, &error), qPrintable(error));
        QCOMPARE(sorted(), (QList<uid_t>{60002, 60009}));
        QVERIFY2(denyUsers(path, {}, {60002}, &error), qPrintable(error));
        QCOMPARE(sorted(), (QList<uid_t>{60009}));
        // A symlink isn't followed.
        QVERIFY(QFile::link(path, dir.filePath("link")));
        QVERIFY(!denyUsers(dir.filePath("link"), {60001}, {}, &error));
    }

    void programPlans() {
        // Every kid blocked, nothing recorded yet.
        auto p = planProgram({{2001, false}, {2002, false}}, {}, false);
        QCOMPARE(p.deny, (QList<uid_t>{2001, 2002}));
        QVERIFY(p.release.isEmpty());
        // 2002 gets a terminal; 2003 left the settings: both are released.
        p = planProgram({{2001, false}, {2002, true}}, {2001, 2002, 2003}, false);
        QCOMPARE(p.deny, (QList<uid_t>{2001}));
        QCOMPARE(p.release, (QList<uid_t>{2002, 2003}));
        QCOMPARE(p.record, (QList<uid_t>{2001}));
        // --kid: only that kid changes; the others stay recorded and blocked.
        p = planProgram({{2002, true}}, {2001, 2002, 2003}, true);
        QVERIFY(p.deny.isEmpty());
        QCOMPARE(p.release, (QList<uid_t>{2002}));
        QCOMPARE(p.record, (QList<uid_t>{2001, 2003}));
        p = planProgram({{2004, false}}, {2001}, true);
        QCOMPARE(p.deny, (QList<uid_t>{2004}));
        QVERIFY(p.release.isEmpty());
        QCOMPARE(p.record, (QList<uid_t>{2001, 2004}));
    }

    void legacyProgramRecordIsRead() {
        // Review finding: the first record format ({"uids": [...]}) was
        // ignored after the switch to per-program records.
        QTemporaryDir dir;
        QFile f(dir.filePath("programs-blocked.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"uids": [1001, 5]})");
        f.close();
        const auto managed = loadManaged(f.fileName());
        QCOMPARE(managed.value("/usr/bin/yt-dlp"), (QList<uid_t>{1001}));
        QVERIFY(managed.value("/usr/bin/ghostty").isEmpty());
    }

    void autologinFollowsSddmOrder() {
        // Review finding: setup read the files in the wrong order and named
        // the first file with an [Autologin] section, not the one that wins.
        QTemporaryDir dir;
        auto write = [&](const QString &path, const QByteArray &text) {
            QDir().mkpath(QFileInfo(dir.path() + path).absolutePath());
            QFile f(dir.path() + path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        write("/usr/lib/sddm/sddm.conf.d/default.conf", "[Autologin]\nUser=\n");
        QCOMPARE(findAutologin(dir.path()).user, QString());
        // A renamed file in conf.d still counts.
        write("/etc/sddm.conf.d/autologin.conf.off", "[Autologin]\nUser=parent\n");
        auto a = findAutologin(dir.path());
        QCOMPARE(a.user, QStringLiteral("parent"));
        QCOMPARE(a.file, QStringLiteral("/etc/sddm.conf.d/autologin.conf.off"));
        // A later conf.d file clearing it wins.
        write("/etc/sddm.conf.d/zz.conf", "[Autologin]\nUser=\n");
        QCOMPARE(findAutologin(dir.path()).user, QString());
        // /etc/sddm.conf comes last of all.
        write("/etc/sddm.conf", "[Autologin]\nUser=parent\n");
        a = findAutologin(dir.path());
        QCOMPARE(a.user, QStringLiteral("parent"));
        QCOMPARE(a.file, QStringLiteral("/etc/sddm.conf"));
        // Review finding: SDDM allows spaces around the "=".
        write("/etc/sddm.conf", "[Autologin]\nUser = parent\n");
        QCOMPARE(findAutologin(dir.path()).user, QStringLiteral("parent"));
    }

    void screenTimeCountsAndLogsOut() {
        QTemporaryDir dir;
        TimeLedger ledger(dir.filePath("usage.json"));
        const QDate today(2026, 12, 7); // a Monday
        QVERIFY(ledger.load(today));
        QStringList said, loggedOut;
        Timekeeper keeper(&ledger, {[&](const QString &u, const QString &t, const QString &) { said << u + ": " + t; },
                                    [&](const QString &u) { loggedOut << u; }});
        QDateTime now(today, QTime(15, 0));
        const QHash<QString, int> limits{{"jamie", 12}, {"sam", 0}};
        const QList<KidSession> onScreen{{"1", "jamie", true, true}, {"2", "sam", true, true}};
        auto run = [&](int seconds, const QList<KidSession> &s) {
            for (int t = 0; t < seconds; t += 30) {
                now = now.addSecs(30);
                keeper.tick(now, s, limits);
            }
        };
        keeper.tick(now, onScreen, limits); // the first tick only starts the clock
        run(60, onScreen);
        QCOMPARE(ledger.usedSeconds("jamie"), 60);
        // A session in the background (the parent's on screen) doesn't count.
        run(120, {{"1", "jamie", false, true}});
        QCOMPARE(ledger.usedSeconds("jamie"), 60);
        // Nor does a remote one.
        run(60, {{"3", "jamie", true, false}});
        QCOMPARE(ledger.usedSeconds("jamie"), 60);
        // A long gap (the laptop asleep) isn't counted either.
        now = now.addSecs(3600);
        keeper.tick(now, onScreen, limits);
        QCOMPARE(ledger.usedSeconds("jamie"), 60);
        // 12 minutes allowed: warnings at 10, 5 and 1 minute left, once each.
        run(60, onScreen);
        QCOMPARE(said, QStringList{"jamie: 10 minutes left"});
        run(300, onScreen);
        QCOMPARE(said.last(), QStringLiteral("jamie: 5 minutes left"));
        run(240, onScreen);
        QCOMPARE(said.last(), QStringLiteral("jamie: 1 minute left"));
        QCOMPARE(said.size(), 3);
        // Time's up, then logged out a minute later; sam has no limit.
        run(60, onScreen);
        QCOMPARE(said.last(), QStringLiteral("jamie: Time's up for today!"));
        QVERIFY(loggedOut.isEmpty());
        run(60, onScreen);
        QCOMPARE(loggedOut, QStringList{"jamie"});
        // Review finding: logging in again that day gave another minute,
        // as often as she liked. Now she's logged out at once, without
        // another "time's up". agy's finding: being logged out only once a
        // minute let a quick login in between stay for most of one; now
        // it's at every check.
        run(30, {});
        said.clear();
        loggedOut.clear();
        run(30, onScreen);
        QVERIFY(said.isEmpty());
        QCOMPARE(loggedOut, QStringList{"jamie"});
        run(30, onScreen);
        QCOMPARE(loggedOut, (QStringList{"jamie", "jamie"}));
        // It's in the file, so a restarted kidstime knows too.
        QVERIFY(ledger.save());
        TimeLedger reread(dir.filePath("usage.json"));
        QVERIFY(reread.load(today));
        QVERIFY(reread.sentHome("jamie"));
        QVERIFY(!reread.sentHome("sam"));
        // Extra time from a parent lets her back in.
        QVERIFY(ledger.save());
        TimeLedger parent(dir.filePath("usage.json"));
        QVERIFY(parent.load(today));
        parent.addBonus("jamie", 15);
        QVERIFY(parent.save());
        QVERIFY(ledger.load(today));
        QVERIFY(ledger.remainingSeconds("jamie", 12) > 10 * 60);
        loggedOut.clear();
        run(60, onScreen);
        QVERIFY(loggedOut.isEmpty());
        QVERIFY(!ledger.sentHome("jamie"));
        // Second review finding: logging out during the minute, before
        // kidstime did, and back in started another minute. Now "time's up"
        // itself is remembered.
        TimeLedger early(dir.filePath("early.json"));
        QVERIFY(early.load(today));
        Timekeeper keeper2(&early, {[&](const QString &u, const QString &t, const QString &) { said << u + ": " + t; },
                                    [&](const QString &u) { loggedOut << u; }});
        const QHash<QString, int> one{{"jamie", 1}};
        said.clear();
        loggedOut.clear();
        QDateTime t2(today, QTime(18, 0));
        keeper2.tick(t2, onScreen, one);
        keeper2.tick(t2 = t2.addSecs(30), onScreen, one);
        keeper2.tick(t2 = t2.addSecs(30), onScreen, one);
        QCOMPARE(said.last(), QStringLiteral("jamie: Time's up for today!"));
        keeper2.tick(t2 = t2.addSecs(30), {}, one); // she logged out herself
        keeper2.tick(t2 = t2.addSecs(30), onScreen, one); // and back in
        QCOMPARE(loggedOut, QStringList{"jamie"});
        // Code review finding: kidstime restarting during the minute logged
        // her out at once. The time "time's up" was said is in the file, so
        // the rest of the minute is kept, and no more.
        QVERIFY(early.save());
        TimeLedger restarted(dir.filePath("early2.json"));
        QVERIFY(restarted.load(today));
        QDateTime t3(today, QTime(19, 0));
        restarted.setSentHome("jamie", t3);
        restarted.addSeconds("jamie", 60);
        QVERIFY(restarted.save());
        TimeLedger reloaded(dir.filePath("early2.json"));
        QVERIFY(reloaded.load(today));
        QCOMPARE(reloaded.sentHomeAt("jamie"), t3);
        Timekeeper keeper3(&reloaded, {[&](const QString &u, const QString &t, const QString &) { said << u + ": " + t; },
                                       [&](const QString &u) { loggedOut << u; }});
        said.clear();
        loggedOut.clear();
        keeper3.tick(t3.addSecs(10), onScreen, one);
        QVERIFY(said.isEmpty());
        QVERIFY(loggedOut.isEmpty());
        keeper3.tick(t3.addSecs(60), onScreen, one);
        QCOMPARE(loggedOut, QStringList{"jamie"});
        QVERIFY(reloaded.sentHome("jamie"));
        QVERIFY(!reloaded.sentHomeAt("jamie").isValid()); // the minute is over, in the file too
        // agy's finding: leaving during the minute, then a kidstime restart,
        // gave the rest of the minute back. Leaving now ends it in the file.
        TimeLedger left(dir.filePath("early4.json"));
        QVERIFY(left.load(today));
        left.setSentHome("jamie", t3);
        left.addSeconds("jamie", 60);
        Timekeeper keeper4(&left, {[&](const QString &, const QString &, const QString &) {},
                                   [&](const QString &u) { loggedOut << u; }});
        keeper4.tick(t3.addSecs(10), {}, one);
        QVERIFY(!left.sentHomeAt("jamie").isValid());
        // A clock stepping back during the minute starts it again from then,
        // instead of logging her out at once.
        TimeLedger stepped(dir.filePath("early5.json"));
        QVERIFY(stepped.load(today));
        stepped.setSentHome("jamie", t3);
        stepped.addSeconds("jamie", 60);
        Timekeeper keeper5(&stepped, {[&](const QString &, const QString &, const QString &) {},
                                      [&](const QString &u) { loggedOut << u; }});
        loggedOut.clear();
        keeper5.tick(t3.addSecs(-600), onScreen, one);
        QVERIFY(loggedOut.isEmpty());
        keeper5.tick(t3.addSecs(-570), onScreen, one);
        QVERIFY(loggedOut.isEmpty());
        keeper5.tick(t3.addSecs(-540), onScreen, one);
        QCOMPARE(loggedOut, QStringList{"jamie"});
        // An older file only said true: the minute counts as over.
        QFile old(dir.filePath("early3.json"));
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.write(R"({"day": "2026-12-07", "kids": {"jamie": {"seconds": 60, "sent_home": true}}})");
        old.close();
        TimeLedger older(dir.filePath("early3.json"));
        QVERIFY(older.load(today));
        QVERIFY(older.sentHome("jamie"));
        QVERIFY(!older.sentHomeAt("jamie").isValid());
        // A new day starts at zero.
        QVERIFY(ledger.load(today.addDays(1)));
        QCOMPARE(ledger.usedSeconds("jamie"), 0);
        QCOMPARE(ledger.bonusMinutes("jamie"), 0);
    }

    void screenTimeSettings() {
        TimeSettings t;
        QString error;
        QVERIFY(TimeSettings::parse(parse(R"({"daily_minutes": 90, "weekend_minutes": 150})"), t, &error));
        QCOMPARE(t.minutesFor(QDate(2026, 12, 7)), 90);  // Monday
        QCOMPARE(t.minutesFor(QDate(2026, 12, 12)), 150); // Saturday
        // Bad values are refused and change nothing.
        QVERIFY(!TimeSettings::parse(parse(R"({"daily_minutes": "90"})"), t, &error));
        QVERIFY(!TimeSettings::parse(parse(R"({"daily_minutes": 90.5})"), t, &error));
        QVERIFY(!TimeSettings::parse(parse(R"({"daily_minutes": -5})"), t, &error));
        QVERIFY(!TimeSettings::parse(parse(R"({"daily_minutes": 2000})"), t, &error));
        QCOMPARE(t.dailyMinutes, 90);
        TimeSettings none;
        QCOMPARE(none.minutesFor(QDate(2026, 12, 7)), 0); // no limit unless set
        // Review finding: "same" (-1) was refused, and "off" at weekends
        // meant the weekday limit. -1: same as weekdays; 0: no limit.
        QVERIFY2(TimeSettings::parse(parse(R"({"weekend_minutes": -1})"), t, &error), qPrintable(error));
        QCOMPARE(t.minutesFor(QDate(2026, 12, 12)), 90);
        QVERIFY(TimeSettings::parse(parse(R"({"weekend_minutes": 0})"), t, &error));
        QCOMPARE(t.minutesFor(QDate(2026, 12, 12)), 0);
        QVERIFY(!TimeSettings::parse(parse(R"({"daily_minutes": -1})"), t, &error));
    }

    void screenTimeLedgerIsSafe() {
        QTemporaryDir dir;
        const auto path = dir.filePath("usage.json");
        const QDate today(2026, 12, 7);
        // Review finding: a stale writer could drop extra time. Every change
        // goes through update(), which reloads under a lock first.
        TimeLedger service(path), parent(path);
        QVERIFY(service.update([&] { service.addSeconds("jamie", 600); }, today));
        QVERIFY(parent.update([&] { parent.addBonus("jamie", 30); }, today));
        QVERIFY(service.update([&] { service.addSeconds("jamie", 30); }, today)); // was holding the old copy
        TimeLedger check(path);
        QVERIFY(check.load(today));
        QCOMPARE(check.bonusMinutes("jamie"), 30);
        QCOMPARE(check.usedSeconds("jamie"), 630);
        // Review finding: anyone may flock a file they can open, so a kid
        // could hold the lock and stop the counting. It's root's alone now,
        // even one an older version left open to everyone.
        const auto noOne = QFileDevice::Permissions{};
        QCOMPARE(QFileInfo(path + ".root-lock").permissions() & (QFile::ReadGroup | QFile::ReadOther), noOne);
        // Code review finding: a kid who opened and locked the old 0644
        // "usage.json.lock" still held it after its mode changed. The lock
        // has a new name now, and the old file goes.
        QFile oldLock(path + ".lock");
        QVERIFY(oldLock.open(QIODevice::WriteOnly));
        oldLock.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
        oldLock.close();
        const int kidFd = ::open(QFile::encodeName(path + ".lock").constData(), O_RDONLY | O_CLOEXEC);
        QVERIFY(kidFd >= 0);
        QCOMPARE(::flock(kidFd, LOCK_EX | LOCK_NB), 0);
        QVERIFY(service.update([&] {}, today));
        QVERIFY(!QFile::exists(path + ".lock"));
        ::close(kidFd);
        // agy's finding: replacing a bad lock file raced with the other
        // writer. It's never replaced now: one that isn't 0600 is refused.
        QVERIFY(QFile::setPermissions(path + ".root-lock", QFile::ReadOwner | QFile::WriteOwner | QFile::ReadOther));
        QString lockError;
        QVERIFY(!service.update([&] {}, today, &lockError));
        QVERIFY(lockError.contains("root-lock"));
        QVERIFY(QFile::setPermissions(path + ".root-lock", QFile::ReadOwner | QFile::WriteOwner));
        // Review finding: a damaged file became a fresh day. Now it's an
        // error, nothing changes, and nothing is written over it.
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{\"day\": \"2026-12-07\", \"kids\": {\"jamie\"");
        f.close();
        QString error;
        QVERIFY(!check.load(today, &error));
        QVERIFY(error.contains("damaged"));
        QCOMPARE(check.usedSeconds("jamie"), 630); // what it had before
        bool ran = false;
        QVERIFY(!service.update([&] { ran = true; }, today, &error));
        QVERIFY(!ran);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().endsWith("\"jamie\"")); // left as it was, for a person to look at
    }

    void desktopTerminalSetting() {
        ModelCatalog models;
        QVERIFY(models.load(QStringLiteral(SOURCE_ROOT "/data/models.json")));
        Settings s;
        QString error;
        QVERIFY(s.loadJson(parse(kSettings), models, &error));
        QVERIFY(!s.desktopFor("jamie").terminal); // off unless turned on
        auto root = parse(kSettings);
        auto kids = root.value("kids").toArray();
        auto sam = kids[1].toObject();
        sam.insert("desktop", QJsonObject{{"terminal", true}});
        kids[1] = sam;
        root.insert("kids", kids);
        QVERIFY2(s.loadJson(root, models, &error), qPrintable(error));
        QVERIFY(s.desktopFor("sam").terminal);
        QVERIFY(!s.desktopFor("jamie").terminal);
        // Games: unset means every installed game; a list narrows it.
        QVERIFY(!s.desktopFor("jamie").gamesSet);
        sam.insert("desktop", QJsonObject{{"games", QJsonArray{"gcompris", "ktuberling"}}});
        kids[1] = sam;
        root.insert("kids", kids);
        QVERIFY2(s.loadJson(root, models, &error), qPrintable(error));
        QVERIFY(s.desktopFor("sam").gamesSet);
        QCOMPARE(s.desktopFor("sam").games, (QStringList{"gcompris", "ktuberling"}));
        sam.insert("desktop", QJsonObject{{"games", "gcompris"}});
        kids[1] = sam;
        root.insert("kids", kids);
        QVERIFY(!s.loadJson(root, models, &error));
        sam.insert("desktop", QJsonObject{{"games", QJsonArray{"../bin/sh"}}});
        kids[1] = sam;
        root.insert("kids", kids);
        QVERIFY(!s.loadJson(root, models, &error));
        // Only a real true or false.
        sam.insert("desktop", QJsonObject{{"terminal", "yes"}});
        kids[1] = sam;
        root.insert("kids", kids);
        QVERIFY(!s.loadJson(root, models, &error));
        QVERIFY(error.contains("desktop.terminal"));
    }

    void programsRefuseMissingAccounts() {
        // Review findings: a kid without an account was skipped and the
        // command still succeeded; then one missing account stopped every
        // other kid being blocked after an upgrade. Now the missing one is
        // reported and the command fails, but the others are still blocked.
        QTemporaryDir dir;
        QVERIFY(QDir().mkpath(dir.filePath("root/usr/bin")));
        const auto path = dir.filePath("root/usr/bin/yt-dlp");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        ModelCatalog models;
        QVERIFY(models.load(QStringLiteral(SOURCE_ROOT "/data/models.json")));
        Settings settings;
        QString error;
        // jamie and sam have no accounts here.
        QVERIFY(settings.loadJson(parse(kSettings), models, &error));
        QCOMPARE(programsCommand({"programs", "apply"}, settings, dir.filePath("root"), dir.filePath("state"), {}, false), 1);
        QVERIFY(deniedUsers(path, &error).isEmpty());
        QCOMPARE(programsCommand({"programs", "status"}, settings, dir.filePath("root"), dir.filePath("state"), {}, false), 1);
        QCOMPARE(programsCommand({"programs", "apply"}, settings, dir.filePath("root"), dir.filePath("state"), "nobody-here", false), 1);

        // Another ordinary account on this computer stands in for a kid who
        // does exist (not this test's own: a file's owner can't be blocked).
        const struct passwd *me = nullptr;
        setpwent();
        while (const struct passwd *pw = getpwent())
            if (pw->pw_uid >= 1000 && pw->pw_uid < 60000 && pw->pw_uid != getuid()) {
                static struct passwd found;
                static QByteArray name;
                name = pw->pw_name;
                found = *pw;
                found.pw_name = name.data();
                me = &found;
                break;
            }
        endpwent();
        if (!me) QSKIP("needs a second ordinary account on this computer");
        auto json = parse(kSettings);
        auto kids = json.value("kids").toArray();
        kids.append(QJsonObject{{"user", QString::fromLocal8Bit(me->pw_name)}, {"name", "Me"}, {"age", 9}});
        json.insert("kids", kids);
        Settings mixed;
        QVERIFY2(mixed.loadJson(json, models, &error), qPrintable(error));
        QCOMPARE(programsCommand({"programs", "apply"}, mixed, dir.filePath("root"), dir.filePath("state"), {}, false), 1);
        QCOMPARE(deniedUsers(path, &error), QList<uid_t>{me->pw_uid});
        QCOMPARE(loadManaged(dir.filePath("state/programs-blocked.json")).value("/usr/bin/yt-dlp"), QList<uid_t>{me->pw_uid});

        // Second review finding: a browser whose /usr/bin entry is a link
        // (into /opt) failed and stayed open. The block goes on what it
        // leads to; a link leading anywhere else isn't followed.
        QVERIFY(QDir().mkpath(dir.filePath("root/opt/brave")));
        const auto brave = dir.filePath("root/opt/brave/brave");
        QFile b(brave);
        QVERIFY(b.open(QIODevice::WriteOnly));
        b.close();
        QVERIFY(QFile::link(brave, dir.filePath("root/usr/bin/brave")));
        QVERIFY(QFile::link(dir.filePath("elsewhere"), dir.filePath("root/usr/bin/firefox")));
        QFile e(dir.filePath("elsewhere"));
        QVERIFY(e.open(QIODevice::WriteOnly));
        e.close();
        QCOMPARE(programsCommand({"programs", "apply"}, mixed, dir.filePath("root"), dir.filePath("state"), {}, false), 1);
        QCOMPARE(deniedUsers(brave, &error), QList<uid_t>{me->pw_uid});
        QVERIFY(deniedUsers(dir.filePath("elsewhere"), &error).isEmpty());
    }

    void daemonUndoesFailedCalls() {
        // Review finding: a failed API call left the kid's message (or the
        // tool results) in the conversation, so it couldn't be retried.
        QTemporaryDir dir;
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        settings.write(kSettings);
        settings.close();

        FakeApi api;
        api.responses << parse(R"({"model": "claude-opus-5-5", "stop_reason": "tool_use", "usage": {},
            "content": [{"type": "tool_use", "id": "t1", "name": "list_files", "input": {}}]})")
                      << parse(R"({"__status": 529, "type": "error", "error": {"type": "overloaded_error", "message": "busy"}})")
                      << parse(R"({"model": "claude-opus-5-5", "stop_reason": "end_turn", "usage": {},
            "content": [{"type": "text", "text": "Sorry, I felt worried. Please talk to a grown-up."},
                        {"type": "tool_use", "id": "f1", "name": "flag_for_grown_up", "input": {"reason": "sad"}}]})")
                      << parse(R"({"model": "claude-opus-5-5", "stop_reason": "end_turn", "usage": {},
            "content": [{"type": "text", "text": "Want to build something?"}]})");

        ServerConfig config;
        config.settingsPath = settings.fileName();
        config.modelsPath = QStringLiteral(SOURCE_ROOT "/data/models.json");
        config.socketPath = dir.filePath("kidsd.sock");
        config.stateDir = dir.filePath("state");
        config.apiKey = "test-key";
        config.apiBase = api.url();
        config.devUid = getuid();
        config.devKid = "jamie";
        Server server(config);
        QVERIFY(server.start(nullptr));

        QLocalSocket client;
        client.connectToServer(config.socketPath);
        QVERIFY(client.waitForConnected(2000));
        auto call = [&](const QJsonObject &request) -> QJsonObject {
            client.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
            if (!QTest::qWaitFor([&] { return client.canReadLine(); }, 5000)) return {{"timeout", true}};
            return QJsonDocument::fromJson(client.readLine()).object();
        };
        const QJsonObject results{{"op", "workshop.tool_results"}, {"project", "p"},
                                  {"results", QJsonArray{QJsonObject{{"tool_use_id", "t1"}, {"content", "(empty)"}}}}};

        QCOMPARE(call({{"op", "workshop.say"}, {"project", "p"}, {"text", "hi"}}).value("outcome").toString(), QStringLiteral("tool_calls"));
        QCOMPARE(call(results).value("error").toString(), QStringLiteral("upstream"));
        // The same results can be sent again, and the flag's gentle text
        // reaches the kid along with the final reply.
        const auto retried = call(results);
        QCOMPARE(retried.value("outcome").toString(), QStringLiteral("reply"));
        QVERIFY(retried.value("text").toString().contains("talk to a grown-up"));
        QVERIFY(retried.value("text").toString().contains("Want to build something?"));
        // Nothing pending now, so empty results are refused without an API call.
        const auto requestsBefore = api.requests.size();
        QCOMPARE(call({{"op", "workshop.tool_results"}, {"project", "p"}, {"results", QJsonArray{}}}).value("error").toString(),
                 QStringLiteral("bad_request"));
        QCOMPARE(api.requests.size(), requestsBefore);
        // A project name with a trailing newline is refused.
        QCOMPARE(call({{"op", "workshop.say"}, {"project", "p\n"}, {"text", "hi"}}).value("error").toString(),
                 QStringLiteral("bad_project"));
    }

    void daemonStopsAtBudget() {
        QTemporaryDir dir;
        auto root = parse(kSettings);
        root.insert("workshop", QJsonObject{{"enabled", true}, {"daily_budget_usd", 0}});
        QFile settings(dir.filePath("settings.json"));
        QVERIFY(settings.open(QIODevice::WriteOnly));
        settings.write(QJsonDocument(root).toJson());
        settings.close();

        FakeApi api;
        ServerConfig config;
        config.settingsPath = settings.fileName();
        config.modelsPath = QStringLiteral(SOURCE_ROOT "/data/models.json");
        config.socketPath = dir.filePath("kidsd.sock");
        config.stateDir = dir.filePath("state");
        config.apiKey = "test-key";
        config.apiBase = api.url();
        config.devUid = getuid();
        config.devKid = "jamie";
        Server server(config);
        QVERIFY(server.start(nullptr));

        QLocalSocket client;
        client.connectToServer(config.socketPath);
        QVERIFY(client.waitForConnected(2000));
        client.write("{\"op\":\"workshop.say\",\"project\":\"x\",\"text\":\"hi\"}\n");
        QTRY_VERIFY_WITH_TIMEOUT(client.canReadLine(), 5000);
        const auto reply = QJsonDocument::fromJson(client.readLine()).object();
        QCOMPARE(reply.value("error").toString(), QStringLiteral("over_budget"));
        QVERIFY(api.requests.isEmpty());
    }
};

QTEST_GUILESS_MAIN(CoreTests)
#include "tst_core.moc"
