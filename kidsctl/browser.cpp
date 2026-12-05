// kidsctl browser: writes each kid's Chromium policy.
//
// Chromium applies every file in its managed-policy folder to everyone on the
// machine. To make a policy apply to one kid only, each kid's file is owned by
// root and readable only by that kid's private group (Arch gives every account
// its own group), mode 0640. Any other account, the parent's included, can't
// read the file, and Chromium skips it for them.

#include "browser.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTextStream>

#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

const QStringList kPolicyDirs{
    "/etc/chromium/policies/managed",
    "/etc/opt/chrome/policies/managed",
    "/etc/brave/policies/managed",
};

QString fileFor(const QString &dir, const QString &user) {
    return dir + "/kidsomarchy-" + user + ".json";
}

// The kid's own group: their primary group, and only if no other account
// shares it, so the policy can't leak to (or be read in place of) anyone else.
bool privateGroup(const QString &user, gid_t *gid, QString *error) {
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!pw) {
        *error = QStringLiteral("there is no account named '%1' on this computer yet").arg(user);
        return false;
    }
    const gid_t g = pw->pw_gid;
    const uid_t uid = pw->pw_uid;
    const struct group *gr = getgrgid(g);
    if (!gr) {
        *error = QStringLiteral("%1's group %2 doesn't exist").arg(user).arg(g);
        return false;
    }
    if (gr->gr_mem && gr->gr_mem[0]) {
        *error = QStringLiteral("%1's group '%2' has other members").arg(user, QString::fromLocal8Bit(gr->gr_name));
        return false;
    }
    setpwent();
    while (const struct passwd *other = getpwent()) {
        if (other->pw_gid == g && other->pw_uid != uid) {
            const auto name = QString::fromLocal8Bit(other->pw_name);
            endpwent();
            *error = QStringLiteral("%1's group '%2' is also %3's group").arg(user, QString::fromLocal8Bit(gr->gr_name), name);
            return false;
        }
    }
    endpwent();
    *gid = g;
    return true;
}

bool writePolicy(const QString &path, const QJsonObject &policy, gid_t gid, bool asRoot, QString *error) {
    // Write a temporary file beside the target, give it its final owner and
    // mode before any content goes in, then rename it into place. The policy
    // is never visible under the target name with the wrong owner or mode,
    // which matters because Chromium applies any file it can read.
    const auto tmp = (path + ".tmp").toLocal8Bit();
    ::unlink(tmp.constData());
    const int fd = ::open(tmp.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        *error = QStringLiteral("cannot write %1 (try sudo)").arg(path);
        return false;
    }
    auto abandon = [&](const QString &message) {
        ::close(fd);
        ::unlink(tmp.constData());
        *error = message;
        return false;
    };
    if (asRoot && ::fchown(fd, 0, gid) != 0) return abandon(QStringLiteral("cannot set the owner of %1").arg(path));
    if (::fchmod(fd, 0640) != 0) return abandon(QStringLiteral("cannot set the mode of %1").arg(path));
    const auto bytes = QJsonDocument(policy).toJson();
    if (::write(fd, bytes.constData(), bytes.size()) != bytes.size() || ::fsync(fd) != 0)
        return abandon(QStringLiteral("could not write %1").arg(path));
    ::close(fd);
    if (::rename(tmp.constData(), path.toLocal8Bit().constData()) != 0) {
        ::unlink(tmp.constData());
        *error = QStringLiteral("could not save %1").arg(path);
        return false;
    }
    return true;
}

} // namespace

bool dropExtensionFlags(const QString &user, QString *error) {
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!pw || pw->pw_uid < 1000) {
        *error = "'" + user + "' isn't a kid's account";
        return false;
    }
    const auto home = QString::fromLocal8Bit(pw->pw_dir);
    // Only rewritten when there's something to take out, and only an
    // ordinary file of a sensible size: it's the kid's, so it could be made
    // huge, or a link to a dotfiles folder that sed -i would replace.
    static const char *script = R"SH(
f="$HOME/.config/chromium-flags.conf"
[ -f "$f" ] && [ ! -L "$f" ] || exit 0
[ "$(stat -c %s -- "$f")" -le 65536 ] || exit 0
grep -q -- "$1" "$f" || exit 0
exec timeout -k 2 10 sed -i "/$1/d" "$f"
)SH";
    QProcess run;
    run.setWorkingDirectory(QFileInfo::exists(home) ? home : QStringLiteral("/"));
    run.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    run.start("runuser", {"-u", user, "--", "env", "HOME=" + home, "sh", "-c", script, "sh",
                          QString::fromLatin1(kExtensionFlagLine)});
    if (!run.waitForFinished(30000) || run.exitStatus() != QProcess::NormalExit || run.exitCode() != 0) {
        *error = "couldn't take Omarchy's extensions out of " + user + "'s Chromium flags";
        return false;
    }
    return true;
}

