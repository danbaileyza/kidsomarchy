#pragma once

#include <QString>
#include <functional>
#include <sys/types.h>

class Settings;

// Who is on the other end of a local socket. The daemon runs as its own
// system user and every kid has their own Unix account, so the kernel's
// answer (SO_PEERCRED) is trustworthy: a kid cannot claim to be a sibling.
namespace Identity {

// The peer's uid, or -1 if the kernel won't say.
qint64 peerUid(qintptr socketDescriptor);

using UserLookup = std::function<QString(uid_t)>;
QString systemUserName(uid_t uid);

// The kid's account name for this uid, or empty if the uid isn't a kid in
// the parent's settings. `devUid`/`devKid` let a developer run the daemon as
// themselves and be treated as one kid; production never sets them.
QString resolveKid(qint64 uid, const Settings &settings, const UserLookup &lookup = systemUserName,
                   qint64 devUid = -1, const QString &devKid = {});

} // namespace Identity
