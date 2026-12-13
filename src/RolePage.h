#pragma once

#include <QVector>
#include <QWidget>

class FluCheckBox;
class FluRadioButton;
class Pet;
class FluLabel;

// The 角色 page (2026-12-10, renamed from the 首页 placeholder): the pet's size
// ladder rendered as five radio buttons. The ladder itself stays in
// Pet::sizeValues_ -- the tray size submenu builds from the same table, so there
// is exactly one source of truth; this page only mirrors it. Clicking a button
// hands the rung's scale to Pet::setDisplayScale(), the very same path the wheel
// and the tray menu use: persistence (saveState) and the menu check marks are
// updated there, not here. The page listens to Pet::displayScaleChanged so a
// wheel step or a menu pick moves the radio checkmark too.
//
// The page chrome (title + hint) is translatable and owned by retranslateUi(),
// like the other real pages. The ladder labels (20% / 26% / ...) are data, not
// UI strings: deliberately not wrapped in tr(), matching the tray submenu.
class RolePage : public QWidget
{
    Q_OBJECT

public:
    explicit RolePage(Pet* pet, QWidget* parent = nullptr);

    // Re-applies the page chrome. Called by AiGirls on language change: Qt's
    // LanguageChange broadcast does not reach hand-built UI.
    void retranslateUi();

private:
    // Re-renders the affinity value line and the checkbox from Pet's current
    // state (connected to Pet::affinityChanged; also run from retranslateUi()
    // because the line carries tr() fragments).
    void reflectAffinity();
    // Checks the button for scrollscale::nearestRung(values, scale) and clears
    // the others; a restored scale off the ladder clamps to the nearest rung.
    void reflectScale(qreal scale);

    Pet* pet_ = nullptr;
    FluLabel* hintLabel_ = nullptr;
    FluLabel* sectionLabel_ = nullptr;
    FluLabel* topmostLabel_ = nullptr;
    // One button per Pet::sizeValues() rung, same order; scales_ caches the
    // values clicked() hands back (the ladder is a constant table).
    QVector<qreal> scales_;
    QVector<FluRadioButton*> scaleButtons_;
    // Mirrors the user's click-through preference (Pet::isClickThroughRequested());
    // the applied state still follows the grace window inside Pet.
    FluCheckBox* clickThroughCheck_ = nullptr;
    FluCheckBox* topmostCheck_ = nullptr;
    // §10.7 affinity group: section hint + the hot-switch checkbox + a read-only
    // value line. The score is Pet-owned (gestures and the daily settle write
    // it); this page mirrors it through Pet::affinityChanged().
    FluLabel* affinityLabel_ = nullptr;
    FluCheckBox* affinityCheck_ = nullptr;
    FluLabel* affinityValue_ = nullptr;
};
