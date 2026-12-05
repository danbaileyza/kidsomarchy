#include "setup.h"

#include "browser.h"
#include "browserpolicy.h"
#include "programs.h"
#include "screentime.h"
#include "settings.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QRegularExpression>
#include <QTextStream>

#include <cerrno>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

QTextStream out(stdout);

struct Step {
    QString what;         // the step, in a few words
    QString why;          // what it does and why it matters, in plain words
    QStringList commands; // lines to run; a line starting with "#" is a note
};

// A small file in a kid's home, read as root: never through a link, never a
// device or a pipe, and no more than 64 KiB. Empty if it isn't one.
QByteArray readKidFile(const QString &path) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return {};
    struct stat st {};
    QByteArray data;
    if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        data.resize(64 * 1024);
        const ssize_t n = ::read(fd, data.data(), data.size());
        data.resize(n > 0 ? int(n) : 0);
    }
    ::close(fd);
    return data;
}

bool inGroup(const QString &user, const char *group) {
    const struct group *gr = getgrnam(group);
    if (!gr) return false;
    // Its main group counts as well as the others it's listed in.
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (pw && pw->pw_gid == gr->gr_gid) return true;
    for (char **m = gr->gr_mem; m && *m; ++m)
        if (user == QString::fromLocal8Bit(*m)) return true;
    return false;
}

} // namespace

QString removeAdminCommand(const QString &user) {
    const struct group *wheel = getgrnam("wheel");
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!wheel || !pw || pw->pw_gid != wheel->gr_gid) return "sudo gpasswd -d " + user + " wheel";
    // Read wheel's members before the next getgrnam, which reuses its buffer.
    bool member = false;
    for (char **m = wheel->gr_mem; m && *m && !member; ++m) member = user == QString::fromLocal8Bit(*m);
    QStringList steps;
    if (!getgrnam(user.toLocal8Bit().constData())) steps << "sudo groupadd " + user;
    steps << "sudo usermod -g " + user + " " + user;
    if (member) steps << "sudo gpasswd -d " + user + " wheel";
    return steps.join(" && ");
}

