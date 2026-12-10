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

    // Shows the 会话 page. Called when the speech bubble's expand control hands a
    // longer conversation to the page; Pet has already brought the window on screen,
    // so this only moves the stack. The nav rail is not touched: its selection stays
    // where the user left it, which is the same behaviour as the settings row.
    void openChatPage();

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
    // Pet::applyLanguage(). The translator object itself is owned by the pet:
    // the pet exists from startup while this window is created on demand, and the
    // speech bubble is a translated surface that can appear before this window does.
    void retranslateUi();

    FluVNavigationView* navView_ = nullptr;
    FluStackedLayout* pages_ = nullptr;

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
