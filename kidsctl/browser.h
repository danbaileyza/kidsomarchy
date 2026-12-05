#pragma once

#include "browserpolicy.h"
#include "settings.h"

#include <QStringList>

// A line in a kid's chromium-flags.conf that loads extensions (Omarchy's
// own). The kid policy blocks extensions, so each would bring up a "Failed to
// load extension" box. The same pattern finds and removes them (sed and
// QRegularExpression both read it).
inline constexpr char kExtensionFlagLine[] = "^[[:space:]]*--load-extension";

// Removes those lines from the kid's file, as the kid, so their own links
// can't point it anywhere else. Needs root.
bool dropExtensionFlags(const QString &user, QString *error);

int browserCommand(const QStringList &args, const Settings &settings, const BrowserPolicy &policy,
                   const QString &onlyKid, const QString &policyDir, bool dryRun);
