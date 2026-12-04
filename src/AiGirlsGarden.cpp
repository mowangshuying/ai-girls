#include "AiGirlsGarden.h"
#include <FluUtils.h>
#include <FluThemeButton.h>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <FramelessHelper/Core/framelessmanager.h>
#include <FramelessHelper/Widgets/framelesswidgetshelper.h>
#include <FramelessHelper/Widgets/standardsystembutton.h>
#include <FramelessHelper/Widgets/standardtitlebar.h>

FRAMELESSHELPER_USE_NAMESPACE

AiGirlsGarden::AiGirlsGarden(QWidget *parent) : FluFrameLessWidget(parent)
{
    setWindowTitle(tr("AiGirlsGarden"));
    resize(1000, 800);

    // Embed FluThemeButton into the title bar, same insertion path as
    // FluGalleryWindow: the StandardTitleBar layout is
    // [stretch, VBox[HBox[min,max,close], stretch]], so index 1 -> index 0
    // reaches the button row and insertWidget(0, ...) puts the theme button
    // left of the minimize button. setHitTestVisible is mandatory -- without
    // it framelesshelper treats the button as draggable caption and clicks
    // never arrive. Height 36 matches the gallery (button is fixed 48x32).
    m_titleBar->setFixedHeight(36);
    if (auto hLayout = qobject_cast<QHBoxLayout *>(m_titleBar->layout());
        hLayout && hLayout->count() > 1) {
        if (auto vLayout = qobject_cast<QVBoxLayout *>(hLayout->itemAt(1)->layout());
            vLayout && vLayout->count() > 0) {
            if (auto buttonRow = qobject_cast<QHBoxLayout *>(vLayout->itemAt(0)->layout());
                buttonRow) {
                auto themeButton = new FluThemeButton;
                buttonRow->insertWidget(0, themeButton);
                FramelessWidgetsHelper::get(this)->setHitTestVisible(themeButton);
            }
        }
    }

    onThemeChanged();
    connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this, [=](FluTheme theme) {
        onThemeChanged();
    });
}

void AiGirlsGarden::onThemeChanged()
{
    const QColor foreground = FluThemeUtils::isLightTheme() ? QColor(Qt::black) : QColor(Qt::white);
    m_titleBar->chromePalette()->setTitleBarActiveBackgroundColor(Qt::transparent);
    m_titleBar->chromePalette()->setTitleBarInactiveBackgroundColor(Qt::transparent);
    m_titleBar->chromePalette()->setTitleBarActiveForegroundColor(foreground);
    m_titleBar->chromePalette()->setTitleBarInactiveForegroundColor(foreground);
    m_titleBar->minimizeButton()->setActiveForegroundColor(foreground);
    m_titleBar->closeButton()->setActiveForegroundColor(foreground);
    m_titleBar->maximizeButton()->setActiveForegroundColor(foreground);
    m_titleBar->show();

    // dir/theme/filename assembly happens inside FluStyleSheetUtils: the base
    // directory was probed by main.cpp (:/stylesheet/), the theme name comes
    // from FluThemeUtils -- the same path the FluentUI controls use. The qss
    // files are embedded by the root CMakeLists via qt_add_resources.
    FluStyleSheetUtils::setQssByFileName(QStringLiteral("AiGirlsGarden.qss"), this,
                                         FluThemeUtils::getUtils()->getTheme());
}
