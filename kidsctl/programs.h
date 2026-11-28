#pragma once

#include "settings.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <sys/types.h>

// Programs a kid's account may not run or read. yt-dlp is what lets mpv
// (and anything else) play a YouTube link from the terminal, around Kids TV
// and the browser block. mpv itself stays usable for local videos: without
// yt-dlp it can't open YouTube pages.
//
// Each program gets a "no access" ACL entry per kid. Denying read as well as
// execute matters: yt-dlp is a Python zip app, so `python3 /usr/bin/yt-dlp`
// would otherwise still run it. Package upgrades replace the file and drop
// its ACL, so a pacman hook runs `kidsctl programs apply` after each one.
extern const QStringList kBlockedPrograms;

// Replaces the file's named-user entries with a no-access entry for each uid.
// The owner, group and other permissions are left as they are.
bool denyUsers(const QString &path, const QList<uid_t> &uids, QString *error);

// The uids with a no-access entry on the file.
QList<uid_t> deniedUsers(const QString &path, QString *error);

int programsCommand(const QStringList &args, const Settings &settings, const QString &root, bool dryRun);
