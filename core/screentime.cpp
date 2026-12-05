#include "screentime.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QJsonParseError>
#include <QSet>

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>

#include <limits>

int TimeSettings::minutesFor(const QDate &day) const {
    const bool weekend = day.dayOfWeek() >= 6;
    return weekend && weekendMinutes >= 0 ? weekendMinutes : dailyMinutes;
}

bool TimeSettings::parse(const QJsonObject &o, TimeSettings &result, QString *error) {
    TimeSettings out = result;
    auto minutes = [&](const char *key, int *target) {
        if (!o.contains(key)) return true;
        const auto v = o.value(key);
        // Whole minutes, up to a day. A typo must not quietly lift the limit.
        if (!v.isDouble() || v.toDouble() != double(v.toInt()) || v.toInt() < 0 || v.toInt() > 24 * 60) {
            if (error) *error = QStringLiteral("time.%1 must be a whole number of minutes from 0 to 1440").arg(QLatin1String(key));
            return false;
        }
        *target = v.toInt();
        return true;
    };
    if (o.value("weekend_minutes") == QJsonValue(-1)) out.weekendMinutes = -1; // back to the daily allowance
    else if (!minutes("weekend_minutes", &out.weekendMinutes)) return false;
    if (!minutes("daily_minutes", &out.dailyMinutes)) return false;
    result = out;
    return true;
}

TimeLedger::TimeLedger(QString path) : m_path(std::move(path)) {}

bool TimeLedger::load(const QDate &today, QString *error) {
    auto fail = [error](const QString &why) {
        if (error) *error = why;
        return false;
    };
    QHash<QString, qint64> used;
    QHash<QString, int> bonus;
    QHash<QString, QDateTime> sentHome;
    QFile file(m_path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("can't read %1").arg(m_path));
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
        if (parse.error != QJsonParseError::NoError || !doc.isObject())
            return fail(QStringLiteral("%1 is damaged (%2)").arg(m_path, parse.errorString()));
        const auto root = doc.object();
        const auto day = QDate::fromString(root.value("day").toString(), Qt::ISODate);
        if (!day.isValid()) return fail(QStringLiteral("%1 has no valid day").arg(m_path));
        // Another day's use counts for nothing today.
        if (day == today) {
            const auto kids = root.value("kids").toObject();
            for (auto it = kids.begin(); it != kids.end(); ++it) {
                const auto k = it.value().toObject();
                used.insert(it.key(), qMax<qint64>(0, qint64(k.value("seconds").toDouble())));
                bonus.insert(it.key(), qMax(0, k.value("bonus_minutes").toInt()));
                const auto sent = k.value("sent_home");
                if (sent.isString())
                    sentHome.insert(it.key(), QDateTime::fromString(sent.toString(), Qt::ISODateWithMs));
                else if (sent.toBool())
                    sentHome.insert(it.key(), QDateTime());
            }
        }
    }
    m_day = today;
    m_used = used;
    m_bonus = bonus;
    m_sentHome = sentHome;
    return true;
}

bool TimeLedger::update(const std::function<void()> &change, const QDate &today, QString *error) {
    // An exclusive lock on a file beside the ledger, held from reading to
    // replacing it. Readers (Kids Home) don't need it: the replace is atomic.
    // Root's alone: on Linux anyone who can open a file can flock it, and a
    // kid holding this lock would stop the counting. An older install used
    // "usage.json.lock", made 0644, and a kid may still hold it open and
    // locked; so this is a new name, made 0600 by root in a folder only root
    // can write to, and never replaced (replacing races with the other
    // writer). The old file is removed; locks on it count for nothing.
    ::unlink((m_path + ".lock").toLocal8Bit().constData());
    const auto lockPath = (m_path + ".root-lock").toLocal8Bit();
    const int fd = ::open(lockPath.constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) {
        if (error) *error = QStringLiteral("can't lock %1 (try sudo)").arg(m_path);
        return false;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_mode & 07777) != 0600 || st.st_uid != ::geteuid()) {
        ::close(fd);
        if (error)
            *error = QStringLiteral("%1.root-lock isn't a 0600 file of this account's; remove it").arg(m_path);
        return false;
    }
    // Never wait forever: whoever holds it only reads and writes a small file.
    bool locked = false;
    for (int i = 0; i < 100 && !locked; ++i) {
        locked = ::flock(fd, LOCK_EX | LOCK_NB) == 0;
        if (!locked) {
            if (errno != EWOULDBLOCK && errno != EINTR) break;
            ::usleep(100 * 1000);
        }
    }
    if (!locked) {
        ::close(fd);
        if (error) *error = QStringLiteral("%1 is busy: something else is holding its lock").arg(m_path);
        return false;
    }
    bool ok = load(today, error);
    if (ok) {
        change();
        ok = save();
        if (!ok && error) *error = QStringLiteral("can't write %1 (try sudo)").arg(m_path);
    }
    ::flock(fd, LOCK_UN);
    ::close(fd);
    return ok;
}

