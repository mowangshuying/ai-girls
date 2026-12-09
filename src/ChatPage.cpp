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
#include <QVBoxLayout>

namespace
{
// The persona sent as the first message of every request. Not a UI string: it is
// prompt text, so it stays out of tr() and out of the translation catalogue.
// Its wording is the boundary from AGENTS.md 项目定位 repeated back to the model.
const char kSystemPersona[] =
    "你是ai娘，一只桌面宠物女孩。你只能通过文字陪伴用户，表达情绪；"
    "你不能操作电脑，也不能获取外部内容。回答口语化、简短、温暖。";

// Requests are non-streaming, so this is the ceiling for the whole round trip.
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
  connect(client_, &ChatClient::replyOk, this, &ChatPage::onReplyOk);
  connect(client_, &ChatClient::replyFailed, this, &ChatPage::onReplyFailed);

  // ChatMsgEdit trims and clears the draft before it emits, so the text arriving here
  // is ready to send. The button is the same control in both states: while a request is
  // in flight the widget asks to stop instead of asking to send.
  connect(input_, &ChatMsgEdit::sendMessage, this, &ChatPage::emitSend);
  connect(input_, &ChatMsgEdit::stopRequested, this, [this]()
  {
    // abort() detaches the reply, so neither replyOk nor replyFailed arrives and this
    // is the only place the stopped state is reported.
    client_->abort();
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
  // need a stored key.
}

void ChatPage::appendBubble(MessageBubble::Role role, const QString &text)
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
  // Markdown rendering only for replies (lite-harness rule: the user's own text
  // is never reinterpreted as markup), see MessageBubble::setContent.
  bubble->setContent(text, role == MessageBubble::Assistant);
  bubble->show();
  scrollToBottom();
}

void ChatPage::scrollToBottom()
{
  if (QScrollBar *bar = list_->verticalScrollBar())
    bar->setValue(bar->maximum());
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

  setBusy(true);
  client_->send(baseUrl, appConfig::modelKey(), body, kRequestTimeoutMs);
}

void ChatPage::onReplyOk(const QString &content)
{
  setBusy(false);
  history_.append({assistantRole(), content});
  appendBubble(MessageBubble::Assistant, content);
  hideStatus();
}

void ChatPage::onReplyFailed(const QString &reason)
{
  // The user's turn stays in the transcript — it was typed and it is what they
  // will want to retry. Only the reply is dropped, so a failed call cannot invent
  // a persona for the pet.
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
