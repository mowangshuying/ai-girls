#include "SettingsPage.h"
#include "Pet.h" // petsettings::kLanguage

#include <FluComboBox.h>
#include <FluHyperLinkButton.h>
#include <FluLabel.h>
#include <FluSettingsSelectBox.h>
#include <FluSettingsVersionBox.h>
#include <FluThemeUtils.h>

#include <QIcon>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

SettingsPage::SettingsPage(QWidget* parent /*= nullptr*/) : QWidget(parent)
{
    // Plain QWidget + WA_StyledBackground: the #settingsPage rule in
    // AiGirlsGarden.qss gives the page the same card look as the other
    // navigation pages (repo rule: pages avoid FluWidget's palette drift).
    setObjectName(QStringLiteral("settingsPage"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(35, 35, 35, 35);
    layout->setSpacing(12);
    layout->setAlignment(Qt::AlignTop);

    titleLabel_ = new FluLabel(FluLabelStyle::TitleTextBlockStyle, this);
    layout->addWidget(titleLabel_);

    // ---- theme ----
    themeSectionLabel_ = new FluLabel(FluLabelStyle::SubTitleTextBlockStyle, this);
    layout->addWidget(themeSectionLabel_);

    themeBox_ = new FluSettingsSelectBox(this);
    themeBox_->setIcon(FluAwesomeType::Color);
    themeBox_->getComboBox()->addItem(tr("浅色"));
    themeBox_->getComboBox()->addItem(tr("深色"));
    // Proper noun, not tr()-wrapped: identical text in either language.
    themeBox_->getComboBox()->addItem(QStringLiteral("Atom One Dark"));
    // FluTheme is Light=0 / Dark=1 / AtomOneDark=2 (utils/FluThemeUtils.h),
    // so the enum value IS the combo row -- same mapping the gallery
    // reference relies on.
    {
        QSignalBlocker blocker(themeBox_->getComboBox());
        themeBox_->getComboBox()->setCurrentIndex(
            static_cast<int>(FluThemeUtils::getUtils()->getTheme()));
    }
    layout->addWidget(themeBox_);
    connect(themeBox_->getComboBox(), &FluComboBox::currentIndexChanged, this, [this](int index) {
        // setTheme persists through FluConfigUtils (same store the title-bar
        // FluThemeButton already uses) and broadcasts themeChanged; no extra
        // app-side persistence here.
        FluThemeUtils::getUtils()->setTheme(static_cast<FluTheme>(index));
    });
    // The title-bar FluThemeButton cycles the same enum without touching this
    // combo; mirror every theme change back into it (blocked, so the write
    // cannot look like a user edit and cannot loop).
    connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this, [this](FluTheme theme) {
        QSignalBlocker blocker(themeBox_->getComboBox());
        themeBox_->getComboBox()->setCurrentIndex(static_cast<int>(theme));
    });

    layout->addSpacing(24);

    // ---- language ----
    languageSectionLabel_ = new FluLabel(FluLabelStyle::SubTitleTextBlockStyle, this);
    layout->addWidget(languageSectionLabel_);

    languageBox_ = new FluSettingsSelectBox(this);
    languageBox_->setIcon(FluAwesomeType::Globe);
    // The rows are locale codes, deliberately not tr()-wrapped: they name the
    // two languages themselves and must read identically in either language
    // (the gallery reference wraps them in tr() for no benefit).
    languageBox_->getComboBox()->addItem(QStringLiteral("en-US"));
    languageBox_->getComboBox()->addItem(QStringLiteral("zh-CN"));
    {
        QSettings settings;
        const QString current = settings
                                    .value(QLatin1String(petsettings::kLanguage), QStringLiteral("zh-CN"))
                                    .toString();
        languageBox_->getComboBox()->setCurrentIndex(current == QLatin1String("en-US") ? 0 : 1);
    }
    layout->addWidget(languageBox_);

    layout->addSpacing(24);

    // ---- about ----
    aboutSectionLabel_ = new FluLabel(FluLabelStyle::SubTitleTextBlockStyle, this);
    layout->addWidget(aboutSectionLabel_);

    versionBox_ = new FluSettingsVersionBox(this);
    // The designed app mark (winres/app-icon.png), not a sprite frame --
    // character assets carry licensing constraints.
    versionBox_->getIconLabel()->setPixmap(QIcon(QStringLiteral(":/app/app-icon.png")).pixmap(40, 40));
    versionBox_->getIconLabel()->setFixedSize(40, 40);

    repoLink_ = new FluHyperLinkButton(QStringLiteral("https://github.com/mowangshuying/ai-girls-garden"), this);
    versionBox_->addWidget(repoLink_);
    versionBox_->addVSplitLine();
    fluentUiLink_ = new FluHyperLinkButton(QStringLiteral("https://github.com/mowangshuying/FluentUI"), this);
    versionBox_->addWidget(fluentUiLink_);
    layout->addWidget(versionBox_);

    layout->addStretch();

    // Connected AFTER the initial index is restored above: wiring first would
    // turn the restore into a spurious "user changed the language" event.
    connect(languageBox_->getComboBox(), &FluComboBox::currentIndexChanged, this, [this](int index) {
        const QString code = (index == 0) ? QStringLiteral("en-US") : QStringLiteral("zh-CN");
        QSettings settings;
        settings.setValue(QLatin1String(petsettings::kLanguage), code);
        emit languageChanged(code);
    });

    retranslateUi();
}

void SettingsPage::retranslateUi()
{
    titleLabel_->setText(tr("设置"));
    themeSectionLabel_->setText(tr("外观"));
    themeBox_->setTitleInfo(tr("应用主题"), tr("选择应用显示的配色主题。"));
    // setItemText (not clear+addItem): keeps the current index and the
    // blocked-signal contract; row 2 is the untranslated proper noun.
    themeBox_->getComboBox()->setItemText(0, tr("浅色"));
    themeBox_->getComboBox()->setItemText(1, tr("深色"));
    languageSectionLabel_->setText(tr("语言"));
    languageBox_->setTitleInfo(tr("界面语言"), tr("选择界面显示的语言。"));
    aboutSectionLabel_->setText(tr("关于"));
    versionBox_->getTitleLabel()->setText(tr("AI 娘花园 桌面宠物"));
    versionBox_->getInfoLabel()->setText(tr("素材与组件版权归各自所有者，详见仓库 ATTRIBUTION.md。"));
#ifdef AGG_APP_VERSION
    versionBox_->getVersionLabel()->setText(QStringLiteral(AGG_APP_VERSION));
#else
    versionBox_->getVersionLabel()->setText(QStringLiteral("0.1.0"));
#endif
    repoLink_->setText(tr("项目仓库"));
    fluentUiLink_->setText(tr("UI 组件：FluentUI"));
}
