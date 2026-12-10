#pragma once

#include <QWidget>

// One visible row of the display tool's call block (docs/ai娘设计.md §13.2-D,
// user decision 2026-12-10: a tool call must be visible, not silently stripped
// from the prose; the row shape follows lite-harness' tool-execution block --
// a coloured tool badge, a state word, a check mark, then the argument).
//
// This project has exactly ONE fixed tool with a single argument, so the block
// is one chip: `[display] 已表演 ✓ 动作名`. No spinner and no result row -- the
// protocol is single-round, and by the time this chip is rendered the
// performance itself is already on screen (or the name did not resolve, which
// the runtime log owns). The transcript keeps the raw `{{display:...}}` text;
// this widget is purely what the user sees of it.
//
// Styling comes from stylesheet/<theme>/AiGirls.qss (#toolCallChip /
// #toolCallBadge / #toolCallState / #toolCallCheck / #toolCallArg), the same
// file that paints the rest of the conversation page, so the three themes stay
// in sync. Every label is single-line on purpose: the first cut wrapped the
// argument, a QLabel with wordWrap collapses its width hint, and -- fed the
// not-yet-laid-out viewport width -- the whole chip squeezed into a vertical
// sliver. Short argument, one row, done.
class ToolCallChip : public QWidget
{
  Q_OBJECT

public:
  // `toolName` is the protocol name exactly as written in the call block
  // ("display") and stays untranslated on purpose; `argument` is the raw action
  // name the model wrote. The state word is the only UI string here.
  ToolCallChip(const QString &toolName, const QString &argument,
               QWidget *parent = nullptr);
};
