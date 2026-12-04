#pragma once

#include <FluFrameLessWidget.h>

class AiGirlsGarden : public FluFrameLessWidget
{
    Q_OBJECT 
public:
    AiGirlsGarden(QWidget *parent = nullptr);

    void onThemeChanged();
};