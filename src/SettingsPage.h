#pragma once

#include <QWidget>

class FluLabel;
class FluLineEdit;
class FluSettingsSelectBox;
class FluSettingsVersionBox;
class FluSpinBox;
class FluHyperLinkButton;

// Settings page of the main window, modeled on the FluentUI gallery's
// FluSettingPage (3rdparty/FluentUI/gallery/FluSettingPage.cpp): a theme
// switch, a language switch, model-access fields (URL / API key / context
// length) and an about section, built from the same controls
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

protected:
    // Hiding the page (navigation switch or the window closing) flushes any
    // in-progress model-access edits; the app can be killed from the tray after.
    void hideEvent(QHideEvent* event) override;

private:
    FluLabel* themeSectionLabel_ = nullptr;
    FluSettingsSelectBox* themeBox_ = nullptr;
    FluLabel* languageSectionLabel_ = nullptr;
    FluSettingsSelectBox* languageBox_ = nullptr;
    FluLabel* modelSectionLabel_ = nullptr;
    // Cards are kept as the base type: retranslateUi() only needs setTitleInfo,
    // the input widgets are reached through their own member pointers.
    FluSettingsSelectBox* modelUrlCard_ = nullptr;
    FluSettingsSelectBox* modelKeyCard_ = nullptr;
    FluSettingsSelectBox* modelContextCard_ = nullptr;
    FluLineEdit* modelUrlEdit_ = nullptr;
    FluLineEdit* modelKeyEdit_ = nullptr;
    FluSpinBox* modelContextSpin_ = nullptr;
    FluLabel* aboutSectionLabel_ = nullptr;
    FluSettingsVersionBox* versionBox_ = nullptr;
    FluHyperLinkButton* repoLink_ = nullptr;
    FluHyperLinkButton* fluentUiLink_ = nullptr;
};