Autologin findAutologin(const QString &root) {
    // SDDM's order: its defaults, then /etc/sddm.conf.d, then /etc/sddm.conf;
    // a later setting wins. It reads every file in a conf.d folder, whatever
    // the name ends in: "autologin.conf.off" still logs someone in.
    QStringList files;
    for (const auto &folder : {QStringLiteral("/usr/lib/sddm/sddm.conf.d"), QStringLiteral("/etc/sddm.conf.d")}) {
        const QDir dir(root + folder);
        for (const auto &f : dir.entryList(QDir::Files, QDir::Name)) files << folder + "/" + f;
    }
    files << "/etc/sddm.conf";
    Autologin result;
    for (const auto &path : files) {
        QFile file(root + path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        bool inAutologin = false;
        for (const auto &raw : QString::fromUtf8(file.readAll()).split('\n')) {
            const auto line = raw.trimmed();
            if (line.startsWith('[')) inAutologin = line == "[Autologin]";
            // SDDM allows spaces around the "=".
            else if (inAutologin && line.contains('=') && line.section('=', 0, 0).trimmed() == "User") {
                result.user = line.section('=', 1).trimmed();
                result.file = path;
            }
        }
    }
    if (result.user.isEmpty()) result.file.clear();
    return result;
}

namespace {

QStringList wrap(const QString &text, int width) {
    QStringList lines;
    QString line;
    for (const auto &word : text.split(' ', Qt::SkipEmptyParts)) {
        if (!line.isEmpty() && line.size() + 1 + word.size() > width) {
            lines << line;
            line.clear();
        }
        line += (line.isEmpty() ? "" : " ") + word;
    }
    if (!line.isEmpty()) lines << line;
    return lines;
}

QString systemctl(const QString &verb, const QString &unit = QStringLiteral("kidsd.service")) {
    QProcess p;
    p.start("systemctl", {verb, unit});
    if (!p.waitForFinished(5000)) return {};
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

} // namespace

int setupCommand(const QString &settingsPath, const ModelCatalog &models, const QString &root) {
    QList<Step> steps;
    QStringList notes;

    // 1. Settings and kids.
    Settings settings;
    QString error;
    const bool haveSettings = QFileInfo::exists(settingsPath);
    if (haveSettings && !settings.load(settingsPath, models, &error))
        steps << Step{"Fix the settings file",
                      "Kids Omarchy can't read its settings: " + error + ".",
                      {"sudoedit " + settingsPath}};
    const bool settingsOk = haveSettings && error.isEmpty();
    if (!haveSettings || (settingsOk && settings.kids().isEmpty()))
        steps << Step{"Tell Kids Omarchy about each kid",
                      "Run this once per kid, with your own kid's details in place of the example: an "
                      "account name (short, lowercase, no spaces; it's what they'll log in as), the name the "
                      "apps should show, and their age, which sets how simply Workshop talks to them. It "
                      "creates the kid's account, an ordinary one that can't install software, change the "
                      "system or see your files, and asks you for the password they'll type at the login screen.",
                      {"sudo kidsctl kid add ACCOUNT --name 'NAME' --age AGE",
                       "# for example: sudo kidsctl kid add alex --name 'Alex' --age 7"}};

    // 2. The kids' accounts: present, and not admins.
    QStringList ready; // kids with a proper account
    if (settingsOk) {
        for (const auto &k : settings.kids()) {
            const struct passwd *pw = getpwnam(k.user.toLocal8Bit().constData());
            if (!pw) {
                steps << Step{QStringLiteral("Create %1's account").arg(k.name),
                              QStringLiteral("%1 is in the settings but has no account to log in to yet. Running "
                                             "kid add again creates it and asks for %1's password.").arg(k.name),
                              {QStringLiteral("sudo kidsctl kid add %1 --name '%2' --age %3").arg(k.user, k.name).arg(k.age)}};
                continue;
            }
            if (pw->pw_uid < 1000) {
                steps << Step{QStringLiteral("Change '%1' in the settings").arg(k.user),
                              QStringLiteral("'%1' is one of the computer's own system accounts, not a kid's.").arg(k.user),
                              {"sudoedit " + settingsPath}};
                continue;
            }
            if (inGroup(k.user, "wheel"))
                steps << Step{QStringLiteral("Take admin rights away from %1").arg(k.name),
                              QStringLiteral("%1's account is an admin, so it could undo every block.").arg(k.name),
                              {removeAdminCommand(k.user)}};
            ready << k.user;
        }
    }

    // 3. Automatic login would drop kids into the parent's session.
    const auto autologin = findAutologin(root);
    // Into a kid's account it's no better: a brother or sister whose time is
    // up would only have to restart the laptop to be let into it.
    if (!autologin.user.isEmpty()) {
        // A file in a conf.d folder can be moved out; the main file is edited.
        const bool inFolder = autologin.file.contains("/sddm.conf.d/");
        const bool kid = ready.contains(autologin.user);
        steps << Step{"Turn off automatic login",
                      (kid ? QStringLiteral("The laptop opens %1's account by itself when it starts, so anyone who "
                                            "restarts it, another kid included, is let into it without a password. "
                                            "With this off, the login screen asks who's using it. ").arg(autologin.user)
                           : QStringLiteral("The laptop opens %1's account by itself when it starts, so a kid would end up "
                                            "in yours. With this off, the login screen asks who's using it, and you'll "
                                            "type your own password too: make sure it's one the kids don't know. ").arg(autologin.user))
                          + (inFolder ? QStringLiteral("The file has to leave the folder: the login screen reads every file "
                                                       "there. To undo it, move the file back.")
                                      : QStringLiteral("Delete the User= line under [Autologin] in this file.")),
                      {inFolder ? "sudo mv " + autologin.file + " /etc/" + QFileInfo(autologin.file).fileName().section('.', 0, 0)
                                      + "-sddm.conf.off   # out of the folder: renaming it isn't enough"
                                : "sudoedit " + autologin.file}};
    }

    // 3b. A login screen where kids can pick their own name.
    if (!QFileInfo::exists(root + "/etc/sddm.conf.d/zz-kidsomarchy-login.conf"))
        steps << Step{"Switch to the login screen with names",
                      "Omarchy's login screen only offers the last account that logged in. Kids Omarchy's "
                      "looks the same but shows everyone's name: pick one with the arrow keys or the mouse, "
                      "then type the password. It takes effect the next time you log out; don't restart the "
                      "login service while you're logged in, as that closes your session. To go back, delete "
                      "the file.",
                      {"sudo install -Dm644 /usr/share/kidsomarchy/sddm-login.conf /etc/sddm.conf.d/zz-kidsomarchy-login.conf"}};

    // 5. The service (checked first: the key step says to restart it).
    const auto enabled = systemctl("is-enabled");
    const auto active = systemctl("is-active");
    const bool running = enabled == "enabled" && active == "active";

    // 4. The API key for Workshop. /etc/credstore is root-only, so this can
    // only be seen with sudo.
    const auto key = root + "/etc/credstore/kidsomarchy.anthropic-key";
    struct stat st {};
    const bool keyVisible = ::stat(key.toLocal8Bit().constData(), &st) == 0;
    const bool cantLook = !keyVisible && errno == EACCES;
    if (!keyVisible)
        steps << Step{cantLook ? "Add your Anthropic API key for Workshop (skip this if you already have)"
                               : "Add your Anthropic API key for Workshop",
                      "Workshop builds things with Claude, through your Anthropic account. The key is stored "
                      "so that only the Kids Omarchy service can read it; the kids never see it. Spending is "
                      "capped per kid per day ($1 unless you change it). Run the command, paste the key, "
                      "press Enter, then Ctrl+D. Without a key, Kids TV still works.",
                      running ? QStringList{"sudo install -Dm600 /dev/stdin /etc/credstore/kidsomarchy.anthropic-key",
                                            "sudo systemctl restart kidsd   # it reads the key when it starts"}
                              : QStringList{"sudo install -Dm600 /dev/stdin /etc/credstore/kidsomarchy.anthropic-key"}};

    if (!running)
        steps << Step{"Start the Kids Omarchy service",
                      "It runs in the background, now and every time the laptop starts. It gives Kids TV the "
                      "videos you've picked, talks to Claude for Workshop, and keeps track of each kid's "
                      "spending and chats.",
                      {"sudo systemctl enable --now kidsd"}};

    // 5b. Screen time.
    bool anyLimit = false;
    if (settingsOk)
        for (const auto &k : settings.kids())
            anyLimit = anyLimit || settings.timeFor(k.user).dailyMinutes > 0 || settings.timeFor(k.user).weekendMinutes > 0;
    {
        const bool timeOn = systemctl("is-enabled", "kidstime.service") == "enabled" &&
                            systemctl("is-active", "kidstime.service") == "active";
        if (!anyLimit && settingsOk && !settings.kids().isEmpty())
            steps << Step{"Choose how long each kid may use the computer each day",
                          "Screen time counts the minutes a kid is logged in with their screen showing. They get "
                          "warnings at 10, 5 and 1 minute left, then they're logged out. Kids Home shows the time "
                          "left. Give extra time on the day with: sudo kidsctl time add 30 --kid NAME. Use a "
                          "different number at weekends with time.weekend_minutes.",
                          {"sudo kidsctl set time.daily_minutes 120 --kid ACCOUNT"}};
        // A damaged usage file stops all counting; say so loudly.
        TimeLedger ledger(root + "/var/lib/kidsomarchy-time/usage.json");
        QString damage;
        if (!ledger.load(QDate::currentDate(), &damage))
            steps << Step{"Fix screen time: it isn't counting",
                          "Today's screen-time file can't be read (" + damage + "), so no kid's time is being "
                          "counted. Removing it starts today's count again from zero.",
                          {"sudo rm /var/lib/kidsomarchy-time/usage.json"}};
        if (!timeOn)
            steps << Step{"Start the screen time service",
                          "Screen time isn't being counted: the service that counts it isn't running. It runs as "
                          "root, because only root may log someone out, and only counts, warns and logs out kids "
                          "who have a limit set. If it stops again, the second command shows why.",
                          {"sudo systemctl enable kidstime && sudo systemctl restart kidstime",
                           "journalctl -u kidstime -n 20"}};
    }

    // 5c. Read-aloud for young kids, when there's one who'd use it.
    bool young = false;
    if (settingsOk)
        for (const auto &k : settings.kids()) young = young || k.age <= 8;
    const bool speech = QFileInfo::exists(root + "/usr/lib/libflite.so") || QFileInfo::exists(root + "/usr/bin/speech-dispatcher");
    if (young && !speech)
        steps << Step{"Let Workshop read its replies aloud",
                      "Flite is a small speech engine that runs on this computer, with no internet. With it, "
                      "Workshop reads its replies aloud, by itself for kids aged 7 and under, and with a 🔊 "
                      "button for everyone.",
                      {"sudo pacman -S flite"}};

    // 6. The blocks, once the kids have accounts.
    if (!ready.isEmpty()) {
        // Chromium skips a policy file the kid can't read, so it has to be
        // there, root's, in the kid's own group, 0640, and (root can check
        // this) the same as the settings make it now.
        QStringList noPolicy, stale;
        bool cantReadPolicy = false;
        BrowserPolicy policy;
        const bool havePolicy = policy.load(root + "/usr/share/kidsomarchy/browser-policy.json");
        for (const auto &user : ready) {
            const auto path = root + "/etc/chromium/policies/managed/kidsomarchy-" + user + ".json";
            const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
            struct stat ps {};
            if (::stat(path.toLocal8Bit().constData(), &ps) != 0 || ps.st_uid != 0 || (ps.st_mode & 0777) != 0640 ||
                ps.st_gid != pw->pw_gid) {
                noPolicy << user;
                continue;
            }
            QFile file(path);
            if (!havePolicy) continue;
            if (!file.open(QIODevice::ReadOnly)) {
                cantReadPolicy = true;
                continue;
            }
            QJsonParseError parse;
            const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
            const auto want = policy.render(settings.browserFor(user));
            if (parse.error != QJsonParseError::NoError || !doc.isObject() || want.isEmpty() || doc.object() != want)
                stale << user;
        }
        if (cantReadPolicy)
            notes << "Without sudo, kidsctl setup can't check that the browser rules in place match your "
                     "settings. sudo kidsctl setup checks them.";
        if (!noPolicy.isEmpty())
            steps << Step{"Turn on the browser block",
                          "In the kids' accounts, Chromium won't open YouTube, YouTube look-alike sites or "
                          "social media feeds, and uses SafeSearch and family-safe DNS. Your own browser "
                          "isn't affected.",
                          {"sudo kidsctl browser apply"}};
        else if (!stale.isEmpty())
            steps << Step{"Bring the browser block up to date for " + stale.join(", "),
                          "The browser rules in place are older than your settings or this version of Kids "
                          "Omarchy.",
                          {"sudo kidsctl browser apply"}};

        // Omarchy's grown-up prompts; only root can look in kids' homes.
        if (geteuid() == 0) {
            QStringList noisy;
            for (const auto &user : ready) {
                const auto home = QString::fromLocal8Bit(getpwnam(user.toLocal8Bit().constData())->pw_dir);
                // Written only once every change has gone through.
                if (!QFileInfo::exists(root + home + "/.local/state/kidsomarchy/desktop-quiet")) noisy << user;
                // Done before this version, Chromium's extension line may
                // still be there; with developer tools off now, it would
                // bring back the "Failed to load extension" boxes.
                else {
                    static const QRegularExpression line(QString::fromLatin1(kExtensionFlagLine),
                                                         QRegularExpression::MultilineOption);
                    if (line.match(QString::fromLocal8Bit(readKidFile(root + home + "/.config/chromium-flags.conf")))
                            .hasMatch())
                        noisy << user;
                }
            }
            if (!noisy.isEmpty())
                steps << Step{"Quiet Omarchy's grown-up notifications for " + noisy.join(", "),
                              "Turns off the reminders after system updates (kids can't run updates) and the "
                              "invitations to set up a coding agent, a fingerprint and git, in the kids' accounts.",
                              {"sudo kidsctl desktop apply"}};
        }

        // Omarchy finishes a new account's setup from inside it, so this
        // comes before the terminal is blocked. Kids' homes are private, so
        // without sudo we can't tell whether it's done.
        QStringList unfinished;
        bool unsure = false;
        for (const auto &user : ready) {
            const auto home = QString::fromLocal8Bit(getpwnam(user.toLocal8Bit().constData())->pw_dir);
            const auto marker = root + home + "/.local/state/omarchy/done/finalize-user";
            struct stat ms {};
            if (::stat(marker.toLocal8Bit().constData(), &ms) == 0) continue;
            if (errno == EACCES) unsure = true;
            unfinished << user;
        }
        QStringList open, textLogin, otherShell, terminalOpen;
        for (const auto &user : ready) {
            const uid_t uid = getpwnam(user.toLocal8Bit().constData())->pw_uid;
            const bool terminal = settings.desktopFor(user).terminal;
            for (const auto &program : kDownloaders + kOtherBrowsers + (terminal ? QStringList{} : kTerminals)) {
                const auto path = root + program;
                if (!QFileInfo::exists(path)) continue;
                QString e;
                if (!deniedUsers(path, &e).contains(uid)) {
                    if (!open.contains(user)) open << user;
                    // chsh is on the list, but it isn't a terminal to open.
                    if (kTerminals.contains(program) && program != "/usr/bin/chsh" && !terminalOpen.contains(user))
                        terminalOpen << user;
                }
            }
            // And text logins, on the real system. Kept apart: the terminal
            // apps themselves may well be blocked already.
            const QString shell = QString::fromLocal8Bit(getpwnam(user.toLocal8Bit().constData())->pw_shell);
            const bool bash = shell == "/bin/bash" || shell == "/usr/bin/bash";
            if (root.isEmpty() && !terminal && bash) textLogin << user;
            else if (root.isEmpty() && !terminal && shell != kKidShell) otherShell << user + " (" + shell + ")";
        }
        // Shown whether or not the terminal is blocked yet: if it is, the
        // way back is to open it for that kid for a moment.
        QStringList closed; // unfinished kids whose terminal is already blocked
        for (const auto &user : unfinished)
            if (!terminalOpen.contains(user) && !settings.desktopFor(user).terminal) closed << user;
        if (!unfinished.isEmpty() && !(unsure && closed.size() == unfinished.size())) {
            QStringList commands;
            for (const auto &user : closed)
                commands << "sudo kidsctl set desktop.terminal true --kid " + user;
            commands << "omarchy finalize user   # in each kid's account";
            for (const auto &user : closed)
                commands << "sudo kidsctl set desktop.terminal false --kid " + user;
            steps << Step{unsure ? "Finish Omarchy's setup in each kid's account (skip any you've done)"
                                 : "Finish Omarchy's setup in each kid's account",
                          "New accounts need one last Omarchy step that has to run inside the account. Log in "
                          "as each kid (" + unfinished.join(", ") + "), press Super+Enter to open a terminal, "
                          "run the command, then log out." +
                          QString(closed.isEmpty() ? " Do this before the terminal is blocked."
                                                   : " Their terminal is already blocked, so open it for them "
                                                     "first and close it again afterwards, as below."),
                          commands};
        } else if (unsure && !closed.isEmpty()) {
            notes << "Without sudo, kidsctl setup can't see whether Omarchy's own setup was finished in each "
                     "kid's account. sudo kidsctl setup checks it.";
        }
        if (!open.isEmpty() || !textLogin.isEmpty())
            steps << Step{"Block YouTube downloads and the terminal",
                          "The kids' accounts can't run yt-dlp, which would play any YouTube video from a "
                          "terminal, or a browser other than Chromium, whose rules wouldn't apply. Nor can they "
                          "open a terminal, or log in to a text screen with Ctrl+Alt+F3 (you can allow a terminal "
                          "per kid later: sudo kidsctl set desktop.terminal true --kid NAME). Nothing changes for "
                          "your account. System updates put this back by themselves.",
                          {"sudo kidsctl programs apply"}};

        if (!otherShell.isEmpty())
            steps << Step{"Give " + otherShell.join(", ") + " the usual shell",
                          "Kids Omarchy only changes the login shell of an account that uses bash, so it can "
                          "stop text logins (Ctrl+Alt+F3). Switch it to bash, then apply the blocks again.",
                          {"sudo usermod -s /bin/bash ACCOUNT", "sudo kidsctl programs apply"}};

        if (settings.videosFor(ready.first()).isEmpty() && settings.json().value("tv").toObject().value("videos").toArray().isEmpty())
            steps << Step{"Put some videos on the Kids TV shelf",
                          "Kids TV only plays videos you add. Paste a YouTube link and give it a title. Add "
                          "--kid NAME to show a video to one kid only. Add as many as you like, any time.",
                          {"sudo kidsctl video add 'https://www.youtube.com/watch?v=aqz-KE-bpKQ' --title 'Big Buck Bunny'"}};
    }

    if (steps.isEmpty()) {
        out << "Kids Omarchy is set up.\n";
    } else {
        out << "Still to do (" << steps.size() << (steps.size() == 1 ? " step" : " steps") << "):\n";
        for (int i = 0; i < steps.size(); ++i) {
            out << "\n  " << i + 1 << ". " << steps[i].what << "\n";
            for (const auto &line : wrap(steps[i].why, 70)) out << "     " << line << "\n";
            out << "\n";
            for (const auto &c : steps[i].commands) out << "       " << c << "\n";
        }
        out << "\nRun kidsctl setup again any time: it shows what's left.\n";
    }
    for (const auto &n : notes) {
        const auto lines = wrap("Note: " + n, 74);
        out << "\n";
        for (const auto &line : lines) out << "  " << line << "\n";
    }
    out.flush();
    return 0;
}
