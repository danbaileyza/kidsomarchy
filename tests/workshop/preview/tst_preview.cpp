// The Workshop preview must show only the project: a hostile page tries every
// way out, and the test checks both what the page saw and every request the
// guard let through.

#include "backend.h"
#include "readaloud.h"
#include "preview.h"
#include "projectfiles.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <unistd.h>
#include <QTemporaryDir>
#include <QtTest>
#include <QtWebEngineCore/QWebEnginePage>
#include <QtWebEngineCore/QWebEngineProfile>
#include <QtWebEngineCore/QWebEngineScript>
#include <QtWebEngineCore/QWebEngineScriptCollection>
#include <QtWebEngineCore/QWebEngineUrlRequestInfo>
#include <QtWebEngineQuick/QtWebEngineQuick>

// Records what the real guard allowed, then lets it decide.
class RecordingGuard : public PreviewGuard {
public:
    QStringList allowed;
    QMutex lock;
    void interceptRequest(QWebEngineUrlRequestInfo &info) override {
        {
            QMutexLocker l(&lock);
            if (PreviewGuard::allow(info.requestUrl(), "hostile")) allowed << info.requestUrl().toString();
        }
        PreviewGuard::interceptRequest(info);
    }
};

// The app's WebEngineView applies the same navigation rule.
class PreviewPage : public QWebEnginePage {
public:
    using QWebEnginePage::QWebEnginePage;
protected:
    bool acceptNavigationRequest(const QUrl &url, NavigationType, bool isMainFrame) override {
        return !isMainFrame || PreviewGuard::allowNavigation(url, "hostile");
    }
};

// Stands in for kidsd: answers each request with what `answer` returns, and
// keeps every request it saw.
class FakeDaemon : public QObject {
public:
    QList<QJsonObject> requests;
    std::function<QJsonObject(const QJsonObject &)> answer;
    QJsonObject workshop{{"enabled", true}, {"daily_budget_usd", 1}};
    QLocalServer server;
    bool start(const QString &path) {
        connect(&server, &QLocalServer::newConnection, this, [this] {
            auto *s = server.nextPendingConnection();
            connect(s, &QLocalSocket::readyRead, this, [this, s] {
                while (s->canReadLine()) {
                    const auto r = QJsonDocument::fromJson(s->readLine()).object();
                    requests << r;
                    auto reply = r.value("op").toString() == "hello"
                        ? QJsonObject{{"ok", true}, {"name", "Sam"}, {"age", 9},
                                      {"workshop", workshop}}
                        : answer(r);
                    reply.insert("id", r.value("id"));
                    s->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
                }
            });
        });
        return server.listen(path);
    }
    int count(const QString &op) const {
        return int(std::count_if(requests.cbegin(), requests.cend(), [&](const QJsonObject &r) { return r.value("op").toString() == op; }));
    }
};

