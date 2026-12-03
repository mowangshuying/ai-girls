#include "PetWindow.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QRandomGenerator>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include "ActionLibrary.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluPMenu.h"

namespace {

// A decoded sheet is ~26 MB at the default decode scale, and the drag cycle
// bounces between exactly two of them (base + drag reaction), so a cache that
// pins the base and the one on screen is enough; no LRU bookkeeping.
constexpr int kCacheCapacity = 3;

// How long the pet may sit untouched before it starts doing something by
// itself. Randomised so it does not look like a metronome.
constexpr int kIdleDelayMinMs = 45000;
constexpr int kIdleDelayMaxMs = 90000;

// FluPMenuStyle draws no check indicator at all (its CE_MenuItem handler looks at
// neither checkState nor QAction::isChecked), so the active entry keeps being
// marked with a CheckMark glyph. The style only reserves the icon column once some
// action of that menu owns an icon (hasChildIcon()), so every entry starts with
// this transparent placeholder instead: marking an item then cannot shift the
// labels of its siblings.
QIcon markPlaceholder(const QSize& iconSize)
{
    QPixmap pixmap(iconSize);
    pixmap.fill(Qt::transparent);
    return QIcon(pixmap);
}

// Submenu row. QMenu::addMenu() would use the child's menuAction(), a plain
// QAction whose icon is frozen at whatever theme was active when it was built;
// attaching the child menu to a FluAction instead puts the row glyph on the same
// theme-refresh path as every other entry. QMenu treats an action with a menu
// attached as a submenu trigger, which is exactly what its own menuAction() is.
FluAction* submenuRow(QWidget* owner, FluPMenu* subMenu, const QString& title, FluAwesomeType icon)
{
    // The text-only ctor leaves the action without an icon, which is what the
    // category rows want: a glyph there would shift every sibling's label.
    FluAction* row = icon == FluAwesomeType::None ? new FluAction(title, owner)
                                                  : new FluAction(icon, title, owner);
    row->setMenu(subMenu);
    return row;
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

    // The sheet handed in by main() is the looping base; overrides only borrow
    // the stage. Seed the cache with it so the first hand-back does not decode.
    baseFile_ = sheet_.action().file;
    sheetCache_.insert(baseFile_, sheet_);
    cacheOrder_.append(baseFile_);
    collectBehaviourActions();

    // One-shot countdown that keeps re-arming itself: untouched for a while, the
    // pet does something by itself, then the countdown starts over.
    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    connect(idleTimer_, &QTimer::timeout, this, [this] {
        // QMenu::exec() runs a nested event loop, so this can fire while the
        // context menu is open; swapping the animation behind it would surprise.
        if (!playing_ || dragging_ || !overrideFile_.isEmpty() || (menu_ && menu_->isVisible())) {
            restartIdleCountdown();
            return;
        }
        QStringList pool;
        for (const QString& file : idlePool_) {
            if (file != baseFile_) {
                pool.append(file);
            }
        }
        if (!pool.isEmpty()) {
            const int index = int(QRandomGenerator::global()->bounded(int(pool.size())));
            playOverride(pool.at(index), false);
        }
        restartIdleCountdown();
    });
    restartIdleCountdown();

    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
}

void PetWindow::collectBehaviourActions()
{
    if (!library_) {
        return;
    }
    for (const PetAction& action : library_->actions()) {
        // The slug prefixes are the manifest's own grouping: exactly one drag
        // reaction and eight idle bits, and they survive a category rename.
        if (action.file.startsWith(QLatin1String("drag-"))) {
            dragFile_ = action.file;
        } else if (action.file.startsWith(QLatin1String("idle-"))) {
            idlePool_.append(action.file);
        }
    }
}

void PetWindow::restartIdleCountdown()
{
    if (!idleTimer_) {
        return;
    }
    const int span = kIdleDelayMaxMs - kIdleDelayMinMs;
    idleTimer_->start(kIdleDelayMinMs + int(QRandomGenerator::global()->bounded(span + 1)));
}

bool PetWindow::loadCached(const QString& file, SpriteSheet* out, QString* error)
{
    if (!library_) {
        if (error) {
            *error = QStringLiteral("没有动作包清单");
        }
        return false;
    }
    const PetAction* action = library_->find(file);
    if (!action) {
        if (error) {
            *error = QStringLiteral("动作清单里找不到：%1").arg(file);
        }
        return false;
    }

    const auto cached = sheetCache_.constFind(action->file);
    if (cached != sheetCache_.constEnd()) {
        *out = cached.value();
        return true;
    }

    SpriteSheet sheet;
    if (!sheet.load(*action, decodeScale_, error)) {
        return false;
    }
    sheetCache_.insert(action->file, sheet);
    cacheOrder_.append(action->file);

    // Each entry pins roughly 26 MB of pixels, so drop the oldest sheet that is
    // neither the base nor the one on screen; when everything left is pinned,
    // stop instead of thrashing the two sheets the layers keep bouncing between.
    while (cacheOrder_.size() > kCacheCapacity) {
        bool dropped = false;
        for (int i = 0; i < cacheOrder_.size(); ++i) {
            const QString candidate = cacheOrder_.at(i);
            if (candidate == baseFile_ || candidate == sheet_.action().file) {
                continue;
            }
            sheetCache_.remove(candidate);
            cacheOrder_.removeAt(i);
            dropped = true;
            break;
        }
        if (!dropped) {
            break;
        }
    }

    *out = sheet;
    return true;
}

void PetWindow::applySheet(const SpriteSheet& sheet)
{
    sheet_ = sheet;
    frame_ = 0;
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

void PetWindow::playOverride(const QString& file, bool loopUntilStopped)
{
    if (file.isEmpty() || !library_ || !playing_) {
        return;
    }
    SpriteSheet sheet;
    QString error;
    if (!loadCached(file, &sheet, &error)) {
        qWarning().noquote() << QStringLiteral("行为动作加载失败：%1").arg(error);
        return;
    }
    if (sheet.action().file == sheet_.action().file) {
        return;
    }
    overrideFile_ = sheet.action().file;
    overrideLoops_ = loopUntilStopped;
    // The window title stays on the base action: an idle bit borrowing the stage
    // is not something the user asked for and should not rename the pet.
    applySheet(sheet);
    qInfo().noquote() << QStringLiteral("临时动作：%1（%2）").arg(sheet.action().id, sheet.action().file);
}

void PetWindow::endOverride()
{
    if (overrideFile_.isEmpty()) {
        return;
    }
    overrideFile_.clear();
    overrideLoops_ = false;
    SpriteSheet sheet;
    QString error;
    if (loadCached(baseFile_, &sheet, &error)) {
        applySheet(sheet);
        qInfo().noquote() << QStringLiteral("回到基础动作：%1（%2）").arg(sheet.action().id, sheet.action().file);
    } else {
        qWarning().noquote() << QStringLiteral("回到基础动作失败：%1").arg(error);
    }
}

void PetWindow::setSheet(const SpriteSheet& sheet)
{
    // An explicit sheet is the looping base: it drops any behaviour override that
    // was borrowing the stage, becomes the window title, and is what the menu
    // marks, because the user asked for this action and not for the idle bit.
    baseFile_ = sheet.action().file;
    overrideFile_.clear();
    overrideLoops_ = false;
    if (!sheetCache_.contains(baseFile_)) {
        sheetCache_.insert(baseFile_, sheet);
        cacheOrder_.append(baseFile_);
    }
    setWindowTitle(sheet.action().id);
    applySheet(sheet);
    refreshChecks();
    restartIdleCountdown();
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
    const int next = (frame_ + 1) % count;
    // A one-shot behaviour bit gives the stage back after exactly one loop. The
    // base action and the drag reaction (overrideLoops_) keep looping instead.
    if (next == 0 && !overrideFile_.isEmpty() && !overrideLoops_) {
        endOverride();
        return;
    }
    frame_ = next;
    update();
}

void PetWindow::setPlaying(bool playing)
{
    // Pausing hands the stage back first, so the frozen frame is the action the
    // user chose rather than whatever idle bit happened to be mid-cycle.
    if (!playing) {
        endOverride();
    }
    playing_ = playing;
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    restartIdleCountdown();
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
        // The manifest ships a dedicated "being dragged" reaction; loop it while
        // the button is held and hand back to the base on release.
        playOverride(dragFile_, true);
        restartIdleCountdown();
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
        // Let go of the drag reaction; the base action takes the stage back.
        endOverride();
        restartIdleCountdown();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

FluPMenu* PetWindow::ensureMenu()
{
    if (menu_) {
        refreshChecks();
        return menu_;
    }

    menu_ = new FluPMenu(this);
    // The popup takes the foreground while it is open; put the sprite back on top
    // once it goes away. aboutToHide() also covers the dismissal paths that do not
    // come back through the blocking exec().
    connect(menu_, &QMenu::aboutToHide, this, &PetWindow::raise);

    // Play / pause. The glyph doubles as the state indicator, because FluPMenuStyle
    // draws no check indicator.
    playToggle_ = new FluAction(FluAwesomeType::Pause, QStringLiteral("暂停动画"), menu_);
    menu_->addAction(playToggle_);
    connect(playToggle_, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    menu_->addSeparator();

    // Action switching: one submenu per manifest category. A submenu row is built as
    // a FluAction carrying the child menu through QAction::setMenu() -- exactly what
    // QMenu::addMenu() does internally with menuAction() -- because that keeps the
    // row's glyph on the theme-refreshed FluIconUtils path instead of a plain QAction.
    const QSize iconSize(menu_->getMenuItemIconWH(), menu_->getMenuItemIconWH());
    if (library_ && !library_->actions().isEmpty()) {
        FluPMenu* actionsMenu = new FluPMenu(QStringLiteral("切换动作"), menu_);
        menu_->addAction(submenuRow(menu_, actionsMenu, QStringLiteral("切换动作"), FluAwesomeType::MapLayers));
        for (const PetAction& action : library_->actions()) {
            FluPMenu* category = categoryMenus_.value(action.category, nullptr);
            if (!category) {
                category = new FluPMenu(action.category, actionsMenu);
                categoryMenus_.insert(action.category, category);
                categoryOrder_.append(action.category);
                actionsMenu->addAction(submenuRow(actionsMenu, category, action.category, FluAwesomeType::None));
            }
            FluAction* item = new FluAction(action.id, category);
            item->setData(action.file);
            item->setIcon(markPlaceholder(iconSize));
            category->addAction(item);
            actionItems_.insert(action.file, item);
            connect(item, &QAction::triggered, this, [this, file = action.file] { switchAction(file); });
        }
    }

    // Size presets.
    FluPMenu* sizeMenu = new FluPMenu(QStringLiteral("大小"), menu_);
    menu_->addAction(submenuRow(menu_, sizeMenu, QStringLiteral("大小"), FluAwesomeType::Zoom));
    for (qreal scale : sizeValues_) {
        FluAction* item = new FluAction(QStringLiteral("%1%").arg(int(qRound(scale * 100.0))), sizeMenu);
        item->setData(scale);
        item->setIcon(markPlaceholder(iconSize));
        sizeMenu->addAction(item);
        sizeItems_.append(item);
        connect(item, &QAction::triggered, this, [this, scale] { setDisplayScale(scale); });
    }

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
    // FluPMenu has no view widget to ask; the style owns the icon metric and the
    // QSS sets it to 20, which is also its default.
    const int iconWH = menu_->getMenuItemIconWH();
    const QIcon placeholder = markPlaceholder(QSize(iconWH, iconWH));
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
    // The marker follows the base action, never the sheet currently on screen: an
    // idle bit or the drag reaction borrowing the stage must not move the CheckMark.
    for (auto it = actionItems_.constBegin(); it != actionItems_.constEnd(); ++it) {
        setMenuMark(it.value(), it.key() == baseFile_, placeholder);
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
    // An explicit pick becomes the new base. The comparison is against baseFile_,
    // not the sheet on screen, which may be an idle bit that is about to be
    // replaced anyway; picking the base again just hands the stage back.
    if (action->file == baseFile_) {
        endOverride();
        restartIdleCountdown();
        return;
    }
    SpriteSheet next;
    QString error;
    if (!loadCached(action->file, &next, &error)) {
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
    FluPMenu* menu = ensureMenu();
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
    FluPMenu* menu = ensureMenu();
    // QContextMenuEvent is not a QSinglePointEvent: map its widget-local
    // position to global coordinates instead.
    // This is QMenu::exec(): it blocks and runs its own adjustPosition(), which is
    // what keeps the popup on screen near the edges -- the manual clamp the
    // FluRoundMenu path needed is gone. aboutToHide() already raised the sprite, the
    // explicit call covers the paths that signal does not fire on.
    menu->exec(mapToGlobal(event->pos()));
    raise();
    // Opening the menu counts as attention: the pet should not start an idle bit
    // right after the user dismissed it.
    restartIdleCountdown();
}

void PetWindow::keyPressEvent(QKeyEvent* event)
{
    restartIdleCountdown();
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
