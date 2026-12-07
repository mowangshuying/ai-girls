#include "Pet.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QSettings>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QToolTip>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include "ActionLibrary.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluIconUtils.h"
#include "FluPMenu.h"
#include "FluThemeUtils.h"
#include "HeadMenu.h"
#include "AiGirlsGarden.h"

namespace {

// A decoded sheet is ~26 MB at the default decode scale, and the drag cycle
// bounces between exactly two of them (base + drag reaction), so a cache that
// pins the base and the one on screen is enough; no LRU bookkeeping.
constexpr int kCacheCapacity = 3;

// How long the pet may sit untouched before it starts doing something by
// itself. Randomised so it does not look like a metronome.
constexpr int kIdleDelayMinMs = 45000;
constexpr int kIdleDelayMaxMs = 90000;

// Walking. The window follows the PLANTED FOOT frame by frame. Screen foot x = window x +
// foot x inside the canvas, so keeping the planted foot still on screen -- which is what
// walking looks like -- requires d(window) = -d(foot). The per-frame series comes from
// SpriteSheet::stanceShift(), measured on the decode worker; nothing here declares a
// distance or a speed.
// Both earlier approaches were wrong. A random 150-350 px asked the feet to cover several
// times their real stride. Averaging a measured total over the active frames was better
// calibrated but still constant-speed, and a foot's real per-frame displacement is not
// constant, so it slid too. Length comes from walking MORE ROUNDS, never from going faster.
constexpr int kWalkDelayMinMs = 15000;
constexpr int kWalkDelayMaxMs = 20000;
constexpr int kWalkRoundsMin = 3;
constexpr int kWalkRoundsMax = 6;

// A sheet earns a window translation only if its planted foot actually slides BACKWARD
// inside the canvas. That is how a walk cycle is drawn: the body advances while the foot
// stays on the ground, so in a fixed canvas the foot travels backward by about one stride
// per stance. An in-place performance has no such slide, however much its legs swing.
// Cadence is the second half of the test, and the one that actually matters here.
// Amplitude alone cannot separate a gait from a rotation. Measured on this build with
// --gait-metrics (the shipped code path; an offline probe uses the INVERTED sign convention
// and was the source of an earlier wrong verdict), denominator = 320 decoded px:
//   move-synth-walk     ratio 0.2407  steps 4  net +77.01 px  (built to walk: +40 px/stance)
//   move-crab-walk      ratio 0.0436  steps 2  net +20.79 px  <-- the one real walker here
//   move-run-turn-left  ratio 0.0479  steps 1  net +13.44 px  (one 49-frame turn arc)
//   move-spin-360       ratio 0.0113  steps 1  net  +5.66 px
//   move-float-step     ratio 0.0000  steps 0  net  -9.69 px
//   idle-breathing      ratio 0.0000  steps 0  net  -1.29 px  (real in-place control)
//   move-synth-inplace  ratio 0.0000  steps 0  net  -0.51 px  (built to oscillate)
// run-turn-left scores a HIGHER ratio than crab-walk yet must not walk: its whole score is
// one continuous drift over frames 71-119 (+15.34 px), which is the arc of the turn, not a
// step -- translating for it slides the pet sideways with its feet planted. crab-walk slides
// in separate repeated stances (36-42:+8.12, 47-51:+4.45, 66-75:+4.85). Repeating is what a
// gait is, so the gate requires at least two distinct backward-slide stances.
constexpr int kWalkMinStepCount = 2;

// Amplitude floor, deliberately low: kStanceMinStepPx already forces every counted stance
// to clear 2.0 decoded px, so cadence carries the discrimination and this only rejects
// sheets whose steps are individually real but collectively negligible.
constexpr qreal kWalkMinStanceRatio = 0.02;

// Both halves must hold. Kept as one predicate so the veto in beginOverride() and the
// arming in applySheet() can never drift apart.
bool sheetCanCarryWalk(const SpriteSheet& sheet)
{
    return sheet.stanceStepCount() >= kWalkMinStepCount
        && sheet.stanceTravelRatio() >= kWalkMinStanceRatio;
}

// Fling physics. Releasing the drag is only a throw when the cursor was still
// moving: below kFlingMinSpeedPxPerS the pet simply stays where it was let go,
// which is what a slow, deliberate drag should feel like.
constexpr int kFlingSampleWindowMs = 120;   // how far back the speed is measured
constexpr int kFlingTickMs = 16;            // ~60 Hz integration step
constexpr qreal kFlingMinSpeedPxPerS = 250.0;
constexpr qreal kFlingStopSpeedPxPerS = 20.0;
constexpr qreal kFlingMaxSpeedPxPerS = 4000.0;  // clamp a violent flick
// Exponential friction: the speed is multiplied by this fraction every second,
// so the travelled distance converges and the settle time barely depends on how
// hard the flick was.
constexpr qreal kFlingRetainPerSecond = 0.25;
constexpr qreal kFlingRestitution = 0.55;   // speed kept after bouncing off an edge

// Window-origin bounds inside which the character -- not its transparent 16:9 window
// -- stays on screen. One definition on purpose: the fling bounce and bringPetToView()
// used to carry their own copy of this arithmetic, and the two drifted apart, so
// restoring the pet from the tray dragged a correctly parked sprite back inside.
QRect visibleOriginBounds(const QRect& available, const QRect& visible)
{
    const int left = available.left() - visible.left();
    const int top = available.top() - visible.top();
    // qMax keeps the range valid when the sprite is bigger than the screen, the same
    // way the old window-rect clamp did.
    return QRect(QPoint(left, top),
                 QPoint(qMax(left, available.right() - visible.right()),
                        qMax(top, available.bottom() - visible.bottom())));
}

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

// Glyph ink height is a design property, not a pipeline one: every FluAction
// renders its glyph at 0.7 of the icon slot, but ChromeClose's X fills the em
// box (measured 14 px ink in the 20 px slot) while Pause / Pin / Zoom /
// MapLayers carry built-in padding (12 px), which made the quit row read as
// oversized. Re-render a glyph shrunk to the 12 px ink height and centred in
// the slot. The app has no runtime theme switch (no setTheme call in src/),
// so the one-off custom icon is not at risk of FluAction::onThemeChanged
// replacing it with the unbalanced 30 px render.
QIcon balancedGlyphIcon(FluAwesomeType type, int slot)
{
    const QPixmap glyph = FluIconUtils::getFluentIconPixmap(type, FluThemeUtils::getUtils()->getTheme(), slot, slot);
    const int ink = slot * 12 / 14; // 20 -> 17, X ink 14 -> 12
    QPixmap canvas(slot, slot);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawPixmap((slot - ink) / 2, (slot - ink) / 2, ink, ink, glyph);
    painter.end();
    return QIcon(canvas);
}

// Submenu row. QMenu::addMenu() would use the child's menuAction(), a plain
// QAction whose icon is frozen at whatever theme was active when it was built;
// attaching the child menu to a FluAction instead puts the row glyph on the same
// theme-refresh path as every other entry. QMenu treats an action with a menu
// attached as a submenu trigger, which is exactly what its own menuAction() is.
FluAction* submenuRow(QWidget* owner, FluPMenu* subMenu, const QString& title, FluAwesomeType icon)
{
    // The text-only ctor leaves the action without an icon; callers passing None
    // must pin the icon column themselves with a transparent placeholder (see
    // ensureMenu). An icon-less row keeps the menu's m_hasIcon false only until
    // the first child submenu lays out: that child's sizeFromContents travels up
    // the style proxy chain with the child as widget, flips this menu's m_hasIcon
    // mid-session, and the next repaint jumps every row's text by the icon column.
    FluAction* row = icon == FluAwesomeType::None ? new FluAction(title, owner)
                                                  : new FluAction(icon, title, owner);
    row->setMenu(subMenu);
    return row;
}

// Bounding box of the non-transparent pixels of an ARGB32_Premultiplied image
// (memory order B,G,R,A on little-endian), null when the image is empty. Used
// to trim the transparent padding of a 16:9 sheet frame down to the character
// itself -- the same rule scripts/make_icon.ps1 applies to the exe icon.
QRect opaqueBoundingBox(const QImage& image)
{
    int minX = image.width(), minY = image.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < image.height(); ++y) {
        const uchar* line = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            if (line[x * 4 + 3] != 0) {
                minX = qMin(minX, x);
                maxX = qMax(maxX, x);
                minY = qMin(minY, y);
                maxY = qMax(maxY, y);
            }
        }
    }
    if (maxX < minX || maxY < minY) {
        return QRect();
    }
    return QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

