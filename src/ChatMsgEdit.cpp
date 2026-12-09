#include "ChatMsgEdit.h"

#include "SendMsgButton.h"

#include <FluAction.h>
#include <FluDef.h>
#include <FluPMenu.h>
#include <FluStyleSheetUtils.h>
#include <FluThemeUtils.h>

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMimeData>
#include <QPoint>
#include <QStyle>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QVBoxLayout>

namespace
{
// lite-harness reads these from its UiScale / LayoutConst tables, which do not
// exist here. ai-girls scales the pet window through its own displayScale, not
// through a global UI factor, so the composer keeps fixed metrics.
constexpr int kCardMargin = 8;
constexpr int kCardBottomMargin = 6;
constexpr int kCardSpacing = 4;
constexpr int kToolRowSpacing = 15;      // the literal LayoutConst::kColGap was
constexpr int kEditMinHeight = 34;
// 118 + 8 + 6 + 4 + 32 = 168 = kCardMaxHeight, so the card cap is exactly the
// fully grown composer; below it the card hugs the draft.
constexpr int kEditMaxHeight = 118;
constexpr int kCardMaxHeight = 168;
} // namespace

QString ChatMsgEdit::qssFileName()
{
  // FluWidget::onThemeChanged feeds this to FluStyleSheetUtils::setQssByFileName,
  // which resolves it under :/stylesheet/<themeName>/ -- the same channel the main
  // window's AiGirls.qss uses.
  return QStringLiteral("ChatMsgEdit.qss");
}

ChatMsgEdit::ChatMsgEdit(QWidget *parent) : FluWidget(parent)
{
  setMaximumHeight(kCardMaxHeight);

  auto *mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(kCardMargin, kCardMargin, kCardMargin, kCardBottomMargin);
  mainLayout->setSpacing(kCardSpacing);

  // Ported shape: lite-harness puts a plain QTextEdit subclass in the card. A
  // plain QTextEdit keeps the QSS cascade honest -- FluentUI's per-class sheets
  // are attached to the widget itself by Flu* controls, and a widget's own sheet
  // always beats the ancestor ChatMsgEdit.qss (the submodule's
  // QTextEdit:focus border-bottom accent would otherwise survive our override).
  // Height is content-driven like the original's auto-adjusting edit: the card
  // hugs a single line when empty and grows with the draft up to kEditMaxHeight,
  // instead of being a permanently tall box.
  m_textEdit = new QTextEdit(this);
  m_textEdit->setObjectName(QStringLiteral("textEdit"));
  m_textEdit->setAcceptRichText(false);
  m_textEdit->setFixedHeight(kEditMinHeight);
  m_textEdit->setTabChangesFocus(true);
  m_textEdit->setContextMenuPolicy(Qt::CustomContextMenu);
  // The composer height follows the draft: one line when empty, growing up to
  // kEditMaxHeight, past which the AsNeeded scrollbar takes over. textChanged
  // covers edits (typing, paste, IME commit, clear); documentSizeChanged covers
  // width-driven relayouts. The document is measured synchronously with
  // adjustSize() because the emitted size can lag the edit; m_growing guards the
  // recursion that very measurement triggers (adjustSize re-emits
  // documentSizeChanged). +2 covers the 1px frame on each side.
  auto fit = [this]
  {
    if (m_growing)
      return;
    m_growing = true;
    m_textEdit->document()->adjustSize();
    const int want =
        qBound(kEditMinHeight, static_cast<int>(m_textEdit->document()->size().height()) + 2,
               kEditMaxHeight);
    if (m_textEdit->height() != want)
      m_textEdit->setFixedHeight(want);
    m_growing = false;
  };
  connect(m_textEdit, &QTextEdit::textChanged, m_textEdit, fit);
  connect(m_textEdit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
          m_textEdit, fit);
  // The card, not the edit, carries the focus ring, so the child's focus events have
  // to be observed from here.
  m_textEdit->installEventFilter(this);
  if (QWidget *viewport = m_textEdit->viewport())
    viewport->installEventFilter(this);
  connect(m_textEdit, &QTextEdit::customContextMenuRequested, this, &ChatMsgEdit::showContextMenu);

  auto *toolRow = new QHBoxLayout;
  toolRow->setContentsMargins(0, 0, 0, 0);
  toolRow->setSpacing(kToolRowSpacing);
  toolRow->setAlignment(Qt::AlignRight);
  m_sendMsgButton = new SendMsgButton(this);
  toolRow->addWidget(m_sendMsgButton, 0, Qt::AlignVCenter);
  mainLayout->addWidget(m_textEdit);
  mainLayout->addLayout(toolRow);

  connect(m_sendMsgButton, &QPushButton::clicked, this, [this]()
  {
    if (m_turnBusy)
    {
      emit stopRequested();
      return;
    }
    if (!m_textEdit->toPlainText().trimmed().isEmpty())
      emitSend();
  });

  // FluWidget only re-applies the QSS on a theme change; the first pass is ours.
  onThemeChanged();
  retranslateUi();
}

