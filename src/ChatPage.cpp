#include "ChatPage.h"

#include "ChatMsgEdit.h"
#include "PetConversation.h"
#include "ToolCallChip.h"
#include "behaviour/ActionTool.h"

#include <FluVScrollView.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
// Share of the list viewport a bubble may occupy. The user's own line is kept
// narrower than the reply so the two are told apart by shape alone.
constexpr double kUserWidthRatio = 0.75;
constexpr double kAssistantWidthRatio = 0.90;
constexpr int kListMinWidth = 200;
} // namespace

ChatPage::ChatPage(PetConversation *conversation, QWidget *parent)
    : QWidget(parent), conversation_(conversation)
{
  setObjectName(QStringLiteral("chatPage"));
  // Without this a plain QWidget silently ignores the QSS background colour.
  setAttribute(Qt::WA_StyledBackground, true);

  list_ = new FluVScrollView(this);
  column_ = list_->getMainLayout();
  column_->setContentsMargins(12, 12, 12, 12);
  column_->setSpacing(6);

  emptyHint_ = new QLabel(list_);
  emptyHint_->setObjectName(QStringLiteral("chatEmptyHint"));
  emptyHint_->setWordWrap(true);
  emptyHint_->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
  column_->addWidget(emptyHint_);
  column_->addStretch(1);

  // The composer is the ported ChatMsgEdit class: it owns the text edit, the round
  // send/stop button, the Enter / Shift+Enter / IME rules and the focus ring, so this
  // page only decides what to do with the text it is handed.
  input_ = new ChatMsgEdit(this);

  auto *inputWrap = new QHBoxLayout;
  inputWrap->setContentsMargins(12, 0, 12, 0);
  inputWrap->addWidget(input_);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("chatStatus"));
  status_->setWordWrap(true);
  status_->setMargin(0);
  status_->hide();

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(35, 35, 35, 35);
  root->setSpacing(8);
  root->addWidget(list_, 1);
  root->addLayout(inputWrap);
  root->addWidget(status_);

  // The page renders whatever the conversation does, including turns started from
  // the speech bubble over the head. Connecting everything here (before any send)
  // lets a synchronous guard failure inside PetConversation::send() emit on the same
  // call stack without reaching a half-built turn.
  connect(conversation_, &PetConversation::userTurn, this,
          [this](const QString &text) { appendBubble(MessageBubble::User, text); });
  connect(conversation_, &PetConversation::replyStarted, this,
          [this]() {
            hideStatus();
            // The assistant bubble is created the moment the request goes out and
            // streamed into, so the user sees the pet begin right away. The placeholder
            // is dropped by the first real delta and never enters the history -- the
            // conversation owns that ledger, the page only ever paints.
            current_ = addBubble(MessageBubble::Assistant);
            current_->startStreaming(tr("处理中…"));
          });
  connect(conversation_, &PetConversation::replyDelta, this, &ChatPage::onTextDelta);
  connect(conversation_, &PetConversation::replySettled, this, &ChatPage::onReplySettled);
  connect(conversation_, &PetConversation::statusNotice, this, &ChatPage::showStatus);
  connect(conversation_, &PetConversation::busyChanged, this, &ChatPage::setBusy);
  // D-11 (2026-12-17): a page built while a reply is streaming (expand is exactly
  // that moment) never receives the busyChanged that started the stream, so its
  // composer stays editable and Enter clears the draft only for send() to return
  // silently. Sync once at construction.
  setBusy(conversation_->isBusy());
  connect(conversation_, &PetConversation::sendRejected, this,
          [this](const QString &text, PetConversation::Surface surface)
  {
    // The composer clears the draft before it emits, so the text would be lost while
    // the user goes to configure the endpoint. Handing it back keeps the retry free.
    // P2-4: only the page's own draft -- the bubble's rejection stays with the bubble.
    if (surface != PetConversation::Surface::Page) {
      return;
    }
    input_->setText(text);
  });
  // The position note a where call produced this turn: parked here when
  // it arrives (before replySettled), shown in the call chip's fold at settle.
  connect(conversation_, &PetConversation::toolResultNote, this,
          [this](const QString &text) { pendingResult_ = text; });

  // Bottom-follow coalescing: a burst of deltas schedules one jump, not one per token.
  scrollCoalesce_ = new QTimer(this);
  scrollCoalesce_->setSingleShot(true);
  scrollCoalesce_->setInterval(30);
  connect(scrollCoalesce_, &QTimer::timeout, this, &ChatPage::doScrollToBottom);

  // "User scrolled up means stop following" — tracked on the real valueChanged signal,
  // not sliderMoved (wheel/keyboard/drag all move the value without moving the slider).
  // programmaticScroll_ suppresses our own jumps so they never clear the flag.
  if (QScrollBar *bar = list_->verticalScrollBar())
  {
    connect(bar, &QScrollBar::valueChanged, this, [this](int value)
    {
      if (programmaticScroll_)
        return;
      const int max = list_->verticalScrollBar()->maximum();
      followBottom_ = value >= max - 4; // small tolerance for sub-pixel rounding
    });
    // When content grows while we were already at the bottom, the new maximum must be
    // chased; when the user had scrolled up, a taller reply must not yank them back.
    connect(bar, &QScrollBar::rangeChanged, this, [this](int, int maximum)
    {
      if (followBottom_)
      {
        Q_UNUSED(maximum);
        requestScrollToBottom();
      }
    });
  }

  // ChatMsgEdit trims and clears the draft before it emits, so the text arriving here
  // is ready to send. The button is the same control in both states: while a request is
  // in flight the widget asks to stop instead of asking to send.
  connect(input_, &ChatMsgEdit::sendMessage, this, &ChatPage::emitSend);
  connect(input_, &ChatMsgEdit::stopRequested, this, [this]()
  {
    // The conversation owns the stopped state: it commits the half-spoken reply to
    // history (the pet remembers how far it got), settles the turn and emits the
    // "已停止。" line. This page only flushes its pending scroll first so the bubble
    // the user is looking at is the one that was on screen when the stop was asked for.
    flushPendingScroll();
    conversation_->abort();
  });

  retranslateUi();

  // A view that appears later has to catch up. The main window -- and with it this
  // page -- is created on demand, so every turn may already have happened in the
  // speech bubble over the head. Without this the page opens on its empty-state hint
  // while the conversation it belongs to already has turns, which is exactly the
  // "two unrelated brains" the shared PetConversation exists to prevent.
  QString parkedResult;
  for (const chathistory::Msg &msg : conversation_->history())
  {
    if (msg.role == QLatin1String("system"))
    {
      // A tool-result note stays off-screen, but its text feeds the fold of the
      // next assistant turn's call block -- the same pairing the live turn had.
      parkedResult = msg.text;
      continue;
    }
    const bool user = msg.role == QLatin1String("user");
    appendBubble(user ? MessageBubble::User : MessageBubble::Assistant, msg.text);
    // The call block travels with the reply it was written into: history keeps
    // the original text, so re-parsing it here rebuilds the same chip the live
    // turn showed.
    if (!user)
    {
      appendChipFor(msg.text, parkedResult);
    }
    parkedResult.clear();
  }
}

