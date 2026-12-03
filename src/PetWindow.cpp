#include "PetWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include "ActionLibrary.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluMenu.h"

PetWindow::PetWindow(const SpriteSheet& sheet, const ActionLibrary* library, qreal displayScale, qreal decodeScale,
                     QWidget* parent)
    : QWidget(parent), sheet_(sheet), library_(library), decodeScale_(decodeScale),
      displayScale_(std::clamp(displayScale, 0.05, 2.0))
{
    // A desktop pet has no title bar, stays above normal windows and does not
    // claim a task bar entry (Qt::Tool).
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    // Only the character pixels are opaque; the rest of the window must stay clear.
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
    setWindowTitle(sheet_.action().id);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &PetWindow::onTick);

    sizeValues_ = {0.20, 0.26, 0.32, 0.42, 0.55};

    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
}

void PetWindow::setSheet(const SpriteSheet& sheet)
{
    sheet_ = sheet;
    frame_ = 0;
    setWindowTitle(sheet_.action().id);
    resize(displaySize());
    timer_->setInterval(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    // Respecting the current play state keeps a paused pet from resuming on its own.
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    update();
}

void PetWindow::setDisplayScale(qreal displayScale)
{
    displayScale_ = std::clamp(displayScale, 0.05, 2.0);
    // Keep the feet in place: grow/shrink around the bottom edge.
    const QPoint bottom = mapToGlobal(QPoint(width() / 2, height()));
    resize(displaySize());
    move(bottom.x() - width() / 2, bottom.y() - height());
    refreshChecks();
    update();
}

QSize PetWindow::displaySize() const
{
    const PetAction& action = sheet_.action();
    return QSize(std::max(1, int(std::lround(action.frameWidth * displayScale_))),
                 std::max(1, int(std::lround(action.frameHeight * displayScale_))));
}

void PetWindow::onTick()
{
    const int count = sheet_.frameCount();
    if (count <= 0) {
        return;
    }
    frame_ = (frame_ + 1) % count;
    update();
}

void PetWindow::setPlaying(bool playing)
{
    playing_ = playing;
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    refreshChecks();
}

void PetWindow::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    sheet_.paintFrame(&painter, rect(), frame_);
}

void PetWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PetWindow::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void PetWindow::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

