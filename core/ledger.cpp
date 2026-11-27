#include "ledger.h"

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
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto o = QJsonDocument::fromJson(file.readAll()).object();
    m_day = QDate::fromString(o.value("day").toString(), Qt::ISODate);
    const auto spent = o.value("spent").toObject();
    for (auto it = spent.begin(); it != spent.end(); ++it) m_spent.insert(it.key(), it.value().toDouble());
}

void Ledger::rollOver(const QDate &today) {
    if (m_day != today) {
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
    save();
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