// Rows a single popup can show before it would leave the work area.
// FluPMenuStyle deliberately does not draw CE_MenuScroller, so an over-tall
// menu is not scrollable: the overflow is simply unreachable. A category that
// cannot fit is therefore split into sibling pages at build time.
// Row pitch is ppMenuItemHeight + ppMenuItemSpacing (30 + 2 in all three themes).
int menuRowBudget(const FluPMenu* menu)
{
    const int pitch = qMax(1, menu->getMenuItemHeight() + menu->getMenuItemSpacing());
    // The menu is built once, before any popup position is known, so the primary
    // screen is the only honest reference here. Two rows of slack cover the
    // cursor anchor and the panel border.
    const QScreen* screen = QGuiApplication::primaryScreen();
    const int available = screen ? screen->availableGeometry().height() : 1040;
    return qMax(4, (available - 2 * pitch) / pitch);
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

Pet::Pet(const SpriteSheet& sheet, const ActionLibrary* library, qreal displayScale, qreal decodeScale,
                     int menuMaxRows, QWidget* parent)
    : QWidget(parent), sheet_(sheet), library_(library), decodeScale_(decodeScale),
      displayScale_(std::clamp(displayScale, 0.05, 2.0)), menuMaxRows_(menuMaxRows)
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
    connect(timer_, &QTimer::timeout, this, &Pet::onTick);

    // Only ever running while a throw is in flight; see beginFling().
    flingTimer_ = new QTimer(this);
    flingTimer_->setTimerType(Qt::PreciseTimer);
    connect(flingTimer_, &QTimer::timeout, this, &Pet::onFlingTick);

    sizeValues_ = {0.20, 0.26, 0.32, 0.42, 0.55};

    // The sheet handed in by main() is the looping base; overrides only borrow
    // the stage. Seed the cache with it so the first hand-back does not decode.
    baseFile_ = sheet_.action().file;
    sheetCache_.insert(baseFile_, sheet_);
    cacheOrder_.append(baseFile_);
    // One worker at a time: two concurrent decodes would double the ~105 MB
    // transient peak for no gain, since only the newest intent is ever applied.
    decodePool_.setMaxThreadCount(1);
    collectBehaviourActions();
    // The drag reaction is the one override a person is actually waiting on, so
    // it is decoded in the background while the pet is still settling in.
    prefetch(dragFile_);

    // One-shot countdown that keeps re-arming itself: untouched for a while, the
    // pet does something by itself, then the countdown starts over.
    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    connect(idleTimer_, &QTimer::timeout, this, [this] {
        // QMenu::exec() runs a nested event loop, so this can fire while the
        // context menu is open; swapping the animation behind it would surprise.
        // A throw in flight counts as "busy" too: an idle bit starting while the
        // pet is still skittering across the screen would look unrelated.
        if (!playing_ || dragging_ || flinging_ || !overrideFile_.isEmpty() || (menu_ && menu_->isVisible())) {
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

    // Walking countdown, same re-arming shape as the idle one: one-shot, re-armed
    // after every fire including the ones that bail for busy.
    walkTimer_ = new QTimer(this);
    walkTimer_->setSingleShot(true);
    connect(walkTimer_, &QTimer::timeout, this, &Pet::startWalk);
    restartWalkCountdown();

    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
    ensureTray();
}

Pet::~Pet()
{
    // The worker captures this pointer to report back, so the window may not
    // finish destructing while a decode is still running.
    decodePool_.waitForDone();
}

namespace {

// A saved position from a monitor that has since been unplugged would put the
// sprite where nobody can click it, which is the exact failure the tray exists to
// recover from -- so the persisted spot is only honoured if some screen still has
// room for the window there.
bool reachableOnSomeScreen(const QPoint& topLeft, const QSize& size)
{
    const QRect rect(topLeft, size);
    const auto screens = QGuiApplication::screens();
    for (QScreen* screen : screens) {
        if (screen->availableGeometry().intersects(rect)) {
            return true;
        }
    }
    return false;
}

}

void Pet::restoreState()
{
    QSettings settings;
    const bool topmost = settings.value(QLatin1String(petsettings::kTopmost), true).toBool();
    if (topmost != topmost_) {
        setTopmost(topmost);
    }

    const QPoint saved = settings.value(QLatin1String(petsettings::kWindowPos)).toPoint();
    if (!saved.isNull() && reachableOnSomeScreen(saved, size())) {
        move(saved);
        return;
    }
    // Sit the pet near the bottom-right of the work area so it is easy to spot.
    const QRect available = QGuiApplication::primaryScreen()->availableGeometry();
    move(available.right() - width() - 64, available.bottom() - height() - 64);
}

void Pet::saveState() const
{
    QSettings settings;
    settings.setValue(QLatin1String(petsettings::kWindowPos), pos());
    settings.setValue(QLatin1String(petsettings::kDisplayScale), displayScale_);
    settings.setValue(QLatin1String(petsettings::kTopmost), topmost_);
}

QIcon Pet::trayIconFor(const SpriteSheet& sheet)
{
    // The character is the icon: frameImage() already composites one frame onto a
    // transparent ARGB32_Premultiplied image, so no extra asset has to ship.
    // But the frames are 16:9: fitting one into a square canvas leaves the figure
    // a narrow band that the shell then shrinks to a few tray pixels. Crop to the
    // opaque bounding box first and re-centre it in a square with a small margin
    // — the same rule scripts/make_icon.ps1 applies to the exe icon.
    // 256 keeps the figure ~115 px tall from the 320x180 decoded frame, so the
    // 120 px canvas fill is a near 1:1 copy instead of a blurry upscale.
    const QImage frame = sheet.frameImage(0, QSize(256, 256));
    const QRect box = opaqueBoundingBox(frame);
    QImage canvas(128, 128, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    if (!box.isEmpty()) {
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        // ~6% margin so the figure does not touch the tray's rounded corners.
        const QSize fitted = box.size().scaled(QSize(120, 120), Qt::KeepAspectRatio);
        painter.drawImage(QRect((128 - fitted.width()) / 2, (128 - fitted.height()) / 2,
                                fitted.width(), fitted.height()),
                          frame, box);
    }
    return QIcon(QPixmap::fromImage(canvas));
}

HeadMenu* Pet::ensureHeadMenu()
{
    if (headMenu_) {
        return headMenu_;
    }
    headMenu_ = new HeadMenu(this);
    // 对话 is a placeholder until the chat feature exists: the button is part
    // of the interaction shape the user asked for, and clicking it says so
    // instead of silently doing nothing.
    connect(headMenu_->chatButton(), &QPushButton::clicked, this, [this] {
        const QPushButton* chat = headMenu_->chatButton();
        const QPoint anchor = chat->mapToGlobal(QPoint(chat->width() / 2, -6));
        headMenu_->hide();
        QToolTip::showText(anchor, QStringLiteral("聊天功能还没实装，敬请期待。"));
    });
    // 设置 opens the AiGirlsGarden window -- an empty shell by user decision;
    // the full menu lives on as the tray menu. show() on an already-created
    // window just un-hides it, so closing the window is never destructive.
    connect(headMenu_->settingsButton(), &QPushButton::clicked, this, [this] {
        headMenu_->hide();
        AiGirlsGarden* window = ensureMainWindow();
        // isVisible() is TRUE for a minimised window, so the old "not visible"
        // guard skipped the restore entirely: raise() and activateWindow() do
        // not undo minimisation, so clicking 设置 on a minimised window brought
        // nothing back. showNormal() un-hides AND un-minimises in one shot.
        const bool firstShow = !window->isVisible();
        window->showNormal();
        if (firstShow) {
            // framelesshelper owns this window's geometry: a manual move()
            // before show() gets corrected by its margin bookkeeping (measured
            // 30 px vertical drift against the work-area centre). waitReady()
            // is the library's own path -- it blocks until the frameless
            // takeover finished, then centres the real window rect on the
            // desktop work area. An already-open window is only raised, never
            // re-centred under the user's cursor.
            window->waitReady();
        }
        window->raise();
        window->activateWindow();
        restartIdleCountdown();
    });
    connect(headMenu_->quitButton(), &QPushButton::clicked, qApp, &QApplication::quit);
    return headMenu_;
}

AiGirlsGarden* Pet::ensureMainWindow()
{
    if (!mainWindow_) {
        // Deliberately unparented: a top-level window owned by the pet would be
        // pulled into the pet's tool/topmost z-band and could never sit behind
        // normal work windows. QApplication still deletes it at exit.
        mainWindow_ = new AiGirlsGarden();
    }
    return mainWindow_;
}

void Pet::ensureTray()
{
    if (tray_) {
        return;
    }
    // The offscreen platform (and a shell without a notification area) reports
    // false here; the app then keeps its previous behaviour instead of failing.
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        qInfo().noquote() << QStringLiteral("系统托盘不可用，仅能通过角色自身与 Esc 操作。");
        return;
    }
    tray_ = new QSystemTrayIcon(this);
    tray_->setIcon(trayIconFor(sheet_));
    tray_->setToolTip(QStringLiteral("AI 娘花园 · %1").arg(sheet_.action().id));
    // One menu, two entry points. Building a second tray menu would duplicate the
    // play/pause and topmost toggles that refreshChecks() keeps in sync, and the
    // two copies would drift.
    tray_->setContextMenu(ensureMenu());
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            bringPetToView();
        }
    });
    tray_->show();
    qInfo().noquote() << QStringLiteral("托盘已就绪：单击找回宠物，右键打开菜单。");
}

