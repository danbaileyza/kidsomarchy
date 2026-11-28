#include "programs.h"

#include <QTextStream>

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

bool denyUsers(const QString &path, const QList<uid_t> &uids, QString *error) {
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
    if (uids.contains(st.st_uid)) {
        ::close(fd);
        return fail(error, QStringLiteral("%1 is owned by a kid's account, so it can't be blocked for them").arg(path));
    }

    acl_t acl = acl_get_fd(fd);
    if (!acl) {
        ::close(fd);
        return fail(error, QStringLiteral("cannot read the permissions of %1: %2").arg(path, errnoText()));
    }
    // Drop every named-user entry (only kidsctl puts them on these files),
    // so a kid who was removed from the settings gets access back.
    QList<acl_entry_t> named;
    acl_entry_t entry;
    for (int which = ACL_FIRST_ENTRY; acl_get_entry(acl, which, &entry) == 1; which = ACL_NEXT_ENTRY) {
        acl_tag_t tag;
        if (acl_get_tag_type(entry, &tag) == 0 && tag == ACL_USER) named << entry;
    }
    bool ok = true;
    for (const auto e : named) ok = ok && acl_delete_entry(acl, e) == 0;
    for (const uid_t uid : uids) {
        acl_entry_t added;
        acl_permset_t perms;
        ok = acl_create_entry(&acl, &added) == 0 && acl_set_tag_type(added, ACL_USER) == 0
             && acl_set_qualifier(added, &uid) == 0 && acl_get_permset(added, &perms) == 0
             && acl_clear_perms(perms) == 0 && acl_set_permset(added, perms) == 0;
        if (!ok) break;
    }
    // A mask is needed once there are named entries; computed from the group
    // class, it leaves the group's own permissions as they were.
    if (ok && !uids.isEmpty()) ok = acl_calc_mask(&acl) == 0;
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

int programsCommand(const QStringList &args, const Settings &settings, const QString &root, bool dryRun) {
    const auto sub = args.value(1);
    if (sub != "status" && sub != "apply") {
        err << "usage: kidsctl programs status|apply [--dry-run]\n";
        return 2;
    }

    QList<uid_t> uids;
    QStringList names;
    for (const auto &kid : settings.kids()) {
        const struct passwd *pw = getpwnam(kid.user.toLocal8Bit().constData());
        if (!pw) {
            err << "skipping " << kid.user << ": there is no account with that name on this computer yet\n";
            continue;
        }
        if (pw->pw_uid < 1000) {
            err << "skipping " << kid.user << ": that's a system account\n";
            continue;
        }
        uids << pw->pw_uid;
        names << kid.user;
    }

    int failures = 0;
    bool any = false;
    for (const auto &program : kBlockedPrograms) {
        const auto path = root + program;
        struct stat st {};
        if (::lstat(path.toLocal8Bit().constData(), &st) != 0) continue; // not installed
        any = true;
        QString error;
        if (sub == "apply" && !dryRun) {
            if (!denyUsers(path, uids, &error)) {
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
    out.flush();
    return failures ? 1 : 0;
}
