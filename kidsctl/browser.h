#pragma once

#include "browserpolicy.h"
#include "settings.h"

#include <QStringList>

int browserCommand(const QStringList &args, const Settings &settings, const BrowserPolicy &policy,
                   const QString &onlyKid, const QString &policyDir, bool dryRun);