class PreviewTests : public QObject {
    Q_OBJECT

private slots:
    void toolsRunInsideTheProject() {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Workshop");
        QString show;
        auto run = [&](const char *json) {
            return Backend::runTool(root, "game", QJsonDocument::fromJson(json).object(), &show);
        };
        auto r = run(R"({"id": "a", "name": "write_file", "input": {"path": "index.html", "content": "hi"}})");
        QVERIFY(!r.value("is_error").toBool());
        QCOMPARE(r.value("tool_use_id").toString(), QStringLiteral("a"));
        QCOMPARE(run(R"({"id": "b", "name": "read_file", "input": {"path": "index.html"}})").value("content").toString(), QStringLiteral("hi"));
        QVERIFY(run(R"({"id": "c", "name": "list_files", "input": {}})").value("content").toString().contains("index.html"));
        QVERIFY(run(R"({"id": "d", "name": "write_file", "input": {"path": "../escape.html", "content": "x"}})").value("is_error").toBool());
        QVERIFY(!QFile::exists(tmp.filePath("Workshop/escape.html")));
        QVERIFY(run(R"({"id": "e", "name": "show_preview", "input": {"path": "missing.html"}})").value("is_error").toBool());
        QVERIFY(show.isEmpty());
        QVERIFY(!run(R"({"id": "f", "name": "show_preview", "input": {"path": "index.html"}})").value("is_error").toBool());
        QCOMPARE(show, QStringLiteral("index.html"));
        QVERIFY(run(R"({"id": "g", "name": "delete_everything", "input": {}})").value("is_error").toBool());
        // A file bigger than one read allows comes back as an error, not a
        // result too large for kidsd to accept.
        QVERIFY(!run(R"({"id": "h", "name": "write_file", "input": {"path": "big.js", "content": ")"
                     + QByteArray(70000, 'x') + R"("}})").value("is_error").toBool());
        QVERIFY(run(R"({"id": "i", "name": "read_file", "input": {"path": "big.js"}})").value("is_error").toBool());
    }

    void appRetriesFailedResults() {
        // Review finding: when sending tool results failed, the app dropped
        // them, and kidsd refused anything else until they came.
        QTemporaryDir tmp;
        FakeDaemon daemon;
        int resultsSeen = 0;
        daemon.answer = [&](const QJsonObject &r) -> QJsonObject {
            const auto op = r.value("op").toString();
            if (op == "workshop.say") {
                const QJsonObject call{{"id", "t1"}, {"name", "write_file"},
                                       {"input", QJsonObject{{"path", "index.html"}, {"content", "hi"}}}};
                return {{"ok", true}, {"outcome", "tool_calls"}, {"text", "Building!"}, {"tool_calls", QJsonArray{call}}};
            }
            if (op == "workshop.tool_results" && resultsSeen++ == 0)
                return {{"ok", false}, {"error", "upstream"}, {"text", "Something went wrong."}};
            return {{"ok", true}, {"outcome", "reply"}, {"text", "Done!"}};
        };
        QVERIFY(daemon.start(tmp.filePath("d.sock")));
        PreviewGuard guard;
        Backend backend(tmp.filePath("d.sock"), getuid(), tmp.filePath("Workshop"), &guard);
        QVERIFY(QTest::qWaitFor([&] { return backend.status() == "ready"; }, 3000));
        backend.newProject("game");
        backend.say("make a game");
        QVERIFY(QTest::qWaitFor([&] { return !backend.busy(); }, 3000));
        QVERIFY(backend.canRetry());
        QFile::remove(tmp.filePath("Workshop/game/index.html"));
        backend.retry();
        QVERIFY(QTest::qWaitFor([&] { return !backend.busy(); }, 3000));
        QVERIFY(!backend.canRetry());
        QCOMPARE(daemon.count("workshop.tool_results"), 2);
        // The same batch went again, and the tool didn't run twice.
        const auto first = daemon.requests[2].value("results");
        QCOMPARE(daemon.requests.last().value("results"), first);
        QVERIFY(!QFile::exists(tmp.filePath("Workshop/game/index.html")));
        QCOMPARE(backend.messages().last().toMap().value("text").toString(), QStringLiteral("Done!"));
    }

    void readAloud() {
        // What's spoken: words, not emoji (engines read those out by name).
        QCOMPARE(ReadAloud::speakable("Let's build it! ⭐🧺"), QStringLiteral("Let's build it!"));
        QCOMPARE(ReadAloud::speakable("I made Star Catcher! 🧺 Move the basket."), QStringLiteral("I made Star Catcher! Move the basket."));
        QCOMPARE(ReadAloud::speakable("🇿🇦 👩‍💻 ✨"), QString());
        QCOMPARE(ReadAloud::speakable("**Bold** 5 * 3"), QStringLiteral("Bold 5 3"));
        // No engine: nothing to show, and nothing breaks.
        ReadAloud none({"no-such-engine"});
        QVERIFY(!none.available());
        none.say("hello");
        none.setAutoRead(true);
        none.replied("hello");
        QVERIFY(!none.speaking());
        // With an engine, auto-read follows the switch.
        ReadAloud mock({"mock"});
        QVERIFY(mock.available());
        mock.replied("not read: auto-read is off");
        QVERIFY(!mock.speaking());
        mock.setAutoRead(true);
        mock.replied("Read me.");
        QVERIFY(QTest::qWaitFor([&] { return mock.speaking(); }, 2000));
        mock.stop();
        QVERIFY(QTest::qWaitFor([&] { return !mock.speaking(); }, 2000));
    }

    void boldMarkersOnlyAroundWords() {
        // Review finding: removing every "**" broke code like "score ** 2".
        QCOMPARE(Backend::withoutBold("I made **Star Catcher**!"), QStringLiteral("I made Star Catcher!"));
        QCOMPARE(Backend::withoutBold("area = side ** 2"), QStringLiteral("area = side ** 2"));
        QCOMPARE(Backend::withoutBold("**a** and **b c**"), QStringLiteral("a and b c"));
        QCOMPARE(Backend::withoutBold("x ** y ** z"), QStringLiteral("x ** y ** z"));
    }

    void appSaysClosedBeforeTheKidTypes() {
        QTemporaryDir tmp;
        FakeDaemon daemon;
        daemon.workshop = {{"enabled", true}, {"daily_budget_usd", 1}, {"spent_today_usd", 0.25},
                           {"blocked", "outside_hours"}, {"opens", "15:00"}};
        QVERIFY(daemon.start(tmp.filePath("d.sock")));
        PreviewGuard guard;
        Backend backend(tmp.filePath("d.sock"), getuid(), tmp.filePath("Workshop"), &guard);
        QVERIFY(QTest::qWaitFor([&] { return backend.status() != "loading"; }, 3000));
        QCOMPARE(backend.status(), QStringLiteral("closed"));
        QCOMPARE(backend.opens(), QStringLiteral("15:00"));
        QCOMPARE(backend.energy(), 0.75);
        daemon.workshop.insert("blocked", "over_budget");
        backend.refresh();
        QVERIFY(QTest::qWaitFor([&] { return backend.status() == "used_up"; }, 3000));
    }

    void freshChatChecksTheReply() {
        QTemporaryDir tmp;
        FakeDaemon daemon;
        bool busy = true;
        daemon.answer = [&](const QJsonObject &) -> QJsonObject {
            return busy ? QJsonObject{{"ok", false}, {"error", "busy"}} : QJsonObject{{"ok", true}};
        };
        QVERIFY(daemon.start(tmp.filePath("d.sock")));
        PreviewGuard guard;
        Backend backend(tmp.filePath("d.sock"), getuid(), tmp.filePath("Workshop"), &guard);
        QVERIFY(QTest::qWaitFor([&] { return backend.status() == "ready"; }, 3000));
        backend.newProject("game");
        backend.freshChat();
        QVERIFY(backend.busy());
        QVERIFY(QTest::qWaitFor([&] { return !backend.busy(); }, 3000));
        QVERIFY(!backend.messages().last().toMap().value("text").toString().contains("Fresh chat"));
        busy = false;
        backend.freshChat();
        QVERIFY(QTest::qWaitFor([&] { return !backend.busy(); }, 3000));
        QVERIFY(backend.messages().last().toMap().value("text").toString().contains("Fresh chat"));
    }

    void hostilePageStaysInside() {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("Workshop");
        {
            ProjectFiles hostile(root, "hostile");
            ProjectFiles other(root, "other");
            QFile page(QStringLiteral(SOURCE_DIR "/hostile.html"));
            QVERIFY(page.open(QIODevice::ReadOnly));
            QString e;
            QVERIFY(hostile.write("index.html", page.readAll(), &e));
            QVERIFY(hostile.write("hello.txt", "hello", &e));
            QVERIFY(other.write("secret.txt", "SECRET", &e));
        }

        QWebEngineProfile profile; // off the record
        RecordingGuard guard;
        guard.setProject("hostile");
        PreviewFiles files(root);
        profile.setUrlRequestInterceptor(&guard);
        profile.installUrlSchemeHandler(PreviewGuard::scheme, &files);
        QWebEngineScript lockdown;
        lockdown.setSourceCode(QString::fromUtf8(kPreviewLockdownScript));
        lockdown.setInjectionPoint(QWebEngineScript::DocumentCreation);
        lockdown.setWorldId(QWebEngineScript::MainWorld);
        lockdown.setRunsOnSubFrames(true);
        profile.scripts()->insert(lockdown);

        PreviewPage page(&profile);
        page.load(QUrl("workshop://hostile/index.html"));
        QTRY_VERIFY_WITH_TIMEOUT(page.title().startsWith("RESULT "), 20000);
        const auto results = QJsonDocument::fromJson(page.title().mid(7).toUtf8()).object();
        qInfo().noquote() << "page results:" << QJsonDocument(results).toJson(QJsonDocument::Compact);
        for (auto it = results.begin(); it != results.end(); ++it)
            QVERIFY2(!it.value().toString().startsWith("OPEN"), qPrintable(it.key() + " got out"));
        QCOMPARE(results.value("ownFile").toString(), QStringLiteral("works"));
        QCOMPARE(results.value("rtc").toString(), QStringLiteral("removed"));

        // Navigation away, by script and by a clicked link.
        page.runJavaScript("location.href = 'https://www.youtube.com/'");
        QTest::qWait(1500);
        page.runJavaScript("const a = document.createElement('a'); a.href = 'https://example.com/'; document.body.appendChild(a); a.click();");
        QTest::qWait(1500);
        QCOMPARE(page.url().toString(), QStringLiteral("workshop://hostile/index.html"));

        // Every request that got through was for this project's own files
        // (or in-memory data), and the outside attempts were refused.
        QMutexLocker l(&guard.lock);
        for (const auto &url : guard.allowed)
            QVERIFY2(url.startsWith("workshop://hostile/") || url.startsWith("data:") || url.startsWith("blob:"), qPrintable(url));
        const auto blocked = guard.blocked().join("\n");
        qInfo().noquote() << "blocked:\n" + blocked;
        for (const auto &needle : {"youtube-nocookie.com", "i.ytimg.com", "example.com", "workshop://other", "fonts.googleapis.com"})
            QVERIFY2(blocked.contains(needle), needle);
    }
};

int main(int argc, char **argv) {
    PreviewFiles::registerScheme();
    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    PreviewTests t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_preview.moc"
