#pragma once

#include <QDate>
#include <QHash>
#include <QString>

// How much each kid's Workshop has spent today, kept by the daemon in its own
// state directory so no kid can reset it. A day is the local calendar day.
class Ledger {
public:
    explicit Ledger(QString path = {});

    double spentToday(const QString &user, const QDate &today = QDate::currentDate());
    void add(const QString &user, double usd, const QDate &today = QDate::currentDate());

    // Saves are atomic (write beside, then rename), so a crash mid-write
    // leaves yesterday's file rather than an empty one that would reset spend.
    bool save() const;

private:
    void rollOver(const QDate &today);
    void loadFile();

    QString m_path;
    QDate m_day;
    QHash<QString, double> m_spent;
};
