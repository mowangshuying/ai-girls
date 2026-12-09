#include "ChatClient.h"

#include "behaviour/ChatParse.h"

#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

ChatClient::ChatClient(QObject *parent) : QObject(parent), manager_(new QNetworkAccessManager(this))
{
}

void ChatClient::send(const QString &baseUrl, const QString &key, const QByteArray &body, int timeoutMs)
{
  // Guard against being called with nothing configured.  §13 of the design doc
  // is absolute: no model address means no request leaves the process.  The
  // page checks this first, so reaching here means the caller forgot.
  if (baseUrl.trimmed().isEmpty())
  {
    qWarning() << QStringLiteral("对话请求被拒绝：未配置模型地址，未发起任何网络请求");
    emit replyFailed(QStringLiteral("未配置模型地址"));
    return;
  }
  if (active_)
  {
    // One request at a time; the page keeps its own busy flag, so this only
    // happens on a programming error and must not corrupt the in-flight reply.
    qWarning() << QStringLiteral("对话请求被拒绝：已有一个请求在途");
    emit replyFailed(QStringLiteral("请求进行中"));
    return;
  }

  // The configured value is a base (…/v1), so normalise the separator before
  // appending the one path this application is allowed to reach.
  QString base = baseUrl.trimmed();
  while (base.endsWith(QLatin1Char('/')))
  {
    base.chop(1);
  }

  const QUrl url(base + QStringLiteral("/chat/completions"));
  if (!url.isValid())
  {
    qWarning() << QStringLiteral("对话请求被拒绝：模型地址无法解析为 URL");
    emit replyFailed(QStringLiteral("模型地址无效"));
    return;
  }

  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setRawHeader("Authorization", QByteArray("Bearer ") + key.toUtf8());
  // Force HTTP/1.1. Qt's HTTP/2 stack reports GOAWAY / RST_STREAM / stalled
  // streams as a bare "Unknown error" -- exactly the intermittent failure seen
  // in the wild on this endpoint, while the same request over a fresh h2
  // session succeeds. A single non-streaming POST gains nothing from
  // multiplexing, and HTTP/1.1 maps its failures to specific, actionable
  // error strings instead.
  request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
  if (timeoutMs > 0)
  {
    request.setTransferTimeout(timeoutMs);
  }

  QNetworkReply *reply = manager_->post(request, body);
  active_ = reply;

  // finished() fires for success, HTTP errors and aborts alike, so exactly one
  // of the two signals leaves this connection for every accepted request.
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    if (active_ == reply)
    {
      active_ = nullptr;
    }

    const QByteArray payload = reply->readAll();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (reply->error() != QNetworkReply::NoError)
    {
      // Transport-level failure (timeout, DNS, refused connection, cancelled).
      // errorString() is Qt's own text and never contains the request or the key.
      const QString reason = reply->errorString();
      qWarning().noquote() << QStringLiteral("对话请求失败：%1").arg(reason);
      emit replyFailed(reason);
      reply->deleteLater();
      return;
    }

    const chatparse::ParseResult parsed = chatparse::parseCompletion(status, payload);
    if (!parsed.ok)
    {
      qWarning().noquote() << QStringLiteral("对话请求失败：") << parsed.error;
      emit replyFailed(parsed.error);
      reply->deleteLater();
      return;
    }

    qInfo().noquote() << QStringLiteral("对话请求完成（%1 字符）").arg(parsed.content.size());
    emit replyOk(parsed.content);
    reply->deleteLater();
  });
}

void ChatClient::abort()
{
  if (!active_)
  {
    return;
  }
  QNetworkReply *reply = active_;
  active_ = nullptr;
  // Detaching the handler is what makes "stop" a caller-owned outcome: the page
  // already knows it asked to stop and prints its own one-liner, so an extra
  // replyFailed("Operation canceled") on top of that would only be noise.
  disconnect(reply, &QNetworkReply::finished, this, nullptr);
  reply->abort();
  reply->deleteLater();
}
