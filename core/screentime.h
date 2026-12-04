#pragma once

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <functional>

// Screen time: how long each kid may be logged in each day, and how long
// they have been. Kept by kidstime, a small root service, because only root
// may log someone out.

// A day's allowance. 0 minutes means no limit.
struct TimeSettings {
    int dailyMinutes = 0;
    int weekendMinutes = -1; // -1: the same as dailyMinutes; 0: no limit at weekends

    int minutesFor(const QDate &day) const;

    // Applies the keys in `o` over `result`; a rejected value leaves it as it was.
    static bool parse(const QJsonObject &o, TimeSettings &result, QString *error);
};

// Today's use per kid, in one small file that everyone may read (Kids Home
// shows the time left) and only root may write. A new calendar day starts at
// zero. Reads and writes are short and whole, so kidsctl adding time and
// kidstime counting it don't trample each other for long; both reload before
// changing anything.
class TimeLedger {
public:
    explicit TimeLedger(QString path);

    // Reads today's use. A damaged or unreadable file is an error and leaves
    // what was loaded before untouched: it must never quietly become a fresh
    // day with a full allowance.
    bool load(const QDate &today = QDate::currentDate(), QString *error = nullptr);
    bool save() const;

    // Load, change, save, holding a lock on the file the whole time, so
    // kidstime counting and kidsctl adding extra time can't undo each other.
    // `change` runs only if the load worked; nothing is saved otherwise.
    bool update(const std::function<void()> &change, const QDate &today = QDate::currentDate(),
                QString *error = nullptr);

    qint64 usedSeconds(const QString &user) const { return m_used.value(user); }
    int bonusMinutes(const QString &user) const { return m_bonus.value(user); }
    void addSeconds(const QString &user, qint64 seconds) { m_used[user] += seconds; }
    void addBonus(const QString &user, int minutes) { m_bonus[user] += minutes; }
    // Logged out today because time ran out. Kept in the file, so logging in
    // again (or kidstime restarting) doesn't start a fresh minute's grace.
    bool sentHome(const QString &user) const { return m_sentHome.contains(user); }
    void setSentHome(const QString &user, bool sent) {
        if (sent) m_sentHome.insert(user);
        else m_sentHome.remove(user);
    }
    QDate day() const { return m_day; }

    // Seconds left today: the allowance plus extra time, less what's used.
    // Negative or zero means time's up. Without a limit, a very large number.
    qint64 remainingSeconds(const QString &user, int limitMinutes) const;

private:
    QString m_path;
    QDate m_day;
    QHash<QString, qint64> m_used;
    QHash<QString, int> m_bonus;
    QSet<QString> m_sentHome;
};

// One of a kid's sessions, as logind reports it.
struct KidSession {
    QString id;
    QString user;
    bool active = false; // on screen now (the foreground console)
    bool local = false;  // on this computer's seat, not over the network
};

// The decisions, kept apart from logind and the clock so they can be tested.
// Each tick counts the time since the last one for every kid with a session
// on screen, warns as the end comes near, and logs a kid out a minute after
// "time's up". A kid who logs in again after that is logged out at once.
class Timekeeper {
public:
    struct Actions {
        std::function<void(const QString &user, const QString &title, const QString &body)> notify;
        std::function<void(const QString &user)> logOut;
    };

    static constexpr int graceSeconds = 60;
    static constexpr qint64 maxTickSeconds = 90; // a longer gap (sleep, a stall) isn't counted

    Timekeeper(TimeLedger *ledger, Actions actions) : m_ledger(ledger), m_actions(std::move(actions)) {}

    // `limits`: each kid's allowance today in minutes (0: no limit). Kids not
    // in it are left alone.
    void tick(const QDateTime &now, const QList<KidSession> &sessions, const QHash<QString, int> &limits);

private:
    TimeLedger *m_ledger;
    Actions m_actions;
    QDateTime m_last;
    QHash<QString, qint64> m_lastRemaining;  // to warn once per threshold
    QHash<QString, QDateTime> m_timeUpAt;    // when "time's up" was said
};
