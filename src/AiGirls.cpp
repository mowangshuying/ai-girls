#include "AiGirls.h"
#include "ActionsPage.h"
#include "AppConfig.h"
#include "ChatPage.h"
#include "SettingsPage.h"
#include <FluUtils.h>
#include <FluThemeButton.h>
#include <FluLabel.h>
#include <FluStackedLayout.h>
#include <FluVNavigationIconTextItem.h>
#include <FluVNavigationView.h>
#include <FluVNavigationSettingsItem.h>
#include <QApplication>
#include <QDebug>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QMouseEvent>
#include <QTranslator>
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
// styled from AiGirls.qss instead, mirroring how the FluentUI gallery
// gives every page its own background/border rules; WA_StyledBackground is
// what makes a plain QWidget honour a qss background at all (without it the
// rule is silently ignored). Colours follow the gallery's one-step-lighter
// than the window tile, so the content area reads as a card.
// The two labels are handed back through out-params so retranslateUi() can
// re-run their tr() calls after a language swap.
QWidget* makePlaceholderPage(const QString& title, const QString& body,
                             FluLabel** titleOut, FluLabel** bodyOut)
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
    *titleOut = titleLabel;
    *bodyOut = bodyLabel;
    return page;
}
} // namespace

AiGirls::AiGirls(Pet *pet, QWidget *parent) : FluFrameLessWidget(parent), pet_(pet)
{
    // The translator has to exist before the first tr() call below, so a
    // saved en-US choice is already reflected while the UI is being built.
    // zh-CN is the source language: no translator, tr() returns the literals.
    translator_ = new QTranslator(this);
    applyLanguage(appConfig::language(QStringLiteral("zh-CN")));

    setWindowTitle(tr("ai娘"));
    resize(1000, 800);

    // FluFrameLessWidget::initialize() stamps a generic Computer icon onto the
    // window (and StandardTitleBar paints it at the left of the title bar),
    // which would override the application-level icon. Replace it with the
    // app's own mark: res/app-icon.png, embedded as :/app/app-icon.png.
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

    homeItem_ = navView_->insertIconTextItem(FluAwesomeType::Home, tr("首页"), QStringLiteral("HomePage"));
    actionsItem_ = navView_->insertIconTextItem(FluAwesomeType::Game, tr("动作"), QStringLiteral("ActionsPage"));
    // Chat is deliberately a SINGLE conversation for the pet (user decision
    // 2026-12-08): no session list, no session management -- that shape
    // belongs to coding-agent frameworks, not to a companion. Page is a
    // placeholder until a model-backed conversation is ever built.
    chatItem_ = navView_->insertIconTextItem(FluAwesomeType::ChatBubbles, tr("会话"), QStringLiteral("ChatPage"));
    settingsItem_ = new FluVNavigationSettingsItem(FluAwesomeType::Settings, tr("设置"), this);
    settingsItem_->setKey(QStringLiteral("SettingPage"));
    navView_->addItemToBottomLayout(settingsItem_);

    // The gallery rail ships a search box above the items; this app has no
    // search semantics (a handful of pages, all reachable by click), so it is
    // hidden through the control's own API -- the submodule stays untouched.
    // Nothing shows it again: only setOnlyCollapseView() calls showSearchItem
    // and we never call that. setViewWidth below still pushes a width onto
    // the hidden item, which is harmless (hidden widgets take no layout
    // space).
    navView_->hideSearchItem();

    // Rail width: gallery default is 300, this app wants a slimmer 226.
    // Must run AFTER every item is inserted -- setViewWidth resizes the rail
    // itself and pushes the new item width through getAllItems() (menu
    // button, search box, icon-text rows, bottom settings row). Items added
    // later would keep their creation-time width, and addItemToBottomLayout
    // alone never touches width (the settings item is born fixed at 180).
    navView_->setViewWidth(226);

    pages_->addWidget(QStringLiteral("HomePage"),
                      makePlaceholderPage(tr("首页"), tr("桌宠状态概览（占位页）。"), &homeTitle_, &homeBody_));
    // The 动作 page is real now: the whole pack as a grid of squares, click to play
    // (see ActionsPage). It needs the pet in both directions -- playback on click and the
    // current base action to highlight -- so it is built with that pointer. Its strings
    // live in the page, like the chat page below.
    actionsPage_ = new ActionsPage(pet_);
    pages_->addWidget(QStringLiteral("ActionsPage"), actionsPage_);
    // The 会话 page is real now: bubbles + one non-streaming request per turn,
    // gated on the user's own endpoint (see ChatPage). Its strings live in the
    // page itself, so retranslateUi() is called on it instead of storing labels.
    chatPage_ = new ChatPage;
    pages_->addWidget(QStringLiteral("ChatPage"), chatPage_);
    // The settings page is real now (language switch + about), modeled on the
    // FluentUI gallery's FluSettingPage. It persists the language choice
    // itself and only tells us to swap the translator.
    settingsPage_ = new SettingsPage;
    pages_->addWidget(QStringLiteral("SettingPage"), settingsPage_);
    pages_->setCurrentWidget(QStringLiteral("HomePage"));

    connect(navView_, &FluVNavigationView::keyChanged, this, [this](const QString& key) {
        pages_->setCurrentWidget(key);
    });
    connect(settingsItem_, &FluVNavigationSettingsItem::itemClicked, this, [this] {
        pages_->setCurrentWidget(QStringLiteral("SettingPage"));
    });
    connect(settingsPage_, &SettingsPage::languageChanged, this, [this](const QString& code) {
        applyLanguage(code);
        retranslateUi();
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

bool AiGirls::eventFilter(QObject *obj, QEvent *event)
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

void AiGirls::onThemeChanged()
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
    FluStyleSheetUtils::setQssByFileName(QStringLiteral("AiGirls.qss"), this,
                                         FluThemeUtils::getUtils()->getTheme());
}

void AiGirls::applyLanguage(const QString& code)
{
    // zh-CN is the source language: removing the translator makes every tr()
    // call fall back to its Chinese literal. en-US loads the catalog compiled
    // by lrelease from i18n/ai-girls_en_US.ts (embedded under :/i18n/
    // by the root CMakeLists, same mechanism as the app stylesheets).
    if (code == QLatin1String("en-US")) {
        if (translator_->load(QStringLiteral(":/i18n/ai-girls_en_US.qm")))
            qApp->installTranslator(translator_);
        else
            qWarning().noquote() << QStringLiteral("翻译资源加载失败，界面保持中文。");
    } else {
        // Removing a translator that was never installed is harmless.
        qApp->removeTranslator(translator_);
    }
    // Deliberately does NOT call retranslateUi(): the constructor runs this
    // before any widget exists (tr() then takes effect during construction),
    // and the runtime caller (the languageChanged lambda) retranslates right
    // after. install/removeTranslator also broadcasts QEvent::LanguageChange,
    // but only uic-generated code acts on it by itself.
}

void AiGirls::retranslateUi()
{
    setWindowTitle(tr("ai娘"));
    homeItem_->getLabel()->setText(tr("首页"));
    actionsItem_->getLabel()->setText(tr("动作"));
    chatItem_->getLabel()->setText(tr("会话"));
    settingsItem_->getLabel()->setText(tr("设置"));
    homeTitle_->setText(tr("首页"));
    homeBody_->setText(tr("桌宠状态概览（占位页）。"));
    actionsPage_->retranslateUi();
    chatPage_->retranslateUi();
    settingsPage_->retranslateUi();
}

