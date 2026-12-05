// kidstime — counts each kid's time logged in, warns as their daily
// allowance runs out, and logs them out a minute after "time's up". Runs as
// root (systemd/kidstime.service), because only root may end a session.

#include "models.h"
#include "screentime.h"
#include "settings.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QProcess>
#include <QTimer>

#include <pwd.h>

namespace {

// The program's output, or false if it didn't finish cleanly.
bool run(const QString &program, const QStringList &args, QString *output) {
    QProcess p;
    p.start(program, args);
    if (!p.waitForFinished(10000)) {
        p.kill();
        p.waitForFinished(1000);
        return false;
    }
    *output = QString::fromUtf8(p.readAllStandardOutput());
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

// Every session logind knows, for the kids among them. False if logind
// couldn't be asked: that's not the same as nobody being logged in.
bool sessions(const QStringList &kids, QList<KidSession> *out) {
    QString list;
    if (!run("loginctl", {"list-sessions", "--no-legend"}, &list)) return false;
    for (const auto &line : list.split('\n', Qt::SkipEmptyParts)) {
        const auto id = line.simplified().section(' ', 0, 0);
        if (id.isEmpty()) continue;
        QString shown;
        // A session can end between the two calls; that one is just skipped.
        if (!run("loginctl", {"show-session", id, "-p", "Name", "-p", "Active", "-p", "Seat", "-p", "Remote", "-p", "Class",
                              "-p", "State"},
                 &shown))
            continue;
        QHash<QString, QString> p;
        for (const auto &kv : shown.split('\n', Qt::SkipEmptyParts)) p.insert(kv.section('=', 0, 0), kv.section('=', 1));
        if (!kids.contains(p.value("Name")) || p.value("Class") != "user" || p.value("State") == "closing") continue;
        *out << KidSession{id, p.value("Name"), p.value("Active") == "yes",
                           p.value("Remote") == "no" && !p.value("Seat").isEmpty()};
    }
    return true;
}

// A desktop notification in the kid's own session, sent as the kid. Not
// waited for, and stopped after 10 seconds: it runs as the kid, on the kid's
// session bus, so a stuck (or stopped) notify-send must never hold up the
// counting or the log-out.
void notify(const QString &user, const QString &title, const QString &body) {
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!pw || pw->pw_uid < 1000) return;
    const auto runtime = QStringLiteral("/run/user/%1").arg(pw->pw_uid);
    QProcess::startDetached("timeout", {"-k", "2", "10", "runuser", "-u", user, "--", "env", "XDG_RUNTIME_DIR=" + runtime,
                                        "DBUS_SESSION_BUS_ADDRESS=unix:path=" + runtime + "/bus", "notify-send", "-u",
                                        "critical", "-a", "Kids Omarchy", title, body});
}

// The last limits that loaded, kept beside today's use. A settings file that
// stops loading (a typo, a damaged models list) keeps these in force rather
// than lifting every limit.
QHash<QString, TimeSettings> loadLimits(const QString &path) {
    QHash<QString, TimeSettings> out;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return out;
    const auto kids = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = kids.begin(); it != kids.end(); ++it) {
        TimeSettings t;
        if (TimeSettings::parse(it.value().toObject(), t, nullptr)) out.insert(it.key(), t);
    }
    return out;
}

