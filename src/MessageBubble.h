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

  // Always plain text: the model's output is never interpreted as markup.
  void setText(const QString &text);
  QString text() const;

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
  int maxBubbleWidth_ = 0;
  bool relayoutGuard_ = false; // document sizeChanged must not recurse
};
