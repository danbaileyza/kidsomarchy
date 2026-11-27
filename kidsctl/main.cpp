// kidsctl — the parent's command for Kids Omarchy settings.
//
//   kidsctl models                         models the parent may pick
//   kidsctl show [--kid USER]              effective settings
//   kidsctl set KEY VALUE [--kid USER]     change one setting
//
// Every change is validated with the same code the daemon uses, then saved
// atomically; the daemon notices the new file on its own. In production the
// settings file is root-owned, so this runs with sudo (and later behind
// upstream Omarchy's `omarchy-parent` command).

#include "models.h"
#include "settings.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTextStream>

namespace {

QTextStream out(stdout);
QTextStream err(stderr);

int fail(const QString &message) {
    err << "kidsctl: " << message << Qt::endl;
    return 1;
}

// Values come in as text; settings keys know their own type.
QJsonValue parseValue(const QString &key, const QString &text) {
    if (key == "enabled" || key == "refusal_fallback") {
        if (text == "true" || text == "on" || text == "yes") return true;
        if (text == "false" || text == "off" || text == "no") return false;
        return QJsonValue::Undefined;
    }
    if (key == "daily_budget_usd") {
        bool ok = false;
        const double v = text.toDouble(&ok);
        return ok ? QJsonValue(v) : QJsonValue::Undefined;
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
    cli.addOptions({kid, settingsPath, modelsPath});
    cli.addPositionalArgument("command", "models | show | set KEY VALUE");
    cli.process(app);

    const auto args = cli.positionalArguments();
    if (args.isEmpty()) cli.showHelp(2);

    ModelCatalog models;
    QString error;
    if (!models.load(cli.value(modelsPath), &error)) return fail(error);

    if (args[0] == "models") {
        for (const auto &m : models.selectable())
            out << m.id << (m.id == models.defaultModel() ? "  (default)" : "") << "\n    " << m.label
                << QStringLiteral("\n    $%1 / $%2 per million input/output tokens, effort: %3\n")
                       .arg(m.input).arg(m.output).arg(m.efforts.join(", "));
        return 0;
    }

    QFile file(cli.value(settingsPath));
    if (!file.open(QIODevice::ReadOnly)) return fail("cannot read " + file.fileName());
    auto root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    Settings settings;
    if (!settings.loadJson(root, models, &error)) return fail(error);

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
        }
        return 0;
    }

    if (args[0] == "set") {
        if (args.size() != 3) return fail("usage: kidsctl set workshop.KEY VALUE [--kid USER]");
        const auto path = args[1];
        if (!path.startsWith("workshop.")) return fail("only workshop.* settings can be set so far");
        const auto key = path.mid(QStringLiteral("workshop.").size());
        const auto value = parseValue(key, args[2]);
        if (value.isUndefined()) return fail(QStringLiteral("'%1' is not a valid value for %2").arg(args[2], path));

        if (cli.isSet(kid)) {
            auto kids = root.value("kids").toArray();
            bool found = false;
            for (int i = 0; i < kids.size(); ++i) {
                auto k = kids[i].toObject();
                if (k.value("user").toString() != cli.value(kid)) continue;
                auto ws = k.value("workshop").toObject();
                ws.insert(key, value);
                k.insert("workshop", ws);
                kids[i] = k;
                found = true;
            }
            if (!found) return fail(QStringLiteral("no kid named '%1'").arg(cli.value(kid)));
            root.insert("kids", kids);
        } else {
            auto ws = root.value("workshop").toObject();
            ws.insert(key, value);
            root.insert("workshop", ws);
        }

        // Validate the whole result before writing anything.
        Settings next;
        if (!next.loadJson(root, models, &error)) return fail(error);

        QSaveFile save(cli.value(settingsPath));
        if (!save.open(QIODevice::WriteOnly)) return fail("cannot write " + save.fileName() + " (try sudo)");
        save.write(QJsonDocument(root).toJson());
        if (!save.commit()) return fail("could not save " + save.fileName());
        // The daemon runs as its own user and must read this; it holds no
        // secrets (the API key is a separate credential), so 0644.
        QFile::setPermissions(save.fileName(), QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                                   | QFileDevice::ReadGroup | QFileDevice::ReadOther);
        out << path << " = " << args[2] << (cli.isSet(kid) ? " for " + cli.value(kid) : QString()) << "\n";
        return 0;
    }

    return fail("unknown command '" + args[0] + "'");
}
