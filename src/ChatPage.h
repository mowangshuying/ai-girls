#pragma once

#include "MessageBubble.h"

#include <QWidget>

class ChatMsgEdit;
class FluVScrollView;
class QLabel;
class PetConversation;
class QTimer;
class QVBoxLayout;

// The 会话 page: a single rolling conversation with the pet, backed by whatever
// OpenAI-compatible endpoint the user configured in 设置 → 模型.
//
// This is a VIEW. The turns, the request gate and the network round live in the
// pet's single PetConversation, which the speech bubble over the head renders as
// well -- one companion, one memory, two surfaces. Everything the page owns is
// presentation: bubbles, widths, bottom-follow scrolling and the status strip.
//
// Constraints this class is built around (docs/ai-girls-design.md §13):
//  - one endpoint, one path (/chat/completions), one request at a time;
//  - no configured model address means no request and no state change at all;
//  - failures are one quiet line of status text, never a dialog;
//  - the conversation lives in memory only. Closing the app forgets it. The pet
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
  // The conversation is not owned here: it belongs to the pet and outlives this
  // window, so closing the page forgets nothing.
  explicit ChatPage(PetConversation *conversation, QWidget *parent = nullptr);

  // Re-applies every translatable string. Called by AiGirls on language change; Qt's
  // LanguageChange broadcast does not reach hand-written UI.
  void retranslateUi();

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  // Creates an empty bubble above the trailing stretch and returns it. appendBubble
  // fills and finalises one in a single shot; the replyStarted handler keeps the
  // streaming bubble returned here as current_ and drives it through
  // startStreaming/appendText/finishStreaming instead.
  MessageBubble *addBubble(MessageBubble::Role role);
  void appendBubble(MessageBubble::Role role, const QString &text);
  // The display tool's call block (docs §13.2-D, user decision 2026-12-10): a
  // reply that called the tool shows a chip below its bubble, so the model's
  // reach into the pet's own action surface is visible rather than silent.
  void appendToolChip(const QString &toolName, const QString &argument,
                      const QString &resultText);
  // Parses a finished reply and appends the chips for its calls. `resultText`
  // (a where note) only feeds where's fold; display has none.
  void appendChipFor(const QString &reply, const QString &resultText);
  void scrollToBottom();
  void updateBubbleWidths();
  // Takes the text the composer already trimmed and cleared and asks the
  // conversation for a turn. The draft comes back through sendRejected if the
  // request cannot go out at all (§13 gate).
  void emitSend(const QString &text);
  void setBusy(bool busy);
  void showStatus(const QString &text);
  void hideStatus();
  // Streaming slots. The conversation produces at most one terminal outcome per
  // accepted send and finalises the history itself -- including a user abort, which
  // it settles before this slot runs -- so the page only ever has to close whatever
  // bubble it holds.
  void onTextDelta(const QString &delta);
  void onReplySettled();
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
  PetConversation *conversation_ = nullptr;

  bool busy_ = false;
  bool hasTurns_ = false; // the empty-state hint is hidden for good after the first turn

  // The in-flight assistant bubble (null when idle). The page never reads its text
  // back: the conversation owns the ledger that becomes history, so this is purely
  // what is on screen right now.
  MessageBubble *current_ = nullptr;
  // The note text a where call produced this turn, parked when it
  // arrives (before replySettled) and handed to the chip's fold at settle.
  QString pendingResult_;
  QTimer *scrollCoalesce_ = nullptr; // 30ms single-shot bottom-follow
  bool programmaticScroll_ = false;  // suppress the follow-flag while WE scroll
  bool followBottom_ = true;         // user scrolled up => false; back to bottom => true
};
