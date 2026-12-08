#include "MessageBubble.h"

#include <QAbstractTextDocumentLayout>
#include <QChar>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QStringList>
#include <QTextBrowser>
#include <QTextDocument>

#include <cmath>

namespace {

// The bubble's inner padding comes from the document margin rather than from
// QSS padding: styling a QTextEdit with QSS padding shifts the viewport and
// fights the fixed height computed from the document layout.
constexpr int kDocumentMargin = 10;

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
    : QWidget(parent), role_(role)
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
  browser_->document()->setDocumentMargin(kDocumentMargin);
  browser_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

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

  setProperty("role", role_ == User ? QStringLiteral("User") : QStringLiteral("Assistant"));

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

void MessageBubble::setText(const QString &text)
{
  // Plain text on purpose: model output may contain anything, and it must never
  // be parsed as HTML.
  browser_->setPlainText(text);
  relayout();
}

QString MessageBubble::text() const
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

  const int chrome = 2 * kDocumentMargin + 2;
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
  browser_->setFixedHeight(qMax(height, browser_->fontMetrics().lineSpacing() + 2 * kDocumentMargin));

  relayoutGuard_ = false;
}
