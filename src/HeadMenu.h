#pragma once

#include <QWidget>

#include "FluDef.h"

class QPushButton;

// The three round buttons that replaced the old right-click menu: 对话 / 设置 /
// 退出, popped above the character's head. It is a Qt::Popup so any click
// outside dismisses it (the click that dismisses is consumed, like menus), and
// translucent so only the discs are visible.
//
// Styling is QSS driven, like every other surface in this repo: the discs read
// stylesheet/<theme>/HeadMenu.qss through FluStyleSheetUtils, and the glyphs are
// re-rendered in the theme's pen colour. Nothing here hardcodes a colour, so
// Light / Dark / Atom One Dark stay in sync with the FluentUI controls.
class HeadMenu : public QWidget {
public:
    explicit HeadMenu(QWidget* pet);

    // Centre the row over the character's crown and keep it on screen.
    void popUp();

    QPushButton* chatButton() const { return chat_; }
    QPushButton* settingsButton() const { return settings_; }
    QPushButton* quitButton() const { return quit_; }

private:
    // Re-read the current theme: QSS for the discs, pen colour for the glyphs.
    // Runs once at construction and again on every FluThemeUtils::themeChanged.
    void applyTheme();

    QWidget* pet_;
    QPushButton* chat_ = nullptr;
    QPushButton* settings_ = nullptr;
    QPushButton* quit_ = nullptr;
    // Kept as members so applyTheme() can re-render them when the theme flips.
    FluAwesomeType chatGlyph_ = FluAwesomeType::Message;
    FluAwesomeType settingsGlyph_ = FluAwesomeType::Settings;
    FluAwesomeType quitGlyph_ = FluAwesomeType::PowerButton;
};
