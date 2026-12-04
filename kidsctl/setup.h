#pragma once

#include "models.h"

#include <QString>

// The account SDDM logs in by itself, and the file that says so, following
// SDDM's own order of settings files. Both empty when there's none.
struct Autologin {
    QString user;
    QString file;
};
Autologin findAutologin(const QString &root = {});

// `kidsctl setup`: looks at what's set up on this computer and prints only
// the steps still to do, each with the command for it. Needs no root, so it
// can run at the end of bin/install and any time after; what it can't see
// without root (the API key) it says so.
int setupCommand(const QString &settingsPath, const ModelCatalog &models, const QString &root = {});
