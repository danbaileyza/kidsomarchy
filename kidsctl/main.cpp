// kidsctl — the parent's command for Kids Omarchy settings.
//
//   kidsctl models                         models the parent may pick
//   kidsctl show [--kid USER]              effective settings
//   kidsctl set KEY VALUE [--kid USER]     change one setting
//   kidsctl browser groups|render|apply|status   kids' Chromium policy
//   kidsctl transcripts [--kid USER] [--days N] [--flags]   what Workshop heard and said
//
// Every change is validated with the same code the daemon uses, then saved
// atomically; the daemon notices the new file on its own. In production the
// settings file is root-owned, so this runs with sudo (and later behind
// upstream Omarchy's `omarchy-parent` command).

#include "browser.h"
#include "programs.h"
#include "setup.h"
#include "models.h"
#include "screentime.h"
#include "settings.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcess>
#include <QSaveFile>
#include <QRegularExpression>
#include <QTextStream>
#include <QUrl>
#include <QUrlQuery>

#include <grp.h>
#include <pwd.h>
#include <unistd.h>

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

int fail(const QString &message) {
    err << "kidsctl: " << message << Qt::endl;
    return 1;
}

// The 11-character id from a YouTube link (watch?v=, youtu.be/, shorts/,
// embed/) or a bare id; empty if there isn't one.
QString videoId(const QString &text) {
    static const QRegularExpression bare(QStringLiteral("\\A[A-Za-z0-9_-]{11}\\z"));
    const auto t = text.trimmed();
    if (bare.match(t).hasMatch()) return t;
    const QUrl url(t);
    const auto host = url.host().toLower();
    QString id;
    if (host == "youtu.be") id = url.path().mid(1);
    else if (host == "youtube.com" || host.endsWith(".youtube.com") || host == "youtube-nocookie.com"
             || host.endsWith(".youtube-nocookie.com")) {
        id = QUrlQuery(url).queryItemValue("v");
        if (id.isEmpty()) {
            const auto parts = url.path().split('/', Qt::SkipEmptyParts);
            if (parts.size() >= 2 && (parts[0] == "shorts" || parts[0] == "embed" || parts[0] == "live")) id = parts[1];
        }
    }
    return bare.match(id).hasMatch() ? id : QString();
}

// Reads the settings file as a JSON object, refusing anything that isn't
// one: a half-edited file must never be treated as empty and saved over.
bool readSettingsRoot(const QString &path, QJsonObject *root, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = "cannot read " + path + " (try sudo)";
        return false;
    }
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
        *error = path + " isn't valid JSON (" + parse.errorString() + "). Fix it with sudoedit before changing it here; nothing was written";
        return false;
    }
    *root = doc.object();
    return true;
}

// Whether the account has a usable password (passwd -S says "P"). Needs root.
bool hasPassword(const QString &user) {
    QProcess p;
    p.start("passwd", {"-S", user});
    if (!p.waitForFinished(5000) || p.exitCode() != 0) return false;
    return QString::fromUtf8(p.readAllStandardOutput()).split(' ').value(1) == "P";
}

// Asks the parent for the kid's password on the terminal.
bool setPassword(const QString &user) {
    QProcess passwd;
    passwd.setProcessChannelMode(QProcess::ForwardedChannels);
    passwd.setInputChannelMode(QProcess::ForwardedInputChannel);
    passwd.start("passwd", {user});
    passwd.waitForFinished(-1);
    return passwd.exitStatus() == QProcess::NormalExit && passwd.exitCode() == 0;
}

