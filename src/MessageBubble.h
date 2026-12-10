#pragma once

#include <QString>
#include <QWidget>

class QHBoxLayout;
class QTextBrowser;
class QTimer;
class QResizeEvent;

// A single chat turn, drawn as a rounded bubble.
//
// Role only ever means two things visually: where the bubble sits and which QSS
// rule paints it.  Colours stay in stylesheet/<theme>/AiGirls.qss under
// #msgBrowser[role="..."]; this class never sets a palette or a stylesheet of
// its own.
class MessageBubble : public QWidget
{
  Q_OBJECT

public:
  enum Role
  {
    User,
    Assistant
  };

  explicit MessageBubble(Role role, QWidget *parent = nullptr);

  // Rendering follows the same two-role rule as lite-harness' MessageBubbleWidget:
  // the user's own line is *always* shown as plain text (typed prose may contain
  // * or _ or backticks that must never be reinterpreted as markup), while an
  // assistant reply is rendered as markdown when asMarkdown is set.  Markdown goes
  // through Qt's built-in parser, which produces a QTextDocument and never executes
  // HTML, so the injection risk stays low; local echoes pass asMarkdown = false so
  // their hard line breaks survive (CommonMark folds single newlines into spaces).
  void setContent(const QString &content, bool asMarkdown = true);
  QString content() const;

  // How many lines the text actually occupies at the current width. Wrapping counts:
  // a reply that is one source line but three visual ones needs three lines of
  // reading time. Used by the speech bubble to decide how long to stay on screen;
  // the page never reads it.
  int displayLines() const;

  // Streaming API, mirroring lite-harness MessageBubbleWidget.  The assistant
  // bubble is created the moment the request is sent (startStreaming paints an
  // optional placeholder), each SSE delta is appended with appendText as *plain*
  // text -- nothing is ever re-parsed as markdown mid-stream, so half a markup
  // token cannot flicker -- and finishStreaming renders the whole accumulated
  // text once.  There is deliberately no per-character timer: whatever the
  // network delivers is what shows, throttled only for relayout cost.
  void startStreaming(const QString &placeholder = QString());
  void appendText(const QString &delta);
  void finishStreaming();

  // The accumulated stream text.  The page writes this back to history, so it
  // must be the ledger (liveText_), NOT toPlainText() -- the latter would still
  // carry the "processing" placeholder if the stream never produced a byte.
  QString streamedText() const { return liveText_; }

  // Upper bound for the bubble itself, called by the page on resize.  The
  // bubble is narrower than this whenever the text is short enough to fit.
  void setMaxBubbleWidth(int width);

  Role role() const { return role_; }

protected:
  // Re-measure only on a width change.  The bubble's own height updates drive a
  // relayout internally; reacting to a height-only resize here would feed the
  // scroll view's resize back into itself (the setWidgetResizable loop lesson
  // from lite-harness updateSize).
  void resizeEvent(QResizeEvent *event) override;

private:
  // Recomputes the browser's fixed width (from the text and the cap) and its
  // fixed height (from the document layout).
  void relayout();
  void updateHeight();

  Role role_ = User;
  QTextBrowser *browser_ = nullptr;
  const int documentMargin_; // role-dependent: 10 for User, 4 for Assistant
  int maxBubbleWidth_ = 0;
  bool relayoutGuard_ = false; // document sizeChanged must not recurse

  // Streaming state.
  bool streaming_ = false;
  QString liveText_;       // ledger of everything appended this stream
  bool plainRendered_ = false; // final markdown/plain render already done (idempotent)
  QTimer *resizeTimer_ = nullptr; // 50 ms coalescer for relayout during stream
  int lastWidth_ = -1;     // last fixed width applied (skip no-op setFixedWidth)
  int lastHeight_ = -1;    // last fixed height applied (skip no-op setFixedHeight)
};
