#pragma once

#include "models.h"

#include <QString>

// `kidsctl setup`: looks at what's set up on this computer and prints only
// the steps still to do, each with the command for it. Needs no root, so it
// can run at the end of bin/install and any time after; what it can't see
// without root (the API key) it says so.
int setupCommand(const QString &settingsPath, const ModelCatalog &models, const QString &root = {});