// Quiets Omarchy's grown-up prompts in a kid's account: the reminders after
// system updates (kids can't run updates), the invitations to choose a
// coding agent, set up a fingerprint and set up git, and Chromium's errors
// about Omarchy's bundled extensions, which the kid policy blocks. Runs as the kid, so it
// can only touch the kid's own files.
bool quietKidDesktop(const QString &user, const QString &name, QString *error) {
    // Never a system account, root included, whatever the settings say.
    const struct passwd *kidPw = getpwnam(user.toLocal8Bit().constData());
    if (!kidPw || kidPw->pw_uid < 1000) {
        *error = "'" + user + "' isn't a kid's account; nothing changed";
        return false;
    }
    // The login screen shows an account's full name: make it the kid's name.
    if (QProcess::execute("usermod", {"-c", name, user}) != 0) {
        *error = "couldn't set " + user + "'s name on the login screen";
        return false;
    }
    // Starts in the kid's own home: they can't enter the folder kidsctl was
    // run from (the parent's), and git refuses to run where it can't look.
    static const char *script = R"SH(
set -e
cd "$HOME"
mkdir -p "$HOME/.config/systemd/user" "$HOME/.local/state/omarchy/done"
for unit in omarchy-migrate-notify.service omarchy-update-user-notify.service; do
  ln -sfn /dev/null "$HOME/.config/systemd/user/$unit"
done
touch "$HOME/.local/state/omarchy/done/agent-setup-invitation" "$HOME/.local/state/omarchy/done/fingerprint-setup-invitation"
# Omarchy's Chromium flags load its bundled extensions (copy-url, yt-dlp,
# WhatsApp). The kid policy blocks extensions, so Chromium greets the kid
# with an error for each; kids don't need them, so don't ask for them.
if [ -f "$HOME/.config/chromium-flags.conf" ]; then
  sed -i '/^--load-extension=/d' "$HOME/.config/chromium-flags.conf"
fi
git config --global user.name >/dev/null 2>&1 || git config --global user.name "$1"
git config --global user.email >/dev/null 2>&1 || git config --global user.email "$2@localhost"
# Last, so it only exists when everything above went through.
mkdir -p "$HOME/.local/state/kidsomarchy"
touch "$HOME/.local/state/kidsomarchy/desktop-quiet"
)SH";
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!pw) {
        *error = "there's no account named " + user;
        return false;
    }
    const auto home = QString::fromLocal8Bit(pw->pw_dir);
    QProcess run;
    run.setWorkingDirectory(home);
    run.setProcessChannelMode(QProcess::ForwardedChannels);
    run.start("runuser", {"-u", user, "--", "env", "HOME=" + home, "sh", "-c", script, "sh", name, user});
    run.waitForFinished(30000);
    const int code = run.exitStatus() == QProcess::NormalExit ? run.exitCode() : -1;
    if (code != 0) {
        *error = "couldn't update " + user + "'s account (" + QString::number(code) + ")";
        return false;
    }
    return true;
}

bool saveSettings(const QString &path, const QJsonObject &root, QString *error) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile save(path);
    if (!save.open(QIODevice::WriteOnly)) {
        *error = "cannot write " + path + " (try sudo)";
        return false;
    }
    save.write(QJsonDocument(root).toJson());
    if (!save.commit()) {
        *error = "could not save " + path;
        return false;
    }
    // The daemon runs as its own user and must read this; it holds no
    // secrets (the API key is a separate credential), so 0644.
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup
                                    | QFileDevice::ReadOther);
    return true;
}