void Pet::bringPetToView()
{
    show();
    QScreen* screen = QGuiApplication::primaryScreen();
    if (screen) {
        // A monitor change or a drag to a dead edge can leave the whole sprite
        // unreachable, so pull it back inside the work area -- measured against the
        // character, through the same helper onFlingTick() uses. Clamping the window
        // rect instead (the old version, which also kept a bare 40 px of it on
        // screen) undid a legitimate edge resting position: a pet parked at -86 was
        // dragged back to 0 and looked like it had never bounced at all.
        const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
        const QPoint here = pos();
        const int x = qBound(bounds.left(), here.x(), bounds.right());
        const int y = qBound(bounds.top(), here.y(), bounds.bottom());
        if (x != here.x() || y != here.y()) {
            move(x, y);
        }
    }
    raise();
    activateWindow();
    restartIdleCountdown();
    qInfo().noquote() << QStringLiteral("从托盘找回宠物：%1").arg(sheet_.action().id);
}

void Pet::collectBehaviourActions()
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
        } else if (action.file.startsWith(QLatin1String("move-"))) {
            // Candidates, not a verdict. Which of these can actually carry the pet is
            // decided from measured pixels in applySheet(), because nothing is decoded
            // yet at this point. Listing the whole move-* family means a genuine forward
            // sheet added later starts walking on its own, with no code change.
            // The verdict is deliberately not inherited from history here: an earlier
            // revision hard-coded this list after a BODY-CENTROID measurement scored
            // move-crab-walk at 0.4 px, apparently identical to idle-breathing, and wrote
            // it off as an in-place march. That measurement was an artefact -- in an
            // alternating gait the left foot swings forward exactly as the right swings
            // back, so a merged centroid cancels the stride it is supposed to reveal.
            // The per-foot re-measurement that followed did NOT rescue crab-walk: dense
            // stance sampling shows its left foot oscillating around x~143 (net -1.28 px
            // per stance) while the right stays pinned at x~176. Every shipped move-*
            // sheet is in-place, so the whole family is listed as candidates and each one
            // is refused by its own pixels in beginOverride().
            walkPool_.append(action.file);
        }
    }
}

