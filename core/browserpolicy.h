#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

// What the kids' Chromium may open.
//
// "blocklist" (the default) blocks the chosen groups of sites, YouTube first.
// It is easy to live with but can be worked around: sites that replay YouTube
// keep appearing, and a list can't name them all.
// "allowlist" opens only the starter list plus sites the parent adds, which
// can't be worked around that way, and suits younger kids.
struct BrowserSettings {
    QString mode = QStringLiteral("blocklist");
    QStringList blockGroups{QStringLiteral("youtube"), QStringLiteral("youtube-mirrors"), QStringLiteral("feeds")};
    QStringList extraBlock; // more hosts to block, in either mode
    QStringList allow;      // in allowlist mode, sites added to the starter list

    static bool parse(const QJsonObject &o, BrowserSettings &out, QString *error);
    static bool validHost(const QString &host);
};

// One website a kid can open from Kids Home.
struct Site {
    QString host;
    QString name;  // "PBS Kids"; the host when the data has no name for it
    QString emoji; // shown when the site's own icon can't be loaded
};

class BrowserPolicy {
public:
    bool load(const QString &path, QString *error = nullptr);
    bool loadJson(const QJsonObject &root, QString *error = nullptr);

    QStringList groups() const { return m_groups.keys(); }
    QString groupLabel(const QString &group) const;

    // The finished managed-policy JSON, or an empty object and an error.
    QJsonObject render(const BrowserSettings &settings, QString *error = nullptr) const;

    // Chromium's id for an unpacked extension loaded from `path`: the first
    // 16 bytes of the SHA-256 of its manifest key (or, without one, of the
    // path), written in the letters a to p.
    static QString unpackedExtensionId(const QString &path);

    // The sites to offer a kid as tiles: the starter list, then the sites the
    // parent added for them, without repeats.
    QList<Site> sitesFor(const BrowserSettings &settings) const;

private:
    QJsonObject m_policy;
    QStringList m_allowedUnpacked;
    QJsonObject m_groups;
    QStringList m_starter;
    QJsonObject m_siteInfo;
};
