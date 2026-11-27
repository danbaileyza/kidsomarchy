// The Workshop preview must show only the project: a hostile page tries every
// way out, and the test checks both what the page saw and every request the
// guard let through.

#include "backend.h"
#include "preview.h"
#include "projectfiles.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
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