ChatMsgEdit::~ChatMsgEdit() = default;

void ChatMsgEdit::retranslateUi()
{
  m_textEdit->setPlaceholderText(tr("输入消息，Enter 发送，Shift+Enter 换行。"));
  // The button owns its tooltip/accessible name, so the retranslation has to reach it.
  if (m_sendMsgButton)
    m_sendMsgButton->retranslateUi();
}

void ChatMsgEdit::setTurnBusy(bool busy)
{
  if (m_turnBusy == busy)
    return;
  m_turnBusy = busy;
  applyBusyState();
}

void ChatMsgEdit::applyBusyState()
{
  // The edit goes read-only through setEnabled; the QSS keeps the normal fill and
  // only dims the text, so a multi-second turn does not read as a dead window.
  // The button is never disabled: it is the only way to stop a running turn.
  m_textEdit->setEnabled(!m_turnBusy);
  m_sendMsgButton->setStopMode(m_turnBusy);
}

void ChatMsgEdit::focusInput()
{
  if (m_turnBusy || !m_textEdit)
    return;
  m_textEdit->setFocus(Qt::OtherFocusReason);
}

void ChatMsgEdit::focusSendButton()
{
  if (m_sendMsgButton)
    m_sendMsgButton->setFocus(Qt::OtherFocusReason);
}

void ChatMsgEdit::setText(const QString &text)
{
  m_textEdit->setPlainText(text);
  m_textEdit->moveCursor(QTextCursor::End);
}

QString ChatMsgEdit::text() const
{
  return m_textEdit->toPlainText();
}

void ChatMsgEdit::clear()
{
  m_textEdit->clear();
}

void ChatMsgEdit::emitSend()
{
  const QString text = m_textEdit->toPlainText().trimmed();
  if (text.isEmpty())
    return;
  // Clear BEFORE emitting: the host slot can synchronously start a turn, which
  // disables the edit. Clearing afterwards could leave the text in place for a
  // second send if the slot throws or re-enters.
  m_textEdit->clear();
  emit sendMessage(text);
}

