#include "settings.h"

#include "models.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {

bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}

bool parseTime(const QJsonValue &value, QTime &out) {
    const auto t = QTime::fromString(value.toString(), QStringLiteral("HH:mm"));
    if (!t.isValid()) return false;
    out = t;
    return true;
}

} // namespace

bool WorkshopSettings::withinHours(const QTime &now) const {
    // An evening window like 15:00-19:00 is the common case; a window that
    // wraps past midnight (21:00-01:00) is allowed too.
    if (start == end) return true; // no window: open all day
    if (start < end) return now >= start && now < end;
    return now >= start || now < end;
}

bool Settings::parseWorkshop(const QJsonObject &o, const ModelCatalog &models, WorkshopSettings &out,
                             QString *error) {
    if (o.contains("enabled")) {
        if (!o.value("enabled").isBool()) return fail(error, "workshop.enabled must be true or false");
        out.enabled = o.value("enabled").toBool();
    }
    if (o.contains("model")) {
        const auto id = o.value("model").toString();
        const auto *m = models.find(id);
        if (!m || !m->selectable)
            return fail(error, QStringLiteral("workshop.model '%1' is not an allowed model (see kidsctl models)").arg(id));
        out.model = id;
        // Effort levels are per model, so keep the inherited effort only if
        // the new model has it; otherwise use the new model's default.
        if (!o.contains("effort") && !m->efforts.contains(out.effort)) out.effort = m->defaultEffort;
    }
    if (o.contains("effort")) {
        const auto *m = models.find(out.model);
        const auto effort = o.value("effort").toString();
        if (!m || !m->efforts.contains(effort))
            return fail(error, QStringLiteral("workshop.effort '%1' is not valid for %2").arg(effort, out.model));
        out.effort = effort;
    }
    if (o.contains("daily_budget_usd")) {
        const auto v = o.value("daily_budget_usd");
        if (!v.isDouble() || v.toDouble() < 0 || v.toDouble() > 50)
            return fail(error, "workshop.daily_budget_usd must be a number from 0 to 50");
        out.dailyBudgetUsd = v.toDouble();
    }
    if (o.contains("hours")) {
        const auto h = o.value("hours").toObject();
        if (!parseTime(h.value("start"), out.start) || !parseTime(h.value("end"), out.end))
            return fail(error, "workshop.hours needs start and end as HH:MM");
    }
    if (o.contains("refusal_fallback")) {
        if (!o.value("refusal_fallback").isBool()) return fail(error, "workshop.refusal_fallback must be true or false");
        out.refusalFallback = o.value("refusal_fallback").toBool();
    }
    return true;
}

bool Settings::load(const QString &path, const ModelCatalog &models, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(error, QStringLiteral("cannot read %1").arg(path));
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (!doc.isObject()) return fail(error, QStringLiteral("%1: %2").arg(path, parse.errorString()));
    return loadJson(doc.object(), models, error);
}