int browserCommand(const QStringList &args, const Settings &settings, const BrowserPolicy &policy,
                   const QString &onlyKid, const QString &policyDir, bool dryRun) {
    const auto sub = args.value(1);
    QStringList users;
    if (!onlyKid.isEmpty()) {
        if (!settings.kid(onlyKid)) {
            err << "kidsctl: no kid named '" << onlyKid << "'" << Qt::endl;
            return 1;
        }
        users << onlyKid;
    } else {
        for (const auto &k : settings.kids()) users << k.user;
    }

    if (sub == "groups") {
        for (const auto &g : policy.groups()) out << g << "\n    " << policy.groupLabel(g) << "\n";
        return 0;
    }

    if (sub == "render") {
        if (users.size() != 1) {
            err << "kidsctl: render needs --kid USER" << Qt::endl;
            return 2;
        }
        QString error;
        const auto json = policy.render(settings.browserFor(users[0]), &error);
        if (json.isEmpty()) {
            err << "kidsctl: " << error << Qt::endl;
            return 1;
        }
        out << QJsonDocument(json).toJson();
        return 0;
    }

    QStringList dirs;
    if (!policyDir.isEmpty()) {
        dirs << policyDir;
    } else {
        // Chromium itself first, then other Chromium-family browsers if
        // they're installed (their policy folder's parent exists).
        for (const auto &d : kPolicyDirs)
            if (d == kPolicyDirs.first() || QFileInfo::exists(QFileInfo(QFileInfo(d).absolutePath()).absolutePath()))
                dirs << d;
    }

    if (sub == "apply") {
        const bool asRoot = geteuid() == 0;
        if (!asRoot && policyDir.isEmpty() && !dryRun) {
            err << "kidsctl: browser apply writes to /etc; run it with sudo" << Qt::endl;
            return 1;
        }
        int failures = 0;
        for (const auto &user : users) {
            QString error;
            gid_t gid = 0;
            const auto json = policy.render(settings.browserFor(user), &error);
            if (json.isEmpty() || !privateGroup(user, &gid, &error)) {
                err << "kidsctl: " << user << ": " << error << Qt::endl;
                ++failures;
                continue;
            }
            for (const auto &dir : dirs) {
                const auto path = fileFor(dir, user);
                if (dryRun) {
                    out << "would write " << path << " (root:" << gid << " 0640)\n";
                    continue;
                }
                QDir().mkpath(dir);
                if (!writePolicy(path, json, gid, asRoot, &error)) {
                    err << "kidsctl: " << user << ": " << error << Qt::endl;
                    ++failures;
                    continue;
                }
                out << "wrote " << path << (asRoot ? "" : "  (not root: owner left as you)") << "\n";
            }
            // Extensions are blocked, so a kid set up before that was the
            // case would get an error box for each one Omarchy's Chromium
            // flags still load. Run by the update hook, so it's done on
            // upgrade, not only when the parent next runs desktop apply.
            // Only a warning if it fails: the file is the kid's, the block
            // holds either way, and the boxes are only a nuisance.
            if (asRoot && policyDir.isEmpty() && !dryRun && !dropExtensionFlags(user, &error))
                err << "kidsctl: " << user << ": " << error << " (the browser rules still apply)" << Qt::endl;
        }
        // Remove files for kids no longer in the settings.
        for (const auto &dir : dirs) {
            for (const auto &name : QDir(dir).entryList({"kidsomarchy-*.json"}, QDir::Files)) {
                const auto user = name.mid(12, name.size() - 12 - 5);
                if (settings.kid(user)) continue;
                if (dryRun) out << "would remove " << dir << "/" << name << "\n";
                else if (QFile::remove(dir + "/" + name)) out << "removed " << dir << "/" << name << "\n";
            }
        }
        return failures ? 1 : 0;
    }

    if (sub == "status") {
        for (const auto &user : users) {
            const auto mode = settings.browserFor(user).mode;
            out << user << " (" << mode << ")\n";
            for (const auto &dir : dirs) {
                const auto path = fileFor(dir, user);
                struct stat st {};
                if (stat(path.toLocal8Bit().constData(), &st) != 0) {
                    out << "  missing  " << path << "\n";
                    continue;
                }
                gid_t gid = 0;
                QString error;
                const bool ok = st.st_uid == 0 && (st.st_mode & 0777) == 0640 && privateGroup(user, &gid, &error) && st.st_gid == gid;
                out << (ok ? "  ok       " : "  WRONG    ") << path
                    << QStringLiteral("  (uid %1, gid %2, mode %3)").arg(st.st_uid).arg(st.st_gid).arg(st.st_mode & 0777, 0, 8) << "\n";
            }
        }
        // Browsers that don't read Chromium's policy folder aren't covered.
        for (const auto &other : {"/usr/bin/firefox", "/usr/bin/zen-browser", "/opt/zen-browser/zen"})
            if (QFileInfo::exists(other))
                out << "warning: " << other << " is installed and isn't covered by this policy\n";
        return 0;
    }

    err << "kidsctl: usage: kidsctl browser groups | render --kid USER | apply [--dry-run] | status" << Qt::endl;
    return 2;
}
