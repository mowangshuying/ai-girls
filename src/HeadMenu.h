#pragma once

#include <QWidget>

class QPushButton;

// The three round buttons that replaced the old right-click menu: 对话 / 设置 /
// 退出, popped above the character's head. It is a Qt::Popup so any click
// outside dismisses it (the click that dismisses is consumed, like menus), and
// translucent so only the dark discs with their light rings are visible.
class HeadMenu : public QWidget {
public:
    explicit HeadMenu(QWidget* pet);

    // Centre the row over the character's crown and keep it on screen.
    void popUp();

    QPushButton* chatButton() const { return chat_; }
    QPushButton* settingsButton() const { return settings_; }
    QPushButton* quitButton() const { return quit_; }

private:
    QWidget* pet_;
    QPushButton* chat_ = nullptr;
    QPushButton* settings_ = nullptr;
    QPushButton* quit_ = nullptr;
};
