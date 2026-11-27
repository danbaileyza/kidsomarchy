#include "guard.h"

#include <QDebug>
#include <QMutexLocker>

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

bool Guard::allow(const QUrl &url, Kind kind, const QSet<QString> &approved) {
    const auto scheme = url.scheme();
    const auto host = url.host();
    switch (kind) {
    case Kind::MainFrame:
        // Our own page, loaded from memory with a fixed https base URL so the
        // player sees a proper origin.
        return scheme == "data" || url.toString().startsWith(pageOrigin);
    case Kind::SubFrame: {
        // Only the player, and only for an approved video.
        if (scheme != "https" || host != "www.youtube-nocookie.com") return false;
        const auto path = url.path();
        if (!path.startsWith("/embed/")) return false;
        return approved.contains(path.mid(7));
    }
    case Kind::Other:
        return scheme == "data" || scheme == "blob" || (scheme == "https" && playerHost(host));
    }
    return false;
}

void Guard::setApproved(const QSet<QString> &videoIds) {
    QMutexLocker lock(&m_mutex);
    m_approved = videoIds;
}

void Guard::interceptRequest(QWebEngineUrlRequestInfo &info) {
    Kind kind = Kind::Other;
    if (info.resourceType() == QWebEngineUrlRequestInfo::ResourceTypeMainFrame) kind = Kind::MainFrame;
    else if (info.resourceType() == QWebEngineUrlRequestInfo::ResourceTypeSubFrame) kind = Kind::SubFrame;
    QSet<QString> approved;
    {
        QMutexLocker lock(&m_mutex);
        approved = m_approved;
    }
    if (!allow(info.requestUrl(), kind, approved)) {
        if (qEnvironmentVariableIsSet("KIDSTV_DEBUG"))
            qInfo().noquote() << "kidstv: blocked" << int(kind) << info.requestUrl().toString(QUrl::RemoveQuery);
        info.block(true);
    }
}
