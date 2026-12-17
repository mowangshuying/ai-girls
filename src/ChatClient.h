#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include "behaviour/SseParser.h"

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// The one place in this application that talks to a server.
//
// Scope is intentionally tiny (§13 of docs/ai-girls-design.md): it posts a
// /chat/completions body to the endpoint the user configured, once per call, and
// streams the assistant text back as it arrives.  There is no retry, no queue, no
// tool loop and no other URL - if the endpoint is not configured the caller never
// reaches this class at all.
//
// Streaming semantics are ported from lite-harness' QOpenAi::ChatStream.  The
// terminal contract is: at most one of streamFinished()/replyFailed() is emitted per
// accepted send, after any number of textDelta() signals.  An aborted request (user
// stop) and an idle-timeout abort differ deliberately - a user abort emits NOTHING
// (the page that asked to stop owns the "stopped" line and finalises the bubble from
// partialText()), while an idle timeout emits exactly one replyFailed().  partial_ is
// preserved across a user abort and only reset by the next send().
class ChatClient : public QObject
{
  Q_OBJECT

public:
  explicit ChatClient(QObject *parent = nullptr);

  // Sends one streaming completion request.  `baseUrl` is the configured root
  // (…/v1); the endpoint path is appended here so callers never build URLs.  `body`
  // is produced by chathistory::buildChatBody(); "stream": true is injected here.
  //
  // `idleTimeoutMs` is now an *inactivity* ceiling, not a whole-round ceiling: the
  // timer restarts on every chunk that carries bytes, so a slow but live stream is
  // never cut off.  Never logs the key: the request is built, posted and forgotten.
  void send(const QString &baseUrl, const QString &key, const QByteArray &body, int idleTimeoutMs);

  // Cancels the request in flight, if any.  Emits no terminal signal; the caller
  // finalises the partial reply itself.  partialText() stays readable after the call.
  void abort();

  bool isBusy() const { return active_ != nullptr; }

  // Everything streamed so far.  After abort() this is the partial text the page turns
  // into a final bubble; after a normal finish it is empty (cleared once streamFinished
  // fired).  The next send() resets it.
  QString partialText() const { return partial_; }

signals:
  void textDelta(const QString &delta);
  void streamFinished(const QString &fullText);
  void replyFailed(const QString &reason);

private:
  void onReadyRead();
  void onStreamFinished();
  void onIdleTimeout();
  void handleFrame(const QByteArray &frame);
  // Promotes every frame the stream left behind -- an event never sealed by a blank
  // line, and a trailing line that never got its newline. Only the clean-end path
  // calls it: on a failure the un-framed bytes are the error body instead.
  void drainTail();
  void finishOk();
  void cleanupReply();

  QNetworkAccessManager *manager_ = nullptr;
  QNetworkReply *active_ = nullptr;
  QTimer *idleTimer_ = nullptr;
  sse::LineSplitter splitter_;
  QString partial_;
  int idleMs_ = 60000;
  bool done_ = false; // a terminal outcome has already been produced
};