void Pet::restartIdleCountdown()
{
    if (!idleTimer_) {
        return;
    }
    const int span = kIdleDelayMaxMs - kIdleDelayMinMs;
    idleTimer_->start(kIdleDelayMinMs + int(QRandomGenerator::global()->bounded(span + 1)));
}

void Pet::restartWalkCountdown()
{
    if (!walkTimer_) {
        return;
    }
    const int span = kWalkDelayMaxMs - kWalkDelayMinMs;
    walkTimer_->start(kWalkDelayMinMs + int(QRandomGenerator::global()->bounded(span + 1)));
}

void Pet::startWalk()
{
    // The same busy rules as the idle countdown: a walk must not start behind a menu,
    // a drag, a throw, or another override.
    if (!playing_ || dragging_ || flinging_ || !overrideFile_.isEmpty()
        || (menu_ && menu_->isVisible()) || walkPool_.isEmpty()) {
        restartWalkCountdown();
        return;
    }
    QStringList pool;
    for (const QString& file : walkPool_) {
        if (file != baseFile_) {
            pool.append(file);
        }
    }
    if (pool.isEmpty()) {
        restartWalkCountdown();
        return;
    }
    const int index = int(QRandomGenerator::global()->bounded(int(pool.size())));
    // How far is deliberately NOT decided here: the distance comes from the sheet's own
    // measured stride in applySheet(), the first place the pixels exist. What is randomised
    // is how many rounds the pet walks, so a longer stroll means more steps at the same
    // honest speed instead of a faster slide -- which is the whole skating bug.
    walkRounds_ = kWalkRoundsMin
                  + int(QRandomGenerator::global()->bounded(kWalkRoundsMax - kWalkRoundsMin + 1));
    walkDir_ = QRandomGenerator::global()->bounded(2) == 0 ? -1 : 1;
    // Only the intent is recorded here. The gait may still need a background decode
    // that takes over a second, and translating during it would slide the base
    // action -- feet planted, window moving -- using the previous walk's step.
    // applySheet() arms the walk once this exact sheet is on screen.
    const QString gait = pool.at(index);
    walkPendingFile_ = gait;
    playOverride(gait, false);
    const PetAction* picked = library_->find(gait);
    qInfo().noquote() << QStringLiteral("自主行走：%1（%2，%3，%4 轮）")
                             .arg(picked ? picked->id : gait, gait,
                                  walkDir_ < 0 ? QStringLiteral("向左") : QStringLiteral("向右"),
                                  QString::number(walkRounds_));
    restartWalkCountdown();
}

void Pet::stopWalk()
{
    walking_ = false;
    walkPendingFile_.clear();
    walkFile_.clear();
    mirrored_ = false;
    walkCarry_ = 0.0;
    // Cleared here as well as armed in applySheet(): a walk cut short by the menu, the
    // screen edge or a drag must not leave rounds outstanding for the next one.
    walkRoundsLeft_ = 0;
}

bool Pet::takeCached(const QString& file, SpriteSheet* out)
{
    const auto cached = sheetCache_.constFind(file);
    if (cached == sheetCache_.constEnd()) {
        return false;
    }
    *out = cached.value();
    cacheOrder_.removeOne(file);
    cacheOrder_.append(file);
    return true;
}

