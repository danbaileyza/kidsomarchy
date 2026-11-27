#include "identity.h"

#include "settings.h"

#include <pwd.h>
#include <sys/socket.h>

namespace Identity {

qint64 peerUid(qintptr socketDescriptor) {
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (getsockopt(static_cast<int>(socketDescriptor), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return -1;
    return cred.uid;
}

QString systemUserName(uid_t uid) {
    const struct passwd *pw = getpwuid(uid);
    return pw ? QString::fromLocal8Bit(pw->pw_name) : QString();
}

QString resolveKid(qint64 uid, const Settings &settings, const UserLookup &lookup, qint64 devUid,
                   const QString &devKid) {
    if (uid < 0) return {};
    if (devUid >= 0 && uid == devUid && settings.kid(devKid)) return devKid;
    // Root and system accounts are never kids, even if a settings file names
    // them, so a typo can't hand a kid profile's limits to the wrong account.
    if (uid < 1000) return {};
    const auto user = lookup(static_cast<uid_t>(uid));
    return settings.kid(user) ? user : QString();
}

} // namespace Identity
