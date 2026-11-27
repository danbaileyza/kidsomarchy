#include "guard.h"

#include <QDebug>
#include <QMutexLocker>
#include <QUrlQuery>

namespace {

bool hostIs(const QString &host, const QString &domain) {
    return host == domain || host.endsWith('.' + domain);
}

// Hosts the embedded player fetches scripts, images, video and its own API
// calls from. Found by watching a real playback; anything else is blocked.
bool playerHost(const QString &host) {
    static const QStringList domains{
        "youtube.com", "youtube-nocookie.com", "ytimg.com", "googlevideo.com",
        "ggpht.com", "gstatic.com", "googleapis.com",
    };
    for (const auto &d : domains)
        if (hostIs(host, d)) return true;
    return false;
}

} // namespace

bool Guard::allow(const QUrl &url, Kind kind, const QSet<QString> &approved, bool pageLoadArmed) {
    const auto scheme = url.scheme();
    const auto host = url.host();
    const bool plain = url.port() == -1 && url.userInfo().isEmpty();
    switch (kind) {
    case Kind::MainFrame:
        // Only our own page, loaded from memory, and only when the app has
        // just asked for it. Nothing else ever replaces the page.
        return scheme == "data" && pageLoadArmed;
    case Kind::SubFrame: {
        // Only the player, only for an approved video, and without the
        // parameters that would turn it into a playlist or a search.
        if (scheme != "https" || host != "www.youtube-nocookie.com" || !plain) return false;
        const auto path = url.path();
        if (!path.startsWith("/embed/") || !approved.contains(path.mid(7))) return false;
        const QUrlQuery query(url);
        for (const auto &key : {"list", "playlist", "listType"})
            if (query.hasQueryItem(key)) return false;
        return true;
    }
    case Kind::Other:
        return scheme == "data" || scheme == "blob" || (scheme == "https" && plain && playerHost(host));
    case Kind::Blocked:
        return false;
    }
    return false;
}

void Guard::setApproved(const QSet<QString> &videoIds) {
    QMutexLocker lock(&m_mutex);
    m_approved = videoIds;
}

void Guard::armPageLoad() {
    QMutexLocker lock(&m_mutex);
    m_armed = true;
}

void Guard::interceptRequest(QWebEngineUrlRequestInfo &info) {
    using R = QWebEngineUrlRequestInfo;
    Kind kind = Kind::Blocked;
    switch (info.resourceType()) {
    case R::ResourceTypeMainFrame: kind = Kind::MainFrame; break;
    case R::ResourceTypeSubFrame: kind = Kind::SubFrame; break;
    // What a video player fetches. Everything else (workers, plug-ins,
    // <object>, navigation preloads, unknown types) is refused.
    case R::ResourceTypeScript:
    case R::ResourceTypeStylesheet:
    case R::ResourceTypeImage:
    case R::ResourceTypeFontResource:
    case R::ResourceTypeMedia:
    case R::ResourceTypeXhr:
    case R::ResourceTypeSubResource:
    case R::ResourceTypeFavicon:
    case R::ResourceTypePing:
        kind = Kind::Other;
        break;
    default:
        break;
    }
    QSet<QString> approved;
    bool armed = false;
    {
        QMutexLocker lock(&m_mutex);
        approved = m_approved;
        armed = m_armed;
        if (kind == Kind::MainFrame) m_armed = false; // one load per arming
    }
    if (!allow(info.requestUrl(), kind, approved, armed)) {
        if (qEnvironmentVariableIsSet("KIDSTV_DEBUG"))
            qInfo().noquote() << "kidstv: blocked type" << int(info.resourceType()) << info.requestUrl().toString(QUrl::RemoveQuery).left(120);
        info.block(true);
    }
}
