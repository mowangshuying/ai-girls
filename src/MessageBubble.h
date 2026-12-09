#pragma once

#include <QString>
#include <QWidget>

class QHBoxLayout;
class QTextBrowser;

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

  // Upper bound for the bubble itself, called by the page on resize.  The
  // bubble is narrower than this whenever the text is short enough to fit.
  void setMaxBubbleWidth(int width);

  Role role() const { return role_; }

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
};
