#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// The models a parent may choose for Workshop, and what each one costs.
// The catalog is data (data/models.json) so a new model is a data change,
// and the spending cap always has a price to work with.
struct ModelInfo {
    QString id;
    QString label;
    bool selectable = false;
    double input = 0, output = 0, cacheRead = 0, cacheWrite = 0; // USD per million tokens
    QStringList efforts;
    QString defaultEffort;
    bool fallbacks = false; // whether the server-side refusal fallback may be sent
};

class ModelCatalog {
public:
    bool load(const QString &path, QString *error = nullptr);
    bool loadJson(const QJsonObject &root, QString *error = nullptr);

    const ModelInfo *find(const QString &id) const;
    QList<ModelInfo> selectable() const;
    QString defaultModel() const { return m_default; }

    // The cost of one usage object from the Messages API, in USD. A response
    // that went through a refusal fallback lists each attempt in
    // usage.iterations with its own model, so each attempt is priced at the
    // model that ran it. A model the catalog doesn't know is priced at the
    // most expensive known rates, so an unknown model can't slip past the cap.
    double cost(const QJsonObject &usage, const QString &responseModel) const;

private:
    double costOf(const QJsonObject &usage, const ModelInfo &model) const;
    ModelInfo mostExpensive() const;

    QHash<QString, ModelInfo> m_models;
    QStringList m_order;
    QString m_default;
};