FluMenu* PetWindow::ensureMenu()
{
    if (menu_) {
        refreshChecks();
        return menu_;
    }

    menu_ = new FluMenu(this);

    // Play / pause. The glyph doubles as the state indicator, so the item stays
    // meaningful even if a QMenu::indicator rule is missing from the theme QSS.
    playToggle_ = new FluAction(FluAwesomeType::Pause, QStringLiteral("暂停动画"), menu_);
    menu_->addAction(playToggle_);
    connect(playToggle_, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    menu_->addSeparator();

    // Action switching: one submenu per manifest category. The 106 items are
    // text only on purpose; giving every item a glyph would render 106 icons
    // through the icon font on each theme change.
    if (library_ && !library_->actions().isEmpty()) {
        FluMenu* actionsMenu = new FluMenu(menu_);
        actionsMenu->setTitle(QStringLiteral("切换动作"));
        QActionGroup* exclusive = new QActionGroup(menu_);
        exclusive->setExclusive(true);
        for (const PetAction& action : library_->actions()) {
            FluMenu* category = categoryMenus_.value(action.category, nullptr);
            if (!category) {
                category = new FluMenu(actionsMenu);
                category->setTitle(action.category);
                categoryMenus_.insert(action.category, category);
                categoryOrder_.append(action.category);
                QAction* holder = actionsMenu->addMenu(category);
                Q_UNUSED(holder);
            }
            FluAction* item = new FluAction(action.id, category);
            item->setCheckable(true);
            item->setData(action.file);
            exclusive->addAction(item);
            category->addAction(item);
            actionItems_.insert(action.file, item);
            connect(item, &QAction::triggered, this, [this, file = action.file] { switchAction(file); });
        }

        FluAction* actionsToggle = new FluAction(FluAwesomeType::MapLayers, QStringLiteral("切换动作"), menu_);
        actionsToggle->setMenu(actionsMenu);
        menu_->addAction(actionsToggle);
    }

    // Size presets.
    FluMenu* sizeMenu = new FluMenu(menu_);
    sizeMenu->setTitle(QStringLiteral("大小"));
    QActionGroup* sizeGroup = new QActionGroup(menu_);
    sizeGroup->setExclusive(true);
    for (qreal scale : sizeValues_) {
        FluAction* item = new FluAction(QStringLiteral("%1%").arg(int(qRound(scale * 100.0))), sizeMenu);
        item->setCheckable(true);
        item->setData(scale);
        sizeGroup->addAction(item);
        sizeMenu->addAction(item);
        sizeItems_.append(item);
        connect(item, &QAction::triggered, this, [this, scale] { setDisplayScale(scale); });
    }
    FluAction* sizeToggle = new FluAction(FluAwesomeType::Zoom, QStringLiteral("大小"), menu_);
    sizeToggle->setMenu(sizeMenu);
    menu_->addAction(sizeToggle);

    // Always-on-top can be turned off so the pet hides behind working windows.
    topmostToggle_ = new FluAction(FluAwesomeType::Pin, QStringLiteral("始终置顶"), menu_);
    topmostToggle_->setCheckable(true);
    menu_->addAction(topmostToggle_);
    connect(topmostToggle_, &QAction::toggled, this, &PetWindow::setTopmost);

    menu_->addSeparator();

    quitAction_ = new FluAction(FluAwesomeType::ChromeClose, QStringLiteral("退出应用"), menu_);
    menu_->addAction(quitAction_);
    connect(quitAction_, &QAction::triggered, qApp, &QApplication::quit);

    refreshChecks();
    return menu_;
}

void PetWindow::refreshChecks()
{
    if (!menu_) {
        return;
    }
    if (playToggle_) {
        playToggle_->setText(playing_ ? QStringLiteral("暂停动画") : QStringLiteral("继续动画"));
        // setAwesomeType() re-renders the glyph for the active theme.
        playToggle_->setAwesomeType(playing_ ? FluAwesomeType::Pause : FluAwesomeType::Play);
    }
    if (topmostToggle_) {
        topmostToggle_->setChecked(topmost_);
    }
    for (FluAction* item : sizeItems_) {
        item->setChecked(qFuzzyCompare(item->data().toDouble(), displayScale_));
    }
    FluAction* current = actionItems_.value(sheet_.action().file, nullptr);
    if (current) {
        current->setChecked(true);
    }
}

void PetWindow::switchAction(const QString& key)
{
    if (!library_) {
        return;
    }
    const PetAction* action = library_->find(key);
    if (!action) {
        qWarning().noquote() << QStringLiteral("动作清单里找不到：%1").arg(key);
        return;
    }
    if (action->file == sheet_.action().file) {
        return;
    }
    SpriteSheet next;
    QString error;
    if (!next.load(*action, decodeScale_, &error)) {
        // Keeping the previous sheet is better than leaving the pet blank.
        qWarning().noquote() << QStringLiteral("切换动作失败，保留当前动作：%1").arg(error);
        return;
    }
    qInfo().noquote() << QStringLiteral("切换到动作：%1（%2）").arg(action->id, action->file);
    setSheet(next);
}

void PetWindow::setTopmost(bool topmost)
{
    if (topmost_ == topmost) {
        return;
    }
    topmost_ = topmost;
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::Tool;
    if (topmost_) {
        flags |= Qt::WindowStaysOnTopHint;
    }
    // Changing the flags of a visible window destroys and recreates its handle,
    // so the window has to be shown again for the new flags to take effect.
    const bool wasVisible = isVisible();
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground);
    if (wasVisible) {
        show();
    }
}

bool PetWindow::captureMenuTo(const QString& path)
{
    FluMenu* menu = ensureMenu();
    menu->show();
    menu->adjustSize();
    const QPixmap pixmap = menu->grab();
    menu->hide();
    if (pixmap.isNull()) {
        qWarning().noquote() << QStringLiteral("菜单截图为空");
        return false;
    }
    if (!pixmap.save(path)) {
        qWarning().noquote() << QStringLiteral("菜单截图保存失败：%1").arg(path);
        return false;
    }
    qInfo().noquote() << QStringLiteral("菜单已导出：%1（%2x%3）").arg(path).arg(pixmap.width()).arg(pixmap.height());
    return true;
}

void PetWindow::contextMenuEvent(QContextMenuEvent* event)
{
    FluMenu* menu = ensureMenu();
    // QContextMenuEvent is not a QSinglePointEvent: map its widget-local
    // position to global coordinates instead.
    menu->exec(mapToGlobal(event->pos()));
}

void PetWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        setPlaying(!playing_);
        return;
    }
    QWidget::keyPressEvent(event);
}
