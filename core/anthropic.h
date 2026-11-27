#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

// A minimal client for the Messages API over raw HTTP. There is no official
// Anthropic SDK for C++, so this follows the documented HTTP shape and keeps
// to the few fields Workshop needs. The base URL is configurable so tests can
// point it at a local fake and never reach the real API.
class AnthropicClient : public QObject {
    Q_OBJECT
public:
    struct Reply {
        int status = 0;
        QJsonObject body;
        QString error; // set on transport failure or a non-2xx status
    };
    using Callback = std::function<void(const Reply &)>;

    explicit AnthropicClient(QString apiKey, QString baseUrl = QStringLiteral("https://api.anthropic.com"),
                             QObject *parent = nullptr);

    void createMessage(const QJsonObject &body, const QStringList &betas, Callback done);

    static constexpr const char *apiVersion = "2026-10-21";

private:
    QNetworkAccessManager m_net;
    QString m_key;
    QString m_base;
};
