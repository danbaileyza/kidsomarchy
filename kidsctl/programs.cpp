#include "programs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QProcess>
#include <QTextStream>

#include <algorithm>

#include <acl/libacl.h>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <pwd.h>
#include <sys/acl.h>
#include <sys/stat.h>
#include <unistd.h>

const QStringList kDownloaders{
    "/usr/bin/yt-dlp",
    "/usr/bin/youtube-dl",
};

// Terminal apps, plus the launcher Omarchy opens them with (Super+Enter).
const QStringList kTerminals{
    "/usr/bin/xdg-terminal-exec",
    "/usr/bin/alacritty",
    "/usr/bin/ghostty",
    "/usr/bin/kitty",
    "/usr/bin/kitten",
    "/usr/bin/foot",
    "/usr/bin/footclient",
    "/usr/bin/wezterm",
    "/usr/bin/wezterm-gui",
    "/usr/bin/xterm",
    "/usr/bin/uxterm",
    "/usr/bin/urxvt",
    "/usr/bin/urxvtc",
    "/usr/bin/st",
    "/usr/bin/konsole",
    "/usr/bin/gnome-terminal",
    "/usr/bin/kgx",
    "/usr/bin/ptyxis",
    "/usr/bin/xfce4-terminal",
    "/usr/bin/lxterminal",
    "/usr/bin/mate-terminal",
    "/usr/bin/qterminal",
    "/usr/bin/terminator",
    "/usr/bin/tilix",
    "/usr/bin/rio",
    "/usr/bin/contour",
    "/usr/bin/cool-retro-term",
    // Not a terminal, but it would let a kid with some other way to run a
    // command put a normal shell back, and text logins with it.
    "/usr/bin/chsh",
};

// Browsers other than Chromium: the kids' browser rules are Chromium policy,
// so any other browser would be a way around them.
const QStringList kOtherBrowsers{
    "/usr/bin/firefox",
    "/usr/lib/firefox/firefox", // /usr/bin/firefox is a script that runs this
    "/usr/lib/firefox/firefox-bin",
    "/usr/bin/firefox-developer-edition",
    "/usr/lib/firefox-developer-edition/firefox",
    "/usr/lib/firefox-developer-edition/firefox-bin",
    "/usr/bin/librewolf",
    "/usr/lib/librewolf/librewolf",
    "/usr/lib/librewolf/librewolf-bin",
    "/usr/bin/zen-browser",
    "/opt/zen-browser-bin/zen",
    "/opt/zen-browser-bin/zen-bin",
    "/opt/zen-browser/zen",
    "/opt/zen-browser/zen-bin",
    "/usr/bin/floorp",
    "/usr/lib/floorp/floorp",
    "/usr/lib/floorp/floorp-bin",
    // Several /usr/bin entries lead to a launcher script; the browser itself
    // can be run directly, so it's blocked too.
    "/usr/bin/brave",
    "/opt/brave-bin/brave",
    "/opt/brave.com/brave/brave",
    "/usr/bin/google-chrome-stable",
    "/usr/bin/google-chrome",
    "/opt/google/chrome/chrome",
    "/usr/bin/vivaldi-stable",
    "/opt/vivaldi/vivaldi-bin",
    "/usr/bin/microsoft-edge-stable",
    "/opt/microsoft/msedge/msedge",
    "/usr/bin/opera",
    "/usr/lib/opera/opera",
    "/usr/bin/epiphany",
    "/usr/bin/falkon",
    "/usr/bin/qutebrowser",
    "/usr/bin/midori",
};

const QString kKidShell = QStringLiteral("/usr/lib/kidsomarchy/bash");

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

