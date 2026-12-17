#pragma once

#include <QWidget>

#include "FluDef.h"

class QPushButton;
class Pet;

// The three round buttons that replaced the old right-click menu: 对话 / 设置 /
// 退出, arranged AROUND the character -- 对话 at her left and 设置 at her right,
// hugging her feet (user feedback moved them down twice: midline -> 3/4 -> foot
// level, and the gap shrank so the three read as one tight cluster), with 退出
// centred just below her feet. The three centres form a downward-pointing
// triangle whose base spans her whole body.
//
// It is a Qt::Popup so any click outside dismisses it (the click that dismisses is
// consumed, like menus), and translucent so only the discs are visible. Because the
// popup's rect now spans the triangle, the empty middle she stands in is inside the
// window -- which is what mousePressEvent is for.
//
// It has been in three places: a row above the crown, a column beside her, and now
// this ring. The strip above the crown is left to the speech bubble, which anchors
// its tail there. The apex-down shape is not decoration: it puts the destructive
// 退出 at the isolated tip, farthest from the other two.
//
// Styling is QSS driven, like every other surface in this repo: the discs read
// stylesheet/<theme>/HeadMenu.qss through FluStyleSheetUtils, and the glyphs are
// re-rendered in the theme's pen colour. Nothing here hardcodes a colour, so
// Light / Dark / Atom One Dark stay in sync with the FluentUI controls.
class HeadMenu : public QWidget {
public:
    // The pet is needed for more than parenting: the column is placed against the
    // character's own opaque box, not the sprite window's rect (the frame is 16:9
    // with a wide band of transparent padding, so the window edge is not her side).
    explicit HeadMenu(Pet* pet);

    // Place the triangle around her and keep it on the work area, then show it.
    void popUp();

    // Positions the three discs around the character's current box WITHOUT showing
    // or clamping. Public because --head-menu needs the same maths to grab an
    // honest picture: adjustSize() would do nothing here, as the widget has no
    // layout.
    void arrange();

protected:
    // Presses that land on the transparent middle dismiss the menu (see the class
    // comment); the discs consume their own presses and never reach this.
    void mousePressEvent(QMouseEvent* event) override;
    // P2-2: re-reads the three tooltips when the language changes.
    void changeEvent(QEvent* event) override;

public:
    QPushButton* chatButton() const { return chat_; }
    QPushButton* settingsButton() const { return settings_; }
    QPushButton* quitButton() const { return quit_; }

private:
    enum class Disc { Chat, Settings, Quit };
    // The tooltip text for a disc, in the current language (context "HeadMenu").
    static QString toolTip(Disc disc);

    // Re-reads the current theme: QSS for the discs, pen colour for the glyphs.
    // Runs once at construction and again on every FluThemeUtils::themeChanged.
    void applyTheme();

    Pet* pet_;
    QPushButton* chat_ = nullptr;
    QPushButton* settings_ = nullptr;
    QPushButton* quit_ = nullptr;
    // Kept as members so applyTheme() can re-render them when the theme flips.
    FluAwesomeType chatGlyph_ = FluAwesomeType::Message;
    FluAwesomeType settingsGlyph_ = FluAwesomeType::Settings;
    FluAwesomeType quitGlyph_ = FluAwesomeType::PowerButton;
};