// Values come in as text; settings keys know their own type.
QJsonValue parseValue(const QString &key, const QString &text) {
    if (key == "enabled" || key == "refusal_fallback" || key == "terminal") {
        if (text == "true" || text == "on" || text == "yes") return true;
        if (text == "false" || text == "off" || text == "no") return false;
        return QJsonValue::Undefined;
    }
    if (key == "daily_minutes" || key == "weekend_minutes") {
        // "off" lifts the limit; weekend "same" goes back to the daily one.
        if (text == "off" || text == "none") return 0;
        if (key == "weekend_minutes" && text == "same") return -1;
        bool ok = false;
        const int v = text.toInt(&ok);
        return ok ? QJsonValue(v) : QJsonValue::Undefined;
    }
    if (key == "daily_budget_usd") {
        bool ok = false;
        const double v = text.toDouble(&ok);
        return ok ? QJsonValue(v) : QJsonValue::Undefined;
    }
    if (key == "block_groups" || key == "extra_block" || key == "allow" || key == "games") {
        // A comma-separated list; an empty string clears it.
        QStringList items;
        for (const auto &part : text.split(',', Qt::SkipEmptyParts)) items << part.trimmed().toLower();
        return QJsonArray::fromStringList(items);
    }
    if (key == "hours") {
        const auto parts = text.split('-');
        if (parts.size() != 2) return QJsonValue::Undefined;
        return QJsonObject{{"start", parts[0].trimmed()}, {"end", parts[1].trimmed()}};
    }
    return text;
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("kidsctl");
    app.setApplicationVersion("0.1.0");

    QCommandLineParser cli;
    cli.setApplicationDescription("Kids Omarchy settings for parents");
    cli.addHelpOption();
    QCommandLineOption kid("kid", "Apply to one kid instead of every kid.", "user");
    QCommandLineOption settingsPath("settings", "Parent settings file.", "path", "/etc/kidsomarchy/settings.json");
    QCommandLineOption modelsPath("models", "Model catalog.", "path", "/usr/share/kidsomarchy/models.json");
    QCommandLineOption browserData("browser-data", "Browser policy data.", "path", "/usr/share/kidsomarchy/browser-policy.json");
    QCommandLineOption policyDir("policy-dir", "Write browser policies here instead of /etc (for testing).", "dir");
    QCommandLineOption dryRun("dry-run", "Show what browser apply or programs apply would do.");
    QCommandLineOption programRoot("program-root", "programs: look for the programs under this folder (for testing).", "dir");
    QCommandLineOption stateDir("state", "kidsd state directory.", "dir", "/var/lib/kidsomarchy");
    QCommandLineOption timeState("time-state", "Screen-time state directory.", "dir", "/var/lib/kidsomarchy-time");
    QCommandLineOption days("days", "transcripts: how many days back (default 1, today).", "n", "1");
    QCommandLineOption kidName("name", "kid add: the name shown in the apps.", "name");
    QCommandLineOption videoTitle("title", "video add: the title shown on the Kids TV shelf.", "text");
    QCommandLineOption kidAge("age", "kid add: the kid's age (3 to 17).", "years");
    QCommandLineOption flagsOnly("flags", "transcripts: only what Workshop flagged for a grown-up, and refusals.");
    cli.addOptions({timeState, kid, kidName, kidAge, videoTitle, settingsPath, modelsPath, browserData, policyDir, dryRun, programRoot, stateDir, days, flagsOnly});
    cli.addPositionalArgument("command", "setup | kid add USER --name NAME --age N | kid remove USER | video add LINK --title TEXT [--kid USER] | models | show | set KEY VALUE | browser groups|render|apply|status | programs status|apply | desktop apply | time [add MINUTES --kid USER] | transcripts");
    cli.process(app);

    const auto args = cli.positionalArguments();
    if (args.isEmpty()) cli.showHelp(2);

    ModelCatalog models;
    QString error;
    if (!models.load(cli.value(modelsPath), &error)) return fail(error);

    if (args[0] == "transcripts") {
        // Read-only. The state directory belongs to the kidsd service, so
        // this needs sudo in production.
        const auto base = cli.value(stateDir) + "/transcripts";
        if (!QFileInfo(base).isReadable()) return fail("cannot read " + base + " (try sudo)");
        QStringList kids = cli.isSet(kid) ? QStringList{cli.value(kid)} : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        const int n = qBound(1, cli.value(days).toInt(), 366);
        int flagged = 0;
        for (const auto &k : kids) {
            for (int d = n - 1; d >= 0; --d) {
                const auto day = QDate::currentDate().addDays(-d).toString(Qt::ISODate);
                QFile file(base + "/" + k + "/" + day + ".jsonl");
                if (!file.open(QIODevice::ReadOnly)) continue;
                bool header = false;
                while (!file.atEnd()) {
                    const auto o = QJsonDocument::fromJson(file.readLine()).object();
                    const bool isFlag = o.contains("flag");
                    if (cli.isSet(flagsOnly) && !isFlag) continue;
                    if (!header) {
                        out << "== " << k << "  " << day << "\n";
                        header = true;
                    }
                    if (isFlag) ++flagged;
                    const auto role = o.value("role").toString();
                    out << o.value("time").toString().mid(11, 5) << "  " << o.value("project").toString() << "  "
                        << (isFlag ? "*** " : "") << role << ": " << o.value("text").toString().replace('\n', "\n        ") << "\n";
                }
            }
        }
        if (cli.isSet(flagsOnly) && flagged == 0) out << "Nothing flagged.\n";
        return 0;
    }

    if (args[0] == "setup") return setupCommand(cli.value(settingsPath), models);

    if (args[0] == "kid") {
        if (args.value(1) == "remove" && args.size() == 3) {
            // Takes the kid out of the settings, and out of any video meant
            // only for them. Their account and files stay; the blocks on it
            // are lifted the next time `kidsctl programs apply` and
            // `kidsctl browser apply` run.
            QJsonObject root;
            if (!readSettingsRoot(cli.value(settingsPath), &root, &error)) return fail(error);
            QJsonArray kids;
            bool found = false;
            for (const auto &k : root.value("kids").toArray()) {
                if (k.toObject().value("user").toString() == args[2]) found = true;
                else kids.append(k);
            }
            if (!found) return fail("no kid named '" + args[2] + "'");
            root.insert("kids", kids);
            auto tv = root.value("tv").toObject();
            QJsonArray videos;
            for (const auto &v : tv.value("videos").toArray()) {
                auto o = v.toObject();
                auto who = o.value("kids").toArray();
                for (int i = who.size() - 1; i >= 0; --i)
                    if (who[i].toString() == args[2]) who.removeAt(i);
                if (o.value("kids").toArray().size() > 0 && who.isEmpty()) continue; // was theirs alone
                o.insert("kids", who);
                videos.append(o);
            }
            tv.insert("videos", videos);
            root.insert("tv", tv);
            Settings next;
            if (!next.loadJson(root, models, &error)) return fail(error);
            if (!saveSettings(cli.value(settingsPath), root, &error)) return fail(error);
            out << "Removed " << args[2] << " from the settings. Their account, if any, is untouched.\n";
            return 0;
        }
        if (args.value(1) != "add" || args.size() != 3 || !cli.isSet(kidAge))
            return fail("usage: sudo kidsctl kid add USER --name NAME --age N | sudo kidsctl kid remove USER");
        const auto user = args[2];
        // Start a settings file the first time, with every default: Workshop
        // on, no terminal, and an empty video shelf.
        QJsonObject root{{"kids", QJsonArray{}}, {"workshop", QJsonObject{{"enabled", true}}},
                         {"desktop", QJsonObject{{"terminal", false}}}, {"tv", QJsonObject{{"videos", QJsonArray{}}}}};
        if (QFileInfo::exists(cli.value(settingsPath)) && !readSettingsRoot(cli.value(settingsPath), &root, &error))
            return fail(error);
        auto kids = root.value("kids").toArray();
        bool listed = false;
        for (const auto &k : kids)
            if (k.toObject().value("user").toString() == user) listed = true;
        // Already listed is fine when the account is still missing: this run
        // creates it. Otherwise there's nothing to do.
        if (geteuid() != 0) return fail("this creates the kid's account, so it needs sudo: sudo kidsctl kid add ...");
        if (listed && getpwnam(user.toLocal8Bit().constData()) && hasPassword(user))
            return fail(user + " is already set up. To change them: sudo kidsctl kid remove " + user + ", then add again");
        if (!listed) {
            kids.append(QJsonObject{{"user", user}, {"name", cli.value(kidName).isEmpty() ? user : cli.value(kidName)},
                                    {"age", cli.value(kidAge).toInt()}});
            root.insert("kids", kids);
        }
        Settings next;
        if (!next.loadJson(root, models, &error)) return fail(error);
        // The kid's own login: an ordinary account with a private group (the
        // browser block relies on that), never an admin.
        const auto name = next.kid(user)->name;
        if (const struct passwd *pw = getpwnam(user.toLocal8Bit().constData())) {
            if (pw->pw_uid < 1000) return fail("'" + user + "' is one of the computer's system accounts; pick another name");
            // An admin could undo every block; checked before anything is
            // asked or changed. The main group counts as well as the others.
            const struct group *wheel = getgrnam("wheel");
            bool admin = wheel && pw->pw_gid == wheel->gr_gid;
            for (char **m = wheel ? wheel->gr_mem : nullptr; m && *m && !admin; ++m) admin = user == QString::fromLocal8Bit(*m);
            if (admin)
                return fail(user + " is an admin (in the wheel group) and could undo every block, so they weren't added. "
                            "Take that away first: sudo gpasswd -d " + user + " wheel (or, if wheel is their main group, "
                            "sudo usermod -g " + user + " " + user + ")");
            out << "The account '" << user << "' already exists; using it.\n";
        } else {
            out.flush();
            if (QProcess::execute("useradd", {"-m", "-U", "-s", "/bin/bash", "-c", name, user}) != 0)
                return fail("couldn't create the account '" + user + "'");
            out << "Created the account '" << user << "'.\n";
        }
        // Without a password the kid can't log in, so the kid isn't added
        // until it's set. Running the same command again asks again.
        if (!hasPassword(user)) {
            out << "Now choose the password " << name << " will type at the login screen.\n";
            out.flush();
            if (!setPassword(user) || !hasPassword(user))
                return fail("the password wasn't set, so " + name + " wasn't added. Run the same command again to try again");
        }

        if (!quietKidDesktop(user, name, &error)) err << "Warning: " << error << "\n";
        if (!saveSettings(cli.value(settingsPath), root, &error)) return fail(error);
        out << "Added " << name << " (" << user << ", age " << next.kid(user)->age << ").\n"
            << "Next: kidsctl setup\n";
        return 0;
    }

    if (args[0] == "video") {
        if (args.value(1) != "add" || args.size() != 3 || cli.value(videoTitle).trimmed().isEmpty())
            return fail("usage: sudo kidsctl video add LINK --title TEXT [--kid USER]");
        const auto id = videoId(args[2]);
        if (id.isEmpty()) return fail("'" + args[2] + "' isn't a YouTube video link or id");
        if (!QFileInfo::exists(cli.value(settingsPath))) return fail("there are no settings yet: add a kid first (sudo kidsctl kid add)");
        QJsonObject root;
        if (!readSettingsRoot(cli.value(settingsPath), &root, &error)) return fail(error);
        auto tv = root.value("tv").toObject();
        auto videos = tv.value("videos").toArray();
        for (const auto &v : videos)
            if (v.toObject().value("id").toString() == id) return fail("that video is already on the shelf");
        videos.append(QJsonObject{{"id", id}, {"title", cli.value(videoTitle).trimmed()},
                                  {"kids", cli.isSet(kid) ? QJsonArray{cli.value(kid)} : QJsonArray{"*"}}});
        tv.insert("videos", videos);
        root.insert("tv", tv);
        Settings next;
        if (!next.loadJson(root, models, &error)) return fail(error);
        if (cli.isSet(kid) && !next.kid(cli.value(kid))) return fail("no kid named '" + cli.value(kid) + "'");
        if (!saveSettings(cli.value(settingsPath), root, &error)) return fail(error);
        out << "Added \"" << cli.value(videoTitle).trimmed() << "\" for "
            << (cli.isSet(kid) ? cli.value(kid) : QStringLiteral("every kid")) << ".\n";
        return 0;
    }

    if (args[0] == "models") {
        for (const auto &m : models.selectable())
            out << m.id << (m.id == models.defaultModel() ? "  (default)" : "") << "\n    " << m.label
                << QStringLiteral("\n    $%1 / $%2 per million input/output tokens, effort: %3\n")
                       .arg(m.input).arg(m.output).arg(m.efforts.join(", "));
        return 0;
    }

    // A damaged file is an error, never an empty one: an empty one would
    // mean no kids, and `programs apply` would lift every block.
    QJsonObject root;
    if (!readSettingsRoot(cli.value(settingsPath), &root, &error)) return fail(error);
    Settings settings;
    if (!settings.loadJson(root, models, &error)) return fail(error);

    BrowserPolicy browser;
    if (!browser.load(cli.value(browserData), &error)) return fail(error);

    if (args[0] == "time") {
        const auto path = cli.value(timeState) + "/usage.json";
        TimeLedger ledger(path);
        const auto today = QDate::currentDate();
        if (args.value(1) == "add") {
            // Extra time for today only, for one kid.
            bool ok = false;
            const int minutes = args.value(2).toInt(&ok);
            if (args.size() != 3 || !ok || minutes < 1 || minutes > 600 || !cli.isSet(kid))
                return fail("usage: sudo kidsctl time add MINUTES --kid USER   (1 to 600 minutes, today only)");
            if (!settings.kid(cli.value(kid))) return fail("no kid named '" + cli.value(kid) + "'");
            if (!ledger.update([&] { ledger.addBonus(cli.value(kid), minutes); }, today, &error)) return fail(error);
            out << "Added " << minutes << " minutes for " << cli.value(kid) << " today.\n";
            return 0;
        }
        if (args.size() != 1) return fail("usage: kidsctl time | sudo kidsctl time add MINUTES --kid USER");
        if (!ledger.load(today, &error)) return fail(error + ". Screen time isn't being counted until it's fixed");
        for (const auto &k : settings.kids()) {
            const int limit = settings.timeFor(k.user).minutesFor(today);
            const int used = int(ledger.usedSeconds(k.user) / 60);
            out << k.name << " (" << k.user << "): " << used << " min used today";
            if (limit <= 0) out << ", no limit";
            else {
                const auto left = ledger.remainingSeconds(k.user, limit);
                out << " of " << limit;
                if (ledger.bonusMinutes(k.user)) out << " + " << ledger.bonusMinutes(k.user) << " extra";
                out << ", " << (left > 0 ? QString::number((left + 59) / 60) + " min left" : QStringLiteral("time's up"));
            }
            out << "\n";
        }
        return 0;
    }

    if (args[0] == "desktop") {
        if (args.value(1) != "apply") return fail("usage: sudo kidsctl desktop apply");
        if (geteuid() != 0) return fail("this changes the kids' accounts, so it needs sudo");
        if (cli.isSet(kid) && !settings.kid(cli.value(kid))) return fail("no kid named '" + cli.value(kid) + "'");
        int failures = 0;
        for (const auto &k : settings.kids()) {
            if (cli.isSet(kid) && k.user != cli.value(kid)) continue;
            if (!getpwnam(k.user.toLocal8Bit().constData())) {
                err << k.user << ": no account yet; skipped\n";
                ++failures;
                continue;
            }
            if (!quietKidDesktop(k.user, k.name, &error)) {
                err << error << "\n";
                ++failures;
                continue;
            }
            out << k.user << ": shown as " << k.name << " at login, update reminders off, setup invitations dismissed, "
                   "no extension errors in Chromium\n";
        }
        return failures ? 1 : 0;
    }

    if (args[0] == "programs") return programsCommand(args, settings, cli.value(programRoot), cli.value(stateDir), cli.value(kid),
                                                         cli.isSet(dryRun));

    if (args[0] == "browser")
        return browserCommand(args, settings, browser, cli.value(kid), cli.value(policyDir), cli.isSet(dryRun));

    if (args[0] == "show") {
        QStringList users;
        if (cli.isSet(kid)) users << cli.value(kid);
        else for (const auto &k : settings.kids()) users << k.user;
        for (const auto &user : users) {
            const auto *k = settings.kid(user);
            if (!k) return fail(QStringLiteral("no kid named '%1'").arg(user));
            const auto ws = settings.workshopFor(user);
            out << k->name << " (" << user << ", " << k->age << ")\n"
                << "  workshop.enabled           " << (ws.enabled ? "true" : "false") << "\n"
                << "  workshop.model             " << ws.model << "\n"
                << "  workshop.effort            " << ws.effort << "\n"
                << "  workshop.daily_budget_usd  " << ws.dailyBudgetUsd << "\n"
                << "  workshop.hours             " << ws.start.toString("HH:mm") << "-" << ws.end.toString("HH:mm") << "\n"
                << "  workshop.refusal_fallback  " << (ws.refusalFallback ? "true" : "false") << "\n"
                << "  tv.videos                  " << settings.videosFor(user).size() << "\n";
            const auto b = settings.browserFor(user);
            out << "  browser.mode               " << b.mode << "\n"
                << "  browser.block_groups       " << b.blockGroups.join(",") << "\n"
                << "  browser.extra_block        " << b.extraBlock.join(",") << "\n"
                << "  browser.allow              " << b.allow.join(",") << "\n"
                << "  time.daily_minutes         " << (settings.timeFor(user).dailyMinutes ? QString::number(settings.timeFor(user).dailyMinutes) : QStringLiteral("off (no limit)")) << "\n"
                << "  time.weekend_minutes       " << (settings.timeFor(user).weekendMinutes < 0 ? QStringLiteral("same as weekdays")
                                                   : settings.timeFor(user).weekendMinutes == 0 ? QStringLiteral("off (no limit)")
                                                   : QString::number(settings.timeFor(user).weekendMinutes)) << "\n"
                << "  desktop.terminal           " << (settings.desktopFor(user).terminal ? "true" : "false") << "\n"
                << "  desktop.games              "
                << (settings.desktopFor(user).gamesSet ? settings.desktopFor(user).games.join(",") : QStringLiteral("(every installed game)"))
                << "\n";
        }
        return 0;
    }

    if (args[0] == "set") {
        if (args.size() != 3) return fail("usage: kidsctl set workshop.KEY|browser.KEY|desktop.KEY|time.KEY VALUE [--kid USER]");
        const auto path = args[1];
        const auto section = path.section('.', 0, 0);
        if (section != "workshop" && section != "browser" && section != "desktop" && section != "time")
            return fail("only workshop.*, browser.*, desktop.* and time.* settings can be set so far");
        const auto key = path.section('.', 1);
        const auto value = parseValue(key, args[2]);
        if (value.isUndefined()) return fail(QStringLiteral("'%1' is not a valid value for %2").arg(args[2], path));

        if (cli.isSet(kid)) {
            auto kids = root.value("kids").toArray();
            bool found = false;
            for (int i = 0; i < kids.size(); ++i) {
                auto k = kids[i].toObject();
                if (k.value("user").toString() != cli.value(kid)) continue;
                auto ws = k.value(section).toObject();
                ws.insert(key, value);
                k.insert(section, ws);
                kids[i] = k;
                found = true;
            }
            if (!found) return fail(QStringLiteral("no kid named '%1'").arg(cli.value(kid)));
            root.insert("kids", kids);
        } else {
            auto ws = root.value(section).toObject();
            ws.insert(key, value);
            root.insert(section, ws);
        }

        // Validate the whole result before writing anything.
        Settings next;
        if (!next.loadJson(root, models, &error)) return fail(error);
        for (const auto &k : next.kids())
            if (browser.render(next.browserFor(k.user), &error).isEmpty()) return fail(error);

        if (!saveSettings(cli.value(settingsPath), root, &error)) return fail(error);
        out << path << " = " << args[2] << (cli.isSet(kid) ? " for " + cli.value(kid) : QString()) << "\n";
        // Browser and terminal settings only work once they're applied, so
        // they're applied now rather than left for the parent to remember.
        int applied = 0;
        if (section == "browser") {
            out << "Applying the browser settings:\n";
            out.flush();
            applied = browserCommand({"browser", "apply"}, next, browser, cli.value(kid), cli.value(policyDir), false);
            if (applied != 0) err << "Saved, but not applied yet. Run: sudo kidsctl browser apply\n";
        } else if (path == "desktop.terminal") {
            out << "Applying the terminal setting:\n";
            out.flush();
            applied = programsCommand({"programs", "apply"}, next, cli.value(programRoot), cli.value(stateDir), cli.value(kid), false);
            if (applied != 0) err << "Saved, but not applied yet. Run: sudo kidsctl programs apply\n";
        }
        return applied;
    }

    return fail("unknown command '" + args[0] + "'");
}
