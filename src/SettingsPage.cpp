#include "SettingsPage.h"
#include "AppConfig.h"
#include "ModelEditDialog.h"

#include <FluComboBox.h>
#include <FluHyperLinkButton.h>
#include <FluLabel.h>
#include <FluPushButton.h>
#include <FluSettingsSelectBox.h>
#include <FluSettingsVersionBox.h>
#include <FluThemeUtils.h>
#include <FluVScrollView.h>

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QIcon>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {

// The card shape FluentUI ships for settings rows (FluSettingsSelectBox) hard-codes a combo
// box on its right. The model-access rows show a read-only value plus an edit button instead,
// so this subclass removes the combo from the protected layout and lets the caller add any
// widget there. Subclassing -- rather than building a card from scratch -- is deliberate: the
// card visuals live in the submodule's FluSettingsSelectBox.qss, whose type selector also
// matches derived classes, and the inherited onThemeChanged() keeps reloading it on every
// theme flip. The row widgets themselves (FluLabel / FluPushButton) carry their own
// theme-aware styles, so no new repo QSS is needed.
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

    // Scroll fallback (2026-12-14): the page used to be a bare QVBoxLayout, and
    // once the model + voice rows landed its layout minimum grew past the screen
    // height (measured 986x1100 vs a 1920x1040 work area). Qt's
    // SetDefaultConstraint then wrote that minimum into the WINDOW, which Windows
    // clamped to the screen -- the main window felt height-locked. Wrapping the
    // rows in a FluVScrollView (same assembly as ActionsPage) keeps the page's
    // own minimum small no matter how many rows land here.
    auto* scroll = new FluVScrollView(this);
    scroll->setObjectName(QStringLiteral("settingsScroll"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(35, 35, 35, 35);
    root->setSpacing(0);
    root->addWidget(scroll, 1);

    auto* layout = scroll->getMainLayout();
    layout->setContentsMargins(12, 12, 12, 12);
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
    // The connection fields the chat page reads on every send (AGENTS.md 项目定位:
    // 用户自备、可关、断网即静默). Empty 模型服务地址 means the pet never touches the
    // network. The key lives in its own file, everything else in config.json, so this
    // stays the single config source; the pet gains no ability to operate the machine
    // from these values -- only the ability to answer in text.
    //
    // Display-not-edit rows: each card shows the stored value as a label and offers an
    // 修改 button opening a FluMessageBox-style modal (ModelEditDialog). A stray keystroke
    // can therefore never mutate a stored setting -- every change needs an explicit 确定,
    // and 取消 discards. The API key label only ever renders dots + last 4 chars.
    modelSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(modelSectionLabel_);

    // Shared row skeleton: value label + 修改 button on the card's right slot.
    // Returns the button so each field can connect its own dialog.
    auto addModelRow = [this, layout](FluAwesomeType icon, FluSettingsSelectBox*& card,
                                      FluLabel*& valueLabel) -> FluPushButton* {
        auto* rowCard = new SettingsInputCard(this);
        rowCard->setIcon(icon);
        auto* row = new QWidget(rowCard);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        valueLabel = new FluLabel(FluLabelStyle::BodyTextBlockStyle, row);
        valueLabel->setFixedWidth(190);
        auto* button = new FluPushButton(tr("修改"), rowCard);
        button->setFixedWidth(88);
        rowLayout->addWidget(valueLabel);
        rowLayout->addWidget(button);
        rowCard->addInput(row);
        card = rowCard;
        layout->addWidget(rowCard);
        return button;
    };

    auto* urlButton = addModelRow(FluAwesomeType::Link, modelUrlCard_, modelUrlValueLabel_);
    connect(urlButton, &QPushButton::clicked, this, [this]() {
        // Dialog title/hint reuse the row's own wording sources where they read
        // right, so most strings are already in the .ts under this context.
        ModelEditDialog dlg(ModelEditDialog::Field::Url, tr("修改模型服务地址"),
                            tr("兼容 OpenAI 格式的接口基地址，留空表示不连接。"),
                            appConfig::modelUrl(QString()), 0, window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setModelUrl(dlg.textValue());
            updateModelValues();
        }
    });

    auto* keyButton = addModelRow(FluAwesomeType::Lock, modelKeyCard_, modelKeyValueLabel_);
    connect(keyButton, &QPushButton::clicked, this, [this]() {
        // The seed value is loaded from config/model.key into a password-echo
        // field; the plain text never reaches config.json or any log line.
        ModelEditDialog dlg(ModelEditDialog::Field::Key, tr("修改 API 密钥"),
                            tr("只保存在本地 model.key 文件中，不写入主配置也不写日志。"),
                            appConfig::modelKey(), 0, window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setModelKey(dlg.textValue());
            updateModelValues();
        }
    });

    auto* nameButton = addModelRow(FluAwesomeType::Tag, modelNameCard_, modelNameValueLabel_);
    connect(nameButton, &QPushButton::clicked, this, [this]() {
        // Seeded with the same fallback the chat request uses, so the dialog shows
        // what would actually go on the wire when nothing was stored.
        ModelEditDialog dlg(ModelEditDialog::Field::Name, tr("修改文本模型"),
                            tr("OpenAI 兼容接口的模型 ID，随每次请求发送。"),
                            appConfig::modelName(QStringLiteral("gpt-4o-mini")), 0, window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setModelName(dlg.textValue());
            updateModelValues();
        }
    });

    auto* contextButton = addModelRow(FluAwesomeType::Calculator, modelContextCard_, modelContextValueLabel_);
    connect(contextButton, &QPushButton::clicked, this, [this]() {
        ModelEditDialog dlg(ModelEditDialog::Field::Context, tr("修改上下文长度"),
                            tr("对话时携带的历史上下文 token 上限。"), QString(),
                            appConfig::modelContextLen(8192), window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setModelContextLen(dlg.intValue());
            updateModelValues();
        }
    });

    updateModelValues();

    // ---- voice model access (2026-12-12) ----
    // The speech pipeline's voice-specific fields; the connection itself (URL +
    // key) is the unified 模型 section above -- ASR (listening) posts there and
    // TTS (speaking) derives its native path from it. The same display-then-edit
    // shape keeps every mutation behind an explicit 确定.
    voiceSectionLabel_ = new FluLabel(FluLabelStyle::BodyStrongTextBlockStyle, this);
    layout->addWidget(voiceSectionLabel_);

    auto* voiceNameButton = addModelRow(FluAwesomeType::Tag, voiceNameCard_, voiceNameValueLabel_);
    connect(voiceNameButton, &QPushButton::clicked, this, [this]() {
        ModelEditDialog dlg(ModelEditDialog::Field::Name, tr("修改语音识别模型"),
                            tr("听你说话用的模型 ID；留空用内置默认。"),
                            appConfig::voiceName(QString()), 0, window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setVoiceName(dlg.textValue());
            updateVoiceValues();
        }
    });

    auto* voiceTtsModelButton = addModelRow(FluAwesomeType::Tag, voiceTtsModelCard_, voiceTtsModelValueLabel_);
    connect(voiceTtsModelButton, &QPushButton::clicked, this, [this]() {
        ModelEditDialog dlg(ModelEditDialog::Field::Name, tr("修改语音合成模型"),
                            tr("她开口说话用的模型 ID；留空用内置默认。"),
                            appConfig::voiceTtsModel(QString()), 0, window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setVoiceTtsModel(dlg.textValue());
            updateVoiceValues();
        }
    });

    auto* voiceContextButton = addModelRow(FluAwesomeType::Calculator, voiceContextCard_, voiceContextValueLabel_);
    connect(voiceContextButton, &QPushButton::clicked, this, [this]() {
        ModelEditDialog dlg(ModelEditDialog::Field::Context, tr("修改语音上下文长度"),
                            tr("朗读送合成前的最大字符数（语音服务单次上限 600）。"), QString(),
                            appConfig::voiceContextLen(600), window());
        if (dlg.exec() == QDialog::Accepted) {
            appConfig::setVoiceContextLen(dlg.intValue());
            updateVoiceValues();
        }
    });

    updateVoiceValues();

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

void SettingsPage::updateModelValues()
{
    // Shared rendering for the free-text rows (地址 / 名称): empty means 未设置,
    // otherwise elide into the fixed-width label and park the full value in the
    // tooltip. minimumWidth (= the fixed 190) not width(): retranslateUi can run
    // before the layout assigns real widths, and width() would be 0 then, eliding
    // to an ellipsis forever.
    auto showText = [this](FluLabel* label, const QString& value) {
        if (value.isEmpty()) {
            label->setText(tr("未设置"));
            label->setToolTip(QString());
            return;
        }
        const QFontMetrics metrics(label->font());
        label->setText(metrics.elidedText(value, Qt::ElideRight, label->minimumWidth()));
        label->setToolTip(value);
    };

    showText(modelUrlValueLabel_, appConfig::modelUrl(QString()));

    const QString key = appConfig::modelKey();
    if (key.isEmpty()) {
        modelKeyValueLabel_->setText(tr("未设置"));
        modelKeyValueLabel_->setToolTip(QString());
    }
    else {
        // Never echo the stored secret back to the screen in full either: fixed
        // dots + last 4 chars identifies which key is in use (API-console convention).
        modelKeyValueLabel_->setText(QStringLiteral("••••••••") + key.right(4));
        modelKeyValueLabel_->setToolTip(tr("已保存于本地 model.key 文件"));
    }

    // Read with an empty fallback on purpose: 未设置 is the truth about what the
    // user stored, even though a request would fall back to the built-in default.
    showText(modelNameValueLabel_, appConfig::modelName(QString()));

    modelContextValueLabel_->setText(QString::number(appConfig::modelContextLen(8192)));
}

void SettingsPage::updateVoiceValues()
{
    // Same empty-fallback convention as the text model row.
    if (appConfig::voiceName(QString()).isEmpty()) {
        voiceNameValueLabel_->setText(tr("跟随内置默认"));
        voiceNameValueLabel_->setToolTip(QString());
    } else {
        const QFontMetrics metrics(voiceNameValueLabel_->font());
        voiceNameValueLabel_->setText(metrics.elidedText(appConfig::voiceName(QString()), Qt::ElideRight, voiceNameValueLabel_->minimumWidth()));
        voiceNameValueLabel_->setToolTip(appConfig::voiceName(QString()));
    }

    // Same empty-fallback convention: blank means the built-in qwen3-tts-flash.
    if (appConfig::voiceTtsModel(QString()).isEmpty()) {
        voiceTtsModelValueLabel_->setText(tr("跟随内置默认"));
        voiceTtsModelValueLabel_->setToolTip(QString());
    } else {
        const QFontMetrics metrics(voiceTtsModelValueLabel_->font());
        voiceTtsModelValueLabel_->setText(metrics.elidedText(appConfig::voiceTtsModel(QString()), Qt::ElideRight, voiceTtsModelValueLabel_->minimumWidth()));
        voiceTtsModelValueLabel_->setToolTip(appConfig::voiceTtsModel(QString()));
    }

    voiceContextValueLabel_->setText(QString::number(appConfig::voiceContextLen(600)));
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
    modelSectionLabel_->setText(tr("文本模型"));
    modelUrlCard_->setTitleInfo(tr("模型服务地址"), tr("兼容 OpenAI 格式的接口基地址，留空表示不连接。"));
    modelKeyCard_->setTitleInfo(tr("API 密钥"), tr("只保存在本地 model.key 文件中，不写入主配置也不写日志。"));
    modelNameCard_->setTitleInfo(tr("文本模型"), tr("OpenAI 兼容接口的模型 ID，随每次请求发送。"));
    modelContextCard_->setTitleInfo(tr("上下文长度"), tr("对话时携带的历史上下文 token 上限。"));
    voiceSectionLabel_->setText(tr("语音模型"));
    voiceNameCard_->setTitleInfo(tr("语音识别模型"), tr("听你说话用的模型 ID；留空用内置默认。"));
    voiceTtsModelCard_->setTitleInfo(tr("语音合成模型"), tr("她开口说话用的模型 ID；留空用内置默认。"));
    voiceContextCard_->setTitleInfo(tr("上下文长度"), tr("朗读送合成前的最大字符数（语音服务单次上限 600）。"));
    // "未设置" is translated, so the value labels ride the retranslation pass too.
    updateModelValues();
    updateVoiceValues();
    aboutSectionLabel_->setText(tr("关于"));
    versionBox_->getTitleLabel()->setText(tr("ai-girls 桌面宠物"));
    versionBox_->getInfoLabel()->setText(tr("素材与组件版权归各自所有者，详见仓库 ATTRIBUTION.md。"));
#ifdef AIG_APP_VERSION
    versionBox_->getVersionLabel()->setText(QStringLiteral(AIG_APP_VERSION));
#else
    versionBox_->getVersionLabel()->setText(QStringLiteral("0.1.0"));
#endif
    repoLink_->setText(tr("项目仓库"));
    fluentUiLink_->setText(tr("UI 组件：FluentUI"));
}
