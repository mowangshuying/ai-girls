#include "ChatClient.h"

#include "behaviour/ChatParse.h"

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

ChatClient::ChatClient(QObject *parent)
    : QObject(parent), manager_(new QNetworkAccessManager(this)), idleTimer_(new QTimer(this))
{
  // The idle timer is a one-shot watchdog with no relationship to the round-trip
  // length: it is (re)started on every chunk that carries bytes, so it only fires when
  // the connection has gone quiet.  That replaces the old whole-transfer timeout, which
  // would cut off a legitimately slow stream.
  idleTimer_->setSingleShot(true);
  connect(idleTimer_, &QTimer::timeout, this, &ChatClient::onIdleTimeout);
}

void ChatClient::send(const QString &baseUrl, const QString &key, const QByteArray &body, int idleTimeoutMs)
{
  // Guard against being called with nothing configured.  §13 of the design doc
  // is absolute: no model address means no request leaves the process.  The
  // page checks this first, so reaching here means the caller forgot.
  //
  // These guards emit synchronously.  That is safe because the page connects its
  // handlers before it calls send(), and every accepted send resets the shared state
  // below - a guard path never touches that state, so there is no half-initialised
  // stream for a late signal to confuse.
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

  // Streaming is a transport concern, so the flag is injected here rather than in the
  // pure body builder (buildChatBody), mirroring lite-harness QOpenAi::startRequest.
  QJsonDocument req = QJsonDocument::fromJson(body);
  QJsonObject obj = req.object();
  obj.insert(QStringLiteral("stream"), true);
  const QByteArray streamBody = QJsonDocument(obj).toJson(QJsonDocument::Compact);

  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setRawHeader("Authorization", QByteArray("Bearer ") + key.toUtf8());
  // Force HTTP/1.1. Qt's HTTP/2 stack reports GOAWAY / RST_STREAM / stalled streams
  // as a bare "Unknown error" -- and in streaming mode that is worse than in the old
  // one-shot request: an h2 teardown arrives *after* deltas have already been painted,
  // mid-sentence, with no actionable text. A single POST gains nothing from h2
  // multiplexing, and HTTP/1.1 maps its failures to specific, actionable strings.
  // (This is not inherited from the reference; the reference predates the flag. Kept
  // deliberately per 693e0b3.)
  request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
  // No setTransferTimeout: liveness is enforced by idleTimer_, restarted per chunk.

  QNetworkReply *reply = manager_->post(request, streamBody);
  active_ = reply;
  splitter_.reset();
  partial_.clear();
  done_ = false;
  idleMs_ = idleTimeoutMs > 0 ? idleTimeoutMs : 60000;
  idleTimer_->start(idleMs_);

  connect(reply, &QNetworkReply::readyRead, this, &ChatClient::onReadyRead);
  connect(reply, &QNetworkReply::finished, this, &ChatClient::onStreamFinished);
}

void ChatClient::onReadyRead()
{
  if (done_ || !active_)
  {
    return;
  }

  const QByteArray incoming = active_->readAll();
  if (incoming.isEmpty())
  {
    return; // a zero-byte readyRead is not liveness; do not reset the watchdog
  }
  idleTimer_->start(idleMs_); // any bytes mean the stream is still alive

  splitter_.append(incoming);
  QByteArray frame;
  while (splitter_.nextFrame(&frame))
  {
    handleFrame(frame);
    if (done_)
    {
      return; // [DONE] / protocol error mid-batch stops further processing
    }
  }
}

void ChatClient::handleFrame(const QByteArray &frame)
{
  const sse::Event ev = sse::parseFrame(frame);
  switch (ev.kind)
  {
  case sse::Event::Kind::None:
    break; // event:/id:/comment, usage tail, role-only frame
  case sse::Event::Kind::Delta:
    partial_ += ev.delta;
    emit textDelta(ev.delta);
    break;
  case sse::Event::Kind::Finish:
    // A terminal frame may still fold in a last content token; emit it first, then
    // close.  finish_reason itself is only worth a log line.
    if (!ev.delta.isEmpty())
    {
      partial_ += ev.delta;
      emit textDelta(ev.delta);
    }
    qInfo().noquote() << QStringLiteral("对话流收到 finish_reason：%1").arg(ev.finishReason);
    finishOk();
    break;
  case sse::Event::Kind::Done:
    finishOk();
    break;
  case sse::Event::Kind::ProtocolError:
    done_ = true;
    idleTimer_->stop();
    qWarning().noquote() << QStringLiteral("对话流协议错误：") << ev.error;
    cleanupReply();
    emit replyFailed(ev.error);
    break;
  }
}

