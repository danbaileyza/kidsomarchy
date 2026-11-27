#pragma once

#include <QMutex>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QtWebEngineCore/QWebEngineUrlRequestInterceptor>
#include <QtWebEngineCore/QWebEngineUrlSchemeHandler>

// The Workshop preview shows what the kid and the model made, and nothing
// else. Pages are served from the project through the workshop:// scheme
// (workshop://<project>/index.html) by PreviewFiles, which reads them with
// ProjectFiles, so a page can't reach other files on the computer. The guard
// refuses every request that isn't for the current project: no websites, no
// YouTube, no WebSockets, no other projects, no file:// at all.
class PreviewGuard : public QWebEngineUrlRequestInterceptor {
public:
    static constexpr const char *scheme = "workshop";

    void setProject(const QString &project);
    void interceptRequest(QWebEngineUrlRequestInfo &info) override;

    static bool allow(const QUrl &url, const QString &project);
    // Whether the preview may navigate to `url` at all: only to the current
    // project's own pages. Checked before navigation starts, so the page is
    // never replaced, not even by an error page.
    static bool allowNavigation(const QUrl &url, const QString &project);

    // What was refused, for tests and debugging.
    QStringList blocked() const;

private:
    mutable QMutex m_mutex;
    QString m_project;
    QStringList m_blocked;
};

class PreviewFiles : public QWebEngineUrlSchemeHandler {
public:
    explicit PreviewFiles(QString workshopRoot) : m_root(std::move(workshopRoot)) {}
    void requestStarted(QWebEngineUrlRequestJob *job) override;

    // Registers the scheme; must run before the application object exists.
    static void registerScheme();

private:
    QString m_root;
};

// Run in every preview frame before the page's own scripts: removes the
// browser features that open connections the request guard can't see.
extern const char *const kPreviewLockdownScript;
