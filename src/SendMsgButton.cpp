#include "SendMsgButton.h"

#include <FluDef.h>
#include <FluIconUtils.h>
#include <FluStyleSheetUtils.h>
#include <FluThemeUtils.h>

#include <QSize>
#include <QStyle>

namespace
{
// lite-harness reads these from its LayoutConst table. ai-girls has no such
// table (and the composer row here already measured 32px before the port), so the
// numbers are local literals; the matching border-radius lives in
// stylesheet/<theme>/SendMsgButton.qss and must stay half of kButtonSize.
constexpr int kButtonSize = 32;
constexpr int kIconSize = 20;
} // namespace

SendMsgButton::SendMsgButton(QWidget *parent) : QPushButton(parent)
{
  setFixedSize(kButtonSize, kButtonSize);
  setIconSize(QSize(kIconSize, kIconSize));
  setCursor(Qt::PointingHandCursor);
  // The ctor seeds both strings because the first setTurnBusy(false) from the host
  // early-returns on the unchanged state, so setStopMode would never run and the
  // button would ship without a tooltip.
  setToolTip(tr("发送"));
  setAccessibleName(tr("发送"));

  // lite-harness binds its QSS through a ThemeAware helper that does not exist
  // here. ai-girls has the same effect with FluWidget's own mechanism, but this
  // button is a plain QPushButton, so it refreshes itself on theme change.
  FluStyleSheetUtils::setQssByFileName(QStringLiteral("SendMsgButton.qss"), this,
                                       FluThemeUtils::getUtils()->getTheme());
  connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this,
          [this](FluTheme theme)
          {
            FluStyleSheetUtils::setQssByFileName(QStringLiteral("SendMsgButton.qss"), this, theme);
            updateIcon();
          });

  updateIcon();
}

SendMsgButton::~SendMsgButton() = default;

void SendMsgButton::setStopMode(bool stop)
{
  if (m_stopMode == stop)
    return; // no redundant polish, no redundant repaint
  m_stopMode = stop;
  // Single source for both user-visible names: the host used to own the tooltip
  // and skip it whenever the busy flag did not actually change.
  setToolTip(stop ? tr("停止") : tr("发送"));
  setAccessibleName(stop ? tr("停止") : tr("发送"));
  setProperty("stopMode", stop);
  style()->unpolish(this);
  style()->polish(this);
  updateIcon();
}

void SendMsgButton::retranslateUi()
{
  setToolTip(m_stopMode ? tr("停止") : tr("发送"));
  setAccessibleName(m_stopMode ? tr("停止") : tr("发送"));
}

void SendMsgButton::updateIcon()
{
  // The pen is always white, never the theme foreground: the accent fill is a
  // mid-tone in every theme, and a dark glyph on the red stop state would fall
  // below the contrast floor. The QSS cannot recolour an icon, hence the pen here.
  setIcon(FluIconUtils::getFluentIcon(m_stopMode ? FluAwesomeType::Stop : FluAwesomeType::Send,
                                      Qt::white));
}
