#include "preview.h"

#include "projectfiles.h"

#include <QBuffer>
#include <QMutexLocker>
#include <QtWebEngineCore/QWebEngineUrlRequestJob>
#include <QtWebEngineCore/QWebEngineUrlScheme>

void PreviewGuard::setProject(const QString &project) {
    QMutexLocker lock(&m_mutex);
    m_project = project;
}

bool PreviewGuard::allow(const QUrl &url, const QString &project) {
    const auto s = url.scheme();
    // In-memory content the page makes itself (canvas images, generated
    // sounds) never leaves the machine.
    if (s == "data" || s == "blob") return true;
    return s == scheme && !project.isEmpty() && url.host() == project && url.port() == -1 && url.userInfo().isEmpty();
}

bool PreviewGuard::allowNavigation(const QUrl &url, const QString &project) {
    return url.scheme() == scheme && allow(url, project);
}

void PreviewGuard::interceptRequest(QWebEngineUrlRequestInfo &info) {
    QMutexLocker lock(&m_mutex);
    if (allow(info.requestUrl(), m_project)) return;
    info.block(true);
    if (m_blocked.size() < 500) m_blocked << info.requestUrl().toString(QUrl::RemoveQuery).left(200);
}

QStringList PreviewGuard::blocked() const {
    QMutexLocker lock(&m_mutex);
    return m_blocked;
}

void PreviewFiles::registerScheme() {
    QWebEngineUrlScheme s(PreviewGuard::scheme);
    s.setSyntax(QWebEngineUrlScheme::Syntax::Host);
    // A secure context, so canvas, audio and the like work, but no CORS
    // access to anything and no access to local files.
    // FetchApiAllowed lets a page fetch() its own files (levels, sounds);
    // the guard still refuses every other project and site.
    s.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::FetchApiAllowed);
    QWebEngineUrlScheme::registerScheme(s);
}

void PreviewFiles::requestStarted(QWebEngineUrlRequestJob *job) {
    const auto url = job->requestUrl();
    ProjectFiles files(m_root, url.host());
    if (!files.isOpen()) return job->fail(QWebEngineUrlRequestJob::UrlNotFound);
    auto path = url.path(QUrl::FullyDecoded);
    if (path.startsWith('/')) path.remove(0, 1);
    if (path.isEmpty()) path = QStringLiteral("index.html");
    QByteArray data;
    QString error;
    if (!files.read(path, ProjectFiles::maxFileBytes, &data, &error))
        return job->fail(QWebEngineUrlRequestJob::UrlNotFound);
    auto *buffer = new QBuffer(job);
    buffer->setData(data);
    job->reply(ProjectFiles::mimeType(path).toUtf8(), buffer);
}

const char *const kPreviewLockdownScript = R"js(
(function () {
  // Peer-to-peer connections don't go through the request guard; nothing a
  // kid builds here needs them.
  for (const name of ["RTCPeerConnection", "webkitRTCPeerConnection", "RTCDataChannel",
                      "WebTransport", "PresentationRequest"]) {
    try { Object.defineProperty(window, name, { value: undefined, configurable: false }); } catch (e) {}
  }
  try { Object.defineProperty(navigator, "serviceWorker", { value: undefined, configurable: false }); } catch (e) {}
  // No new windows: the preview is one page.
  try { Object.defineProperty(window, "open", { value: function () { return null; }, configurable: false }); } catch (e) {}
})();
)js";