bool TimeLedger::save() const {
    QJsonObject kids;
    QSet<QString> users;
    for (auto it = m_used.cbegin(); it != m_used.cend(); ++it) users.insert(it.key());
    for (auto it = m_bonus.cbegin(); it != m_bonus.cend(); ++it) users.insert(it.key());
    for (auto it = m_sentHome.cbegin(); it != m_sentHome.cend(); ++it) users.insert(it.key());
    for (const auto &user : users) {
        QJsonObject k{{"seconds", double(m_used.value(user))}, {"bonus_minutes", m_bonus.value(user)}};
        if (m_sentHome.contains(user)) {
            const auto at = m_sentHome.value(user);
            k.insert("sent_home", at.isValid() ? QJsonValue(at.toUTC().toString(Qt::ISODateWithMs)) : QJsonValue(true));
        }
        kids.insert(user, k);
    }
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    // Kids Home shows the time left, so everyone may read it; nothing secret.
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    file.write(QJsonDocument(QJsonObject{{"day", m_day.toString(Qt::ISODate)}, {"kids", kids}}).toJson());
    return file.commit();
}

qint64 TimeLedger::remainingSeconds(const QString &user, int limitMinutes) const {
    if (limitMinutes <= 0) return std::numeric_limits<qint64>::max();
    return qint64(limitMinutes + bonusMinutes(user)) * 60 - usedSeconds(user);
}

void Timekeeper::tick(const QDateTime &now, const QList<KidSession> &sessions, const QHash<QString, int> &limits) {
    qint64 elapsed = m_last.isValid() ? m_last.secsTo(now) : 0;
    if (elapsed < 0 || elapsed > maxTickSeconds) elapsed = 0;
    m_last = now;

    for (auto it = limits.cbegin(); it != limits.cend(); ++it) {
        const auto &user = it.key();
        const int limit = it.value();
        bool onScreen = false, loggedIn = false;
        for (const auto &s : sessions) {
            if (s.user != user || !s.local) continue;
            loggedIn = true;
            onScreen = onScreen || s.active;
        }
        if (onScreen) m_ledger->addSeconds(user, elapsed);
        if (!loggedIn) {
            // Gone after "time's up": coming back doesn't finish the minute,
            // even after a kidstime restart (so it's in the file too).
            if (m_ledger->sentHome(user)) {
                m_timeUpAt.insert(user, QDateTime());
                m_ledger->setSentHome(user, QDateTime());
            } else {
                m_timeUpAt.remove(user);
            }
            m_lastRemaining.remove(user);
            continue;
        }
        if (limit <= 0) continue;

        const qint64 remaining = m_ledger->remainingSeconds(user, limit);
        const qint64 before = m_lastRemaining.value(user, std::numeric_limits<qint64>::max());
        m_lastRemaining.insert(user, remaining);

        if (remaining > 0) {
            m_timeUpAt.remove(user); // extra time was added
            m_ledger->clearSentHome(user);
            // Warn when passing 10, 5 and 1 minute left, saying how long is
            // really left (a kid logging in with 3 minutes hears "3").
            for (const int minutes : {10, 5, 1}) {
                if (before > minutes * 60 && remaining <= minutes * 60) {
                    const qint64 left = (remaining + 59) / 60;
                    m_actions.notify(user,
                                     left == 1 ? QStringLiteral("1 minute left") : QStringLiteral("%1 minutes left").arg(left),
                                     QStringLiteral("Time to finish what you're doing and save it."));
                    break;
                }
            }
            continue;
        }
        if (m_ledger->sentHome(user)) {
            // Already told today. This session gets the rest of its minute
            // (after a kidstime restart too); a new one (logged in again)
            // goes at once. After a logout, anyone still or again here is
            // logged out at every check.
            const auto since = m_timeUpAt.contains(user) ? m_timeUpAt.value(user) : m_ledger->sentHomeAt(user);
            if (since.isValid() && since > now) {
                // The clock stepped back: the minute starts again from now,
                // rather than ending at once or never.
                m_timeUpAt.insert(user, now);
                m_ledger->setSentHome(user, now);
                continue;
            }
            if (!since.isValid() || since.secsTo(now) >= graceSeconds) {
                m_actions.logOut(user);
                m_timeUpAt.insert(user, QDateTime());
                m_ledger->setSentHome(user, QDateTime());
            }
            continue;
        }
        // Noted as soon as "time's up" is said: logging out during the minute
        // and back in again must not start another one.
        m_timeUpAt.insert(user, now);
        m_ledger->setSentHome(user, now);
        m_actions.notify(user, QStringLiteral("Time's up for today!"),
                         QStringLiteral("You'll be logged out in a minute. See you tomorrow!"));
    }
}
