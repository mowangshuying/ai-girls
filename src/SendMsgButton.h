#pragma once

#include <QPushButton>

// Round accent-filled send / stop control of the chat composer.
//
// Ported in class shape from the author's own lite-harness (src/SendMsgButton.h
// and .cpp): a QPushButton whose QSS is driven by the dynamic property
// "stopMode", with the tooltip and the accessible name owned here rather than by
// the host widget. Only the input control is ported; nothing from lite-harness's
// agent side comes with it.
//
// Two contract points worth keeping:
//   * The button is NEVER disabled. While a turn is in flight it is the stop
//     control, so greying it out would remove the only way to cancel.
//   * "stopMode" is deliberately not set in the constructor. Writing it there
//     would force a first unpolish/polish pass for a state the widget already
//     starts in; the QSS base rule is the send state.
class SendMsgButton : public QPushButton
{
  Q_OBJECT

public:
  explicit SendMsgButton(QWidget *parent = nullptr);
  ~SendMsgButton() override;

  // Switches between the send and the stop affordance: fill colour (via the
  // "stopMode" property), glyph, tooltip and accessible name. No-op when the
  // state is unchanged.
  void setStopMode(bool stop);

  bool isStopMode() const { return m_stopMode; }

  // Re-runs the tr() lookups held by the tooltip / accessible name.
  void retranslateUi();

protected:
  void updateIcon();

private:
  bool m_stopMode = false; // default is send; see the class comment
};
