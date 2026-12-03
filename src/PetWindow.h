#pragma once

#include <QPoint>
#include <QWidget>

#include "SpriteSheet.h"

class QTimer;

// The pet: a borderless, transparent, always-on-top sprite window.
//
// Deliberately a plain QWidget with no FluentUI controls, so the sprite does not
// inherit the licensing weight of FluentUI::Controls. When the settings window
// arrives, this can move onto the frameless base the submodule already vendors.
class PetWindow : public QWidget {
    Q_OBJECT
public:
    // displayScale maps one manifest frame (640x360) to on-screen pixels.
    explicit PetWindow(const SpriteSheet& sheet, qreal displayScale = 0.32, QWidget* parent = nullptr);

    // Frame rate and geometry always come from the manifest, never from here.
    void setSheet(const SpriteSheet& sheet);
    void setDisplayScale(qreal displayScale);
    QSize displaySize() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private slots:
    void onTick();

private:
    void setPlaying(bool playing);

    SpriteSheet sheet_;
    QTimer* timer_ = nullptr;
    qreal displayScale_ = 0.32;
    int frame_ = 0;
    bool playing_ = true;
    bool dragging_ = false;
    QPoint dragOffset_;
};
