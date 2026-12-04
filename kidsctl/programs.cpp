#include "programs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>

#include <acl/libacl.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <pwd.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <unistd.h>

const QStringList kBlockedPrograms{
    "/usr/bin/yt-dlp",
    "/usr/bin/youtube-dl",
};

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}

QString errnoText() {
    return QString::fromLocal8Bit(strerror(errno));
}

} // namespace

bool denyUsers(const QString &path, const QList<uid_t> &deny, const QList<uid_t> &release, QString *error) {
    // Work on an open descriptor of a regular file, so a symlink swapped in
    // can't redirect the change.
    const int fd = ::open(path.toLocal8Bit().constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return fail(error, QStringLiteral("cannot open %1: %2").arg(path, errnoText()));
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return fail(error, QStringLiteral("%1 isn't a plain file").arg(path));
    }
    // The owner's own permissions win over a named entry, so a kid who owns
    // the file can't be blocked from it this way.
    if (deny.contains(st.st_uid)) {
        ::close(fd);
        return fail(error, QStringLiteral("%1 is owned by a kid's account, so it can't be blocked for them").arg(path));
    }

    acl_t acl = acl_get_fd(fd);
    if (!acl) {
        ::close(fd);
        return fail(error, QStringLiteral("cannot read the permissions of %1: %2").arg(path, errnoText()));
    }
    // Only entries for the accounts kidsctl manages change: those it denies
    // now (replaced), and those it denied before and no longer should
    // (removed). Anyone else's entries, an administrator's included, stay.
    QList<acl_entry_t> drop;
    int otherNamed = 0;
    acl_entry_t entry;
    for (int which = ACL_FIRST_ENTRY; acl_get_entry(acl, which, &entry) == 1; which = ACL_NEXT_ENTRY) {
        acl_tag_t tag;
        if (acl_get_tag_type(entry, &tag) != 0) continue;
        if (tag == ACL_GROUP) ++otherNamed;
        if (tag != ACL_USER) continue;
        auto *q = static_cast<uid_t *>(acl_get_qualifier(entry));
        if (!q) continue;
        if (deny.contains(*q) || release.contains(*q)) drop << entry;
        else ++otherNamed;
        acl_free(q);
    }
    bool ok = true;
    for (const auto e : drop) ok = ok && acl_delete_entry(acl, e) == 0;
    for (const uid_t uid : deny) {
        if (!ok) break;
        acl_entry_t added;
        acl_permset_t perms;
        ok = acl_create_entry(&acl, &added) == 0 && acl_set_tag_type(added, ACL_USER) == 0
             && acl_set_qualifier(added, &uid) == 0 && acl_get_permset(added, &perms) == 0
             && acl_clear_perms(perms) == 0 && acl_set_permset(added, perms) == 0;
    }
    // A mask is needed while there are named entries; computed from the
    // group class, it leaves the group's own permissions as they were.
    if (ok && (!deny.isEmpty() || otherNamed > 0)) ok = acl_calc_mask(&acl) == 0;
    if (ok) ok = acl_valid(acl) == 0 && acl_set_fd(fd, acl) == 0;
    const auto why = errnoText();
    acl_free(acl);
    ::close(fd);
    if (!ok) return fail(error, QStringLiteral("cannot change the permissions of %1: %2 (try sudo)").arg(path, why));
    return true;
}

QList<uid_t> deniedUsers(const QString &path, QString *error) {
    QList<uid_t> denied;
    acl_t acl = acl_get_file(path.toLocal8Bit().constData(), ACL_TYPE_ACCESS);
    if (!acl) {
        fail(error, QStringLiteral("cannot read the permissions of %1: %2").arg(path, errnoText()));
        return denied;
    }
    acl_entry_t entry;
    for (int which = ACL_FIRST_ENTRY; acl_get_entry(acl, which, &entry) == 1; which = ACL_NEXT_ENTRY) {
        acl_tag_t tag;
        acl_permset_t perms;
        if (acl_get_tag_type(entry, &tag) != 0 || tag != ACL_USER || acl_get_permset(entry, &perms) != 0) continue;
        if (acl_get_perm(perms, ACL_READ) || acl_get_perm(perms, ACL_WRITE) || acl_get_perm(perms, ACL_EXECUTE)) continue;
        if (auto *q = static_cast<uid_t *>(acl_get_qualifier(entry))) {
            denied << *q;
            acl_free(q);
        }
    }
    acl_free(acl);
    return denied;
}

