// The Kids TV guard: what the web view may load and where it may navigate.

#include "guard.h"

#include <QtTest>

class GuardTests : public QObject {
    Q_OBJECT
    const QSet<QString> approved{"aqz-KE-bpKQ"};

    bool allow(const char *url, Guard::Kind kind) { return Guard::allow(QUrl(url), kind, approved); }

private slots:
    void mainFrameIsOnlyOurPage() {
        QVERIFY(allow("data:text/html,hi", Guard::Kind::MainFrame));
        QVERIFY(allow("https://kidstv.local/", Guard::Kind::MainFrame));
        QVERIFY(!allow("https://www.youtube.com/watch?v=aqz-KE-bpKQ", Guard::Kind::MainFrame));
        QVERIFY(!allow("https://www.youtube.com/", Guard::Kind::MainFrame));
        QVERIFY(!allow("https://kidstv.local.evil.example/", Guard::Kind::MainFrame));
    }

    void onlyApprovedEmbeds() {
        QVERIFY(allow("https://www.youtube-nocookie.com/embed/aqz-KE-bpKQ?rel=0", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube.com/embed/aqz-KE-bpKQ", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com/watch?v=aqz-KE-bpKQ", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://googleads.g.doubleclick.net/pagead/", Guard::Kind::SubFrame));
    }

    void playerResourcesOnly() {
        QVERIFY(allow("https://www.youtube.com/iframe_api", Guard::Kind::Other));
        QVERIFY(allow("https://rr2---sn-x.googlevideo.com/videoplayback", Guard::Kind::Other));
        QVERIFY(allow("https://i.ytimg.com/vi/aqz-KE-bpKQ/hqdefault.jpg", Guard::Kind::Other));
        QVERIFY(!allow("http://www.youtube.com/iframe_api", Guard::Kind::Other));
        QVERIFY(!allow("https://static.doubleclick.net/instream/ad_status.js", Guard::Kind::Other));
        QVERIFY(!allow("https://evil-youtube.com/x.js", Guard::Kind::Other));
    }
};

QTEST_GUILESS_MAIN(GuardTests)
#include "tst_guard.moc"
