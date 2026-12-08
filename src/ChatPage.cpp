#include "ChatPage.h"

#include "ChatClient.h"
#include "AppConfig.h"
#include "behaviour/ChatHistory.h"

#include <FluDef.h>
#include <FluIconUtils.h>
#include <FluTextEdit.h>
#include <FluThemeUtils.h>
#include <FluVScrollView.h>

#include <QEvent>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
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

  edit_ = new FluTextEdit(this);
  edit_->setAcceptRichText(false);
  // The API exists in the submodule, but the height floor keeps the row from
  // collapsing to a single line before the first newline.
  edit_->setAutoAdjustSize(true);
  edit_->setMinimumHeight(72);
  edit_->installEventFilter(this);
  if (QWidget *viewport = edit_->viewport())
    viewport->installEventFilter(this);

  send_ = new QPushButton(this);
  send_->setObjectName(QStringLiteral("chatSendButton"));
  send_->setFixedSize(44, 44);
  send_->setCursor(Qt::PointingHandCursor);

  auto *inputRow = new QHBoxLayout;
  inputRow->setContentsMargins(12, 0, 12, 0);
  inputRow->setSpacing(8);
  inputRow->addWidget(edit_, 1);
  inputRow->addWidget(send_, 0, Qt::AlignBottom);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("chatStatus"));
  status_->setWordWrap(true);
  status_->setMargin(0);
  status_->hide();

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(8);
  root->addWidget(list_, 1);
  root->addLayout(inputRow);
  root->addWidget(status_);

  client_ = new ChatClient(this);
  connect(client_, &ChatClient::replyOk, this, &ChatPage::onReplyOk);
  connect(client_, &ChatClient::replyFailed, this, &ChatPage::onReplyFailed);
  connect(send_, &QPushButton::clicked, this, [this]()
  {
    if (busy_)
    {
      // The button is the stop control while a request is in flight. abort()
      // detaches the reply, so neither replyOk nor replyFailed arrives and this
      // is the only place the stopped state is reported.
      client_->abort();
      setBusy(false);
      showStatus(tr("已停止。"));
      return;
    }
    emitSend();
  });

  // The glyph is rendered for the current theme, so it has to be re-picked when
  // the theme flips; the QSS cannot recolour a pixmap.
  connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this,
          [this](FluTheme)
          { refreshSendButton(); });

  retranslateUi();
}

void ChatPage::retranslateUi()
{
  emptyHint_->setText(tr("还没有聊天。配置好「设置 → 模型」后，就能在这里和 ai娘 说话。"));
  edit_->setPlaceholderText(tr("输入消息，Enter 发送，Shift+Enter 换行。"));
  refreshSendButton();
  // A visible status line quotes a string built in the language that was active
  // when the failure happened. Leaving it is honest and cheap; rewriting it would
  // need a stored key.
}

void ChatPage::refreshSendButton()
{
  const FluTheme theme = FluThemeUtils::getUtils()->getTheme();
  if (busy_)
  {
    send_->setIcon(FluIconUtils::getFluentIconPixmap(FluAwesomeType::Stop, theme, 20, 20));
    send_->setToolTip(tr("请求进行中，点击停止"));
  }
  else
  {
    send_->setIcon(FluIconUtils::getFluentIconPixmap(FluAwesomeType::Send, theme, 20, 20));
    send_->setToolTip(tr("发送"));
  }
  // The button is never disabled: while busy it is the stop control.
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
  bubble->setText(text);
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

bool ChatPage::eventFilter(QObject *watched, QEvent *event)
{
  if (watched != edit_ && watched != edit_->viewport())
    return QWidget::eventFilter(watched, event);

  switch (event->type())
  {
  case QEvent::InputMethod:
  {
    // Enter is consumed by the IME while a candidate is open, and the commit
    // arrives here instead of as a KeyPress. Only the pre-edit string tells the
    // two apart: a non-empty preedit means the user is still composing.
    // Returning false lets the base class insert the text.
    auto *ime = static_cast<QInputMethodEvent *>(event);
    imeComposing_ = !ime->preeditString().isEmpty();
    return false;
  }
  case QEvent::FocusOut:
    imeComposing_ = false;
    return false;
  case QEvent::KeyPress:
  {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() != Qt::Key_Return && key->key() != Qt::Key_Enter)
      return false;
    if (imeComposing_)
      return false; // the IME owns this keystroke
    // KeypadModifier is set alongside the real modifier on numpad Enter, so it is
    // masked out before the comparison. Any other modifier (Ctrl, Alt) is a chord
    // we do not own and must leave alone.
    Qt::KeyboardModifiers pure = key->modifiers() & ~Qt::KeypadModifier;
    if (pure == Qt::ShiftModifier)
      return false; // newline
    if (pure != Qt::NoModifier)
      return false;
    emitSend();
    return true; // swallowed, otherwise the edit inserts a newline as well
  }
  default:
    return false;
  }
}

void ChatPage::emitSend()
{
  if (busy_)
    return; // one request at a time

  const QString text = edit_->toPlainText().trimmed();
  if (text.isEmpty())
    return;

  // The gate from §13: no configured endpoint means no network traffic. Checked
  // before anything is written to the transcript so the page does not claim to
  // have sent a message that could not go anywhere.
  const QString baseUrl = appConfig::modelUrl(QString());
  if (baseUrl.isEmpty())
  {
    showStatus(tr("还没有配置模型地址：请先在「设置 → 模型」填写地址、密钥与模型名称。"));
    return;
  }

  hideStatus();

  history_.append({userRole(), text});
  appendBubble(MessageBubble::User, text);
  edit_->clear();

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
  refreshSendButton();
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
