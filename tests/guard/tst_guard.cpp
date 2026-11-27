// The Kids TV guard: what the web view may load and where it may navigate.

#include "guard.h"

#include <QtTest>

class GuardTests : public QObject {
    Q_OBJECT
    const QSet<QString> approved{"aqz-KE-bpKQ"};

    bool allow(const char *url, Guard::Kind kind, bool armed = false) { return Guard::allow(QUrl(url), kind, approved, armed); }

private slots:
    void mainFrameIsOnlyOurPage() {
        QVERIFY(allow("data:text/html,hi", Guard::Kind::MainFrame, true));
        QVERIFY(!allow("data:text/html,hi", Guard::Kind::MainFrame, false));
        QVERIFY(!allow("https://kidstv.invalid/", Guard::Kind::MainFrame, true));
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
        // Review findings: playlist parameters, ports and login details.
        QVERIFY(allow("https://www.youtube-nocookie.com/embed/aqz-KE-bpKQ?enablejsapi=1&origin=x", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com/embed/aqz-KE-bpKQ?playlist=dQw4w9WgXcQ", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com/embed/aqz-KE-bpKQ?list=PL123", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com/embed/aqz-KE-bpKQ?listType=search&list=cats", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://www.youtube-nocookie.com:8443/embed/aqz-KE-bpKQ", Guard::Kind::SubFrame));
        QVERIFY(!allow("https://user@www.youtube-nocookie.com/embed/aqz-KE-bpKQ", Guard::Kind::SubFrame));
    }

    void playerResourcesOnly() {
        QVERIFY(allow("https://www.youtube.com/iframe_api", Guard::Kind::Other));
        QVERIFY(allow("https://rr2---sn-x.googlevideo.com/videoplayback", Guard::Kind::Other));
        QVERIFY(allow("https://i.ytimg.com/vi/aqz-KE-bpKQ/hqdefault.jpg", Guard::Kind::Other));
        QVERIFY(!allow("http://www.youtube.com/iframe_api", Guard::Kind::Other));
        QVERIFY(!allow("https://static.doubleclick.net/instream/ad_status.js", Guard::Kind::Other));
        QVERIFY(!allow("https://evil-youtube.com/x.js", Guard::Kind::Other));
        QVERIFY(!allow("https://www.youtube.com/sw.js", Guard::Kind::Blocked));
    }
};

QTEST_GUILESS_MAIN(GuardTests)
#include "tst_guard.moc"
