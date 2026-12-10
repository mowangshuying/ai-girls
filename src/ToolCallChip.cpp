#include "ToolCallChip.h"

#include <QHBoxLayout>
#include <QLabel>

ToolCallChip::ToolCallChip(const QString &toolName, const QString &argument,
                           QWidget *parent)
    : QWidget(parent)
{
  setObjectName(QStringLiteral("toolCallChip"));
  // Same rule as every page: a plain QWidget silently ignores QSS backgrounds
  // without this.
  setAttribute(Qt::WA_StyledBackground, true);

  // The lite-harness tool-block row: coloured tool badge, state word, check
  // mark, then the argument. All single-line (see the class comment for the
  // word-wrap collapse this avoids).
  auto *badge = new QLabel(toolName, this);
  badge->setObjectName(QStringLiteral("toolCallBadge"));
  auto *state = new QLabel(tr("已表演"), this);
  state->setObjectName(QStringLiteral("toolCallState"));
  auto *check = new QLabel(QStringLiteral("\u2713"), this);
  check->setObjectName(QStringLiteral("toolCallCheck"));
  auto *arg = new QLabel(argument, this);
  arg->setObjectName(QStringLiteral("toolCallArg"));

  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(10, 6, 10, 6);
  row->setSpacing(8);
  // The badge must NOT fill the row vertically: a QLabel that stretches paints
  // its QSS background over the whole chip height, which is what made the first
  // cut read as a fat slab. Centre it instead so it stays a small tag, the way
  // lite-harness' tool badges do.
  row->addWidget(badge, 0, Qt::AlignVCenter);
  row->addWidget(state, 0, Qt::AlignVCenter);
  row->addWidget(check, 0, Qt::AlignVCenter);
  row->addWidget(arg, 1, Qt::AlignVCenter);
}