bool Settings::loadJson(const QJsonObject &root, const ModelCatalog &models, QString *error) {
    QList<Kid> kids;
    // Unix user names: lowercase start, then lowercase, digits, _ or -.
    static const QRegularExpression userPattern(QStringLiteral("\\A[a-z_][a-z0-9_-]{0,31}\\z"));
    for (const auto &value : root.value("kids").toArray()) {
        const auto o = value.toObject();
        Kid k;
        k.user = o.value("user").toString();
        if (!userPattern.match(k.user).hasMatch()) return fail(error, QStringLiteral("kid user '%1' is not a valid account name").arg(k.user));
        for (const auto &other : kids)
            if (other.user == k.user) return fail(error, QStringLiteral("kid '%1' is listed twice").arg(k.user));
        k.name = o.value("name").toString(k.user);
        k.age = o.value("age").toInt();
        if (k.age < 3 || k.age > 17) return fail(error, QStringLiteral("kid '%1' needs an age from 3 to 17").arg(k.user));
        k.workshopOverrides = o.value("workshop").toObject();
        k.browserOverrides = o.value("browser").toObject();
        k.desktopOverrides = o.value("desktop").toObject();
        k.timeOverrides = o.value("time").toObject();
        kids << k;
    }

    WorkshopSettings workshop;
    workshop.model = models.defaultModel();
    workshop.effort = models.find(workshop.model)->defaultEffort;
    if (!parseWorkshop(root.value("workshop").toObject(), models, workshop, error)) return false;

    // Check every kid's overrides now, so one kid's bad value fails the whole
    // file at load time instead of at that kid's first request.
    for (const auto &k : kids) {
        WorkshopSettings scratch = workshop;
        QString kidError;
        if (!parseWorkshop(k.workshopOverrides, models, scratch, &kidError))
            return fail(error, QStringLiteral("kid '%1': %2").arg(k.user, kidError));
    }

    QList<Video> videos;
    static const QRegularExpression videoPattern(QStringLiteral("\\A[A-Za-z0-9_-]{11}\\z"));
    for (const auto &value : root.value("tv").toObject().value("videos").toArray()) {
        const auto o = value.toObject();
        Video v;
        v.id = o.value("id").toString();
        if (!videoPattern.match(v.id).hasMatch()) return fail(error, QStringLiteral("'%1' is not a YouTube video id").arg(v.id));
        v.title = o.value("title").toString();
        for (const auto &k : o.value("kids").toArray()) v.kids << k.toString();
        if (v.kids.isEmpty()) v.kids << QStringLiteral("*");
        videos << v;
    }

    BrowserSettings browser;
    if (!BrowserSettings::parse(root.value("browser").toObject(), browser, error)) return false;
    for (const auto &k : kids) {
        BrowserSettings scratch = browser;
        QString kidError;
        if (!BrowserSettings::parse(k.browserOverrides, scratch, &kidError))
            return fail(error, QStringLiteral("kid '%1': %2").arg(k.user, kidError));
    }

    DesktopSettings desktop;
    if (!DesktopSettings::parse(root.value("desktop").toObject(), desktop, error)) return false;
    for (const auto &k : kids) {
        DesktopSettings scratch = desktop;
        QString kidError;
        if (!DesktopSettings::parse(k.desktopOverrides, scratch, &kidError))
            return fail(error, QStringLiteral("kid '%1': %2").arg(k.user, kidError));
    }

    TimeSettings time;
    if (!TimeSettings::parse(root.value("time").toObject(), time, error)) return false;
    for (const auto &k : kids) {
        TimeSettings scratch = time;
        QString kidError;
        if (!TimeSettings::parse(k.timeOverrides, scratch, &kidError))
            return fail(error, QStringLiteral("kid '%1': %2").arg(k.user, kidError));
    }

    m_root = root;
    m_browser = browser;
    m_desktop = desktop;
    m_time = time;
    m_kids = kids;
    m_workshop = workshop;
    m_videos = videos;
    m_models = &models;
    return true;
}

const Kid *Settings::kid(const QString &user) const {
    for (const auto &k : m_kids)
        if (k.user == user) return &k;
    return nullptr;
}

WorkshopSettings Settings::workshopFor(const QString &user) const {
    WorkshopSettings out = m_workshop;
    if (const auto *k = kid(user)) parseWorkshop(k->workshopOverrides, *m_models, out, nullptr);
    return out;
}

BrowserSettings Settings::browserFor(const QString &user) const {
    BrowserSettings out = m_browser;
    if (const auto *k = kid(user)) BrowserSettings::parse(k->browserOverrides, out, nullptr);
    return out;
}

TimeSettings Settings::timeFor(const QString &user) const {
    TimeSettings out = m_time;
    if (const auto *k = kid(user)) TimeSettings::parse(k->timeOverrides, out, nullptr);
    return out;
}

DesktopSettings Settings::desktopFor(const QString &user) const {
    DesktopSettings out = m_desktop;
    if (const auto *k = kid(user)) DesktopSettings::parse(k->desktopOverrides, out, nullptr);
    return out;
}

bool DesktopSettings::parse(const QJsonObject &o, DesktopSettings &result, QString *error) {
    DesktopSettings out = result;
    if (o.contains("terminal")) {
        // Only a real true or false: a typo mustn't quietly hand out a terminal.
        if (!o.value("terminal").isBool()) {
            if (error) *error = QStringLiteral("desktop.terminal must be true or false");
            return false;
        }
        out.terminal = o.value("terminal").toBool();
    }
    if (o.contains("games")) {
        static const QRegularExpression id(QStringLiteral("\\A[a-z0-9-]{1,40}\\z"));
        const auto v = o.value("games");
        if (!v.isArray()) {
            if (error) *error = QStringLiteral("desktop.games must be a list of game names");
            return false;
        }
        QStringList games;
        for (const auto &g : v.toArray()) {
            if (!g.isString() || !id.match(g.toString()).hasMatch()) {
                if (error) *error = QStringLiteral("desktop.games must be a list of game names like gcompris");
                return false;
            }
            games << g.toString();
        }
        out.games = games;
        out.gamesSet = true;
    }
    result = out;
    return true;
}

QList<Video> Settings::videosFor(const QString &user) const {
    QList<Video> out;
    for (const auto &v : m_videos)
        if (v.kids.contains(QStringLiteral("*")) || v.kids.contains(user)) out << v;
    return out;
}
