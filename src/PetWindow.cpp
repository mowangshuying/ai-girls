#include "PetWindow.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include "ActionLibrary.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluMenuAniType.h"
#include "FluRoundMenu.h"

namespace {

// QGuiApplication has no availableGeometry(); ask the screen the pet lives on.
QRect availableScreenRect(const QWidget* widget)
{
    QScreen* target = widget->screen();
    if (target == nullptr) {
        target = QGuiApplication::primaryScreen();
    }
    return target ? target->availableGeometry() : QRect();
}

// FluRoundMenu::exec() is non-blocking and never flips the popup above the cursor,
// so pull the anchor point back until the whole popup (its layout reserves the
// side and lower margins for the drop shadow) fits inside the available geometry.
QPoint clampToScreen(const QPoint& pos, const QSize& size, const QRect& available)
{
    if (!available.isValid()) {
        return pos;
    }
    QPoint clamped = pos;
    clamped.setX(qMin(clamped.x(), available.right() - size.width()));
    clamped.setY(qMin(clamped.y(), available.bottom() - size.height()));
    clamped.setX(qMax(clamped.x(), available.left()));
    clamped.setY(qMax(clamped.y(), available.top()));
    return clamped;
}

// FluRoundMenu renders no check state at all (neither FluRoundMenu.qss nor its
// delegates look at QAction::isChecked), so the active entry is marked with a
// CheckMark glyph. The delegate only reserves the icon column when some action of
// that menu owns an icon, so every entry starts with this transparent placeholder
// instead: marking an item then cannot shift the labels of its siblings.
QIcon markPlaceholder(const QSize& iconSize)
{
    QPixmap pixmap(iconSize);
    pixmap.fill(Qt::transparent);
    return QIcon(pixmap);
}

void setMenuMark(FluAction* item, bool active, const QIcon& placeholder)
{
    if ((item->getAwesomeType() == FluAwesomeType::CheckMark) == active) {
        return;
    }
    if (active) {
        item->setAwesomeType(FluAwesomeType::CheckMark);
    } else {
        // setAwesomeType(None) keeps the previous icon, so clear it by hand.
        item->setAwesomeType(FluAwesomeType::None);
        item->setIcon(placeholder);
    }
}

} // namespace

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
    // The CheckMark marker has to follow the newly loaded action.
    refreshChecks();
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

FluRoundMenu* PetWindow::ensureMenu()
{
    if (menu_) {
        refreshChecks();
        return menu_;
    }

    menu_ = new FluRoundMenu(QString(), FluAwesomeType::None, this);
    // FluRoundMenuView starts with m_maxVisibleItem = -1, i.e. no cap at all, which
    // would let the 106 actions blow the popup up past the screen height.
    menu_->setMaxVisibleItems(15);
    // The popup takes the foreground when it opens; bring the sprite back once it is
    // dismissed. Note closed() only fires from QMenu::close(), so the explicit
    // raise() after exec() covers a dismissal done through hide().
    connect(menu_, &FluRoundMenu::closed, this, &PetWindow::raise);

    // Play / pause. The glyph doubles as the state indicator, because there is no
    // check indicator to fall back on in this menu.
    playToggle_ = new FluAction(FluAwesomeType::Pause, QStringLiteral("暂停动画"), menu_);
    menu_->addAction(playToggle_);
    connect(playToggle_, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    menu_->addSeparator();

    // Action switching: one submenu per manifest category. Submenus have to be
    // FluRoundMenu objects (FluRoundMenu::addMenu builds a FluSubMenuItemWidget for
    // them) and every entry has to be a FluAction, because addAction() casts the
    // QAction* it is handed to FluAction* without checking.
    if (library_ && !library_->actions().isEmpty()) {
        const QSize iconSize = menu_->getView()->iconSize();
        FluRoundMenu* actionsMenu = new FluRoundMenu(QStringLiteral("切换动作"), FluAwesomeType::MapLayers, menu_);
        for (const PetAction& action : library_->actions()) {
            FluRoundMenu* category = categoryMenus_.value(action.category, nullptr);
            if (!category) {
                category = new FluRoundMenu(action.category, FluAwesomeType::None, actionsMenu);
                category->setMaxVisibleItems(15);
                categoryMenus_.insert(action.category, category);
                categoryOrder_.append(action.category);
                actionsMenu->addMenu(category);
            }
            FluAction* item = new FluAction(action.id, category);
            item->setData(action.file);
            item->setIcon(markPlaceholder(iconSize));
            category->addAction(item);
            actionItems_.insert(action.file, item);
            connect(item, &QAction::triggered, this, [this, file = action.file] { switchAction(file); });
        }
        menu_->addMenu(actionsMenu);
    }

    // Size presets.
    FluRoundMenu* sizeMenu = new FluRoundMenu(QStringLiteral("大小"), FluAwesomeType::Zoom, menu_);
    sizeMenu->setMaxVisibleItems(15);
    const QSize sizeIconSize = sizeMenu->getView()->iconSize();
    for (qreal scale : sizeValues_) {
        FluAction* item = new FluAction(QStringLiteral("%1%").arg(int(qRound(scale * 100.0))), sizeMenu);
        item->setData(scale);
        item->setIcon(markPlaceholder(sizeIconSize));
        sizeMenu->addAction(item);
        sizeItems_.append(item);
        connect(item, &QAction::triggered, this, [this, scale] { setDisplayScale(scale); });
    }
    menu_->addMenu(sizeMenu);

    // Always-on-top can be turned off so the pet hides behind working windows. Its
    // state is shown by the glyph, so the action stays non-checkable.
    topmostToggle_ = new FluAction(FluAwesomeType::Pin, QStringLiteral("始终置顶"), menu_);
    menu_->addAction(topmostToggle_);
    connect(topmostToggle_, &QAction::triggered, this, [this] { setTopmost(!topmost_); });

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
    const QIcon placeholder = markPlaceholder(menu_->getView()->iconSize());
    if (playToggle_) {
        playToggle_->setText(playing_ ? QStringLiteral("暂停动画") : QStringLiteral("继续动画"));
        // setAwesomeType() re-renders the glyph for the active theme.
        playToggle_->setAwesomeType(playing_ ? FluAwesomeType::Pause : FluAwesomeType::Play);
    }
    if (topmostToggle_) {
        topmostToggle_->setAwesomeType(topmost_ ? FluAwesomeType::PinnedFill : FluAwesomeType::Pin);
    }
    for (FluAction* item : sizeItems_) {
        setMenuMark(item, qFuzzyCompare(item->data().toDouble(), displayScale_), placeholder);
    }
    // The marker follows the sheet that is actually loaded, which is what setSheet()
    // changes on a successful switchAction().
    for (auto it = actionItems_.constBegin(); it != actionItems_.constEnd(); ++it) {
        setMenuMark(it.value(), it.key() == sheet_.action().file, placeholder);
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
    // The glyph is the only state indicator this menu has.
    refreshChecks();
}

bool PetWindow::captureMenuTo(const QString& path)
{
    FluRoundMenu* menu = ensureMenu();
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
    FluRoundMenu* menu = ensureMenu();
    // QContextMenuEvent is not a QSinglePointEvent: map its widget-local
    // position to global coordinates instead.
    // FluRoundMenu::exec() shadows QMenu::exec(): it does not block and never flips
    // the popup near the screen edge, so clamp here. The menu size is final because
    // every addAction()/addMenu() already ran adjustSize().
    const QPoint pos = clampToScreen(mapToGlobal(event->pos()), menu->size(), availableScreenRect(this));
    menu->exec(pos, true, FluMenuAniType::dropDown);
    raise();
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
