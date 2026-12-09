#pragma once

#include <FluWidget.h>

class QHBoxLayout;
class QTextEdit;
class SendMsgButton;

// The chat composer: a bordered card holding a multi-line text edit and a round
// send button on its own tool row below it.
//
// Ported in class shape from the author's own lite-harness (src/ChatMsgEdit.h and
// .cpp). Carried over: the class name, the inner object name "textEdit", the
// dynamic "focused" property that the QSS turns into an accent ring, the
// tool-row layout with SendMsgButton at the right, the Enter / Shift+Enter /
// IME-composition rules, and the clear-before-emit ordering.
//
// Deliberately not carried over: the image-attach row, the model picker and the
// paste-as-attachment behaviour. This is the input control only -- ai-girls has no
// attachment path and, per AGENTS.md §13, no model management beyond the single
// endpoint the user configures on the settings page.
//
// QSS contract (stylesheet/<theme>/ChatMsgEdit.qss, applied by FluWidget through
// the qssFileName() override, so a theme switch re-applies it on its own):
//   ChatMsgEdit              the card: fill, 2px ring, 16px corners
//   ChatMsgEdit[focused]     ring becomes the theme accent while the edit has focus
//   #textEdit                the edit inside the card
//   #textEdit:disabled       the busy state (dimmed text, unchanged fill)
class ChatMsgEdit : public FluWidget
{
  Q_OBJECT

public:
  explicit ChatMsgEdit(QWidget *parent = nullptr);
  ~ChatMsgEdit() override;

  // While a turn is in flight the edit is read-only and the button is the stop
  // control. The button itself is never disabled.
  void setTurnBusy(bool busy);
  bool isTurnBusy() const { return m_turnBusy; }

  void focusInput();
  void focusSendButton();

  void setText(const QString &text);
  QString text() const;
  void clear();

  // Re-runs the tr() lookups the widget owns (placeholder, menu entries).
  void retranslateUi();

  QTextEdit *textEdit() const { return m_textEdit; }
  SendMsgButton *sendButton() const { return m_sendMsgButton; }

signals:
  // Emitted with the trimmed message; the field is already cleared.
  void sendMessage(const QString &text);
  // Emitted when the button is clicked while a turn is in flight.
  void stopRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  QString qssFileName() override;

private:
  void applyBusyState();
  void emitSend();
  void showContextMenu(const QPoint &pos);

  QTextEdit *m_textEdit = nullptr;
  SendMsgButton *m_sendMsgButton = nullptr;
  bool m_turnBusy = false;
  // True while an input-method candidate window is open. Enter then belongs to the
  // IME, not to us (see eventFilter).
  bool m_imeComposing = false;
  // Re-entrancy guard for the height clamp (see ctor): measuring the document
  // with adjustSize() re-emits documentSizeChanged synchronously, and without
  // this flag that loop overflows the stack.
  bool m_growing = false;
};
