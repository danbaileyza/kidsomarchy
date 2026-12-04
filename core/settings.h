#pragma once

#include "screentime.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTime>

#include "browserpolicy.h"

class ModelCatalog;

struct WorkshopSettings {
    bool enabled = false;
    QString model;
    QString effort;
    double dailyBudgetUsd = 1.0;
    QTime start{0, 0};
    QTime end{0, 0}; // start == end: open all day
    bool refusalFallback = true;

    bool withinHours(const QTime &now) const;
};

// What a kid's own desktop allows. Enforced by `kidsctl programs apply`.
struct DesktopSettings {
    bool terminal = false; // terminal apps; off unless a parent turns it on
    // Which of Kids Home's games to show, by id (data/games.json). Unset:
    // every game that's installed.
    QStringList games;
    bool gamesSet = false;

    // Applies the keys in `o` over `result`; a rejected value leaves it as it was.
    static bool parse(const QJsonObject &o, DesktopSettings &result, QString *error);
};

struct Kid {
    QString user;
    QString name;
    int age = 0;
    QJsonObject workshopOverrides;
    QJsonObject browserOverrides;
    QJsonObject desktopOverrides;
    QJsonObject timeOverrides;
};

struct Video {
    QString id;
    QString title;
    QStringList kids; // user names, or "*" for every kid
};

// The parent's settings: which accounts are kids, and what each may use.
// The file is the parent's (root-owned in production); kids only ever see the
// answers the daemon gives them about themselves.
class Settings {
public:
    bool load(const QString &path, const ModelCatalog &models, QString *error = nullptr);
    bool loadJson(const QJsonObject &root, const ModelCatalog &models, QString *error = nullptr);

    const Kid *kid(const QString &user) const;
    QList<Kid> kids() const { return m_kids; }

    // The machine-wide Workshop settings with this kid's overrides applied.
    WorkshopSettings workshopFor(const QString &user) const;
    QList<Video> videosFor(const QString &user) const;
    // The machine-wide browser settings with this kid's overrides applied.
    BrowserSettings browserFor(const QString &user) const;
    DesktopSettings desktopFor(const QString &user) const;
    TimeSettings timeFor(const QString &user) const;

    QJsonObject json() const { return m_root; }

    // Validates one Workshop object (machine-wide or a kid's overrides) and
    // fills `out`. Shared with kidsctl, so a bad value is refused when the
    // parent sets it, not discovered later by the daemon.
    static bool parseWorkshop(const QJsonObject &o, const ModelCatalog &models, WorkshopSettings &out,
                              QString *error);

private:
    QJsonObject m_root;
    QList<Kid> m_kids;
    WorkshopSettings m_workshop;
    QList<Video> m_videos;
    BrowserSettings m_browser;
    DesktopSettings m_desktop;
    TimeSettings m_time;
    const ModelCatalog *m_models = nullptr;
};
