#include "SettingsPage.h"
#include "AppConfig.h"

#include <FluComboBox.h>
#include <FluHyperLinkButton.h>
#include <FluLabel.h>
#include <FluLineEdit.h>
#include <FluSettingsSelectBox.h>
#include <FluSettingsVersionBox.h>
#include <FluSpinBox.h>
#include <FluThemeUtils.h>

#include <QHideEvent>
#include <QIcon>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {

// The card shape FluentUI ships for settings rows (FluSettingsSelectBox) hard-codes a combo
// box on its right. The model-access rows need a text/number input instead, so this subclass
// removes the combo from the protected layout and lets the caller add any widget there.
// Subclassing -- rather than building a card from scratch -- is deliberate: the card visuals
// live in the submodule's FluSettingsSelectBox.qss, whose type selector also matches derived
// classes, and the inherited onThemeChanged() keeps reloading it on every theme flip. The
// input widgets themselves (FluLineEdit / FluSpinBox) carry their own theme-aware styles,
// so no new repo QSS is needed.
class SettingsInputCard : public FluSettingsSelectBox
{
public:
    explicit SettingsInputCard(QWidget* parent = nullptr) : FluSettingsSelectBox(parent)
    {
        m_mainLayout->removeWidget(m_comboBoxEx);
        m_comboBoxEx->deleteLater();
    }

    void addInput(QWidget* input) { m_mainLayout->addWidget(input); }
};

}  // namespace