bool kidShellReady() {
    if (!QFileInfo(kKidShell).isExecutable()) return false;
    QFile shells("/etc/shells");
    if (!shells.open(QIODevice::ReadOnly)) return false;
    for (const auto &line : shells.readAll().split('\n'))
        if (QString::fromLocal8Bit(line).trimmed() == kKidShell) return true;
    return false;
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

ProgramPlan planProgram(const QList<KidAccess> &kids, const QList<uid_t> &recorded, bool onlyTheseKids) {
    ProgramPlan plan;
    for (const auto &k : kids)
        if (!k.allowed) plan.deny << k.uid;
    // Accounts kidsctl may release: everything it recorded, or with --kid
    // just that kid, so other kids' entries stay as they are.
    QList<uid_t> scope;
    if (onlyTheseKids)
        for (const auto &k : kids) scope << k.uid;
    else scope = recorded;
    for (const uid_t u : recorded) {
        if (scope.contains(u) && !plan.deny.contains(u)) plan.release << u;
        if (!scope.contains(u)) plan.record << u;
    }
    plan.record += plan.deny;
    return plan;
}

using Managed = QHash<QString, QList<uid_t>>; // program path -> uids kidsctl blocked

Managed loadManaged(const QString &path) {
    Managed managed;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return managed;
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    // The first version kept one list for the downloaders: {"uids": [...]}.
    // Read it as that, so kids it blocked can still be released; the next
    // apply writes the per-program form.
    for (const auto &v : root.value("uids").toArray())
        if (v.toInteger(-1) >= 1000)
            for (const auto &program : kDownloaders) managed[program] << uid_t(v.toInteger());
    const auto programs = root.value("programs").toObject();
    for (auto it = programs.begin(); it != programs.end(); ++it)
        for (const auto &v : it.value().toArray())
            if (v.toInteger(-1) >= 1000) managed[it.key()] << uid_t(v.toInteger());
    return managed;
}

bool saveManaged(const QString &path, const Managed &managed, QString *error) {
    // The state folder belongs to kidsd's service, which may not have run
    // yet; systemd gives it the right owner when it first starts.
    const auto dir = QFileInfo(path).absolutePath();
    if (!QFileInfo::exists(dir) && !QDir().mkpath(dir))
        return fail(error, QStringLiteral("cannot create %1 (try sudo)").arg(dir));
    QJsonObject programs;
    for (auto it = managed.cbegin(); it != managed.cend(); ++it) {
        auto uids = it.value();
        std::sort(uids.begin(), uids.end());
        uids.erase(std::unique(uids.begin(), uids.end()), uids.end());
        if (uids.isEmpty()) continue;
        QJsonArray list;
        for (const uid_t u : uids) list << qint64(u);
        programs.insert(it.key(), list);
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return fail(error, QStringLiteral("cannot write %1 (try sudo)").arg(path));
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(QJsonDocument(QJsonObject{{"programs", programs}}).toJson());
    if (!file.commit()) return fail(error, QStringLiteral("cannot write %1 (try sudo)").arg(path));
    return true;
}

// The file a program's link leads to, if it's somewhere only root may
// change: under /usr or /opt, a regular file, owned by root. Otherwise empty,
// with the reason: a link kidsctl can't vouch for isn't followed.
QString programBehindLink(const QString &path, const QString &root, QString *error) {
    char resolved[PATH_MAX];
    if (!::realpath(path.toLocal8Bit().constData(), resolved)) {
        if (error) *error = QStringLiteral("%1: the link leads nowhere (%2)").arg(path, errnoText());
        return {};
    }
    const QString target = QString::fromLocal8Bit(resolved);
    struct stat st {};
    const bool placed = target.startsWith(root + "/usr/") || target.startsWith(root + "/opt/");
    const bool regular = ::stat(resolved, &st) == 0 && S_ISREG(st.st_mode);
    const bool rootOwned = !root.isEmpty() || st.st_uid == 0; // test folders belong to the tester
    if (!placed || !regular || !rootOwned) {
        if (error) *error = QStringLiteral("%1 leads to %2, which isn't a program only root may change; not blocked").arg(path, target);
        return {};
    }
    return target;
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

    // Every kid named should have a real account. One that doesn't is
    // reported (and the command fails), but the others are still blocked:
    // one missing account mustn't leave every kid unblocked after an upgrade.
    struct Account { QString user; uid_t uid; bool terminal; };
    QList<Account> accounts;
    QStringList problems;
    for (const auto &kid : settings.kids()) {
        if (!onlyKid.isEmpty() && kid.user != onlyKid) continue;
        const struct passwd *pw = getpwnam(kid.user.toLocal8Bit().constData());
        if (!pw) problems << kid.user + ": there is no account with that name on this computer yet";
        else if (pw->pw_uid < 1000) problems << kid.user + ": that's a system account";
        else accounts << Account{kid.user, pw->pw_uid, settings.desktopFor(kid.user).terminal};
    }
    for (const auto &p : problems) err << p << "\n";
    if (!problems.isEmpty())
        err << "Create the account or take the kid out of the settings, then run this again. The other kids are "
               "still blocked.\n";
    // With a kid missing, nobody else's recorded block is lifted either.
    const bool keepOthers = !onlyKid.isEmpty() || !problems.isEmpty();

    // What kidsctl blocked last time, so a kid taken out of the settings, or
    // given a terminal, gets access back without touching anyone else's entries.
    const auto recordPath = stateDir + "/programs-blocked.json";
    const auto managed = loadManaged(recordPath);
    Managed next = managed;

    int failures = problems.size();
    bool any = false;
    for (const auto &program : kDownloaders + kOtherBrowsers + kTerminals) {
        const bool terminal = kTerminals.contains(program);
        QStringList should, allowed;
        for (const auto &a : accounts) (terminal && a.terminal ? allowed : should) << a.user;
        QList<KidAccess> access;
        for (const auto &a : accounts) access << KidAccess{a.uid, terminal && a.terminal};
        const auto plan = planProgram(access, managed.value(program), keepOthers);
        next[program] = plan.record;

        auto path = root + program;
        struct stat st {};
        if (::lstat(path.toLocal8Bit().constData(), &st) != 0) continue; // not installed
        any = true;
        QString error;
        // Several browsers' /usr/bin entries are links into /opt or /usr/lib.
        // The block goes on the program the link leads to.
        if (S_ISLNK(st.st_mode)) {
            path = programBehindLink(path, root, &error);
            if (path.isEmpty()) {
                err << error << "\n";
                ++failures;
                next[program] = managed.value(program);
                continue;
            }
        }
        if (sub == "apply" && !dryRun) {
            if (!denyUsers(path, plan.deny, plan.release, &error)) {
                err << error << "\n";
                ++failures;
                // Not changed, so what was recorded before still holds.
                next[program] = managed.value(program);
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
        for (const auto &a : accounts)
            if (!(terminal && a.terminal)) (denied.contains(a.uid) ? blocked : open) << a.user;
        out << program << ": ";
        if (sub == "apply" && dryRun) out << "would block for " << (should.isEmpty() ? "no one" : should.join(", "));
        else {
            out << "blocked for " << (blocked.isEmpty() ? "no one" : blocked.join(", "));
            if (!open.isEmpty()) out << "; NOT blocked for " << open.join(", ");
            if (sub == "status" && !open.isEmpty()) ++failures;
        }
        if (!allowed.isEmpty()) out << "; allowed for " << allowed.join(", ") << " (desktop.terminal)";
        out << "\n";
    }
    if (!any) out << "none of the blocked programs are installed\n";

    // The login shell: without a terminal, a text login (Ctrl+Alt+F3) must
    // not give a shell either. Only the real system is changed, and only an
    // account whose shell is bash or Kids Omarchy's own.
    if (root.isEmpty()) {
        for (const auto &a : accounts) {
            const struct passwd *pw = getpwnam(a.user.toLocal8Bit().constData());
            if (!pw) continue;
            const QString shell = QString::fromLocal8Bit(pw->pw_shell);
            const QString want = a.terminal ? QStringLiteral("/bin/bash") : kKidShell;
            const bool ours = shell == "/bin/bash" || shell == "/usr/bin/bash" || shell == kKidShell;
            if (!ours) {
                out << a.user << ": login shell " << shell << " is not bash, so it was left alone\n";
                continue;
            }
            const bool right = a.terminal ? shell != kKidShell : shell == kKidShell;
            if (!right && sub == "apply" && !dryRun) {
                // Logins refuse a shell that isn't in /etc/shells, so never
                // switch to one that isn't there or isn't listed.
                if (!a.terminal && !kidShellReady()) {
                    err << kKidShell << " is missing or not listed in /etc/shells; reinstall Kids Omarchy\n";
                    ++failures;
                    continue;
                }
                out.flush();
                if (QProcess::execute("usermod", {"-s", want, a.user}) != 0) {
                    err << a.user << ": couldn't change the login shell\n";
                    ++failures;
                    continue;
                }
            }
            if (sub == "apply" && dryRun && !right) out << a.user << ": would change the login shell to " << want << "\n";
            else if (right || sub == "apply")
                out << a.user << ": text logins (Ctrl+Alt+F3) " << (a.terminal ? "allowed" : "blocked") << "\n";
            else {
                out << a.user << ": text logins NOT " << (a.terminal ? "allowed" : "blocked") << "\n";
                ++failures;
            }
        }
    }

    // Someone kidsctl gave its shell who is no longer a kid (kid remove)
    // gets bash back, so their terminal works again. Done even with --kid or
    // a kid's account missing: only accounts not in the settings change.
    if (root.isEmpty() && sub == "apply") {
        QStringList former;
        setpwent();
        while (const struct passwd *pw = getpwent())
            if (QString::fromLocal8Bit(pw->pw_shell) == kKidShell && !settings.kid(QString::fromLocal8Bit(pw->pw_name)))
                former << QString::fromLocal8Bit(pw->pw_name);
        endpwent();
        for (const auto &user : former) {
            if (dryRun) {
                out << user << ": no longer a kid; would change the login shell back to /bin/bash\n";
                continue;
            }
            out.flush();
            if (QProcess::execute("usermod", {"-s", "/bin/bash", user}) != 0) {
                err << user << ": couldn't change the login shell back to /bin/bash\n";
                ++failures;
            } else {
                out << user << ": no longer a kid; login shell back to /bin/bash\n";
            }
        }
    }

    // Saved even if a kid was missing: what was done for the others is real.
    if (sub == "apply" && !dryRun) {
        QString error;
        if (!saveManaged(recordPath, next, &error)) {
            err << error << "\n";
            ++failures;
        }
    }
    out.flush();
    return failures ? 1 : 0;
}
