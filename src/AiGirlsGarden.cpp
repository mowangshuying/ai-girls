#include "AiGirlsGarden.h"
#include <FluUtils.h>
#include <FluThemeButton.h>
#include <FluLabel.h>
#include <FluStackedLayout.h>
#include <FluVNavigationView.h>
#include <FluVNavigationSettingsItem.h>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QMouseEvent>
#include <QVBoxLayout>
#include <QWindow>
#include <FramelessHelper/Core/framelessmanager.h>
#include <FramelessHelper/Widgets/framelesswidgetshelper.h>
#include <FramelessHelper/Widgets/standardsystembutton.h>
#include <FramelessHelper/Widgets/standardtitlebar.h>

FRAMELESSHELPER_USE_NAMESPACE

namespace {
// Placeholder page: a plain QWidget with a title and a one-line body. Kept as
// QWidget (not FluWidget) on purpose -- FluWidget would paint its own palette
// background and drift from the window colour in dark themes. The page is
// styled from AiGirlsGarden.qss instead, mirroring how the FluentUI gallery
// gives every page its own background/border rules; WA_StyledBackground is
// what makes a plain QWidget honour a qss background at all (without it the
// rule is silently ignored). Colours follow the gallery's one-step-lighter
// than the window tile, so the content area reads as a card.
QWidget* makePlaceholderPage(const QString& title, const QString& body)
{
    auto page = new QWidget;
    page->setObjectName(QStringLiteral("placeholderPage"));
    page->setAttribute(Qt::WA_StyledBackground, true);
    auto layout = new QVBoxLayout(page);
    layout->setContentsMargins(24, 24, 24, 24);
    layout->setSpacing(8);
    auto titleLabel = new FluLabel(FluLabelStyle::TitleTextBlockStyle, page);
    titleLabel->setText(title);
    auto bodyLabel = new FluLabel(FluLabelStyle::BodyTextBlockStyle, page);
    bodyLabel->setText(body);
    layout->addWidget(titleLabel);
    layout->addWidget(bodyLabel);
    layout->addStretch();
    return page;
}
} // namespace

AiGirlsGarden::AiGirlsGarden(QWidget *parent) : FluFrameLessWidget(parent)
{
    setWindowTitle(tr("ai-girls-garden"));
    resize(1000, 800);

    // FluFrameLessWidget::initialize() stamps a generic Computer icon onto the
    // window (and StandardTitleBar paints it at the left of the title bar),
    // which would override the application-level icon. Replace it with the
    // app's own mark: winres/app-icon.png, embedded as :/app/app-icon.png.
    setWindowIcon(QIcon(QStringLiteral(":/app/app-icon.png")));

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

    // Navigation rail, same assembly as FluGalleryWindow: a keyed
    // FluStackedLayout beside a FluVNavigationView inside the frameless
    // content row. Icon-text items emit keyChanged(key) on click; the
    // bottom settings row only emits its own itemClicked, so it needs a
    // separate connection.
    navView_ = new FluVNavigationView(this);
    pages_ = new FluStackedLayout;
    m_contentLayout->addWidget(navView_);
    m_contentLayout->addLayout(pages_, 1);

    navView_->insertIconTextItem(FluAwesomeType::Home, tr("首页"), QStringLiteral("HomePage"));
    navView_->insertIconTextItem(FluAwesomeType::Game, tr("动作"), QStringLiteral("ActionsPage"));
    auto settingsItem = new FluVNavigationSettingsItem(FluAwesomeType::Settings, tr("设置"), this);
    settingsItem->setKey(QStringLiteral("SettingPage"));
    navView_->addItemToBottomLayout(settingsItem);

    // Rail width: gallery default is 300, this app wants a slimmer 226.
    // Must run AFTER every item is inserted -- setViewWidth resizes the rail
    // itself and pushes the new item width through getAllItems() (menu
    // button, search box, icon-text rows, bottom settings row). Items added
    // later would keep their creation-time width, and addItemToBottomLayout
    // alone never touches width (the settings item is born fixed at 180).
    navView_->setViewWidth(226);

    pages_->addWidget(QStringLiteral("HomePage"), makePlaceholderPage(tr("首页"), tr("桌宠状态概览（占位页）。")));
    pages_->addWidget(QStringLiteral("ActionsPage"), makePlaceholderPage(tr("动作"), tr("动作库浏览（占位页）。")));
    pages_->addWidget(QStringLiteral("SettingPage"), makePlaceholderPage(tr("设置"), tr("应用设置（占位页）。")));
    pages_->setCurrentWidget(QStringLiteral("HomePage"));

    connect(navView_, &FluVNavigationView::keyChanged, this, [this](const QString& key) {
        pages_->setCurrentWidget(key);
    });
    connect(settingsItem, &FluVNavigationSettingsItem::itemClicked, this, [this] {
        pages_->setCurrentWidget(QStringLiteral("SettingPage"));
    });

    // Dragging fallback: WM_NCHITTEST on this window answers HTCLIENT across
    // the whole title bar (measured), so framelesshelper's HTCAPTION path is
    // not reachable here. Pressing the bare bar therefore starts a system move
    // explicitly -- the same pattern Qt's own frameless examples use. The
    // filter sits on the title bar widget itself: presses on child controls
    // (theme/min/max/close buttons) are consumed by those widgets and never
    // reach it, so buttons keep working.
    m_titleBar->installEventFilter(this);

    onThemeChanged();
    connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this, [=](FluTheme theme) {
        onThemeChanged();
    });
}

bool AiGirlsGarden::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_titleBar && event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            if (auto *handle = windowHandle()) {
                std::ignore = handle->startSystemMove();
            }
        }
    }
    return FluFrameLessWidget::eventFilter(obj, event);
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