void ChatPage::retranslateUi()
{
  emptyHint_->setText(tr("还没有聊天。配置好「设置 → 模型」后，就能在这里和 ai-girls 说话。"));
  // The placeholder and the button tooltip live in the composer, with their own
  // translation context.
  input_->retranslateUi();
  // A visible status line quotes a string built in the language that was active
  // when the failure happened. Leaving it is honest and cheap; rewriting it would
  // need a stored key. The transient strings of a live turn are the same kind of
  // line: "处理中…" is built here, "已停止。" and "模型没有返回内容。" in
  // PetConversation -- none of them is re-applied, because none of them outlives
  // the turn it belongs to.
}

MessageBubble *ChatPage::addBubble(MessageBubble::Role role)
{
  auto *bubble = new MessageBubble(role, list_);
  if (!hasTurns_)
  {
    // The hint made its point once; the transcript replaces it for good.
    emptyHint_->hide();
    hasTurns_ = true;
  }
  // Insert above the trailing stretch so bubbles keep their order.
  column_->insertWidget(column_->count() - 1, bubble);
  bubble->setMaxBubbleWidth(role == MessageBubble::User
                                ? static_cast<int>(list_->viewport()->width() * kUserWidthRatio)
                                : static_cast<int>(list_->viewport()->width() * kAssistantWidthRatio));
  bubble->show();
  // A new turn is worth chasing to the bottom even if the user had scrolled up to
  // reread — this is their own action, not a token arriving from the network.
  followBottom_ = true;
  requestScrollToBottom();
  return bubble;
}

void ChatPage::appendBubble(MessageBubble::Role role, const QString &text)
{
  MessageBubble *bubble = addBubble(role);
  // Markdown rendering only for replies (lite-harness rule: the user's own text
  // is never reinterpreted as markup), see MessageBubble::setContent.  The
  // display tool's call block is protocol, not prose (docs §13.2-D): the
  // transcript keeps it, the rendered bubble does not; user lines pass as-is.
  bubble->setContent(role == MessageBubble::Assistant ? action_tool::displayText(text) : text,
                     role == MessageBubble::Assistant);
}

void ChatPage::appendChipFor(const QString &reply, const QString &resultText)
{
  const auto parsed = action_tool::parse(reply);
  for (const action_tool::Call &call : parsed.calls)
  {
    // Only the tool that PRODUCED text gets the fold data: display's result is
    // the on-screen performance, where's is the parked position note.
    const bool isPosition = call.tool == QLatin1String(action_tool::kWhereName);
    appendToolChip(call.tool, call.argument, isPosition ? resultText : QString());
  }
}

