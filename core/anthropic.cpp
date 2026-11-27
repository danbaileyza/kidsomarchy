#include "anthropic.h"

#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

AnthropicClient::AnthropicClient(QString apiKey, QString baseUrl, QObject *parent)
    : QObject(parent), m_key(std::move(apiKey)), m_base(std::move(baseUrl)) {}

void AnthropicClient::createMessage(const QJsonObject &body, const QStringList &betas, Callback done) {
    QNetworkRequest request(QUrl(m_base + QStringLiteral("/v1/messages")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("x-api-key", m_key.toUtf8());
    request.setRawHeader("anthropic-version", apiVersion);
    if (!betas.isEmpty()) request.setRawHeader("anthropic-beta", betas.join(',').toUtf8());
    // Non-streaming requests with max_tokens 16000 can take minutes.
    request.setTransferTimeout(10 * 60 * 1000);

    auto *reply = m_net.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)] {
        reply->deleteLater();
        Reply r;
        r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(bytes, &parse);
        r.body = doc.object();
        if (r.status == 0 || (r.status >= 200 && r.status < 300 && reply->error() != QNetworkReply::NoError)) {
            // No response at all, or a 2xx cut off partway (a reset mid-body).
            r.error = reply->errorString();
        } else if (r.status >= 200 && r.status < 300 && (parse.error != QJsonParseError::NoError || !doc.isObject())) {
            r.error = QStringLiteral("HTTP %1 with a body that isn't a JSON object").arg(r.status);
        } else if (r.status < 200 || r.status >= 300) {
            const auto message = r.body.value("error").toObject().value("message").toString();
            r.error = QStringLiteral("HTTP %1: %2").arg(r.status).arg(message.isEmpty() ? QString::fromUtf8(bytes.left(200)) : message);
        }
        done(r);
    });
}