QList<uid_t> loadManaged(const QString &path) {
    QList<uid_t> uids;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return uids;
    for (const auto &v : QJsonDocument::fromJson(file.readAll()).object().value("uids").toArray())
        if (v.toInteger(-1) >= 1000) uids << uid_t(v.toInteger());
    return uids;
}

bool saveManaged(const QString &path, QList<uid_t> uids, QString *error) {
    // The state folder belongs to kidsd's service, which may not have run
    // yet; systemd gives it the right owner when it first starts.
    const auto dir = QFileInfo(path).absolutePath();
    if (!QFileInfo::exists(dir) && !QDir().mkpath(dir))
        return fail(error, QStringLiteral("cannot create %1 (try sudo)").arg(dir));
    std::sort(uids.begin(), uids.end());
    uids.erase(std::unique(uids.begin(), uids.end()), uids.end());
    QJsonArray list;
    for (const uid_t u : uids) list << qint64(u);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return fail(error, QStringLiteral("cannot write %1 (try sudo)").arg(path));
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(QJsonDocument(QJsonObject{{"uids", list}}).toJson());
    if (!file.commit()) return fail(error, QStringLiteral("cannot write %1 (try sudo)").arg(path));
    return true;
}

int programsCommand(const QStringList &args, const Settings &settings, const QString &root, const QString &stateDir,
                    const QString &onlyKid, bool dryRun) {
    const auto sub = args.value(1);
    if (sub != "status" && sub != "apply") {
        err << "usage: kidsctl programs status|apply [--kid USER] [--dry-run]\n";
        return 2;
    }
    if (!onlyKid.isEmpty() && !settings.kid(onlyKid)) {
        err << "'" << onlyKid << "' isn't a kid in the settings\n";
        return 1;
    }

    // Every kid named must have a real account, or nothing changes: a kid
    // left out silently would be a kid left unblocked.
    QList<uid_t> uids;
    QStringList names, problems;
    for (const auto &kid : settings.kids()) {
        if (!onlyKid.isEmpty() && kid.user != onlyKid) continue;
        const struct passwd *pw = getpwnam(kid.user.toLocal8Bit().constData());
        if (!pw) problems << kid.user + ": there is no account with that name on this computer yet";
        else if (pw->pw_uid < 1000) problems << kid.user + ": that's a system account";
        else {
            uids << pw->pw_uid;
            names << kid.user;
        }
    }
    if (!problems.isEmpty()) {
        for (const auto &p : problems) err << p << "\n";
        err << "Create the account or take the kid out of the settings, then run this again. Nothing was changed.\n";
        return 1;
    }

    // Which accounts kidsctl blocked last time, so a kid taken out of the
    // settings gets access back without touching anyone else's entries.
    const auto recordPath = stateDir + "/programs-blocked.json";
    const auto managed = loadManaged(recordPath);
    QList<uid_t> release;
    if (onlyKid.isEmpty())
        for (const uid_t u : managed)
            if (!uids.contains(u)) release << u;

    int failures = 0;
    bool any = false;
    for (const auto &program : kBlockedPrograms) {
        const auto path = root + program;
        struct stat st {};
        if (::lstat(path.toLocal8Bit().constData(), &st) != 0) continue; // not installed
        any = true;
        QString error;
        if (sub == "apply" && !dryRun) {
            if (!denyUsers(path, uids, release, &error)) {
                err << error << "\n";
                ++failures;
                continue;
            }
        }
        const auto denied = deniedUsers(path, &error);
        if (!error.isEmpty()) {
            err << error << "\n";
            ++failures;
            continue;
        }
        QStringList blocked, open;
        for (int i = 0; i < uids.size(); ++i) (denied.contains(uids[i]) ? blocked : open) << names[i];
        out << program << ": ";
        if (sub == "apply" && dryRun) out << "would block for " << (names.isEmpty() ? "no one" : names.join(", "));
        else {
            out << "blocked for " << (blocked.isEmpty() ? "no one" : blocked.join(", "));
            if (!open.isEmpty()) out << "; NOT blocked for " << open.join(", ");
            if (sub == "status" && !open.isEmpty()) ++failures;
        }
        out << "\n";
    }
    if (!any) out << "none of the blocked programs are installed\n";
    if (sub == "apply" && !dryRun && failures == 0) {
        QString error;
        if (!saveManaged(recordPath, onlyKid.isEmpty() ? uids : managed + uids, &error)) {
            err << error << "\n";
            ++failures;
        }
    }
    out.flush();
    return failures ? 1 : 0;
}
