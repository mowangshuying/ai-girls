#pragma once

// Response decoding for the chat page (docs/ai-girls-design.md §13).
//
// Pure logic on purpose: Qt6::Core only, no widget includes, so the whole
// failure surface of a model reply is testable in tests/tst_chat.cpp without a
// window, a network stack or a server.  src/ChatClient.cpp owns the transport
// and hands us (status, body) exactly as it arrived.
//
// The caller decides what to do with a failure: the page shows one line of
// status text and nothing else.  Nothing in here logs, pops a dialog or raises
// an exception, and the reason strings never contain the request or the key.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>

namespace chatparse {

// `ok` is true only when there is a non-empty assistant message to show.
// When it is false, `content` is empty and `error` holds the user-facing
// reason.  The two fields are never both populated.
struct ParseResult
{
  bool ok = false;
  QString content;
  QString error;
};

// A reply that carries no text is a failure, not an empty bubble: the user
// would read a blank message as the pet having ignored them.
inline ParseResult emptyReply()
{
  ParseResult r;
  r.error = QStringLiteral("模型返回了空内容");
  return r;
}

// Turn an OpenAI-style completion reply into a reply string or a reason.
//
// The error status is examined first, because that is where the endpoint
// reports its own problem: prefer the `error.message` the gateway sent,
// otherwise fall back to the bare status code, which is then the only
// information we have.  A failed request with an unparseable body still yields
// "HTTP <status>" - a broken body must not hide that the request failed.
inline ParseResult parseCompletion(int httpStatus, const QByteArray &body)
{
  QJsonParseError parseError{};
  const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
  const bool asObject = (parseError.error == QJsonParseError::NoError) && doc.isObject();

  if (httpStatus < 200 || httpStatus > 299)
  {
    if (asObject)
    {
      const QJsonObject err = doc.object().value(QStringLiteral("error")).toObject();
      const QString message = err.value(QStringLiteral("message")).toString().trimmed();
      if (!message.isEmpty())
      {
        ParseResult r;
        r.error = message;
        return r;
      }
    }
    ParseResult r;
    r.error = QStringLiteral("HTTP %1").arg(httpStatus);
    return r;
  }

  // 2xx from here on.
  if (parseError.error != QJsonParseError::NoError)
  {
    ParseResult r;
    r.error = QStringLiteral("响应不是合法 JSON");
    return r;
  }
  if (!asObject)
  {
    // Valid JSON that is not an object (null, array, scalar) cannot describe a
    // completion, and an empty body lands here too.
    return emptyReply();
  }

  const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
  if (choices.isEmpty() || !choices.first().isObject())
  {
    return emptyReply();
  }

  const QJsonObject message = choices.first().toObject().value(QStringLiteral("message")).toObject();
  const QJsonValue content = message.value(QStringLiteral("content"));
  if (!content.isString() || content.toString().trimmed().isEmpty())
  {
    return emptyReply();
  }

  ParseResult r;
  r.ok = true;
  r.content = content.toString();
  return r;
}

// A human-readable reason from a failed *streaming* response.
//
// When the round trip does not reach a 2xx, the body is not SSE at all: it is the
// gateway's own {"error":{"message","code"}} JSON (or, worse, an HTML proxy page).
// Some of those bytes may already have been pulled into the line splitter before the
// error was recognised, so the caller hands over all three sources and we merge them
// the way lite-harness' parseErrorDetail does: pendingFrame + '\n' + buffer + replyBody.
//
// Truncation order matters: the merged bytes are decoded in full and only then cut to
// 400 characters, so a multi-byte character straddling the cut becomes nothing rather
// than U+FFFD.  This is the deliberate correction to the reference, which cut bytes
// before decoding.
inline QString streamErrorBody(const QByteArray &pendingFrame, const QByteArray &buffer,
                               const QByteArray &replyBody)
{
  QByteArray merged = pendingFrame;
  if (!merged.isEmpty() && !buffer.isEmpty())
  {
    merged += '\n';
  }
  merged += buffer;
  if (!replyBody.isEmpty())
  {
    if (!merged.isEmpty())
    {
      merged += '\n';
    }
    merged += replyBody;
  }

  const QByteArray trimmed = merged.trimmed();
  if (trimmed.isEmpty())
  {
    return QStringLiteral("服务端未返回错误详情");
  }

  const QJsonDocument doc = QJsonDocument::fromJson(trimmed);
  if (doc.isObject())
  {
    const QJsonObject err = doc.object().value(QStringLiteral("error")).toObject();
    const QString message = err.value(QStringLiteral("message")).toString().trimmed();
    const QString code = err.value(QStringLiteral("code")).toString().trimmed();
    if (!message.isEmpty())
    {
      return code.isEmpty() ? message : message + QStringLiteral(" [") + code + QStringLiteral("]");
    }
  }

  // Not JSON, or JSON without a usable message: show the raw text, decoded whole then
  // character-truncated.
  return QString::fromUtf8(trimmed).left(400);
}

} // namespace chatparse