void ChatClient::onStreamFinished()
{
  if (done_)
  {
    // Already resolved via [DONE], a protocol error, an idle timeout or an abort.
    return;
  }
  if (!active_)
  {
    return;
  }
  idleTimer_->stop();

  QNetworkReply *reply = active_;
  const QNetworkReply::NetworkError err = reply->error();

  // 1) Cancelled.  We disconnect before aborting on every cancel path, so this is
  //    defensive; it must stay silent, never surface a spurious failure.
  if (err == QNetworkReply::OperationCanceledError)
  {
    done_ = true;
    cleanupReply();
    return;
  }

  // 2) An HTTP status that is not 2xx.  The body of a failed request is not SSE but
  //    the gateway's own error JSON, so merge all three byte sources (splitter tail +
  //    unread body) and decode.  readAll() MUST happen before cleanupReply()/
  //    deleteLater(), otherwise the detail is gone.
  const QVariant statusVar = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
  const int status = statusVar.isValid() ? statusVar.toInt() : 0;
  if (status != 0 && (status < 200 || status > 299))
  {
    const QString detail =
        chatparse::streamErrorBody(splitter_.pending(), splitter_.leftover(), reply->readAll());
    const QString reason = QStringLiteral("HTTP %1 错误: %2").arg(status).arg(detail);
    done_ = true;
    qWarning().noquote() << QStringLiteral("对话请求失败：") << reason;
    cleanupReply();
    emit replyFailed(reason);
    return;
  }

  // 3) A transport-level failure with no usable status (connection refused, DNS, the
  //    peer closing mid-stream).  errorString() is Qt's own text and never leaks the
  //    request or the key.
  if (err != QNetworkReply::NoError)
  {
    const QString reason = reply->errorString();
    done_ = true;
    qWarning().noquote() << QStringLiteral("对话请求失败：%1").arg(reason);
    cleanupReply();
    emit replyFailed(reason);
    return;
  }

  // 4) A clean end without ever seeing [DONE] (server closed the stream).  Treat the
  //    accumulated text as the final reply - the same outcome finishOk() produces.
  //    The tail has to be harvested first: nextFrame() only yields events the server
  //    sealed with a blank line, so a last frame that rode in without one -- and
  //    therefore the last words, and possibly the {{walk:…}} block at the end of the
  //    sentence -- used to be dropped while the turn still reported success. The
  //    voice client got this fix; the text one was the path that shipped the bug.
  drainTail();
  finishOk();
}

void ChatClient::drainTail()
{
  QByteArray frame;
  while (splitter_.flush(&frame))
  {
    handleFrame(frame);
    if (done_)
    {
      return; // [DONE] or a protocol error inside the tail already closed the stream
    }
  }
}

void ChatClient::onIdleTimeout()
{
  if (done_)
  {
    return;
  }

  done_ = true;
  const QString reason = QStringLiteral("服务器无响应（连续 %1 ms 未收到数据）。").arg(idleMs_);
  qWarning().noquote() << QStringLiteral("对话请求超时：") << reason;
  cleanupReply(); // disconnects + aborts, so onStreamFinished will not also fire
  emit replyFailed(reason);
}

void ChatClient::finishOk()
{
  done_ = true;
  idleTimer_->stop();
  const QString full = partial_;
  qInfo().noquote() << QStringLiteral("对话流完成（%1 字符）").arg(full.size());
  cleanupReply();
  emit streamFinished(full);
  // Cleared only on a normal finish.  An abort must NOT reach here, so partial_ survives
  // a user stop for the page's partialText(); the next send() resets it regardless.
  partial_.clear();
}

void ChatClient::abort()
{
  if (done_ && !active_)
  {
    return;
  }
  done_ = true;
  idleTimer_->stop();
  if (!active_)
  {
    return;
  }
  // Disconnect BOTH readyRead and finished before aborting.  The old code only detached
  // finished(), which left a final queued chunk able to fire a textDelta() into a bubble
  // the page has already finalised - exactly the bug the streaming rewrite must not
  // reintroduce.
  cleanupReply();
  // partial_ is deliberately preserved: the page reads partialText() to turn the partial
  // text into a final bubble.  It is reset by the next send().
}

void ChatClient::cleanupReply()
{
  if (!active_)
  {
    return;
  }
  QNetworkReply *reply = active_;
  active_ = nullptr;
  reply->disconnect(this);
  reply->abort();
  reply->deleteLater();
}