void ChatMsgEdit::showContextMenu(const QPoint &pos)
{
  // FluPMenu (not FluRoundMenu) because that is the one menu class ai-girls already
  // embeds and styles; exec() clamps itself to the screen.
  auto *menu = new FluPMenu(this);

  auto *undo = new FluAction(FluAwesomeType::Undo, tr("撤销"), menu);
  undo->setShortcut(QKeySequence::Undo);
  undo->setEnabled(m_textEdit->document()->isUndoAvailable());
  connect(undo, &QAction::triggered, m_textEdit, &QTextEdit::undo);

  auto *redo = new FluAction(FluAwesomeType::Redo, tr("重做"), menu);
  redo->setShortcut(QKeySequence::Redo);
  redo->setEnabled(m_textEdit->document()->isRedoAvailable());
  connect(redo, &QAction::triggered, m_textEdit, &QTextEdit::redo);

  const bool hasSelection = m_textEdit->textCursor().hasSelection();
  const bool hasText = !m_textEdit->toPlainText().isEmpty();
  const bool canPaste = QApplication::clipboard()->mimeData()->hasText();

  auto *cut = new FluAction(FluAwesomeType::Cut, tr("剪切"), menu);
  cut->setShortcut(QKeySequence::Cut);
  cut->setEnabled(hasSelection);
  connect(cut, &QAction::triggered, m_textEdit, &QTextEdit::cut);

  auto *copy = new FluAction(FluAwesomeType::Copy, tr("复制"), menu);
  copy->setShortcut(QKeySequence::Copy);
  copy->setEnabled(hasSelection);
  connect(copy, &QAction::triggered, m_textEdit, &QTextEdit::copy);

  auto *paste = new FluAction(FluAwesomeType::Paste, tr("粘贴"), menu);
  paste->setShortcut(QKeySequence::Paste);
  paste->setEnabled(canPaste);
  connect(paste, &QAction::triggered, m_textEdit, &QTextEdit::paste);

  auto *selectAll = new FluAction(FluAwesomeType::SelectAll, tr("全选"), menu);
  selectAll->setShortcut(QKeySequence::SelectAll);
  selectAll->setEnabled(hasText);
  connect(selectAll, &QAction::triggered, m_textEdit, &QTextEdit::selectAll);

  menu->addAction(undo);
  menu->addAction(redo);
  menu->addSeparator();
  menu->addAction(cut);
  menu->addAction(copy);
  menu->addAction(paste);
  menu->addSeparator();
  menu->addAction(selectAll);

  menu->exec(m_textEdit->mapToGlobal(pos));
  menu->deleteLater();
}

bool ChatMsgEdit::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == m_textEdit || watched == m_textEdit->viewport())
  {
    switch (event->type())
    {
    case QEvent::InputMethod:
    {
      // Qt 6.9 offers no "is the IME mid-composition" query bit that holds up under
      // TSF, and QInputMethod::isAnimating() is unreliable there. The commit does
      // not arrive as a KeyPress, so the pre-edit string in this event is the only
      // truthful signal. Returning false is required: swallowing the event would
      // stop the candidate from ever being inserted.
      const auto *ime = static_cast<QInputMethodEvent *>(event);
      m_imeComposing = !ime->preeditString().isEmpty();
      return false;
    }
    case QEvent::FocusIn:
    case QEvent::FocusOut:
    {
      // Property + polish, no custom painting: the ring colour comes from QSS.
      const bool focused = event->type() == QEvent::FocusIn;
      if (property("focused").toBool() != focused)
      {
        setProperty("focused", focused);
        style()->unpolish(this);
        style()->polish(this);
        update();
      }
      if (!focused)
        m_imeComposing = false; // a lost focus window never delivers the commit
      return false;
    }
    case QEvent::KeyPress:
    {
      const auto *keyEvent = static_cast<QKeyEvent *>(event);
      if (keyEvent->key() != Qt::Key_Return && keyEvent->key() != Qt::Key_Enter)
        break;
      if (m_imeComposing)
        return false; // the keystroke belongs to the candidate window
      // KeypadModifier rides along with the real modifier on numpad Enter, so it is
      // masked out before comparing. Any other modifier is a chord this widget does
      // not own and must reach the edit untouched.
      const Qt::KeyboardModifiers pure = keyEvent->modifiers() & ~Qt::KeypadModifier;
      if (pure == Qt::ShiftModifier)
        return false; // newline
      if (pure != Qt::NoModifier && pure != Qt::ControlModifier)
        return false;
      if (!m_textEdit->toPlainText().trimmed().isEmpty())
        emitSend();
      return true; // otherwise the edit appends a newline to the sent text
    }
    default:
      break;
    }
  }
  return FluWidget::eventFilter(watched, event);
}