SettingsPage::SettingsPage(QWidget* parent /*= nullptr*/) : QWidget(parent)
{
    // Plain QWidget + WA_StyledBackground: the #settingsPage rule in
    // AiGirls.qss gives the page the same card look as the other
    // navigation pages (repo rule: pages avoid FluWidget's palette drift).
    setObjectName(QStringLiteral("settingsPage"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(35, 35, 35, 35);
    layout->setSpacing(12);
    layout->setAlignment(Qt::AlignTop);

    // ---- theme ----
    themeSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(themeSectionLabel_);

    themeBox_ = new FluSettingsSelectBox(this);
    themeBox_->setIcon(FluAwesomeType::Color);
    themeBox_->getComboBox()->addItem(tr("浅色"));
    themeBox_->getComboBox()->addItem(tr("深色"));
    // The Chinese name IS the source string (zh-CN is the source language), so
    // zh-CN shows 暗色 and en-US translates it back to the proper noun.
    themeBox_->getComboBox()->addItem(tr("暗色"));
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
    languageSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(languageSectionLabel_);

    languageBox_ = new FluSettingsSelectBox(this);
    languageBox_->setIcon(FluAwesomeType::Globe);
    // The rows are locale codes, deliberately not tr()-wrapped: they name the
    // two languages themselves and must read identically in either language
    // (the gallery reference wraps them in tr() for no benefit).
    languageBox_->getComboBox()->addItem(QStringLiteral("en-US"));
    languageBox_->getComboBox()->addItem(QStringLiteral("zh-CN"));
    const QString current = appConfig::language(QStringLiteral("zh-CN"));
    languageBox_->getComboBox()->setCurrentIndex(current == QLatin1String("en-US") ? 0 : 1);
    layout->addWidget(languageBox_);

    layout->addSpacing(24);

    // ---- model access ----
    // Inert settings for now: no code talks to a model yet. These are the user-provided
    // connection fields the far-future chat feature is gated on (AGENTS.md 项目定位: 用户自备、
    // 可关、断网即静默). Adding the entry here keeps config.json the single config source
    // when chat lands; the pet gains no capability from these values.
    modelSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(modelSectionLabel_);

    auto* urlCard = new SettingsInputCard(this);
    urlCard->setIcon(FluAwesomeType::Link);
    modelUrlEdit_ = new FluLineEdit(urlCard);
    // The placeholder is an example URL, not UI copy: literal, untranslated.
    modelUrlEdit_->setPlaceholderText(QStringLiteral("https://api.example.com/v1"));
    modelUrlEdit_->setClearButtonEnabled(true);
    modelUrlEdit_->setFixedWidth(280);
    modelUrlEdit_->setText(appConfig::modelUrl(QString()));
    urlCard->addInput(modelUrlEdit_);
    modelUrlCard_ = urlCard;
    layout->addWidget(urlCard);

    auto* keyCard = new SettingsInputCard(this);
    keyCard->setIcon(FluAwesomeType::Lock);
    modelKeyEdit_ = new FluLineEdit(keyCard);
    modelKeyEdit_->setEchoMode(QLineEdit::Password);
    modelKeyEdit_->setClearButtonEnabled(true);
    modelKeyEdit_->setFixedWidth(280);
    // Loaded into the field (masked visually); the plain text only ever lives in this
    // widget and in config/model.key -- never in config.json, never in a log line.
    modelKeyEdit_->setText(appConfig::modelKey());
    keyCard->addInput(modelKeyEdit_);
    modelKeyCard_ = keyCard;
    layout->addWidget(keyCard);

    auto* contextCard = new SettingsInputCard(this);
    contextCard->setIcon(FluAwesomeType::Calculator);
    modelContextSpin_ = new FluSpinBox(contextCard);
    modelContextSpin_->setRange(512, 1048576);
    modelContextSpin_->setSingleStep(512);
    modelContextSpin_->setValue(appConfig::modelContextLen(8192));
    modelContextSpin_->setFixedWidth(140);
    contextCard->addInput(modelContextSpin_);
    modelContextCard_ = contextCard;
    layout->addWidget(contextCard);

    // Writes are guarded on "actually changed" so merely opening and closing the window
    // never grows config.json with default-valued keys.
    connect(modelUrlEdit_, &FluLineEdit::editingFinished, this, [this]() {
        const QString url = modelUrlEdit_->text().trimmed();
        if (url != appConfig::modelUrl(QString())) {
            appConfig::setModelUrl(url);
        }
    });
    connect(modelKeyEdit_, &FluLineEdit::editingFinished, this, [this]() {
        const QString key = modelKeyEdit_->text().trimmed();
        if (key != appConfig::modelKey()) {
            appConfig::setModelKey(key);
        }
    });
    // Connected AFTER the restore above: a startup setValue must not look like a user edit.
    connect(modelContextSpin_, &FluSpinBox::valueChanged, this, [this](int value) {
        if (value != appConfig::modelContextLen(8192)) {
            appConfig::setModelContextLen(value);
        }
    });

    layout->addSpacing(24);

    // ---- about ----
    aboutSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(aboutSectionLabel_);

    versionBox_ = new FluSettingsVersionBox(this);
    // The designed app mark (res/app-icon.png), not a sprite frame --
    // character assets carry licensing constraints.
    versionBox_->getIconLabel()->setPixmap(QIcon(QStringLiteral(":/app/app-icon.png")).pixmap(40, 40));
    versionBox_->getIconLabel()->setFixedSize(40, 40);

    repoLink_ = new FluHyperLinkButton(QStringLiteral("https://github.com/mowangshuying/ai-girls"), this);
    versionBox_->addWidget(repoLink_);
    versionBox_->addVSplitLine();
    fluentUiLink_ = new FluHyperLinkButton(QStringLiteral("https://github.com/mowangshuying/FluentUI"), this);
    versionBox_->addWidget(fluentUiLink_);
    layout->addWidget(versionBox_, 0, Qt::AlignTop);

    layout->addStretch();

    // Connected AFTER the initial index is restored above: wiring first would
    // turn the restore into a spurious "user changed the language" event.
    connect(languageBox_->getComboBox(), &FluComboBox::currentIndexChanged, this, [this](int index) {
        const QString code = (index == 0) ? QStringLiteral("en-US") : QStringLiteral("zh-CN");
        appConfig::setLanguage(code);
        emit languageChanged(code);
    });

    retranslateUi();
}

void SettingsPage::hideEvent(QHideEvent* event)
{
    // Closing the main window hides this page; a QLineEdit that loses focus with the
    // window does not always emit editingFinished in time, and the app can be killed
    // from the tray afterwards. Flush the two text fields here (guarded, so a window
    // that was merely opened and closed writes nothing).
    if (modelUrlEdit_) {
        const QString url = modelUrlEdit_->text().trimmed();
        if (url != appConfig::modelUrl(QString())) {
            appConfig::setModelUrl(url);
        }
    }
    if (modelKeyEdit_) {
        const QString key = modelKeyEdit_->text().trimmed();
        if (key != appConfig::modelKey()) {
            appConfig::setModelKey(key);
        }
    }
    QWidget::hideEvent(event);
}

void SettingsPage::retranslateUi()
{
    themeSectionLabel_->setText(tr("外观"));
    themeBox_->setTitleInfo(tr("应用主题"), tr("选择应用显示的配色主题。"));
    // setItemText (not clear+addItem): keeps the current index and the
    // blocked-signal contract.
    themeBox_->getComboBox()->setItemText(0, tr("浅色"));
    themeBox_->getComboBox()->setItemText(1, tr("深色"));
    themeBox_->getComboBox()->setItemText(2, tr("暗色"));
    languageSectionLabel_->setText(tr("语言"));
    languageBox_->setTitleInfo(tr("界面语言"), tr("选择界面显示的语言。"));
    modelSectionLabel_->setText(tr("模型接入"));
    modelUrlCard_->setTitleInfo(tr("模型服务地址"), tr("兼容 OpenAI 格式的接口基地址，留空表示不连接。"));
    modelKeyCard_->setTitleInfo(tr("API 密钥"), tr("只保存在本地 model.key 文件中，不写入主配置也不写日志。"));
    modelContextCard_->setTitleInfo(tr("上下文长度"), tr("对话时携带的历史上下文 token 上限。"));
    aboutSectionLabel_->setText(tr("关于"));
    versionBox_->getTitleLabel()->setText(tr("ai娘 桌面宠物"));
    versionBox_->getInfoLabel()->setText(tr("素材与组件版权归各自所有者，详见仓库 ATTRIBUTION.md。"));
#ifdef AIG_APP_VERSION
    versionBox_->getVersionLabel()->setText(QStringLiteral(AIG_APP_VERSION));
#else
    versionBox_->getVersionLabel()->setText(QStringLiteral("0.1.0"));
#endif
    repoLink_->setText(tr("项目仓库"));
    fluentUiLink_->setText(tr("UI 组件：FluentUI"));
}
