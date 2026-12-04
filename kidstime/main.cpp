// kidstime — counts each kid's time logged in, warns as their daily
// allowance runs out, and logs them out a minute after "time's up". Runs as
// root (systemd/kidstime.service), because only root may end a session.

#include "models.h"
#include "screentime.h"
#include "settings.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QTimer>

#include <pwd.h>

namespace {

QString run(const QString &program, const QStringList &args) {
    QProcess p;
    p.start(program, args);
    if (!p.waitForFinished(10000)) {
        p.kill();
        return {};
    }
    return QString::fromUtf8(p.readAllStandardOutput());
}

// Every session logind knows, for the kids among them.
QList<KidSession> sessions(const QStringList &kids) {
    QList<KidSession> out;
    for (const auto &line : run("loginctl", {"list-sessions", "--no-legend"}).split('\n', Qt::SkipEmptyParts)) {
        const auto id = line.simplified().section(' ', 0, 0);
        if (id.isEmpty()) continue;
        QHash<QString, QString> p;
        for (const auto &kv : run("loginctl", {"show-session", id, "-p", "Name", "-p", "Active", "-p", "Seat", "-p", "Remote",
                                               "-p", "Class", "-p", "State"})
                                  .split('\n', Qt::SkipEmptyParts))
            p.insert(kv.section('=', 0, 0), kv.section('=', 1));
        if (!kids.contains(p.value("Name")) || p.value("Class") != "user" || p.value("State") == "closing") continue;
        out << KidSession{id, p.value("Name"), p.value("Active") == "yes",
                          p.value("Remote") == "no" && !p.value("Seat").isEmpty()};
    }
    return out;
}

// A desktop notification in the kid's own session, sent as the kid.
void notify(const QString &user, const QString &title, const QString &body) {
    const struct passwd *pw = getpwnam(user.toLocal8Bit().constData());
    if (!pw || pw->pw_uid < 1000) return;
    const auto runtime = QStringLiteral("/run/user/%1").arg(pw->pw_uid);
    QProcess::execute("runuser", {"-u", user, "--", "env", "XDG_RUNTIME_DIR=" + runtime,
                                  "DBUS_SESSION_BUS_ADDRESS=unix:path=" + runtime + "/bus", "notify-send", "-u",
                                  "critical", "-a", "Kids Omarchy", title, body});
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
            if (!dry) QProcess::execute("loginctl", {"terminate-user", user});
        },
    });

    auto check = [&] {
        // Settings are read each time, so a parent's change applies within
        // one check. Bad or missing settings: nothing to enforce, nothing lost.
        ModelCatalog models;
        Settings settings;
        QString error;
        if (!models.load(cli.value(modelsPath), &error) || !settings.load(cli.value(settingsPath), models, &error)) {
            qWarning().noquote() << "kidstime:" << error;
            return;
        }
        const auto today = QDate::currentDate();
        QStringList kids;
        QHash<QString, int> limits;
        for (const auto &k : settings.kids()) {
            kids << k.user;
            limits.insert(k.user, settings.timeFor(k.user).minutesFor(today));
        }
        const auto found = sessions(kids);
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
