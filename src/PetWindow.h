#pragma once

#include <QHash>
#include <QPoint>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "SpriteSheet.h"

class ActionLibrary;
class FluAction;
class FluRoundMenu;
class QTimer;

// The pet: a borderless, transparent, always-on-top sprite window.
//
// The sprite itself stays a plain QWidget so the character is not tied to any
// widget styling. The context menu however is FluentUI's own FluRoundMenu (with
// FluAction items), which is what pulls FluentUI::Controls into the binary.
class PetWindow : public QWidget {
    Q_OBJECT
public:
    // displayScale maps one manifest frame (640x360) to on-screen pixels.
    // library may be null; without it the menu offers no action switching.
    explicit PetWindow(const SpriteSheet& sheet, const ActionLibrary* library = nullptr, qreal displayScale = 0.32,
                       qreal decodeScale = 0.5, QWidget* parent = nullptr);

    // Frame rate and geometry always come from the manifest, never from here.
    void setSheet(const SpriteSheet& sheet);
    void setDisplayScale(qreal displayScale);
    QSize displaySize() const;

    // Renders the FluentUI context menu into a PNG without exec(). Used by the
    // offscreen self-check so QSS loading and glyph rendering are verifiable
    // without a screen capture.
    bool captureMenuTo(const QString& path);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private slots:
    void onTick();
    // Loads another action from the library; keeps the current one on failure.
    void switchAction(const QString& key);
    void setTopmost(bool topmost);

private:
    void setPlaying(bool playing);
    // Builds the FluentUI menu once, then only refreshes its state markers.
    FluRoundMenu* ensureMenu();
    void refreshChecks();

    SpriteSheet sheet_;
    const ActionLibrary* library_ = nullptr;
    qreal decodeScale_ = 0.5;
    QTimer* timer_ = nullptr;
    qreal displayScale_ = 0.32;
    int frame_ = 0;
    bool playing_ = true;
    bool dragging_ = false;
    bool topmost_ = true;
    QPoint dragOffset_;

    FluRoundMenu* menu_ = nullptr;
    FluAction* playToggle_ = nullptr;
    FluAction* topmostToggle_ = nullptr;
    FluAction* quitAction_ = nullptr;
    QVector<FluAction*> sizeItems_;
    QVector<qreal> sizeValues_;
    // Action key (manifest slug) -> its menu item, so the 106 items are built once.
    QHash<QString, FluAction*> actionItems_;
    QStringList categoryOrder_;
    QHash<QString, FluRoundMenu*> categoryMenus_;
};
