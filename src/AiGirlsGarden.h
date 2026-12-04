#pragma once

#include <FluFrameLessWidget.h>

class FluVNavigationView;
class FluStackedLayout;

class AiGirlsGarden : public FluFrameLessWidget
{
    Q_OBJECT 
public:
    AiGirlsGarden(QWidget *parent = nullptr);

    void onThemeChanged();

protected:
    // Left-press on the bare title bar starts a system move. framelesshelper's
    // WM_NCHITTEST path does not hand us HTCAPTION here (measured: HTCLIENT
    // everywhere on the bar, drag delta 0), so the drag is driven explicitly.
    // Child controls (theme/min/max/close buttons) consume their own presses
    // and never reach this filter.
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    FluVNavigationView* navView_ = nullptr;
    FluStackedLayout* pages_ = nullptr;
};