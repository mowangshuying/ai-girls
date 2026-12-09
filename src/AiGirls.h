#pragma once

#include <FluFrameLessWidget.h>

class FluLabel;
class FluStackedLayout;
class FluVNavigationIconTextItem;
class FluVNavigationSettingsItem;
class FluVNavigationView;
class ChatPage;
class ActionsPage;
class Pet;
class QTranslator;
class SettingsPage;

class AiGirls : public FluFrameLessWidget
{
    Q_OBJECT 
public:
    // The pet is not a parent: this window outlives nothing and must not own the pet.
    // It is needed because the action page plays through the pet (and listens for the
    // base action changing), and the page must be built with that pointer.
    AiGirls(Pet *pet, QWidget *parent = nullptr);

    void onThemeChanged();

protected:
    // Left-press on the bare title bar starts a system move. framelesshelper's
    // WM_NCHITTEST path does not hand us HTCAPTION here (measured: HTCLIENT
    // everywhere on the bar, drag delta 0), so the drag is driven explicitly.
    // Child controls (theme/min/max/close buttons) consume their own presses
    // and never reach this filter.
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    // Re-run every tr() call and push the results onto the stored widgets.
    // Qt broadcasts QEvent::LanguageChange on translator install/remove but
    // only uic-generated code retranslates itself; hand-built UIs must do it
    // explicitly, so the languageChanged handler calls this right after
    // applyLanguage(). applyLanguage itself never calls it: the constructor
    // runs it before any widget exists.
    void retranslateUi();

    // Install (en-US) or remove (zh-CN) the app translator. Called once from
    // the constructor BEFORE any tr() string is built, and again whenever
    // SettingsPage emits languageChanged(). zh-CN is the source language:
    // no translator, tr() returns the Chinese literals.
    void applyLanguage(const QString& code);

    FluVNavigationView* navView_ = nullptr;
    FluStackedLayout* pages_ = nullptr;
    QTranslator* translator_ = nullptr;

    // Strings the constructor sets through tr(); kept as members so
    // retranslateUi() can re-set them in place after a language swap.
    FluVNavigationIconTextItem* homeItem_ = nullptr;
    FluVNavigationIconTextItem* actionsItem_ = nullptr;
    FluVNavigationIconTextItem* chatItem_ = nullptr;
    FluVNavigationSettingsItem* settingsItem_ = nullptr;
    FluLabel* homeTitle_ = nullptr;
    FluLabel* homeBody_ = nullptr;
    // Real page (not a placeholder): its own retranslateUi() owns the strings,
    // so nothing is stored here beyond the pointer. The action page is the same
    // shape and additionally needs the pet to send playback requests to.
    ActionsPage* actionsPage_ = nullptr;
    ChatPage* chatPage_ = nullptr;
    SettingsPage* settingsPage_ = nullptr;
    Pet* pet_ = nullptr;
};
