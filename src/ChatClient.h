#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

// The one place in this application that talks to a server.
//
// Scope is intentionally tiny (§13 of docs/ai娘设计.md): it posts a
// /chat/completions body to the endpoint the user configured, once per call,
// and reports either the reply text or a reason.  There is no retry, no queue,
// no tool loop and no other URL - if the endpoint is not configured the caller
// never reaches this class at all.
//
// Exactly one of replyOk()/replyFailed() is emitted per accepted send, with one
// exception the caller handles itself: an aborted request emits neither, so the
// page that asked for the abort owns the "stopped" message and the busy state.
class ChatClient : public QObject
{
  Q_OBJECT

public:
  explicit ChatClient(QObject *parent = nullptr);

  // Sends one non-streaming completion request.  `baseUrl` is the configured
  // root (…/v1); the endpoint path is appended here so callers never build
  // URLs.  `body` is produced by chathistory::buildChatBody().
  //
  // Never logs the key: the request is built, posted and forgotten.
  void send(const QString &baseUrl, const QString &key, const QByteArray &body, int timeoutMs);

  // Cancels the request in flight, if any.
  void abort();

  bool isBusy() const { return active_ != nullptr; }

signals:
  void replyOk(const QString &content);
  void replyFailed(const QString &reason);

private:
  QNetworkAccessManager *manager_ = nullptr;
  QNetworkReply *active_ = nullptr;
};