void Pet::cacheSheet(const SpriteSheet& sheet)
{
    const QString file = sheet.action().file;
    if (file.isEmpty() || sheetCache_.contains(file)) {
        return;
    }
    sheetCache_.insert(file, sheet);
    cacheOrder_.append(file);

    // Each entry pins roughly 26 MB of pixels. The base and the drag reaction are
    // what the behaviour layers keep bouncing between, so those stay; everything
    // else goes oldest first. QImage is implicitly shared, so dropping a sheet
    // that is still on screen does not pull the pixels out from under the painter.
    while (cacheOrder_.size() > kCacheCapacity) {
        bool dropped = false;
        for (int i = 0; i < cacheOrder_.size(); ++i) {
            const QString candidate = cacheOrder_.at(i);
            if (candidate == baseFile_ || candidate == dragFile_) {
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
}

void Pet::requestSheet(const QString& file, Wanted mode, bool loopUntilStopped)
{
    if (file.isEmpty() || !library_) {
        return;
    }
    const PetAction* action = library_->find(file);
    if (!action) {
        qWarning().noquote() << QStringLiteral("动作清单里找不到：%1").arg(file);
        return;
    }
    wantedFile_ = action->file;
    wantedMode_ = mode;
    wantedLoops_ = loopUntilStopped;

    SpriteSheet sheet;
    if (takeCached(action->file, &sheet)) {
        applyWanted(sheet, mode, loopUntilStopped);
        return;
    }
    if (decodingFile_ != action->file) {
        startBackgroundDecode(*action);
    }
}

void Pet::startBackgroundDecode(const PetAction& action)
{
    // The worker gets a copy: ActionLibrary belongs to the GUI thread, and
    // SpriteSheet::load() only ever touches QImage/QImageReader, which are
    // reentrant. Nothing here may create a QPixmap or paint.
    const PetAction target = action;
    const qreal scale = decodeScale_;
    decodingFile_ = target.file;
    decodePool_.start([this, target, scale]() {
        QElapsedTimer clock;
        clock.start();
        SpriteSheet sheet;
        QString error;
        const bool ok = sheet.load(target, scale, &error);
        const qint64 elapsedMs = clock.elapsed();
        QMetaObject::invokeMethod(this, [this, target, sheet, ok, error, elapsedMs]() {
            onSheetDecoded(target.file, sheet, ok, error, elapsedMs);
        }, Qt::QueuedConnection);
    });
}

void Pet::onSheetDecoded(const QString& file, const SpriteSheet& sheet, bool ok, const QString& error, qint64 elapsedMs)
{
    if (decodingFile_ == file) {
        decodingFile_.clear();
    }
    if (!ok) {
        qWarning().noquote() << QStringLiteral("解码精灵图失败：%1（%2）").arg(file, error);
        if (wantedFile_ == file) {
            wantedFile_.clear();
            wantedMode_ = Wanted::None;
        }
        return;
    }
    qInfo().noquote() << QStringLiteral("后台解码 %1：%2 ms").arg(file).arg(elapsedMs);
    cacheSheet(sheet);
    // The newest intent wins. A sheet that landed late is still worth keeping,
    // but it must not overwrite something the user asked for in the meantime.
    if (wantedFile_ != file) {
        return;
    }
    const Wanted mode = wantedMode_;
    const bool loops = wantedLoops_;
    wantedFile_.clear();
    wantedMode_ = Wanted::None;
    wantedLoops_ = false;
    applyWanted(sheet, mode, loops);
}

void Pet::applyWanted(const SpriteSheet& sheet, Wanted mode, bool loopUntilStopped)
{
    switch (mode) {
    case Wanted::Base:
        qInfo().noquote() << QStringLiteral("切换到动作：%1（%2）")
                                 .arg(sheet.action().id, sheet.action().file);
        setSheet(sheet);
        break;
    case Wanted::HandBack:
        overrideFile_.clear();
        overrideLoops_ = false;
        applySheet(sheet);
        qInfo().noquote() << QStringLiteral("回到基础动作：%1（%2）")
                                 .arg(sheet.action().id, sheet.action().file);
        break;
    case Wanted::OverrideOnce:
    case Wanted::OverrideLoop:
        beginOverride(sheet, loopUntilStopped);
        break;
    case Wanted::None:
        break;
    }
}

void Pet::beginOverride(const SpriteSheet& sheet, bool loopUntilStopped)
{
    if (sheet.action().file == sheet_.action().file) {
        return;
    }
    // A walk the gait's own pixels refuse must not be performed in place. This veto has
    // to happen BEFORE overrideFile_ is set: applySheet() runs after the override is
    // already committed, so rejecting there still plays the whole gait out on the spot.
    // That is what "the pet keeps running in place" actually was -- the walk scheduler
    // picked a gait, announced a direction and a round count, and then translated nothing.
    // A locomotion intent that cannot locomote is not a performance worth showing; the
    // base action simply keeps playing. The sheet stays reachable from the menu, where
    // picking it is an explicit request to watch it rather than a failed attempt to walk.
    if (!walkPendingFile_.isEmpty() && sheet.action().file == walkPendingFile_
        && !sheetCanCarryWalk(sheet)) {
        // Permanent, not per-attempt: leaving it in means every walk countdown pays
        // another ~1.4 s cold decode to arrive at the same rejection.
        walkPool_.removeAll(sheet.action().file);
        walkPendingFile_.clear();
        qInfo().noquote() << QStringLiteral("步态无重复迈步（比 %1，%2 段），取消行走：%3")
                                 .arg(sheet.stanceTravelRatio(), 0, 'f', 4)
                                 .arg(sheet.stanceStepCount())
                                 .arg(sheet.action().file);
        return;
    }
    overrideFile_ = sheet.action().file;
    overrideLoops_ = loopUntilStopped;
    // The window title stays on the base action: an idle bit borrowing the stage
    // is not something the user asked for and should not rename the pet.
    applySheet(sheet);
    qInfo().noquote() << QStringLiteral("临时动作：%1（%2）")
                             .arg(sheet.action().id, sheet.action().file);
}

void Pet::prefetch(const QString& file)
{
    if (file.isEmpty() || !library_) {
        return;
    }
    SpriteSheet sheet;
    if (takeCached(file, &sheet)) {
        return;
    }
    const PetAction* action = library_->find(file);
    if (!action) {
        return;
    }
    // No intent recorded: the result only lands in the cache.
    startBackgroundDecode(*action);
}


void Pet::applySheet(const SpriteSheet& sheet)
{
    // A walk belongs to the gait that armed it. If a different sheet is taking the
    // stage -- the menu picked a new base, an idle bit slipped in -- the walk ends
    // here. setSheet() clears overrideFile_ without going through endOverride(), and
    // onTick()'s round-end test keys off overrideFile_, so an uncancelled walk would
    // keep translating the new sheet with the previous gait's envelope until the
    // screen clamp stopped it. This is the one choke point every sheet change
    // passes through, which is why the guard lives here and not in setSheet().
    if (walking_ && sheet.action().file != walkFile_) {
        stopWalk();
    }
    sheet_ = sheet;
    frame_ = 0;
    resize(displaySize());
    if (!walkPendingFile_.isEmpty()) {
        if (sheet.action().file == walkPendingFile_ && sheetCanCarryWalk(sheet)) {
            // The gait is on screen now, so this is where the walk arms -- not in
            // startWalk(). A cold decode takes over a second, and translating during it
            // would slide the base action with its feet planted.
            walkPendingFile_.clear();
            walking_ = true;
            // The guard at the top of this function compares against this, so it has
            // to name the sheet the walk was armed against. Left empty it would
            // degrade into "stop on every sheet change" -- safe by accident, wrong
            // in intent, and it would also stop a walk that is being re-armed onto
            // the very same gait.
            walkFile_ = sheet.action().file;
            // The gait sheets face left, so a rightward walk mirrors the character to
            // face where it is going instead of moonwalking.
            mirrored_ = (walkDir_ > 0);
            walkCarry_ = 0.0;
            walkRoundsLeft_ = qMax(1, walkRounds_);
            // No distance and no per-frame step are computed here any more: onTick reads
            // stanceShift()[frame_] and moves the window by the planted foot's own
            // displacement. Declaring either was the source of the sliding.
            qInfo().noquote() << QStringLiteral("步态支撑期后移比 %1，逐帧跟随：%2")
                                     .arg(sheet.stanceTravelRatio(), 0, 'f', 4)
                                     .arg(sheet.action().file);
        } else if (sheet.action().file == walkPendingFile_) {
            // Backstop for the paths that do not go through beginOverride() (the menu
            // picking this exact sheet as base while a walk is pending). The walk path
            // itself is refused upstream in beginOverride(), BEFORE the override is
            // committed, so a gait that cannot carry the pet is never performed in place.
            // Rejecting only here used to leave overrideFile_ set, which played the whole
            // gait out on the spot -- the "pet keeps running in place" symptom.
            // Drop it from the pool for good, not just for this attempt: leaving it in
            // means every walk countdown pays another ~1.4 s cold decode (and the ~105 MB
            // peak behind it) to arrive at the same rejection. A real forward sheet added
            // later clears the bar and walks without a code change.
            walkPool_.removeAll(sheet.action().file);
            qInfo().noquote() << QStringLiteral("步态无支撑期后移（比 %1），不平移：%2")
                                     .arg(sheet.stanceTravelRatio(), 0, 'f', 4)
                                     .arg(sheet.action().file);
            walkPendingFile_.clear();
        } else {
            // Something else took the stage before the gait landed (an idle bit, or
            // the user picking an action). Drop the pending walk instead of letting
            // it arm later against an unrelated sheet.
            walkPendingFile_.clear();
        }
    }
    timer_->setInterval(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    // Respecting the current play state keeps a paused pet from resuming on its own.
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    update();
}

void Pet::playOverride(const QString& file, bool loopUntilStopped)
{
    if (file.isEmpty() || !library_ || !playing_) {
        return;
    }
    if (file == sheet_.action().file) {
        return;
    }
    requestSheet(file, loopUntilStopped ? Wanted::OverrideLoop : Wanted::OverrideOnce, loopUntilStopped);
}


void Pet::endOverride()
{
    // The walk rides on the override: handing the stage back ends it.
    stopWalk();
    // A drag can end before its reaction finished decoding. That pending override
    // has to be dropped, otherwise it would take the stage after the button is
    // already gone.
    if (wantedMode_ == Wanted::OverrideOnce || wantedMode_ == Wanted::OverrideLoop) {
        wantedFile_.clear();
        wantedMode_ = Wanted::None;
        wantedLoops_ = false;
    }
    if (overrideFile_.isEmpty()) {
        return;
    }
    // Handing back does not wait on a decode: the base is pinned in the cache.
    requestSheet(baseFile_, Wanted::HandBack);
}


void Pet::setSheet(const SpriteSheet& sheet)
{
    // An explicit sheet is the looping base: it drops any behaviour override that
    // was borrowing the stage, becomes the window title, and is what the menu
    // marks, because the user asked for this action and not for the idle bit.
    baseFile_ = sheet.action().file;
    overrideFile_.clear();
    overrideLoops_ = false;
    cacheSheet(sheet);
    setWindowTitle(sheet.action().id);
    if (tray_) {
        tray_->setIcon(trayIconFor(sheet));
        tray_->setToolTip(QStringLiteral("AI 娘花园 · %1").arg(sheet.action().id));
    }
    applySheet(sheet);
    refreshChecks();
    restartIdleCountdown();
}

void Pet::setDisplayScale(qreal displayScale)
{
    displayScale_ = std::clamp(displayScale, 0.05, 2.0);
    // Keep the feet in place: grow/shrink around the bottom edge.
    const QPoint bottom = mapToGlobal(QPoint(width() / 2, height()));
    resize(displaySize());
    move(bottom.x() - width() / 2, bottom.y() - height());
    refreshChecks();
    update();
    saveState();
}

QSize Pet::displaySize() const
{
    const PetAction& action = sheet_.action();
    return QSize(std::max(1, int(std::lround(action.frameWidth * displayScale_))),
                 std::max(1, int(std::lround(action.frameHeight * displayScale_))));
}

QRect Pet::visibleSpriteRect() const
{
    const QSize window = size();
    const QRect cell = sheet_.frameRect(0);
    const QRect bounds = sheet_.opaqueBounds();
    if (cell.isEmpty() || bounds.isEmpty() || window.isEmpty()) {
        // No sheet (or a fully transparent one): the window is all there is.
        return QRect(QPoint(0, 0), window);
    }

    // Reproduce the fit-and-centre transform SpriteSheet::paintFrame() draws with,
    // so the box lines up with the pixels instead of drifting by the rounding.
    QSize fitted = cell.size();
    fitted.scale(window, Qt::KeepAspectRatio);
    if (fitted.isEmpty()) {
        return QRect(QPoint(0, 0), window);
    }
    const QPoint origin((window.width() - fitted.width()) / 2,
                        (window.height() - fitted.height()) / 2);
    const qreal sx = qreal(fitted.width()) / qreal(cell.width());
    const qreal sy = qreal(fitted.height()) / qreal(cell.height());
    const QRect out(origin + QPoint(int(std::lround(bounds.x() * sx)), int(std::lround(bounds.y() * sy))),
                    QSize(qMax(1, int(std::lround(bounds.width() * sx))),
                          qMax(1, int(std::lround(bounds.height() * sy)))));
    const QRect clipped = out.intersected(QRect(QPoint(0, 0), window));
    if (mirrored_) {
        // Mirror the box about the window's vertical centre line, so the clamp follows
        // the pixels the user sees rather than the un-mirrored sheet.
        return QRect(QPoint(window.width() - clipped.x() - clipped.width(), clipped.y()), clipped.size());
    }
    return clipped;
}

void Pet::onTick()
{
    const int count = sheet_.frameCount();
    if (count <= 0) {
        return;
    }
    const int next = (frame_ + 1) % count;
    // A one-shot behaviour bit gives the stage back after exactly one loop. The
    // base action and the drag reaction (overrideLoops_) keep looping instead.
    // A walk is the exception that has to be counted rather than assumed: its speed is
    // pinned to the sheet's measured stride, so the only way to go further is to keep the
    // same gait running for more rounds. Ending at the first wrap would cut every walk to
    // one stride (a couple of dozen pixels) and make the calibration invisible.
    if (next == 0 && !overrideFile_.isEmpty() && !overrideLoops_) {
        if (walking_ && walkRoundsLeft_ > 1) {
            --walkRoundsLeft_;
        } else {
            endOverride();
            return;
        }
    }
    frame_ = next;
    // The window follows the planted foot, frame by frame. stanceShift()[i] is that foot's
    // own displacement inside the canvas, so moving the window by its negation keeps the
    // foot still on screen. Frames where the foot switches or does not slide carry 0, so the
    // pinned lead-in and the settling tail advance the animation without moving the window
    // -- no separate active-window gate is needed, the series already encodes it.
    if (walking_) {
        const QVector<qreal>& shift = sheet_.stanceShift();
        if (frame_ >= 0 && frame_ < shift.size() && shift[frame_] != 0.0) {
            // The source sheets face left. Walking left (walkDir_ -1, unmirrored) the body
            // advances left while the planted foot slides RIGHT inside the canvas, so the
            // window moves by -shift. Walking right mirrors the sprite, which flips canvas
            // x, so it moves by +shift. Both cases are walkDir_ * shift.
            // stanceShift is in decoded pixels while the widget draws at displayScale_, so
            // the ratio converts between them without needing the frame width.
            const qreal scale = displayScale_ / decodeScale_;
            walkCarry_ += qreal(walkDir_) * shift[frame_] * scale;
            // Truncate toward zero and keep the remainder's sign, so a leftward walk
            // accumulates fractional pixels exactly as a rightward one does.
            const int step = (walkCarry_ >= 0.0) ? int(walkCarry_) : -int(-walkCarry_);
            walkCarry_ -= qreal(step);
            if (step != 0) {
                QPoint target = pos() + QPoint(step, 0);
                QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
                if (!screen) {
                    screen = QGuiApplication::primaryScreen();
                }
                if (screen) {
                    // Same clamp the fling bounce and the tray recall use: the character's
                    // visible box, not the window rect.
                    const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
                    target.setX(qBound(bounds.left(), target.x(), bounds.right()));
                }
                if (target == pos()) {
                    // The edge is reached: end the walk instead of straining against the
                    // clamp for the rest of the round.
                    stopWalk();
                    endOverride();
                } else {
                    move(target);
                }
            }
        }
    }
    update();
}

void Pet::setPlaying(bool playing)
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

void Pet::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    if (mirrored_) {
        // Mirror about the window's vertical centre line: the gait sheets face right,
        // so a leftward walk flips the character to face where it is going.
        painter.translate(width(), 0);
        painter.scale(-1, 1);
    }
    sheet_.paintFrame(&painter, rect(), frame_);
}

void Pet::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        // Grabbing a pet that is still flying cancels the throw; it is not a
        // settle, so the spot is not written and the animation is not handed
        // back yet -- the new drag's override takes over a few lines below.
        stopFling(false);
        // Grabbing the pet cancels a walk in progress: a walk that keeps translating
        // under the user's cursor would fight the drag.
        stopWalk();
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        // The manifest ships a dedicated "being dragged" reaction; loop it while
        // the button is held and hand back to the base on release.
        playOverride(dragFile_, true);
        restartIdleCountdown();
        // Start the speed window from scratch: a sample from the previous drag
        // would leak into this one's release velocity.
        dragClock_.start();
        dragSamples_.clear();
        noteDragSample(event->globalPosition().toPoint());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void Pet::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        noteDragSample(event->globalPosition().toPoint());
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void Pet::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        setCursor(Qt::OpenHandCursor);
        // A release that still carries speed turns into a throw. The drag
        // reaction then keeps the stage and the spot stays unsaved until the
        // pet has actually settled -- see stopFling().
        beginFling();
        if (!flinging_) {
            // Let go of the drag reaction; the base action takes the stage back.
            endOverride();
            restartIdleCountdown();
            // Only on release: saving per move event would hammer the registry
            // for a position that is still changing.
            saveState();
        }
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void Pet::noteDragSample(const QPoint& globalPos)
{
    if (!dragClock_.isValid()) {
        return;
    }
    const qint64 now = dragClock_.elapsed();
    dragSamples_.append(qMakePair(now, globalPos));
    // Keep only the trailing window; older samples would drag the average down
    // and make a fast flick read as slow.
    while (!dragSamples_.isEmpty() && now - dragSamples_.first().first > kFlingSampleWindowMs) {
        dragSamples_.removeFirst();
    }
}

void Pet::beginFling()
{
    if (dragSamples_.size() < 2) {
        return;
    }
    const qint64 span = dragSamples_.last().first - dragSamples_.first().first;
    if (span <= 0) {
        return;
    }
    const QPoint delta = dragSamples_.last().second - dragSamples_.first().second;
    QPointF velocity(qreal(delta.x()) * 1000.0 / qreal(span), qreal(delta.y()) * 1000.0 / qreal(span));
    const qreal speed = std::hypot(velocity.x(), velocity.y());
    if (speed < kFlingMinSpeedPxPerS) {
        return;
    }
    if (speed > kFlingMaxSpeedPxPerS) {
        velocity *= kFlingMaxSpeedPxPerS / speed;
    }
    flingVelocity_ = velocity;
    flinging_ = true;
    flingClock_.start();
    flingLastMs_ = 0;
    flingTimer_->start(kFlingTickMs);
}

void Pet::stopFling(bool settle)
{
    if (!flinging_) {
        return;
    }
    flinging_ = false;
    flingTimer_->stop();
    flingVelocity_ = QPointF();
    dragSamples_.clear();
    if (settle) {
        // The throw is over: give the animation back and persist the resting spot.
        endOverride();
        restartIdleCountdown();
        saveState();
    }
}

void Pet::onFlingTick()
{
    if (!flinging_) {
        flingTimer_->stop();
        return;
    }
    const qint64 now = flingClock_.elapsed();
    const qreal dt = flingLastMs_ == 0 ? qreal(kFlingTickMs) / 1000.0
                                       : qreal(now - flingLastMs_) / 1000.0;
    flingLastMs_ = now;
    if (dt <= 0.0) {
        return;
    }

    // Exponential decay over the real elapsed time, so a stalled timer tick
    // cannot make the pet drift further than the wall clock allows.
    flingVelocity_ *= std::pow(kFlingRetainPerSecond, dt);

    QPoint next = pos() + QPoint(int(std::lround(flingVelocity_.x() * dt)),
                                 int(std::lround(flingVelocity_.y() * dt)));

    // Bounce off the work area of the screen the sprite is on, measured against
    // the character's visible box rather than the window rect: a 16:9 frame is
    // mostly transparent padding (~90 px on each side at the default size), so
    // clamping the window made the pet reverse well before it looked like it had
    // reached the edge. qMax guards the case where the sprite is larger than the
    // screen itself, the same way bringPetToView() does.
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
        // Only reflect when the pet is actually heading into that edge. A slow drag
        // can leave the window outside these bounds (dragging has never clamped),
        // and reversing a velocity that already points back inside would fling the
        // pet straight off screen again instead of letting it walk back.
        if (next.x() < bounds.left()) {
            next.setX(bounds.left());
            if (flingVelocity_.x() < 0.0) {
                flingVelocity_.setX(-flingVelocity_.x() * kFlingRestitution);
            }
        } else if (next.x() > bounds.right()) {
            next.setX(bounds.right());
            if (flingVelocity_.x() > 0.0) {
                flingVelocity_.setX(-flingVelocity_.x() * kFlingRestitution);
            }
        }
        if (next.y() < bounds.top()) {
            next.setY(bounds.top());
            if (flingVelocity_.y() < 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
            }
        } else if (next.y() > bounds.bottom()) {
            next.setY(bounds.bottom());
            if (flingVelocity_.y() > 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
            }
        }
    }

    move(next);

    if (std::hypot(flingVelocity_.x(), flingVelocity_.y()) < kFlingStopSpeedPxPerS) {
        stopFling(true);
    }
}

FluPMenu* Pet::ensureMenu()
{
    if (menu_) {
        refreshChecks();
        return menu_;
    }

    menu_ = new FluPMenu(this);
    // The popup takes the foreground while it is open; put the sprite back on top
    // once it goes away. aboutToHide() also covers the dismissal paths that do not
    // come back through the blocking exec().
    connect(menu_, &QMenu::aboutToHide, this, &Pet::raise);

    // Play / pause. The glyph doubles as the state indicator, because FluPMenuStyle
    // draws no check indicator.
    playToggle_ = new FluAction(FluAwesomeType::Pause, QStringLiteral("暂停动画"), menu_);
    menu_->addAction(playToggle_);
    connect(playToggle_, &QAction::triggered, this, [this] { setPlaying(!playing_); });

    menu_->addSeparator();

    // Action switching: one submenu per manifest category, split into balanced
    // pages when a category cannot fit the work area (FluPMenuStyle draws no
    // CE_MenuScroller, so an over-tall popup is unreachable, not scrollable).
    // A submenu row is built as a FluAction carrying the child menu through
    // QAction::setMenu() -- exactly what QMenu::addMenu() does internally with
    // menuAction() -- because that keeps the row's glyph on the theme-refreshed
    // FluIconUtils path instead of a plain QAction.
    const QSize iconSize(menu_->getMenuItemIconWH(), menu_->getMenuItemIconWH());
    if (library_ && !library_->actions().isEmpty()) {
        FluPMenu* actionsMenu = new FluPMenu(QStringLiteral("切换动作"), menu_);
        menu_->addAction(submenuRow(menu_, actionsMenu, QStringLiteral("切换动作"), FluAwesomeType::MapLayers));

        // Group the manifest by category, first-appearance order.
        const QVector<PetAction>& actions = library_->actions();
        QVector<QPair<QString, QVector<int>>> grouped;
        for (int i = 0; i < actions.size(); ++i) {
            const QString& category = actions.at(i).category;
            bool found = false;
            for (auto& group : grouped) {
                if (group.first == category) {
                    group.second.append(i);
                    found = true;
                    break;
                }
            }
            if (!found) {
                grouped.append(qMakePair(category, QVector<int>{i}));
            }
        }

        const int budget = menuMaxRows_ > 0 ? menuMaxRows_ : menuRowBudget(menu_);
        for (const auto& group : grouped) {
            const int total = group.second.size();
            const int pages = qMax(1, (total + budget - 1) / budget);
            const int per = (total + pages - 1) / pages;
            for (int page = 0; page < pages; ++page) {
                QString title = group.first;
                if (pages > 1) {
                    title = QStringLiteral("%1 · %2/%3").arg(group.first).arg(page + 1).arg(pages);
                }
                FluPMenu* categoryMenu = new FluPMenu(title, actionsMenu);
                FluAction* categoryRow = submenuRow(actionsMenu, categoryMenu, title, FluAwesomeType::None);
                // Transparent placeholder, same trick as the leaf items: it pins
                // this menu's icon column during its own first layout. Without it
                // m_hasIcon stays false until the first category submenu lays out
                // -- that child's sizeFromContents travels up the style proxy
                // chain with the child as widget and flips the flag here -- and
                // the next repaint then jumps every category label by the icon
                // column (measured: 5 -> 27 px on first submenu hover).
                categoryRow->setIcon(markPlaceholder(iconSize));
                actionsMenu->addAction(categoryRow);
                const int first = page * per;
                const int last = qMin(first + per, total);
                for (int i = first; i < last; ++i) {
                    const PetAction& action = actions.at(group.second.at(i));
                    FluAction* item = new FluAction(action.id, categoryMenu);
                    item->setData(action.file);
                    item->setIcon(markPlaceholder(iconSize));
                    categoryMenu->addAction(item);
                    actionItems_.insert(action.file, item);
                    connect(item, &QAction::triggered, this, [this, file = action.file] { switchAction(file); });
                }
            }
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

    quitAction_ = new FluAction(balancedGlyphIcon(FluAwesomeType::ChromeClose, menu_->getMenuItemIconWH()),
                                QStringLiteral("退出应用"), menu_);
    menu_->addAction(quitAction_);
    connect(quitAction_, &QAction::triggered, qApp, &QApplication::quit);

    refreshChecks();
    return menu_;
}

void Pet::refreshChecks()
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

void Pet::switchAction(const QString& key)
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
    requestSheet(action->file, Wanted::Base);
}


void Pet::closeEvent(QCloseEvent* event)
{
    saveState();
    QWidget::closeEvent(event);
    // Esc is documented as "exit the app". quitOnLastWindowClosed is disabled
    // (see main.cpp) so that closing the AiGirlsGarden window cannot kill the
    // pet, which means the promise has to be kept here explicitly.
    qApp->quit();
}

void Pet::setTopmost(bool topmost)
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
    refreshChecks();    saveState();

}

bool Pet::captureHeadMenuTo(const QString& path)
{
    HeadMenu* menu = ensureHeadMenu();
    menu->adjustSize();
    const QPixmap pixmap = menu->grab();
    if (pixmap.isNull() || !pixmap.save(path)) {
        qWarning().noquote() << QStringLiteral("导出头顶按钮失败：%1").arg(path);
        return false;
    }
    qInfo().noquote() << QStringLiteral("已导出头顶按钮：%1（%2x%3）").arg(path).arg(pixmap.width()).arg(pixmap.height());
    return true;
}

bool Pet::captureMenuTo(const QString& path)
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

QString Pet::menuTreeText()
{
    FluPMenu* menu = ensureMenu();
    const int budget = menuMaxRows_ > 0 ? menuMaxRows_ : menuRowBudget(menu);
    QString text;
    QTextStream stream(&text);
    // Text, not pixels: this stays runnable under offscreen, where --menu-shot
    // cannot be trusted (no CJK font fallback). The counts are the evidence that
    // an over-tall category was split into pages.
    stream << QStringLiteral("菜单行预算：%1\n").arg(budget);
    const auto topLevel = menu->actions();
    for (QAction* action : topLevel) {
        if (action->isSeparator()) {
            stream << QStringLiteral("---\n");
            continue;
        }
        QMenu* sub = action->menu();
        if (!sub) {
            stream << QStringLiteral("- %1\n").arg(action->text());
            continue;
        }
        stream << QStringLiteral("* %1 (%2)\n").arg(action->text()).arg(sub->actions().size());
        const auto rows = sub->actions();
        for (QAction* row : rows) {
            QMenu* leaf = row->menu();
            if (leaf) {
                stream << QStringLiteral("    - %1 (%2)\n").arg(row->text()).arg(leaf->actions().size());
            } else {
                stream << QStringLiteral("    - %1\n").arg(row->text());
            }
        }
    }
    return text;
}

void Pet::contextMenuEvent(QContextMenuEvent* event)
{
    Q_UNUSED(event)
    // The direct menu popup is gone: right click now shows the three round
    // buttons above the head, and 设置 opens the same FluPMenu from there.
    ensureHeadMenu()->popUp();
    // Opening the buttons counts as attention: the pet should not start an idle
    // bit right after the user dismissed them.
    restartIdleCountdown();
}

void Pet::keyPressEvent(QKeyEvent* event)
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
