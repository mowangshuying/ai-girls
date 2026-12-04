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

private:
    FluVNavigationView* navView_ = nullptr;
    FluStackedLayout* pages_ = nullptr;
};