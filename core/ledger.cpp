#include "ledger.h"

#include <QDebug>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

Ledger::Ledger(QString path) : m_path(std::move(path)) {
    loadFile();
}

void Ledger::loadFile() {
    if (m_path.isEmpty()) return;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) return; // first run
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        qWarning().noquote() << "kidsd: ledger" << m_path << "is unreadable; today's spending starts again from $0";
        return;
    }
    const auto o = doc.object();
    m_day = QDate::fromString(o.value("day").toString(), Qt::ISODate);
    const auto spent = o.value("spent").toObject();
    for (auto it = spent.begin(); it != spent.end(); ++it) m_spent.insert(it.key(), it.value().toDouble());
}

void Ledger::rollOver(const QDate &today) {
    // Only a later day starts a fresh count. If the clock steps backwards
    // (a wrong clock at boot corrected by NTP), keep counting against the
    // stored day rather than giving the kids a free budget.
    if (!m_day.isValid() || today > m_day) {
        m_day = today;
        m_spent.clear();
    }
}

double Ledger::spentToday(const QString &user, const QDate &today) {
    rollOver(today);
    return m_spent.value(user, 0.0);
}

void Ledger::add(const QString &user, double usd, const QDate &today) {
    rollOver(today);
    m_spent[user] += usd;
    if (!save()) qWarning().noquote() << "kidsd: could not save the ledger" << m_path << "- spending may reset on restart";
}

bool Ledger::save() const {
    if (m_path.isEmpty()) return true;
    QJsonObject spent;
    for (auto it = m_spent.begin(); it != m_spent.end(); ++it) spent.insert(it.key(), it.value());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject{{"day", m_day.toString(Qt::ISODate)}, {"spent", spent}}).toJson());
    return file.commit();
}
