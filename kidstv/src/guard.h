#pragma once

#include <QMutex>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QtWebEngineCore/QWebEngineUrlRequestInterceptor>

// Decides every request the Kids TV web view makes. The page is ours; the
// only frame allowed inside it is YouTube's privacy-enhanced player for a
// video the parent approved; and the player may fetch what it needs to play,
// but nothing may navigate anywhere else: not youtube.com, not a channel,
// not a recommendation, not a new window.
class Guard : public QWebEngineUrlRequestInterceptor {
public:
    enum class Kind { MainFrame, SubFrame, Other };

    static constexpr const char *pageOrigin = "https://kidstv.local/";

    void setApproved(const QSet<QString> &videoIds);
    void interceptRequest(QWebEngineUrlRequestInfo &info) override;

    // The rule itself, separate from Qt's request object so it can be tested.
    static bool allow(const QUrl &url, Kind kind, const QSet<QString> &approved);

private:
    QMutex m_mutex; // interceptRequest runs on WebEngine's IO thread
    QSet<QString> m_approved;
};
