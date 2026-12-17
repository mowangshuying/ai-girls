#include "MessageBubble.h"

#include <QAbstractTextDocumentLayout>
#include <QChar>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QResizeEvent>
#include <QStringList>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>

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

// Coalescing window for relayout during a stream.  Deltas can arrive far faster
// than the eye needs; re-measuring the document at most every 50 ms keeps the
// GUI thread cheap without visibly lagging the text.  Matches lite-harness'
// MessageBubbleWidget throttle.
constexpr int kStreamResizeMs = 50;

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
  // P2-1 (2026-12-17): a click on the reply or status text used to move the focus
  // into the browser -- the composer lost its caret and Enter no longer sent.
  // Text stays selectable; the browser just never takes keyboard focus.
  browser_->setFocusPolicy(Qt::NoFocus);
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

  // Front-edge throttled relayout for the streaming path.  appendText starts it
  // only when idle, so a burst of deltas collapses into at most one re-measure
  // per interval.  It is single-shot; a delta arriving after the timeout re-arms.
  resizeTimer_ = new QTimer(this);
  resizeTimer_->setSingleShot(true);
  resizeTimer_->setInterval(kStreamResizeMs);
  connect(resizeTimer_, &QTimer::timeout, this, &MessageBubble::relayout);
}

void MessageBubble::setContent(const QString &content, bool asMarkdown)
{
  // This is the non-streaming path (user messages, local echoes, and any whole
  // text handed in at once).  Mark the bubble as not streaming and already
  // rendered so a later finishStreaming() would not double-paint, and clear the
  // measure cache so relayout recomputes from scratch.
  streaming_ = false;
  plainRendered_ = true;
  lastWidth_ = -1;
  lastHeight_ = -1;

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

void MessageBubble::startStreaming(const QString &placeholder)
{
  streaming_ = true;
  plainRendered_ = false;
  liveText_.clear();
  lastWidth_ = -1;
  lastHeight_ = -1;

  // The placeholder is a transient affordance only; it lives in the view but
  // never in liveText_, so appendText's drop step and streamedText() both stay
  // clean of it.
  browser_->setPlainText(placeholder);
  relayout();
}

void MessageBubble::appendText(const QString &delta)
{
  if (!streaming_ || delta.isEmpty())
  {
    return;
  }

  // Drop the placeholder on the very first real byte, and only before the
  // ledger grows -- otherwise liveText_.isEmpty() is already false and the
  // stale "processing" text would be baked into the final markdown.
  if (liveText_.isEmpty() && !browser_->document()->isEmpty())
  {
    browser_->clear();
  }

  liveText_ += delta;

  // Append as plain text at the cursor end.  No setMarkdown() during the stream:
  // re-parsing the whole document on every delta is O(n^2) and would flicker on
  // incomplete markup.  Qt keeps the undo stack empty because the browser has
  // setUndoRedoEnabled(false) (constructor) -- the lite-harness memory lesson.
  QTextCursor cursor = browser_->textCursor();
  cursor.movePosition(QTextCursor::End);
  cursor.insertText(delta);
  browser_->setTextCursor(cursor);

  // Coalesced relayout rather than one per delta.
  if (!resizeTimer_->isActive())
  {
    resizeTimer_->start();
  }
}

void MessageBubble::finishStreaming()
{
  streaming_ = false;
  resizeTimer_->stop();

  // Idempotent: if the stream already finalised (or setContent ran), the view
  // holds the rendered text and we must not re-parse it.
  if (!plainRendered_)
  {
    if (role_ == Assistant && !liveText_.isEmpty())
    {
      browser_->setMarkdown(liveText_);
    }
    else
    {
      browser_->setPlainText(liveText_);
    }
    plainRendered_ = true;
  }

  // Force a final measure now that the wrap width may change under markdown.
  lastWidth_ = -1;
  lastHeight_ = -1;
  relayout();
}

void MessageBubble::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);

  // Only a width change is worth re-measuring.  Our own relayout sets the
  // browser height, which propagates here as a height-only resize; reacting to
  // it would relayout in a loop.  The page's updateBubbleWidths drives the real
  // width changes through setMaxBubbleWidth instead.
  if (event->oldSize().width() == event->size().width())
  {
    return;
  }
  relayout();
}

QString MessageBubble::content() const
{
  return browser_->toPlainText();
}

int MessageBubble::displayLines() const
{
  // The rendered height divided by the line spacing, not a count of '\n': the
  // document already wrapped the text at the fixed width, and its size includes the
  // document margin (see updateHeight), so the margin comes back out before the
  // division. Never below one -- an empty or single-word bubble still gets a beat.
  const int lineSpacing = browser_->fontMetrics().lineSpacing();
  if (lineSpacing <= 0)
    return 1;
  const qreal content = browser_->document()->size().height() - 2 * documentMargin_;
  return qMax(1, int(std::ceil(content / qreal(lineSpacing))));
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

  // Streaming fast path: once the bubble is pinned at its cap and the cap has
  // not changed, appended text can only wrap within it, so the hugging width is
  // settled.  Skip the per-line QFontMetrics scan entirely and just re-measure
  // the height.  finishStreaming()/setMaxBubbleWidth()/setContent() reset
  // lastWidth_ to force a fresh scan when the geometry can actually move.
  if (streaming_ && lastWidth_ == maxBubbleWidth_)
  {
    updateHeight();
    return;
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

  // setFixedWidth invalidates the whole layout even for the same value; during a
  // stream the width often stops changing once text hits the cap, so skip the
  // redundant set.  updateHeight still runs: the document may have grown taller
  // at the same width.
  if (width != lastWidth_)
  {
    browser_->setFixedWidth(width);
    lastWidth_ = width;
  }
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
  const int finalHeight = qMax(height, browser_->fontMetrics().lineSpacing() + 2 * documentMargin_);

  // Same reason as the width guard: a repeated setFixedHeight for an unchanged
  // value costs a layout pass we do not need, and on a stream it would compound.
  if (finalHeight != lastHeight_)
  {
    browser_->setFixedHeight(finalHeight);
    lastHeight_ = finalHeight;
  }

  relayoutGuard_ = false;
}