bool saveLimits(const QString &path, const QHash<QString, TimeSettings> &limits) {
    QJsonObject kids;
    for (auto it = limits.cbegin(); it != limits.cend(); ++it)
        kids.insert(it.key(), QJsonObject{{"daily_minutes", it->dailyMinutes}, {"weekend_minutes", it->weekendMinutes}});
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(QJsonDocument(kids).toJson());
    return file.commit();
}

} // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("kidstime");
    app.setApplicationVersion("0.1.0");

    QCommandLineParser cli;
    cli.setApplicationDescription("Kids Omarchy screen time");
    cli.addHelpOption();
    QCommandLineOption settingsPath("settings", "Parent settings file.", "path", "/etc/kidsomarchy/settings.json");
    QCommandLineOption modelsPath("models", "Model catalog.", "path", "/usr/share/kidsomarchy/models.json");
    QCommandLineOption state("state", "Where today's use is kept.", "dir", "/var/lib/kidsomarchy-time");
    QCommandLineOption interval("interval", "Seconds between checks.", "seconds", "30");
    QCommandLineOption dryRun("dry-run", "Count, but only print warnings and log-outs instead of doing them.");
    cli.addOptions({settingsPath, modelsPath, state, interval, dryRun});
    cli.process(app);

    QDir().mkpath(cli.value(state));
    TimeLedger ledger(cli.value(state) + "/usage.json");
    const bool dry = cli.isSet(dryRun);
    Timekeeper keeper(&ledger, {
        [dry](const QString &user, const QString &title, const QString &body) {
            qInfo().noquote() << "kidstime:" << user << "-" << title;
            if (!dry) notify(user, title, body);
        },
        [dry](const QString &user) {
            qInfo().noquote() << "kidstime: logging out" << user;
            if (!dry) QProcess::startDetached("timeout", {"10", "loginctl", "terminate-user", user});
        },
    });

    const auto limitsPath = cli.value(state) + "/limits.json";
    auto known = loadLimits(limitsPath);
    bool saved = true;  // limits.json matches `known`
    bool saveWarned = false;
    QString lastError;

    auto check = [&] {
        // Settings are read each time, so a parent's change applies within
        // one check. If they stop loading, the last limits that did stay in
        // force (and are said to be in the journal), instead of none at all.
        ModelCatalog models;
        Settings settings;
        QString error;
        if (models.load(cli.value(modelsPath), &error) && settings.load(cli.value(settingsPath), models, &error)) {
            QHash<QString, TimeSettings> now;
            for (const auto &k : settings.kids()) now.insert(k.user, settings.timeFor(k.user));
            bool changed = now.size() != known.size();
            for (auto it = now.cbegin(); !changed && it != now.cend(); ++it)
                changed = !known.contains(it.key()) || known[it.key()].dailyMinutes != it->dailyMinutes ||
                          known[it.key()].weekendMinutes != it->weekendMinutes;
            if (changed) saved = false;
            known = now;
            lastError.clear();
        } else if (error != lastError) {
            qCritical().noquote() << "kidstime: settings don't load, so the last limits that did stay in force:" << error;
            lastError = error;
        }
        // Tried again each check until it's written (even while settings
        // don't load), so a full disk doesn't leave old limits, or none, for
        // after a restart.
        if (!saved) {
            saved = saveLimits(limitsPath, known);
            if (!saved && !saveWarned)
                qWarning().noquote() << "kidstime: can't save" << limitsPath << "; trying again each check";
            saveWarned = !saved;
        }
        const auto today = QDate::currentDate();
        QStringList kids;
        QHash<QString, int> limits;
        for (auto it = known.cbegin(); it != known.cend(); ++it) {
            kids << it.key();
            limits.insert(it.key(), it->minutesFor(today));
        }
        QList<KidSession> found;
        if (!sessions(kids, &found)) {
            qWarning().noquote() << "kidstime: couldn't ask logind who's logged in; trying again next time";
            return;
        }
        // Counted under the ledger's lock, reloading first, so extra time
        // kidsctl just added is kept. If the file can't be read, nothing is
        // counted or saved, and it says so every time until someone looks.
        QString ledgerError;
        if (!ledger.update([&] { keeper.tick(QDateTime::currentDateTime(), found, limits); }, today, &ledgerError))
            qCritical().noquote() << "kidstime: not counting:" << ledgerError;
    };
    QTimer timer;
    timer.setInterval(qBound(5, cli.value(interval).toInt(), 300) * 1000);
    QObject::connect(&timer, &QTimer::timeout, check);
    timer.start();
    QTimer::singleShot(0, check);
    return app.exec();
}
