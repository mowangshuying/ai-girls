#pragma once

#include <QHash>
#include <QWidget>

class FluVScrollView;
class QLabel;
class Pet;

// The 动作 page: every action of the pack as a 96x96 square, laid out in a wrapping
// grid and split into one section per manifest category. Clicking a square hands the
// action's file name to Pet::playAction(), i.e. the very same path the tray menu uses,
// so this page owns no playback logic: no decoding, no override priority, no state
// machine (docs/ai娘设计.md §13 -- the pet plays, it does not operate).
//
// The tile whose file equals the pet's current base action is marked through the
// dynamic "current" property; the paint lives in stylesheet/<theme>/AiGirls.qss.
//
// Tile labels and category headers come from behaviour/ActionSemantics.h, which is
// generated from the asset manifest. They are data, not UI strings: deliberately not
// wrapped in tr() and never entered in i18n/ai-girls_en_US.ts. The only translatable
// strings here are the two lines of page chrome.
class ActionsPage : public QWidget
{
    Q_OBJECT

public:
    // pet may be null (the page then builds itself but never plays anything and never
    // highlights); the main window always passes the pet that owns it.
    explicit ActionsPage(Pet* pet, QWidget* parent = nullptr);

    // Re-applies the page chrome. Called by AiGirls on language change: Qt's
    // LanguageChange broadcast does not reach hand-built UI. The action names and
    // category headers stay untouched because they are not translatable.
    void retranslateUi();

protected:
    // The base action also moves through paths this page does not participate in
    // (tray menu, head buttons), so the highlight is re-read whenever the page
    // becomes visible rather than trusting the last signal we happened to catch.
    void showEvent(QShowEvent* event) override;

private:
    // Pushes the pet's current base file onto every tile's "current" property.
    void refreshCurrent();

    Pet* pet_ = nullptr;

    FluVScrollView* scroll_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* hintLabel_ = nullptr;

    // file (as in the manifest, with the .webp suffix) -> tile. Insertion order does
    // not matter: the grid order comes from the layout, this map only drives the
    // highlight pass.
    QHash<QString, QWidget*> tiles_;
};