void ChatPage::appendToolChip(const QString &toolName, const QString &argument,
                              const QString &resultText)
{
  // The tool-execution block (lite-harness ToolBlock pattern, on the ported
  // CollapsibleBlock base): one foldable row per call, so the model's reach
  // into the pet's own action surface is inspectable rather than silent. The
  // fold shows what the tool produced (the position note); display's fold
  // carries the execution semantics instead of a data value.
  auto *chip = new ToolCallChip(toolName, argument, resultText, list_);
  column_->insertWidget(column_->count() - 1, chip);
  // No maximum width on purpose: the viewport width is meaningless before the
  // page is laid out (the history catch-up path runs in the constructor), and
  // updateBubbleWidths() only revisits MessageBubbles -- a capped chip from
  // that path would stay a vertical sliver for ever. The chip sizes itself to
  // its one-line content instead.
  chip->show();
  // Like addBubble: this turn is the user's own, chase it to the bottom.
  followBottom_ = true;
  requestScrollToBottom();
}

void ChatPage::doScrollToBottom()
{
  QScrollBar *bar = list_->verticalScrollBar();
  if (!bar)
    return;
  // Mark this as our own jump so the valueChanged handler does not mistake it for the
  // user leaving the bottom.
  programmaticScroll_ = true;
  bar->setValue(bar->maximum());
  programmaticScroll_ = false;
}

void ChatPage::requestScrollToBottom()
{
  if (!followBottom_)
    return; // the user is reading earlier turns; do not yank them down
  if (!scrollCoalesce_->isActive())
    scrollCoalesce_->start(); // collapse a burst of deltas into one jump
}

void ChatPage::flushPendingScroll()
{
  const bool wasPending = scrollCoalesce_->isActive();
  scrollCoalesce_->stop();
  if (wasPending && followBottom_)
    doScrollToBottom();
}

void ChatPage::updateBubbleWidths()
{
  const int width = qMax(kListMinWidth, list_->viewport()->width());
  const int userWidth = static_cast<int>(width * kUserWidthRatio);
  const int assistantWidth = static_cast<int>(width * kAssistantWidthRatio);
  for (int i = 0; i < column_->count(); ++i)
  {
    auto *bubble = qobject_cast<MessageBubble *>(column_->itemAt(i)->widget());
    if (!bubble)
      continue;
    bubble->setMaxBubbleWidth(bubble->role() == MessageBubble::User ? userWidth : assistantWidth);
  }
}

void ChatPage::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  updateBubbleWidths();
}

void ChatPage::emitSend(const QString &text)
{
  // Everything this used to decide -- one request at a time, the empty check, the
  // §13 gate on an unconfigured endpoint, what enters history and how the body is
  // built -- now lives in PetConversation, because the speech bubble over the head
  // has to make exactly the same decisions. The page hands over the text and renders
  // what comes back as signals.
  conversation_->send(text);
}

void ChatPage::onTextDelta(const QString &delta)
{
  if (!current_)
    return; // a turn that was already settled has nowhere left to stream to
  current_->appendText(delta);
  requestScrollToBottom();
}

void ChatPage::onReplySettled()
{
  // One slot for every ending: finished, failed or stopped. What the reply cost the
  // history is the conversation's business (it commits the full text, or the partial
  // text the pet managed to say before the failure -- the user's decision that a
  // half-spoken sentence is remembered rather than erased). Here the bubble on screen
  // simply stops being a stream and gets its final markdown layout.
  if (!current_)
  {
    // A view that joined mid-stream never saw replyStarted, so it has no bubble to
    // finalise. The conversation commits before it settles, so the turn is already in
    // the history -- rendering it from there beats losing it silently.
    const QVector<chathistory::Msg> &history = conversation_->history();
    if (!history.isEmpty() && history.last().role == QLatin1String("assistant"))
    {
      appendBubble(MessageBubble::Assistant, history.last().text);
      appendChipFor(history.last().text, pendingResult_);
    }
    pendingResult_.clear();
    return;
  }
  current_->finishStreaming();
  appendChipFor(current_->streamedText(), pendingResult_);
  pendingResult_.clear();
  current_ = nullptr;
  flushPendingScroll();
}

void ChatPage::setBusy(bool busy)
{
  busy_ = busy;
  // Everything the busy state does to the input — dim the text, keep the fill, flip the
  // button to its red stop mode, leave it clickable as the stop control — is the
  // composer's own business.
  input_->setTurnBusy(busy);
}

void ChatPage::showStatus(const QString &text)
{
  // D-24: an empty status is a clear ("朗读中…" goes away when the queue runs dry);
  // an empty label would otherwise sit there as a blank row.
  if (text.isEmpty()) {
    hideStatus();
    return;
  }
  status_->setText(text);
  status_->show();
}

void ChatPage::hideStatus()
{
  status_->hide();
}
