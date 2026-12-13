#pragma once

#include <QWidget>

class FluLabel;
class FluSettingsSelectBox;
class FluSettingsVersionBox;
class FluHyperLinkButton;

// Settings page of the main window, modeled on the FluentUI gallery's
// FluSettingPage (3rdparty/FluentUI/gallery/FluSettingPage.cpp): a theme
// switch, a language switch, model-access fields (URL / API key / model name /
// context length) and an about section, built from the same controls
// (FluSettingsSelectBox / FluSettingsVersionBox / FluHyperLinkButton).
//
// Two deliberate deviations from the reference:
//   - The page is a plain QWidget with WA_StyledBackground (repo rule: pages
//     avoid FluWidget, whose palette background drifts in dark themes); the
//     card look comes from AiGirls.qss via objectName "settingsPage".
//   - The gallery's language combo only persists FluConfigUtils::setLanguage
//     -- the submodule installs no QTranslator anywhere, so its UI never
//     actually changes, and its config file is CWD-relative. Here the choice
//     is persisted through appConfig (the "pet/language" member of the
//     config/config.json beside the executable) and emitted as languageChanged();
//     AiGirls installs/removes the translator and re-runs retranslateUi(), so
//     switching really switches the window chrome. zh-CN is the source
//     language; en-US loads :/i18n/ai-girls_en_US.qm.
//
// Scope note: only the main window chrome is translated. The pet's menus are
// built from QStringLiteral literals and the action names are manifest data,
// so they stay Chinese for now.
class SettingsPage : public QWidget
{
    Q_OBJECT
public:
    explicit SettingsPage(QWidget* parent = nullptr);

    // Re-assign every tr()-based string. Called once from the constructor and
    // again by AiGirls after a translator install/remove.
    void retranslateUi();

signals:
    // Emitted when the user picks a different UI language ("zh-CN"/"en-US").
    // The value is already persisted by the time this fires.
    void languageChanged(const QString& code);

private:
    // Re-read the three stored model-access values into their display labels
    // (the API key only as a mask). Called after the constructor, after every
    // accepted edit dialog and from retranslateUi() ("未设置" is translated).
    void updateModelValues();
    // Same rendering pass for the voice section: blank URL/key mean "follow
    // the text model", which the labels say instead of 未设置.
    void updateVoiceValues();

private:
    FluLabel* themeSectionLabel_ = nullptr;
    FluSettingsSelectBox* themeBox_ = nullptr;
    FluLabel* languageSectionLabel_ = nullptr;
    FluSettingsSelectBox* languageBox_ = nullptr;
    FluLabel* modelSectionLabel_ = nullptr;
    // Cards are kept as the base type: retranslateUi() only needs setTitleInfo.
    // The rows display values read-only; editing happens in a ModelEditDialog,
    // so the page holds nothing but the value labels to refresh.
    FluSettingsSelectBox* modelUrlCard_ = nullptr;
    FluSettingsSelectBox* modelKeyCard_ = nullptr;
    FluSettingsSelectBox* modelNameCard_ = nullptr;
    FluSettingsSelectBox* modelContextCard_ = nullptr;
    FluLabel* modelUrlValueLabel_ = nullptr;
    FluLabel* modelKeyValueLabel_ = nullptr;
    FluLabel* modelNameValueLabel_ = nullptr;
    FluLabel* modelContextValueLabel_ = nullptr;
    // The voice section (2026-12-12): its own URL / key / recognition model /
    // context length, so the speech pipeline can point at a different service
    // than the text chat. Blank URL and key fall back to the text model's.
    FluLabel* voiceSectionLabel_ = nullptr;
    FluSettingsSelectBox* voiceNameCard_ = nullptr;
    FluSettingsSelectBox* voiceTtsModelCard_ = nullptr;
    FluSettingsSelectBox* voiceContextCard_ = nullptr;
    FluLabel* voiceNameValueLabel_ = nullptr;
    FluLabel* voiceTtsModelValueLabel_ = nullptr;
    FluLabel* voiceContextValueLabel_ = nullptr;
    FluLabel* aboutSectionLabel_ = nullptr;
    FluSettingsVersionBox* versionBox_ = nullptr;
    FluHyperLinkButton* repoLink_ = nullptr;
    FluHyperLinkButton* fluentUiLink_ = nullptr;
};
