#pragma once

#include <QHash>
#include <QWidget>

class FluVScrollView;
class FluRadioButton;
class QButtonGroup;
class QLabel;
class Pet;

// The 动作 page: every action of the pack as one text row (FluRadioButton), grouped
// into per-category cards inside the scroll view. Each card is a styled QWidget with
// the category header on top and the radios in a fixed-column grid at a uniform
// width -- the flat flow layout this replaced read as one undifferentiated wall of
// ragged-edged names. Clicking a radio hands the action's file name to
// Pet::playAction() -- the same path the tray menu uses, so this page owns no
// playback logic: no decoding, no override priority, no state machine
// (docs/ai-girls-design.md §13 -- the pet plays, it does not operate).
//
// The radio whose file equals the pet's current base action is the checked one.
// Because a radio's parent is now its card, QRadioButton's autoExclusive-by-parent
// no longer spans the page: an explicit QButtonGroup keeps "exactly one checked"
// across all 106, and refreshCurrent() just setChecked()s. A click checks the
// clicked radio immediately -- good instant feedback, because requestSheet() only
// emits baseActionChanged after the sheet is decoded and on the stage.
//
// Radio labels and category headers come from behaviour/ActionSemantics.h, which is
// generated from the asset manifest. They are data, not UI strings: deliberately not
// wrapped in tr() and never entered in i18n/ai-girls_en_US.ts. Since 2026-12-14 the
// table also carries English display columns (nameEn/categoryEn), and this page
// picks a column by the UI language (appConfig::language) -- the Chinese name stays
// the data key (radios_ is keyed by file). retranslateUi() re-labels everything on
// a language switch; there is still no tr() string on this page.
class ActionsPage : public QWidget
{
    Q_OBJECT

public:
    // pet may be null (the page then builds itself but never plays anything and never
    // checks a radio); the main window always passes the pet that owns it.
    explicit ActionsPage(Pet* pet, QWidget* parent = nullptr);

    // Re-labels the radios, the category headers and the radio width for the UI
    // language (English since 2026-12-14, Chinese otherwise). AiGirls calls it on
    // language change.
    void retranslateUi();

protected:
    // The base action also moves through paths this page does not participate in
    // (tray menu, head buttons), so the checked radio is re-read whenever the page
    // becomes visible rather than trusting the last signal we happened to catch.
    void showEvent(QShowEvent* event) override;

private:
    // Checks the radio whose file matches the pet's current base file, clears the rest.
    void refreshCurrent();

    Pet* pet_ = nullptr;

    FluVScrollView* scroll_ = nullptr;
    // One group for all 106 radios: cards split their parents, so the exclusive
    // behaviour must come from here, not from autoExclusive-by-parent.
    QButtonGroup* group_ = nullptr;

    // file (as in the manifest, with the .webp suffix) -> radio. Insertion order does
    // not matter: the flow order comes from the layouts, this map only drives the
    // checked pass.
    QHash<QString, FluRadioButton*> radios_;

    // Chinese category -> its header label. The Chinese category is the key so
    // retranslateUi() can look up the English column on every switch.
    QHash<QString, QLabel*> categoryHeaders_;
};
