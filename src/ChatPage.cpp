#include "ChatPage.h"

#include "ChatClient.h"
#include "ChatMsgEdit.h"
#include "AppConfig.h"
#include "behaviour/ChatHistory.h"

#include <FluVScrollView.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
// The persona sent as the first message of every request. Not a UI string: it is
// prompt text, so it stays out of tr() and out of the translation catalogue.
// Its wording is the boundary from AGENTS.md 项目定位 repeated back to the model.
const char kSystemPersona[] =
    "你是ai娘，一只桌面宠物女孩。你只能通过文字陪伴用户，表达情绪；"
    "你不能操作电脑，也不能获取外部内容。回答口语化、简短、温暖。";

// Idle ceiling for a streaming round: ChatClient restarts this on every chunk, so a
// reply that keeps trickling in is never cut off — only a silent server is.
constexpr int kRequestTimeoutMs = 60000;

// Share of the list viewport a bubble may occupy. The user's own line is kept
// narrower than the reply so the two are told apart by shape alone.
constexpr double kUserWidthRatio = 0.75;
constexpr double kAssistantWidthRatio = 0.90;
constexpr int kListMinWidth = 200;

QString userRole() { return QStringLiteral("user"); }
QString assistantRole() { return QStringLiteral("assistant"); }
} // namespace

ChatPage::ChatPage(QWidget *parent)
    : QWidget(parent)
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

  client_ = new ChatClient(this);
  // The transport emits a run of textDelta then at most one terminal signal. Connecting
  // all three here (before any send) lets the synchronous guard failures in send() emit
  // replyFailed on the same call stack safely.
  connect(client_, &ChatClient::textDelta, this, &ChatPage::onTextDelta);
  connect(client_, &ChatClient::streamFinished, this, &ChatPage::onStreamFinished);
  connect(client_, &ChatClient::replyFailed, this, &ChatPage::onStreamFailed);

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
    // abort() detaches the reply, so no terminal signal arrives; this is the only place
    // the stopped state is finalised. The partial text already painted in the bubble is
    // kept on screen and committed to history so the pet remembers how far it got.
    stopRequested_ = true;
    flushPendingScroll();
    client_->abort();
    if (current_)
    {
      const QString spoken = current_->streamedText();
      current_->finishStreaming();
      if (!spoken.isEmpty())
        history_.append({assistantRole(), spoken});
      current_ = nullptr;
    }
    setBusy(false);
    showStatus(tr("已停止。"));
  });

  retranslateUi();
}

void ChatPage::retranslateUi()
{
  emptyHint_->setText(tr("还没有聊天。配置好「设置 → 模型」后，就能在这里和 ai娘 说话。"));
  // The placeholder and the button tooltip live in the composer, with their own
  // translation context.
  input_->retranslateUi();
  // A visible status line quotes a string built in the language that was active
  // when the failure happened. Leaving it is honest and cheap; rewriting it would
  // need a stored key. The new streaming strings (the bubble placeholder "处理中…",
  // "已停止。", "模型没有返回内容。") are the same kind of transient line, so they
  // are not re-applied here either — they exist only while a turn is live.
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
  // is never reinterpreted as markup), see MessageBubble::setContent.
  bubble->setContent(text, role == MessageBubble::Assistant);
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
  if (busy_)
    return; // one request at a time
  if (text.isEmpty())
    return;

  // The gate from §13: no configured endpoint means no network traffic. Checked
  // before anything is written to the transcript so the page does not claim to
  // have sent a message that could not go anywhere.
  const QString baseUrl = appConfig::modelUrl(QString());
  if (baseUrl.isEmpty())
  {
    showStatus(tr("还没有配置模型地址：请先在「设置 → 模型」填写地址、密钥与模型名称。"));
    // The composer clears the draft before it emits, so the text would be lost while
    // the user goes to configure the endpoint. Handing it back keeps the retry free.
    input_->setText(text);
    return;
  }

  hideStatus();

  history_.append({userRole(), text});
  appendBubble(MessageBubble::User, text);

  chathistory::Msg persona;
  persona.role = QStringLiteral("system");
  persona.text = QString::fromUtf8(kSystemPersona);

  QVector<chathistory::Msg> withSystem;
  withSystem.reserve(history_.size() + 1);
  withSystem.append(persona);
  withSystem.append(chathistory::trimToBudget(history_,
                                              chathistory::estimateTokens(persona.text),
                                              appConfig::modelContextLen(8192)));

  const QByteArray body = chathistory::buildChatBody(appConfig::modelName(QStringLiteral("gpt-4o-mini")),
                                                    withSystem);

  // The assistant bubble is created up front and streamed into, so the user sees the pet
  // begin right away. The placeholder is dropped by the first real delta and never enters
  // history_ — streamedText() (the live ledger), not toPlainText(), is the write-back
  // source. stopRequested_ is cleared for the same reason a fresh send resets the client:
  // a stop from the previous turn must not silence this one's terminal signal.
  stopRequested_ = false;
  current_ = addBubble(MessageBubble::Assistant);
  current_->startStreaming(tr("处理中…"));

  setBusy(true);
  client_->send(baseUrl, appConfig::modelKey(), body, kRequestTimeoutMs);
}

void ChatPage::onTextDelta(const QString &delta)
{
  if (!current_)
    return; // a stop already finalised the bubble; a late delta has nowhere to go
  current_->appendText(delta);
  requestScrollToBottom();
}

void ChatPage::onStreamFinished(const QString &fullText)
{
  if (current_)
  {
    current_->finishStreaming();
    // The client's full-text ledger is authoritative (it is the concatenation of every
    // delta), so history_ records what the model said, not what the bubble rendered.
    if (!fullText.isEmpty())
      history_.append({assistantRole(), fullText});
    else
      showStatus(tr("模型没有返回内容。"));
    current_ = nullptr;
  }
  setBusy(false);
  if (!fullText.isEmpty())
    hideStatus();
  flushPendingScroll();
}

void ChatPage::onStreamFailed(const QString &reason)
{
  // The user's turn always stays in the transcript. On a mid-stream failure the partial
  // reply is committed too (the user's decision): the pet keeps what it managed to say
  // rather than erasing a half-spoken sentence. An empty partial commits nothing.
  if (current_)
  {
    const QString spoken = current_->streamedText();
    current_->finishStreaming();
    if (!spoken.isEmpty())
      history_.append({assistantRole(), spoken});
    current_ = nullptr;
  }
  setBusy(false);
  showStatus(tr("发送失败：%1").arg(reason));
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
  status_->setText(text);
  status_->show();
}

void ChatPage::hideStatus()
{
  status_->hide();
}
