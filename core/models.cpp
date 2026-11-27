#include "models.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

bool ModelCatalog::load(const QString &path, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot read %1").arg(path);
        return false;
    }
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (!doc.isObject()) {
        if (error) *error = QStringLiteral("%1: %2").arg(path, parse.errorString());
        return false;
    }
    return loadJson(doc.object(), error);
}

bool ModelCatalog::loadJson(const QJsonObject &root, QString *error) {
    m_models.clear();
    m_order.clear();
    for (const auto &value : root.value("models").toArray()) {
        const auto o = value.toObject();
        ModelInfo m;
        m.id = o.value("id").toString();
        if (m.id.isEmpty()) continue;
        m.label = o.value("label").toString(m.id);
        m.selectable = o.value("selectable").toBool(false);
        m.input = o.value("input").toDouble();
        m.output = o.value("output").toDouble();
        m.cacheRead = o.value("cache_read").toDouble(m.input);
        m.cacheWrite = o.value("cache_write").toDouble(m.input * 1.25);
        for (const auto &e : o.value("efforts").toArray()) m.efforts << e.toString();
        m.defaultEffort = o.value("default_effort").toString();
        m.fallbacks = o.value("fallbacks").toBool(false);
        if (m.input < 0 || m.output < 0 || m.cacheRead < 0 || m.cacheWrite < 0) {
            if (error) *error = QStringLiteral("model '%1' has a negative price").arg(m.id);
            return false;
        }
        m_models.insert(m.id, m);
        m_order << m.id;
    }
    m_default = root.value("default").toString();
    const auto *def = find(m_default);
    if (!def || !def->selectable) {
        if (error) *error = QStringLiteral("default model '%1' is not a selectable model").arg(m_default);
        return false;
    }
    return true;
}

const ModelInfo *ModelCatalog::find(const QString &id) const {
    const auto it = m_models.constFind(id);
    return it == m_models.constEnd() ? nullptr : &it.value();
}

QList<ModelInfo> ModelCatalog::selectable() const {
    QList<ModelInfo> out;
    for (const auto &id : m_order)
        if (m_models.value(id).selectable) out << m_models.value(id);
    return out;
}

ModelInfo ModelCatalog::mostExpensive() const {
    ModelInfo worst;
    worst.id = QStringLiteral("unknown");
    for (const auto &m : m_models) {
        worst.input = qMax(worst.input, m.input);
        worst.output = qMax(worst.output, m.output);
        worst.cacheRead = qMax(worst.cacheRead, m.cacheRead);
        worst.cacheWrite = qMax(worst.cacheWrite, m.cacheWrite);
    }
    return worst;
}

double ModelCatalog::costOf(const QJsonObject &usage, const ModelInfo &m) const {
    const double perToken = 1.0 / 1'000'000.0;
    return perToken * (usage.value("input_tokens").toDouble() * m.input
                       + usage.value("output_tokens").toDouble() * m.output
                       + usage.value("cache_read_input_tokens").toDouble() * m.cacheRead
                       + usage.value("cache_creation_input_tokens").toDouble() * m.cacheWrite);
}

double ModelCatalog::cost(const QJsonObject &usage, const QString &responseModel) const {
    auto priced = [this](const QString &id) {
        const auto *m = find(id);
        return m ? *m : mostExpensive();
    };
    const auto iterations = usage.value("iterations").toArray();
    if (iterations.isEmpty())
        return costOf(usage, priced(responseModel));
    double total = 0;
    for (const auto &value : iterations) {
        const auto it = value.toObject();
        total += costOf(it, priced(it.value("model").toString(responseModel)));
    }
    // If the iterations don't look the way we expect, the top-level usage
    // still counts: charge whichever is larger, never zero by accident.
    return qMax(total, costOf(usage, priced(responseModel)));
}
