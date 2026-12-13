#pragma once

#include <QHash>
#include <QWidget>

class FluVScrollView;
class FluRadioButton;
class Pet;

// The 动作 page: every action of the pack as one text row (FluRadioButton), flowing
// inside a per-category section of the scroll view. Clicking a radio hands the
// action's file name to Pet::playAction() -- the same path the tray menu uses, so
// this page owns no playback logic: no decoding, no override priority, no state
// machine (docs/ai娘设计.md §13 -- the pet plays, it does not operate).
//
// The radio whose file equals the pet's current base action is the checked one.
// The radio's native checked state replaced the 96x96 tile's dynamic-property
// highlight: refreshCurrent() just setChecked()s, and QRadioButton's autoExclusive
// (all radios share one parent widget through the flow layouts) keeps exactly one
// checked without a QButtonGroup. A click checks the clicked radio immediately --
// good instant feedback, because requestSheet() only emits baseActionChanged after
// the sheet is decoded and on the stage.
//
// Radio labels and category headers come from behaviour/ActionSemantics.h, which is
// generated from the asset manifest. They are data, not UI strings: deliberately not
// wrapped in tr() and never entered in i18n/ai-girls_en_US.ts. The page chrome
// (title + hint line) was removed on 2026-12-14, so there is no translatable string
// left here at all; retranslateUi() stays as an empty hook for AiGirls.
class ActionsPage : public QWidget
{
    Q_OBJECT

public:
    // pet may be null (the page then builds itself but never plays anything and never
    // checks a radio); the main window always passes the pet that owns it.
    explicit ActionsPage(Pet* pet, QWidget* parent = nullptr);

    // Empty since the page chrome was removed (2026-12-14): the radio labels and the
    // category headers are manifest data and were never translated. The hook stays
    // because AiGirls calls it on language change.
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

    // file (as in the manifest, with the .webp suffix) -> radio. Insertion order does
    // not matter: the flow order comes from the layouts, this map only drives the
    // checked pass.
    QHash<QString, FluRadioButton*> radios_;
};
