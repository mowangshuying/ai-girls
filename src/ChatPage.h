#pragma once

#include "MessageBubble.h"
#include "behaviour/ChatHistory.h"

#include <QVector>
#include <QWidget>

class ChatClient;
class ChatMsgEdit;
class FluVScrollView;
class QLabel;
class QTimer;
class QVBoxLayout;

// The 会话 page: a single rolling conversation with the pet, backed by whatever
// OpenAI-compatible endpoint the user configured in 设置 → 模型.
//
// Constraints this class is built around (docs/ai娘设计.md §13):
//  - one endpoint, one path (/chat/completions), one request at a time;
//  - no configured model address means no request and no state change at all;
//  - failures are one quiet line of status text, never a dialog;
//  - the conversation lives in memory only. Closing the page forgets it. The pet
//    has no cross-session log because that would need files, which §13 forbids.
//
// The composer is not built here any more: it is the ChatMsgEdit class (ported from
// lite-harness), which owns the text edit, the send/stop button, the Enter/Shift+Enter
// and IME handling, and its own stylesheet/<theme>/ChatMsgEdit.qss + SendMsgButton.qss.
// Colours for the rest of the page live in stylesheet/<theme>/AiGirls.qss and are
// selected by the object names set in the constructor (#chatPage, #chatEmptyHint,
// #chatStatus) and by the bubbles' dynamic "role" property.
class ChatPage : public QWidget
{
  Q_OBJECT

public:
  explicit ChatPage(QWidget *parent = nullptr);

  // Re-applies every translatable string. Called by AiGirls on language change; Qt's
  // LanguageChange broadcast does not reach hand-written UI.
  void retranslateUi();

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  // Creates an empty bubble above the trailing stretch and returns it. appendBubble
  // fills and finalises one in a single shot; emitSend keeps the streaming bubble
  // returned here as current_ and drives it through startStreaming/appendText/
  // finishStreaming instead.
  MessageBubble *addBubble(MessageBubble::Role role);
  void appendBubble(MessageBubble::Role role, const QString &text);
  void scrollToBottom();
  void updateBubbleWidths();
  // Takes the text the composer already trimmed and cleared. The draft is handed back
  // to ChatMsgEdit if the request cannot go out at all (§13 gate).
  void emitSend(const QString &text);
  void setBusy(bool busy);
  void showStatus(const QString &text);
  void hideStatus();
  // Streaming slots (ChatClient emits at most one terminal signal per accepted send;
  // a user abort emits none and is finalised in the stop lambda below).
  void onTextDelta(const QString &delta);
  void onStreamFinished(const QString &fullText);
  void onStreamFailed(const QString &reason);
  // Bottom-follow scrolling: doScrollToBottom jumps now; requestScrollToBottom coalesces
  // many deltas into one jump (30ms) so a fast stream does not relayout the list per
  // token; flushPendingScroll applies any pending jump immediately (before abort/status).
  void doScrollToBottom();
  void requestScrollToBottom();
  void flushPendingScroll();

  FluVScrollView *list_ = nullptr;
  QVBoxLayout *column_ = nullptr;
  QLabel *emptyHint_ = nullptr;
  QLabel *status_ = nullptr;
  ChatMsgEdit *input_ = nullptr; // text edit + send/stop button, focus ring inside
  ChatClient *client_ = nullptr;

  // The turns shown as bubbles, oldest first, without the system persona.
  QVector<chathistory::Msg> history_;

  bool busy_ = false;
  bool hasTurns_ = false; // the empty-state hint is hidden for good after the first turn

  // The in-flight assistant bubble (null when idle). Its text is the source for writing
  // the partial reply into history_ on a failure/abort, so the pet remembers how far it
  // got rather than losing a half-spoken sentence.
  MessageBubble *current_ = nullptr;
  bool stopRequested_ = false;    // guards a stop that races the terminal signal
  QTimer *scrollCoalesce_ = nullptr; // 30ms single-shot bottom-follow
  bool programmaticScroll_ = false;  // suppress the follow-flag while WE scroll
  bool followBottom_ = true;         // user scrolled up => false; back to bottom => true
};
