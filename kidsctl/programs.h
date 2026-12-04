#pragma once

#include "settings.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <sys/types.h>

// Programs a kid's account may not run or read.
//
// Downloaders, for every kid: yt-dlp is what lets mpv (and anything else)
// play a YouTube link from the terminal, around Kids TV and the browser
// block. mpv itself stays usable for local videos: without yt-dlp it can't
// open YouTube pages.
//
// Terminals, for each kid whose desktop.terminal is off (the default).
//
// Each program gets a "no access" ACL entry per kid. Denying read as well as
// execute matters: yt-dlp is a Python zip app, so `python3 /usr/bin/yt-dlp`
// would otherwise still run it. Package upgrades replace the files and drop
// their ACLs, so a pacman hook runs `kidsctl programs apply` after each one.
extern const QStringList kDownloaders;
extern const QStringList kTerminals;

// Gives each uid in `deny` a no-access entry and removes the entries for the
// uids in `release`. Every other entry, and the owner, group and other
// permissions, are left as they are.
bool denyUsers(const QString &path, const QList<uid_t> &deny, const QList<uid_t> &release, QString *error);

// The uids with a no-access entry on the file.
QList<uid_t> deniedUsers(const QString &path, QString *error);

// Who to block and release on one program. `recorded` is who kidsctl blocked
// there before; with `onlyTheseKids` (--kid), other recorded kids are left
// alone. `record` is what to remember afterwards.
struct KidAccess {
    uid_t uid;
    bool allowed; // desktop.terminal on, for a terminal program
};
struct ProgramPlan {
    QList<uid_t> deny, release, record;
};
ProgramPlan planProgram(const QList<KidAccess> &kids, const QList<uid_t> &recorded, bool onlyTheseKids);

// What kidsctl blocked, per program path; reads the first version's format too.
QHash<QString, QList<uid_t>> loadManaged(const QString &path);

// The accounts kidsctl blocked are recorded in <stateDir>/programs-blocked.json.
int programsCommand(const QStringList &args, const Settings &settings, const QString &root, const QString &stateDir,
                    const QString &onlyKid, bool dryRun);
