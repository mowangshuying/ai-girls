#include "MessageBubble.h"

#include <QAbstractTextDocumentLayout>
#include <QChar>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QStringList>
#include <QTextBrowser>
#include <QTextDocument>

#include <FluAction.h>
#include <FluPMenu.h>

#include <cmath>
#include <functional>

namespace {

// The bubble's inner padding comes from the document margin rather than from
// QSS padding: styling a QTextEdit with QSS padding shifts the viewport and
// fights the fixed height computed from the document layout.  The split by
// role is the lite-harness one (MessageBubbleWidget::setRole): the accent-filled
// user bubble needs breathing room around its text, the transparent assistant
// reply hugs it.
constexpr int kUserDocumentMargin = 10;
constexpr int kAssistantDocumentMargin = 4;

// A couple of pixels of slack so the last line never gets clipped by rounding
// in the document layout.
constexpr int kHeightSlack = 2;

// Narrowest bubble worth drawing; anything shorter than this still reads as a
// bubble instead of a sliver.
constexpr int kMinBubbleWidth = 56;

// Horizontal gutter between a bubble and the edge of the list it lives in.
constexpr int kSideGutter = 6;

} // namespace

MessageBubble::MessageBubble(Role role, QWidget *parent)
    : QWidget(parent), role_(role),
      documentMargin_(role == User ? kUserDocumentMargin : kAssistantDocumentMargin)
{
  // The QSS selector is #msgBrowser[role="..."], so the object name and the
  // dynamic property are the styling contract.  No colour is set here.
  browser_ = new QTextBrowser(this);
  browser_->setObjectName(QStringLiteral("msgBrowser"));
  browser_->setFrameShape(QFrame::NoFrame);
  browser_->setReadOnly(true);
  browser_->setUndoRedoEnabled(false);
  // Selectable text, nothing else: the bubble must not become an edit field or
  // steal the list's scroll wheel.
  browser_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
  browser_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  browser_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  browser_->setLineWrapMode(QTextEdit::WidgetWidth);
  browser_->document()->setDocumentMargin(documentMargin_);
  browser_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

  // Right-click menu ported from lite-harness MessageBubbleWidget::makeTextView:
  // a rebuilt-on-demand FluPMenu (same menu class the tray uses, so the FluentUI
  // look comes for free).  Copy is only offered while a selection exists; Select
  // All only while there is anything to select.  Rebuilding per popup also means
  // no LanguageChange handling is needed for the two tr() strings.
  browser_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(browser_, &QTextBrowser::customContextMenuRequested, this,
          [this, browser = browser_](const QPoint &pos)
          {
            auto menu = new FluPMenu(this);

            auto addAction = [menu, browser](FluAwesomeType icon, const QString &text,
                                             const QKeySequence &shortcut, bool enabled,
                                             const std::function<void()> &handler)
            {
              auto action = new FluAction(icon, text, menu);
              action->setShortcut(shortcut);
              action->setEnabled(enabled);
              menu->addAction(action);
              QObject::connect(action, &QAction::triggered, menu, handler);
            };

            addAction(FluAwesomeType::Copy, tr("复制"), QKeySequence::Copy,
                      browser->textCursor().hasSelection(), [browser]() { browser->copy(); });
            addAction(FluAwesomeType::SelectAll, tr("全选"), QKeySequence::SelectAll,
                      !browser->toPlainText().isEmpty(), [browser]() { browser->selectAll(); });

            menu->exec(browser->mapToGlobal(pos));
            menu->deleteLater();
          });

  // The role decides the alignment only; the widget always spans the list width
  // so that the two roles differ by side, not by available space.
  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(kSideGutter, 0, kSideGutter, 0);
  row->setSpacing(0);
  if (role_ == User)
  {
    row->addWidget(browser_, 0, Qt::AlignRight);
  }
  else
  {
    browser_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row->addWidget(browser_, 0, Qt::AlignLeft);
  }

  // The selector is #msgBrowser[role=...]: object name and property must sit on
  // the same widget, i.e. the text browser, not this outer container.
  browser_->setProperty("role", role_ == User ? QStringLiteral("User") : QStringLiteral("Assistant"));

  // The document knows its own height once the wrap width is fixed, so every
  // relayout of the text is an opportunity to drop the vertical scrollbar.
  // Qt 6 moved the size notification off QTextDocument ("sizeChanged" is gone)
  // onto the layout that paints it, which QTextEdit installs on its document in
  // its own constructor -- hence the null check rather than a bare dereference.
  if (QAbstractTextDocumentLayout *layout = browser_->document()->documentLayout())
  {
    connect(layout, &QAbstractTextDocumentLayout::documentSizeChanged, this,
            &MessageBubble::updateHeight);
  }
}

void MessageBubble::setContent(const QString &content, bool asMarkdown)
{
  // Same dispatch as lite-harness MessageBubbleWidget::setContent: the user's own
  // line never goes through the markup parser, an assistant reply only does when
  // asMarkdown says so.  Qt's markdown importer emits a QTextDocument, not HTML,
  // so model output cannot inject widgets or scripts into the bubble.
  if (role_ == User || !asMarkdown)
  {
    browser_->setPlainText(content);
  }
  else
  {
    browser_->setMarkdown(content);
  }
  relayout();
}

QString MessageBubble::content() const
{
  return browser_->toPlainText();
}

void MessageBubble::setMaxBubbleWidth(int width)
{
  if (width == maxBubbleWidth_)
  {
    return;
  }
  maxBubbleWidth_ = width;
  relayout();
}

void MessageBubble::relayout()
{
  if (maxBubbleWidth_ <= 0)
  {
    return; // nothing to measure against until the page has a width
  }

  // The bubble hugs its text: measure the longest visual line and cap it.  A
  // single line wider than the cap wraps, which is what the cap is for.
  const QFontMetrics fm(browser_->font());
  int natural = 0;
  const QStringList lines = browser_->toPlainText().split(QChar('\n'));
  for (const QString &line : lines)
  {
    natural = qMax(natural, fm.horizontalAdvance(line));
  }

  const int chrome = 2 * documentMargin_ + 2;
  const int width = qBound(kMinBubbleWidth, natural + chrome, maxBubbleWidth_);
  browser_->setFixedWidth(width);
  updateHeight();
}

void MessageBubble::updateHeight()
{
  if (relayoutGuard_)
  {
    return;
  }
  relayoutGuard_ = true;

  // documentSize() already includes the document margin, i.e. the text height
  // plus the top and bottom padding.
  const int height = int(std::ceil(browser_->document()->size().height())) + kHeightSlack;
  browser_->setFixedHeight(qMax(height, browser_->fontMetrics().lineSpacing() + 2 * documentMargin_));

  relayoutGuard_ = false;
}
