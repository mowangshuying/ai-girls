#include "Pet.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTranslator>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "ActionLibrary.h"
#include "AppConfig.h"
#include "FluAction.h"
#include "FluDef.h"
#include "FluIconUtils.h"
#include "FluPMenu.h"
#include "FluThemeUtils.h"
#include "HeadMenu.h"
#include "AiGirls.h"
#include "PetChatBubble.h"
#include "AudioPlayer.h"
#include "AudioRecorder.h"
#include "PetConversation.h"
#include "VoiceClient.h"
#include "behaviour/ActionTool.h"
#include "behaviour/Affinity.h"
#include "behaviour/IdleSchedule.h"
#include "behaviour/ScrollScale.h"

namespace {

// A decoded sheet is ~26 MB at the default decode scale, and the drag cycle
// bounces between exactly two of them (base + drag reaction), so a cache that
// pins the base and the one on screen is enough; no LRU bookkeeping.
constexpr int kCacheCapacity = 3;

// How long the pet may sit untouched before it starts doing something by
// itself. Randomised so it does not look like a metronome.
constexpr int kIdleDelayMinMs = 45000;
constexpr int kIdleDelayMaxMs = 90000;

// Walking. Displacement does not come from the animation's pixels, but it is not free of it
// either: two quantities decide the trip, and the hand-annotated table below owns both. The
// speed tier decides HOW FAST -- a trip covers `speed x real elapsed time`, exactly like the
// reference desktop pet (Coopanion keeps its step cadence and its travel speed as separate
// formulas), and the foot slide inside the canvas is only the amplitude of the illusion, never
// the source of the distance. The stride window decides WHEN -- the window of frames in which
// the character actually has a foot on the ground; outside it the pet stands still rather than
// skating on planted feet, which is the other way a "walking" desktop pet reads as broken.
//
// So the table below -- hand-annotated -- is the single truth for who walks, which way it
// faces, how fast and during which frames (docs/ai娘设计.md:131 makes motion a human
// verdict with only Translate allowed to move the window; :132 forces Front never to be
// mirrored; :139 keeps Pivot out of the walk pool). It lives in code, NOT in
// res/pets/qwen/manifest.json, which describes asset facts and is rewritten wholesale by
// scripts/fetch_pet_anims.py.
//
// Pixel measurements are a cross-check for the --gait-metrics report, never a decision
// input. Tracing the body alpha centroid frame by frame shows that every sheet in this pack is
// drawn centred in its canvas with no travel of its own. Those numbers are in NATIVE single
// frame pixels (the manifest's 640x360 cell, which is what the report measures even though the
// sheet is decoded at half that size): move-crab-walk spans 17.1 px with a net drift of -0.8,
// move-run-turn-left 39.0 px with +0.2 (that span is the leftward dash and its turn-back, not
// distance covered), move-float-step only 2.9 px, move-spin-360 35.9 px with 0.0 net (a pivot),
// idle-breathing 6.9 px with -0.0. The gate this replaces instead measured the planted-foot
// slide along the bottom band of the half-size decoded image -- +20.79 px per cycle, in a unit
// that is not the one above -- and treated it as travel. That is roughly 2 px/s: the visible
// result was the pet walking on the spot.
constexpr int kWalkDelayMinMs = 15000;
constexpr int kWalkDelayMaxMs = 20000;

// Speed tiers, as multiples of the DISPLAYED sprite width per second, so they follow
// displayScale_ and the window size without a magic pixel number. At the default 0.32 scale a
// frame is 640 x 0.32 = 205 px wide, so a stroll is ~123 px/s -- about one and a half body
// lengths per second, which is what a desktop pet's walk looks like -- and a run ~390 px/s.
constexpr qreal kStrollWidthsPerSecond = 0.6;
constexpr qreal kRunWidthsPerSecond = 1.9;

// How far one trip goes, as a fraction of the screen's available width, grouped by speed tier
// and attached to the table rows that use it. Shortened to 0.6x on 2026-12-07 because the earlier
// values read as a full crossing of the desktop every couple of minutes; a stroll is now a
// half-crossing: 288-634 px at 1920 px wide, roughly 2.3-5.2 s at ~123 px/s, which still fits
// inside one open stride window (f14-f102 is ~7.4 s of walking). A dash is a short burst:
// 134-230 px, so 0.35-0.6 s at ~390 px/s, well inside a single round of its own animation.
constexpr qreal kStrollTripMinFraction = 0.15;
constexpr qreal kStrollTripMaxFraction = 0.33;
constexpr qreal kRunTripMinFraction = 0.07;
constexpr qreal kRunTripMaxFraction = 0.12;

// Stride integration clock. Deliberately not the animation tick: at 12 fps the frame timer
// fires every ~83 ms, which makes the step size depend on the frame rate and makes one tick
// look like the whole trip. Same ~60 Hz step the fling integration uses.
constexpr int kWalkTickMs = 16;

// A tick that lands this late means the process was suspended or the window sat hidden, not
// that the pet took an enormous stride. Same guard the fling integration uses.
constexpr qint64 kWalkMaxStepMs = 250;

// The semantic table. Facing is what the artist drew, checked by eye on individual frames, and
// both walking sheets came out three-quarter LEFT: on move-crab-walk frames 0/45/85 both eyes
// are visible, so it is not a profile, but the head and torso sit left of centre with the hair
// drifting right -- a body turned slightly away from the direction of travel. Reading it as
// Front and sliding it sideways is the moonwalk this project's own design notes warn about
// (docs/ai娘设计.md §3.4), so it carries Facing::Left and is mirrored on rightward trips,
// exactly like move-run-turn-left. The cost is visible and accepted: during a rightward walk
// the fan and the satchel swap sides for those few seconds. A row that is not Translate carries
// no facing, no speed, no stride window and no trip budget. Everything else in the pack -- all
// 101 remaining actions -- is unlisted and therefore InPlace: an unannotated sheet never moves
// the window.
//
// The stride window (stepFirstFrame, stepLastFrame, inclusive) is the same kind of human verdict
// as facing, backed by the per-frame body centroid trace of the shipped sheets: move-crab-walk
// drifts 0.10-1.22 px/frame over f0-f13 (feet together, only the fan arm moving) and 0.21 down to
// 0.00 px/frame over f103-f119, while from f14 the feet separate and the steps reach 1.4-2.96
// px/frame; move-run-turn-left stands still at 0.00-0.03 px/frame over f0-f5 and settles back to
// 0.01-0.05 over f112-f119, with the run and its turn-back in between. Whole-frame energy cannot
// give this: SpriteSheet::motionWindow() calls move-crab-walk active from f2, because the fan
// wave already changes pixels while the character is still standing. Frame numbers belong to this
// asset pack (manifest frames=120), so re-measure them if the art changes.
const WalkProfile kWalkProfiles[] = {
    {"move-crab-walk.webp", "螃蟹走路", WalkMotion::Translate, WalkFacing::Left, kStrollWidthsPerSecond,
     14, 102, kStrollTripMinFraction, kStrollTripMaxFraction, true},
    {"move-run-turn-left.webp", "原地左转奔跑", WalkMotion::Translate, WalkFacing::Left, kRunWidthsPerSecond,
     6, 111, kRunTripMinFraction, kRunTripMaxFraction, true},
    {"move-float-step.webp", "原地漂浮踏步", WalkMotion::InPlace, WalkFacing::None, 0.0, 0, 0, 0.0, 0.0,
     false},
    {"move-spin-360.webp", "小幅度原地360度旋转展示", WalkMotion::Pivot, WalkFacing::None, 0.0, 0, 0, 0.0,
     0.0, false},
    {"work-pacing.webp", "工作状态-原地踱步张望", WalkMotion::InPlace, WalkFacing::None, 0.0, 0, 0, 0.0,
     0.0, false},
};

// A walk that cannot reach even this far in either direction means the pet is wedged against
// a wall; skip the trip rather than grind against the clamp for one tick.
constexpr int kWalkMinRoomPx = 60;
// Cap for the sequential-leg queue: a reply planning a two-leg journey sends
// two; three leaves room for a correction. Beyond it the leg is dropped.
constexpr int kWalkQueueMax = 3;
// Upper bound on how long a trip may wait for its gait to decode before the intent is
// dropped. A cold decode is ~1.4 s, so this only fires when the sheet never arrives.
constexpr qint64 kWalkPendingTimeoutMs = 6000;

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

// ---- 阶段 4 wiring: gesture feedback sheets (§4.1 / §4.2 / §10.1) ----
// Sheet names come from the manifest and nowhere else, so every slug below is one of the nine
// reactive emotion sheets that actually ship in res/pets/qwen/manifest.json. They are ASCII, hence
// char arrays plus fromLatin1() at the call site rather than a namespace-scope QString global.
// §4.2 pairs a primary with an alternative precisely so a repeated interaction is not the same
// performance twice; the alternative is only used when the primary is already what is on stage.
constexpr char kGestureTapSheet[] = "emotion-cheerful-wave.webp";       // 元气挥手
constexpr char kGestureTapAltSheet[] = "emotion-curtsy.webp";           // 淑女屈膝礼
constexpr char kGestureDoubleTapSheet[] = "emotion-giggly-tickle.webp"; // 挠痒咯咯笑
constexpr char kGestureHoldSheet[] = "emotion-happy-bounce.webp";       // 开心跃动
// §10.1 offers 害羞惊讶 or 挠痒咯咯笑 for a rub. The second slug is also the double-tap sheet, so
// the pair alternates and serveGestureFile() steps over whichever one is already playing.
constexpr const char* kGesturePatSheets[] = {"emotion-shy-surprised.webp", "emotion-giggly-tickle.webp"};
constexpr int kGesturePatSheetCount = 2;
// §4.2: one step of the attention ledger decays per this interval. It is a seconds-scale mood, so
// it has to settle by itself instead of keeping the pet annoyed until the process restarts.
constexpr qint64 kAttentionDecayMs = 8000;

// §4.2's upper tiers, wired by §10.7: the impatient tap and the tsundere sulk. Both
// are manifest slugs, like the four sheets above.
constexpr char kGestureImpatientSheet[] = "emotion-impatient-tap.webp";
constexpr char kGestureAnnoyedSheet[] = "emotion-tsundere-angry.webp";

// Which sheet a tap gets, by the three tiers of the attention ledger. A pet that was
// just tapped five times in a row does not wave again; by six it is cross.
static QString tapReactionFor(int attentionDebt, bool waveOnStage)
{
    switch (affinity::temperFor(attentionDebt)) {
    case affinity::Temper::Annoyed:
        return QString::fromLatin1(kGestureAnnoyedSheet);
    case affinity::Temper::Impatient:
        return QString::fromLatin1(kGestureImpatientSheet);
    case affinity::Temper::Friendly:
        break;
    }
    return QString::fromLatin1(waveOnStage ? kGestureTapAltSheet : kGestureTapSheet);
}

// Log names for the §10.7 events: a score line says both what happened and its cost.
static QString affinityEventName(affinity::Event event)
{
    switch (event) {
    case affinity::Event::Tap:
        return QStringLiteral("轻点 +1");
    case affinity::Event::Pat:
        return QStringLiteral("摸头 +3");
    case affinity::Event::HoldRelease:
        return QStringLiteral("长按 +2");
    case affinity::Event::DragGentle:
        return QStringLiteral("轻放 +1");
    case affinity::Event::FlingIntoEdge:
        return QStringLiteral("甩到屏幕边 -2");
    case affinity::Event::FatigueTier:
        return QStringLiteral("连点太多，烦了 -1");
    case affinity::Event::MissedDay:
        return QStringLiteral("无互动的一天 -1");
    }
    return QString();
}

// The classifier carries its own integer point so the state machine stays free of Qt's geometry
// types. Rounding to whole pixels is deliberate: its thresholds (6 px, 20 px) are pixel counts,
// and a sub-pixel device coordinate must not be able to cross one of them.
gesture::Point gesturePoint(const QPointF& pos)
{
    gesture::Point out;
    out.x = qint64(std::llround(pos.x()));
    out.y = qint64(std::llround(pos.y()));
    return out;
}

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
// Same floor the sheet loader uses (SpriteSheet's kOpaqueAlphaThreshold), and for the
// same measured reason: WebP carries lossy edge debris at alpha 1-7. Treating "not
// exactly zero" as opaque means one stray speck in the padding sets the box to the
// whole 16:9 frame, and the character is then scaled down to a sliver inside the
// 128 canvas -- the exact failure this crop exists to prevent, arriving silently.
constexpr uchar kOpaqueAlphaThreshold = 8;

QRect opaqueBoundingBox(const QImage& image)
{
    int minX = image.width(), minY = image.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < image.height(); ++y) {
        const uchar* line = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            if (line[x * 4 + 3] >= kOpaqueAlphaThreshold) {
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
    // claim a task bar entry (Qt::Tool). Composed by rebuildWindowFlags() so the topmost and
    // click-through flags have exactly one source of truth; at this point topmost_ is on and
    // nothing is transparent, which is the same set the literal flags used to give.
    rebuildWindowFlags();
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

    // The click-through grace window (§10.2). One-shot, armed only while the user has the
    // toggle on: when it fires the pet stops receiving input for real, unless an exception
    // list entry is up. This is the pet's own clock -- the design's earlier "hold a key to be
    // clickable again" path is forbidden by §13.1, and a transparent window could not see the
    // key press anyway.
    clickThroughTimer_ = new QTimer(this);
    clickThroughTimer_->setSingleShot(true);
    connect(clickThroughTimer_, &QTimer::timeout, this,
            [this] { applyClickThrough(QStringLiteral("宽限窗结束")); });

    // ---- 阶段 4 wiring ----
    // The gesture clock is armed once, here, and never re-armed: it is the single monotonic zero
    // every classifier window is measured against (hold deadline, double-tap interval, the 1.5 s
    // rub window). Re-arming it per press would reset that zero while a pending double-tap window
    // is still stored as an elapsed value, so the interval would go negative and every later
    // gesture would read as a double tap. Before this call the timer is invalid, which the
    // handlers read as 0 -- no interaction has been graded yet, and nothing may ever be fed the
    // wall clock here: click-through and the decode blacklist use
    // QDateTime::currentMSecsSinceEpoch() for their own TTLs, and handing that to the classifier
    // would teleport a hold past its 500 ms deadline on a DST jump.
    armGestureClock();
    // §4.2 attention ledger decay. Single-shot and re-armed by each step, so the count drains one
    // per kAttentionDecayMs and the timer simply stops once the ledger is back at zero.
    attentionDecayTimer_ = new QTimer(this);
    attentionDecayTimer_->setSingleShot(true);
    connect(attentionDecayTimer_, &QTimer::timeout, this, [this] {
        if (attentionDebt_ <= 0) {
            attentionDecayMs_ = 0;
            return;
        }
        --attentionDebt_;
        restartAttentionDecay();
    });
    // Pat (§10.1) arrives as hover, and Qt only delivers unpressed mouseMoveEvent() to a widget
    // that asked for it. The pet starts parked, so tracking is on from the beginning.
    setHoverTrackingEnabled(true);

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
    // The long-term score is restored and its missed days settled before the first
    // beat, so the first draw already sees the right lean (§10.7).
    restoreAffinity();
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
        // pet is still skittering across the screen would look unrelated. So does a
        // walk: while its gait is still decoding overrideFile_ is empty, and an idle
        // bit that lands in that window steals the stage, so the trip never arms. The head
        // buttons are a Qt::Popup with no nested loop of their own, so they have to be named
        // here or an idle bit starts behind them. So does the speech bubble: it is a Qt::Tool
        // window anchored to the crown, and an idle bit that walks off while the pet is
        // mid-sentence drags the tail across the screen.
        // §5.2 / §10.6 / §10.8: the beat belongs to the scheduler. Being busy is no longer a
        // reason to throw the beat away -- the scheduler parks it in its one slot and
        // serves it on the first free beat. A PAUSED pet is different: paused means
        // quiet, not "keep them for later", so its beats are simply not scheduled.
        // The busy truth itself is isBehaviourBusy(); this beat's one extra -- a gait
        // still decoding -- is added inside scheduleIdleBeat().
        if (!playing_) {
            restartIdleCountdown();
            return;
        }
        scheduleIdleBeat();
    });
    restartIdleCountdown();

    // Walking countdown, same re-arming shape as the idle one: one-shot, re-armed
    // after every fire including the ones that bail for busy.
    walkTimer_ = new QTimer(this);
    walkTimer_->setSingleShot(true);
    connect(walkTimer_, &QTimer::timeout, this, &Pet::startWalk);
    restartWalkCountdown();

    // The stride clock, stopped again by stopWalk(). It is repeating and it is not
    // timer_: the animation may run at 12 fps while the walk still integrates at ~60 Hz,
    // which is what keeps a fast trip smooth instead of lurching once per frame.
    walkMoveTimer_ = new QTimer(this);
    walkMoveTimer_->setTimerType(Qt::PreciseTimer);
    connect(walkMoveTimer_, &QTimer::timeout, this, &Pet::onWalkTick);

    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
    // The conversation exists from the first moment. Both of its surfaces -- the
    // 会话 page inside the main window and the speech bubble over the head -- are
    // created lazily, so whichever opens first has to find the same turns.
    conversation_ = new PetConversation(this);
    // The display tool (docs/ai娘设计.md §13.2-D, user decision 2026-12-10): the
    // catalogue is the manifest's own CJK names, advertised once in the persona;
    // a call resolves through the same find() the menu uses and plays exactly one
    // ambient round -- armWalk() is never armed from here, so a Translate gait
    // performs in place and the window does not move. An unknown name is
    // ignored: the model cannot make her do anything the pack does not contain.
    if (library_) {
        QStringList displayNames;
        displayNames.reserve(library_->actions().size());
        for (const PetAction& action : library_->actions()) {
            displayNames.append(action.id);
        }
        conversation_->setDisplayActions(displayNames);
        connect(conversation_, &PetConversation::displayRequested, this, [this](const QString& name) {
            // Every branch feeds a result note back: the tool loop (user
            // decision 2026-12-12) continues on any call, and the model's next
            // round needs to know what happened. Quiet = history only; the
            // chip fold stays reserved for where's position note.
            // Refusals report now; a started performance reports from
            // endOverride() when it is actually over, so the loop's next
            // request never lands while she is still on stage.
            if (!playing_) {
                conversation_->appendSystemNote(
                    QStringLiteral("display 未执行：她正暂停着（%1）。").arg(name), true);
                conversation_->toolFinished();
                return;
            }
            const PetAction* action = library_->find(name);
            if (!action) {
                qInfo().noquote() << QStringLiteral("display 动作不在清单中，忽略：%1").arg(name);
                conversation_->appendSystemNote(
                    QStringLiteral("display 未执行：清单里没有动作「%1」。").arg(name), true);
                conversation_->toolFinished();
                return;
            }
            // playOverride() hands the stage straight back when that action is already
            // on it, so nothing will ever end and nobody would report this call. Say so
            // now instead of registering an obligation the stage cannot honour -- that
            // stale flag used to be settled by some later, unrelated endOverride(), which
            // wrote a "表演已经结束" note for a performance that never happened.
            if (action->file == sheet_.action().file) {
                conversation_->appendSystemNote(
                    QStringLiteral("display 未执行：她本来就在做「%1」。").arg(name), true);
                conversation_->toolFinished();
                return;
            }
            // One slot, so a second call in the same reply supersedes the first. The
            // superseded one is owed its report right here: endOverride() can only ever
            // settle the name that is actually on stage.
            if (displayFromTool_) {
                displayFromTool_ = false;
                conversation_->appendSystemNote(
                    QStringLiteral("display 未完成：「%1」的表演被同一条回复里的下一个调用顶掉了。")
                        .arg(displayToolName_),
                    true);
                conversation_->toolFinished();
            }
            playOverride(action->file, false, override_policy::OverridePolicy::ambient());
            displayFromTool_ = true;
            displayToolName_ = action->id;
            // A model-called performance is attention, same as a gesture: the idle
            // and walk beats must not land on top of it.
            noteUserAttention();
        });
        connect(conversation_, &PetConversation::positionRequested, this, [this] {
            // Her OWN geometry (docs §13.2-D): where she sits, not what is around
            // her. The note rides into history as a system turn, so the model
            // reads it on the NEXT request -- no second request is fired here,
            // and no turn continues automatically.
            QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
            if (!screen) {
                screen = QGuiApplication::primaryScreen();
            }
            if (!screen) {
                return;
            }
            // Measured, not predicted: the note is built from the geometry as it is
// at this moment (shared with the walk result, which must say where she
// really stopped).
const QString position = positionNoteText();
if (position.isEmpty()) {
    return;
}
conversation_->appendSystemNote(
    QStringLiteral("（系统注记：%1）").arg(position));
        });
        connect(conversation_, &PetConversation::walkRequested, this,
                [this](int dx, int dy, int px, bool run) { dispatchToolWalk(dx, dy, px, run); });
    }
    // The voice path (2026-12-12): one recorder, one player, one endpoint client,
    // owned by the pet -- the bubble's mic and speaker controls reach the same
    // objects whether the conversation runs in the bubble or on the 会话 page.
    // Nothing here touches a device or a network endpoint: the recorder opens the
    // microphone only between a mic click and the next one, and the client only
    // speaks when a configured reply has actually settled.
    voiceClient_ = new VoiceClient(this);
    recorder_ = new AudioRecorder(this);
    player_ = new AudioPlayer(this);
    connect(recorder_, &AudioRecorder::captured, this, &Pet::sendRecorded);
    connect(voiceClient_, &VoiceClient::asrFinished, this, [this](const QString& text) {
        awaitingAsr_ = false;
        // A spoken command is attention, exactly like a typed one: the idle and
        // walk beats must not land on top of the answer.
        noteUserAttention();
        conversation_->send(text);
    });
    connect(voiceClient_, &VoiceClient::asrFailed, this, [this](const QString& reason) {
        awaitingAsr_ = false;
        if (chatBubble_) {
            chatBubble_->showStatus(tr("识别失败：%1").arg(reason));
        }
    });
    connect(voiceClient_, &VoiceClient::ttsFinished, this, [this](const QByteArray& pcm) {
        awaitingTts_ = false;
        if (!player_->play(pcm) && chatBubble_) {
            chatBubble_->showStatus(tr("播放失败：没有可用的扬声器"));
        }
        pumpSpeakQueue();
    });
    connect(voiceClient_, &VoiceClient::ttsFailed, this, [this](const QString& reason) {
        awaitingTts_ = false;
        if (chatBubble_) {
            chatBubble_->showStatus(tr("语音合成失败：%1").arg(reason));
        }
        pumpSpeakQueue();
    });
    connect(conversation_, &PetConversation::replyTextSettled, this, &Pet::speakReply);

    // Before any surface that carries tr() strings exists: the saved choice has to
    // be in effect for the bubble and for the main window whenever they are built.
    applyLanguage(appConfig::language(QStringLiteral("zh-CN")));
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
    const bool topmost = appConfig::topmost(true);
    if (topmost != topmost_) {
        setTopmost(topmost);
    }

    // Click-through is a preference, so it comes back on. The grace window deliberately does
    // NOT: the deadline is transient state, so a restored "on" re-arms the full 15 s from this
    // instant. The pet is therefore clickable right after a launch and goes transparent 15 s
    // later, which is the safe direction -- a pet that is unclickable the moment it appears has
    // no way to be interacted with until the tray is opened.
    const bool through = appConfig::clickThrough(false);
    if (through != clickThrough_.isRequested()) {
        setClickThrough(through);
    }

    QPoint saved;
    if (appConfig::windowPos(&saved) && reachableOnSomeScreen(saved, size())) {
        move(saved);
        return;
    }
    // Sit the pet near the bottom-right of the work area so it is easy to spot.
    const QRect available = QGuiApplication::primaryScreen()->availableGeometry();
    move(available.right() - width() - 64, available.bottom() - height() - 64);
}

void Pet::saveState() const
{
    appConfig::setWindowPos(pos());
    appConfig::setDisplayScale(displayScale_);
    appConfig::setTopmost(topmost_);
    // Re-persisted as it stands: saveState() never decides this, only the toggle does (§13.1
    // lists the click-through switch among the settings autonomous behaviour may not touch).
    appConfig::setClickThrough(clickThrough_.isRequested());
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
    // The round buttons are a Qt::Popup of their own and the second entry on the §10.2 exception
    // list: the pet has to stay clickable while they are up and may go transparent again once
    // they are dismissed. The click that dismisses the popup is consumed by it, so the Hide
    // event below is the only notice the pet gets. (Qt 6.9 has no QWidget::hidden signal; the
    // event filter sees Hide with isVisible() already false, unlike QMenu::aboutToHide.)
    headMenu_->installEventFilter(this);
    // 对话 opens the speech bubble over the head. The button sits in a Qt::Popup, so it
    // has to be dismissed by hand first: a popup swallows the click that lands outside
    // it, which would eat the first click on the bubble.
    connect(headMenu_->chatButton(), &QPushButton::clicked, this, [this] {
        headMenu_->hide();
        ensureChatBubble()->openComposer();
        // Answering the user is attention: an idle bit or a trip starting while the
        // bubble is up would drag the tail across the screen.
        noteUserAttention();
    });
    // 设置 opens the AiGirls window -- the full menu lives on as the tray menu.
    connect(headMenu_->settingsButton(), &QPushButton::clicked, this, [this] {
        headMenu_->hide();
        presentMainWindow();
        noteUserAttention();
    });
    connect(headMenu_->quitButton(), &QPushButton::clicked, qApp, &QApplication::quit);
    return headMenu_;
}

PetChatBubble* Pet::ensureChatBubble()
{
    if (chatBubble_) {
        return chatBubble_;
    }
    chatBubble_ = new PetChatBubble(this, conversation_);
    // The third interactive surface of the pet and the third entry on the §10.2 exception
    // list: a transparent bubble cannot be typed into. It is a Qt::Tool rather than a
    // Qt::Popup, so it is dismissed by its own button, by Esc or by the dwell deadline
    // instead of by a click outside -- which is why the Hide event below is the only
    // notice the pet gets.
    chatBubble_->installEventFilter(this);
    // The expand control hands a longer conversation to the 会话 page: the same window
    // the 设置 button opens, navigated after it is on screen.
    connect(chatBubble_, &PetChatBubble::expandRequested, this, [this] {
        presentMainWindow();
        ensureMainWindow()->openChatPage();
    });
    connect(chatBubble_, &PetChatBubble::micClicked, this, &Pet::onBubbleMic);
    connect(chatBubble_, &PetChatBubble::speakClicked, this, &Pet::onBubbleSpeak);
    chatBubble_->setSpeaking(appConfig::voiceSpeak(false));

    return chatBubble_;
}

// The one path that brings the main window back. Both entry points need the same
// three steps, and each of them exists because of a measured failure:
//  - isVisible() is TRUE for a minimised window, so a "not visible" guard used to skip
//    the restore entirely (raise/activateWindow do not undo minimisation); showNormal()
//    un-hides AND un-minimises in one shot.
//  - framelesshelper owns this window's geometry: a manual move() before show() gets
//    corrected by its margin bookkeeping (measured 30 px vertical drift against the
//    work-area centre). waitReady() is the library's own path, and it only makes sense
//    on the first show -- an already-open window is raised, never re-centred under the
//    user's cursor.
void Pet::presentMainWindow()
{
    AiGirls* window = ensureMainWindow();
    const bool firstShow = !window->isVisible();
    window->showNormal();
    if (firstShow) {
        window->waitReady();
    }
    window->raise();
    window->activateWindow();
}

AiGirls* Pet::ensureMainWindow()
{
    if (!mainWindow_) {
        // Deliberately unparented: a top-level window owned by the pet would be
        // pulled into the pet's tool/topmost z-band and could never sit behind
        // normal work windows. QApplication still deletes it at exit.
        mainWindow_ = new AiGirls(this);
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
    tray_->setToolTip(QStringLiteral("ai娘 · %1").arg(sheet_.action().id));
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
    noteUserAttention();
    qInfo().noquote() << QStringLiteral("从托盘找回宠物：%1").arg(sheet_.action().id);
}

// Read-only access to the walk semantic table, so --gait-metrics can cross-check the very
// rows the runtime reads instead of keeping a second copy of the annotations.
const WalkProfile* Pet::walkProfileTable(int* count)
{
    if (count) {
        *count = int(sizeof(kWalkProfiles) / sizeof(kWalkProfiles[0]));
    }
    return kWalkProfiles;
}

const WalkProfile* Pet::walkProfileFor(const QString& file)
{
    for (const WalkProfile& profile : kWalkProfiles) {
        // The literals below are UTF-8 (the target is compiled with /utf-8), and only the
        // file slug is compared, which is ASCII.
        if (file == QString::fromUtf8(profile.file)) {
            return &profile;
        }
    }
    return nullptr;
}

const char* Pet::walkMotionName(WalkMotion motion)
{
    switch (motion) {
    case WalkMotion::Translate: return "Translate";
    case WalkMotion::Pivot: return "Pivot";
    case WalkMotion::InPlace: break;
    }
    return "InPlace";
}

const char* Pet::walkFacingName(WalkFacing facing)
{
    switch (facing) {
    case WalkFacing::Front: return "Front";
    case WalkFacing::Left: return "Left";
    case WalkFacing::Right: return "Right";
    case WalkFacing::None: break;
    }
    return "-";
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
        } else if (idle_schedule::isWarmSheet(action.file)) {
            warmPool_.append(action.file);
        } else if (idle_schedule::isAloofSheet(action.file)) {
            aloofPool_.append(action.file);
        } else if (const WalkProfile* profile = walkProfileFor(action.file)) {
            // The walk pool is the table's Translate rows -- nothing else may move the
            // window (docs/ai娘设计.md:131). An unannotated sheet is InPlace by
            // definition, so the other 101 actions never reach this list, and no pixel
            // measurement is consulted to add or remove an entry. A Translate sheet that
            // happens to be the base action stays in the pool: walking is what that sheet
            // is for, so it is a legal gait rather than something to exclude.
            if (profile->motion == WalkMotion::Translate) {
                walkPool_.append(action.file);
            }
        }
    }
}

bool Pet::isBehaviourBusy() const
{
    // The single busy truth; the per-condition rationale lives on the declaration in Pet.h.
    return dragging_ || flinging_ || walking_ || !overrideFile_.isEmpty()
        || (menu_ && menu_->isVisible()) || (headMenu_ && headMenu_->isVisible())
        || (chatBubble_ && chatBubble_->isVisible());
}

void Pet::noteUserAttention()
{
    // Always as a pair: attention is the one event that pushes the whole autonomous
    // rhythm back, not just the idle beat.
    restartIdleCountdown();
    restartWalkCountdown();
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
    // The shared busy truth (isBehaviourBusy()) plus two walk-specific checks: the pause
    // gate -- the idle beat checks it one lambda earlier, a trip has no such front desk --
    // and an empty pool, because with no gait to draw there is nothing to arm. The
    // per-condition commentary moved to isBehaviourBusy() with the conditions themselves.
    if (!playing_ || isBehaviourBusy() || walkPool_.isEmpty()) {
        restartWalkCountdown();
        return;
    }
    if (!walkPendingFile_.isEmpty()) {
        if (walkClock_.isValid() && walkClock_.elapsed() <= kWalkPendingTimeoutMs) {
            // The previous trip is still waiting for its gait to decode. Its intent stands:
            // queue another countdown instead of choosing a second destination for the same
            // pet, which used to overwrite walkPendingFile_ mid-flight.
            restartWalkCountdown();
            return;
        }
        // The gait never landed -- the decode failed or a later request won the race. A
        // pending trip that can no longer arm would block every countdown for the rest of
        // the process, so drop it here and fall through to a fresh intent.
        qWarning().noquote() << QStringLiteral("行走动作未在 %1 ms 内就位，取消本次行程：%2")
                                    .arg(kWalkPendingTimeoutMs).arg(walkPendingFile_);
        // Same reason as the decode-failure branch in onSheetDecoded(): dropping the
        // pending file alone would orphan the leg's tool-loop report, so the trip is
        // ended properly. stopWalk() clears walkPendingFile_ on its way out.
        stopWalk();
    }

    // Same third exclusion as the idle draw: a gait that failed to decode is not a
    // candidate (§10.9). Nothing is logged here -- the walk countdown fires every few
    // tens of seconds, and only the moment a sheet goes dark deserves a line.
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    QStringList pool;
    pool.reserve(walkPool_.size());
    for (const QString& file : walkPool_) {
        if (!decodeFailures_.isBlocked(file, nowMs)) {
            pool.append(file);
        }
    }
    if (pool.isEmpty()) {
        // Every gait is dark. Skipping the trip is the whole point: arming one would
        // decode a known-broken sheet and then never show it, because the pending trip
        // times out first.
        restartWalkCountdown();
        return;
    }

    const QString gait = pool.at(int(QRandomGenerator::global()->bounded(pool.size())));
    const WalkProfile* profile = walkProfileFor(gait);
    if (!profile || profile->motion != WalkMotion::Translate) {
        // Unreachable for a pool that is exactly the table's Translate rows; a trip without
        // a speed tier or a facing has nothing to translate into motion.
        restartWalkCountdown();
        return;
    }
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        restartWalkCountdown();
        return;
    }
    const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
    const int roomLeft = pos().x() - bounds.left();
    const int roomRight = bounds.right() - pos().x();
    if (qMax(roomLeft, roomRight) < kWalkMinRoomPx) {
        // Wedged against a wall with nowhere to go. The next countdown may find the pet
        // somewhere with room -- the user will have dragged it back to the middle.
        restartWalkCountdown();
        return;
    }

    // How far is a distance drawn from the screen, not from the animation, and from the
    // budget group the row's own speed tier owns: a stroll takes a long fraction of the work
    // area, the dash a short one. Reading only the stroll group here is what made the run
    // fractions dead constants -- the dash then covered a stroll's distance at three times
    // the speed, i.e. a full second of sprinting across the screen.
    const qreal fraction = profile->tripMinFraction
        + QRandomGenerator::global()->generateDouble()
              * (profile->tripMaxFraction - profile->tripMinFraction);
    const int nominal = qRound(fraction * screen->availableGeometry().width());
    // Both walking sheets are drawn three-quarter to the left, so both set off leftward and
    // armWalk() mirrors them only on the trips that go right. A direction is refused when the
    // room that way cannot hold kWalkMinRoomPx -- then the pet turns around rather than grind
    // against the clamp, and the budget itself is capped by whatever room there is.
    const int preferred = (profile->facing == WalkFacing::Left)   ? -1
                          : (profile->facing == WalkFacing::Right) ? 1
                                                                   : (QRandomGenerator::global()->bounded(2) == 0 ? -1 : 1);
    const int preferredRoom = (preferred < 0) ? roomLeft : roomRight;
    const int otherRoom = (preferred < 0) ? roomRight : roomLeft;
    walkStepX_ = (preferredRoom < kWalkMinRoomPx && otherRoom > preferredRoom) ? -preferred : preferred;
    walkStepY_ = 0;

    // Everything after the draw -- the room clamp, the speed tier, the arming --
    // is shared with the model-called trip and lives in beginTrip().
    const PetAction* picked = library_->find(gait);
    if (!beginTrip(gait, *profile, walkStepX_, 0, nominal, bounds)) {
        restartWalkCountdown();
        return;
    }
    qInfo().noquote()
        << QStringLiteral(
               "自主行走：%1（%2，%3，%4 px/s，预算 %5 px，行程档 %6-%7 屏宽，迈步段 %8-%9）")
               .arg(picked ? picked->id : QString::fromUtf8(profile->name), gait,
                    walkStepX_ < 0 ? QStringLiteral("向左") : QStringLiteral("向右"),
                    QString::number(walkSpeedPxPerSecond_, 'f', 0),
                    QString::number(walkRemainingPx_),
                    QString::number(profile->tripMinFraction, 'f', 2),
                    QString::number(profile->tripMaxFraction, 'f', 2))
               .arg(profile->stepFirstFrame)
               .arg(profile->stepLastFrame);
    restartWalkCountdown();
}

bool Pet::beginTrip(const QString& gait, const WalkProfile& profile, int stepX,
                    int stepY, int nominalPx, const QRect& bounds)
{
    // The room is measured from where she stands, so a call that names more
    // pixels than the desktop has simply ends at the edge -- the clamp the
    // random draw has always applied. A wedge (less than one step of room) is
    // a refusal, not a reversal: whoever named the direction meant that side.
    // Vertical trips room off the work area's top and bottom the same way.
    const int room = qMax(0, stepX != 0 ? (stepX < 0 ? pos().x() - bounds.left()
                                                     : bounds.right() - pos().x())
                                        : (stepY < 0 ? pos().y() - bounds.top()
                                                     : bounds.bottom() - pos().y()));
    if (room < kWalkMinRoomPx) {
        return false;
    }
    walkStepX_ = stepX;
    walkStepY_ = stepY;
    walkRemainingPx_ = qMin(nominalPx, room);
    // Pixels per second, normalised by the width the pet is drawn at so the size menu scales
    // the stride with the body. displaySize() and not the ink box: it is identical for every
    // sheet in this pack, whereas the opaque bounds differ from sheet to sheet. Vertical trips
    // use the same tiers -- she walks or runs upward, she does not drift.
    walkSpeedPxPerSecond_ = profile.widthsPerSecond * displaySize().width();
    walkTravelledPx_ = 0;
    walkClock_.restart();
    walkLastMs_ = 0;

    if (gait == sheet_.action().file) {
        // The gait is already on stage, which for a Translate sheet is the case whenever the
        // user picks a walking action as the base. Walking is what this sheet is for, so there
        // is nothing to borrow: no override, and baseFile_, the window title and the menu
        // check mark stay untouched.
        armWalk(profile, gait);
    }
    else {
        // Only the intent is recorded here: the gait may still need a background decode of
        // over a second, and translating during it would slide whatever is on screen with its
        // feet planted. applySheet() arms the trip the moment this exact sheet lands.
        walkPendingFile_ = gait;
        // Looping for the stroll and the run: an override that hands the stage back after one
        // round would end a trip that outlives that round -- endOverride() stops the walk, so
        // the model's distance would silently truncate at ~one cycle (~3100 px for a run).
        // With the loop the stride gate's own cycle seam (settle + wind-up, 32 frames) turns
        // a longer trip into run-pause-run, the exact pattern the crab's long-trip trace
        // verified. The autonomous dash still ends inside its first cycle, so nothing changes
        // for the random draw.
        playOverride(gait, profile.loops, override_policy::OverridePolicy::ambient());
    }
    return true;
}

bool Pet::walkToolRequested(int dx, int dy, int distancePx, bool run)
{
    // Paused means quiet, also for a model-called trip -- the same gate the display
    // lambda applies two connects up.
    if (!playing_) {
        return false;
    }
    const QString dirWord = dy < 0 ? QStringLiteral("上")
                            : dy > 0 ? QStringLiteral("下")
                            : dx < 0 ? QStringLiteral("左")
                                     : QStringLiteral("右");
    // The shared busy truth, plus the pending window and an empty pool: a model call
    // never interrupts a gesture, another trip, or a gait still decoding. The bubble
    // case is the one exception: her reply bubble is anchored to her head and a trip
    // would drag its tail across the screen (§10.2), so the intent is PARKED in the
    // single slot and flushes from the bubble's Hide event -- the two real bubble calls
    // that were silently lost here (2026-12-12 log) are what turned the drop into a
    // park. Newest intent wins; a flush re-checks everything, so anything else that
    // keeps her busy at that moment is still the plain drop.
    if (isBehaviourBusy() || !walkPendingFile_.isEmpty() || walkPool_.isEmpty()) {
        // A trip (or its gait decode) already owns the stage: queue this leg
        // instead of dropping it, so a reply that plans "right then down"
        // walks both legs in order.
        if ((walking_ || !walkPendingFile_.isEmpty()) && walkQueue_.size() < kWalkQueueMax) {
            walkQueue_.append({dx, dy, distancePx, run});
            qInfo().noquote() << QStringLiteral("模型行走排队：方向 %1，%2 px（队列长 %3）")
                                        .arg(dirWord).arg(distancePx).arg(walkQueue_.size());
            return true;
        }
        if (chatBubble_ && chatBubble_->isVisible() && !walkPool_.isEmpty()) {
            // One slot, newest intent wins -- but the leg being overwritten is still
            // owed its report, and flushParkedWalk() only ever runs the survivor.
            if (hasParkedWalk_) {
                conversation_->appendSystemNote(
                    QStringLiteral("walk 未完成：停靠的那段行程被同一条回复里的下一个调用顶掉了。"), true);
                conversation_->toolFinished();
            }
            hasParkedWalk_ = true;
            parkedWalkDx_ = dx;
            parkedWalkDy_ = dy;
            parkedWalkPx_ = distancePx;
            parkedWalkRun_ = run;
            qInfo().noquote() << QStringLiteral("模型行走：气泡开着，收起后自动出发：方向 %1，%2 px")
                                        .arg(dirWord).arg(distancePx);
            return true;
        }
        qInfo().noquote() << QStringLiteral("模型行走暂不可用，忽略：方向 %1，%2 px")
                                    .arg(dirWord).arg(distancePx);
        return false;
    }
    // The gait the call asks for: the speed tier it names (run picks the fastest row,
    // the default stroll the slowest), minus sheets that failed to decode (§10.9) --
    // the same exclusion the random draw applies. The tier applies to every direction:
    // she walks or runs up and down with the same gaits she walks left and right with
    // (2026-12-12 user decision: no floating -- the word and the drift are both out).
    // Distance stays the call's business; only speed comes from the tier.
    QString gait;
    const WalkProfile* picked = nullptr;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    for (const QString& file : walkPool_) {
        if (decodeFailures_.isBlocked(file, nowMs)) {
            continue;
        }
        const WalkProfile* profile = walkProfileFor(file);
        if (!profile || profile->motion != WalkMotion::Translate) {
            continue;
        }
        if (!picked
            || (run ? profile->widthsPerSecond > picked->widthsPerSecond
                    : profile->widthsPerSecond < picked->widthsPerSecond)) {
            picked = profile;
            gait = file;
        }
    }
    if (!picked) {
        qInfo().noquote() << QStringLiteral("模型行走没有可用步态，忽略：方向 %1，%2 px")
                                    .arg(dirWord).arg(distancePx);
        return false;
    }
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return false;
    }
    const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
    if (!beginTrip(gait, *picked, dx, dy, distancePx, bounds)) {
        qInfo().noquote() << QStringLiteral("模型行走没有空间，忽略：方向 %1，%2 px")
                                    .arg(dirWord).arg(distancePx);
        return false;
    }
    walkFromTool_ = true;  // the trip reports to the loop when it ends
    const PetAction* action = library_ ? library_->find(gait) : nullptr;
    qInfo().noquote() << QStringLiteral("模型行走：%1（%2，向%3，%4 px，%5 px/s）")
                                .arg(action ? action->id : QString::fromUtf8(picked->name), gait,
                                     dirWord,
                                     QString::number(walkRemainingPx_),
                                     QString::number(walkSpeedPxPerSecond_, 'f', 0));
    // A model-called trip is attention, same as a gesture or a display round: the
    // idle and walk beats must not land on top of it. This also re-arms the walk
    // countdown the trip's end will not re-arm through startWalk().
    noteUserAttention();
    return true;
}

// The parked trip flushes when the bubble that blocked it hides (Pet::eventFilter,
// QEvent::Hide on chatBubble_). Everything is re-checked inside walkToolRequested:
// the bubble is gone, but a drag, another trip or a pending decode may own the stage
// instead, and a paused pet stays quiet -- a refusal here is the plain drop, not an
// error. One slot, newest intent wins, so parking over a parked trip only overwrites.
void Pet::dispatchToolWalk(int dx, int dy, int px, bool run)
{
    // An accepted leg reports from stopWalk() when its trip ends; a refused
    // one has no trip, so the result goes back right here. Either way the
    // loop hears exactly once per call.
    if (!walkToolRequested(dx, dy, px, run)) {
        conversation_->appendSystemNote(
            QStringLiteral("walk 未执行：她正被占用，或那个方向没有足够空间。"), true);
        conversation_->toolFinished();
    }
}

void Pet::abandonQueuedWalks()
{
    // The user grabbed or paused her: every leg still in the queue is dead,
    // and each one owes the loop a report.
    for (int i = 0; i < walkQueue_.size(); ++i) {
        conversation_->appendSystemNote(
            QStringLiteral("walk 未执行：用户接管了她（被抓起或暂停），计划中的这段行程取消。"), true);
        conversation_->toolFinished();
    }
    walkQueue_.clear();
}

void Pet::startNextQueuedWalk()
{
    if (walkQueue_.isEmpty()) {
        return;
    }
    const QueuedWalk next = walkQueue_.takeFirst();
    // Re-enters the full gate: a drag or a pause that started in between
    // drops the leg exactly like a fresh call -- and reports like one.
    dispatchToolWalk(next.dx, next.dy, next.px, next.run);
}

void Pet::flushParkedWalk()
{
    if (!hasParkedWalk_) {
        return;
    }
    hasParkedWalk_ = false;
    dispatchToolWalk(parkedWalkDx_, parkedWalkDy_, parkedWalkPx_, parkedWalkRun_);
}

void Pet::armWalk(const WalkProfile& profile, const QString& file)
{
    walking_ = true;
    // A trip is self-motion: the pet slides across a stationary cursor several times a second,
    // and the hover stream during it would be indistinguishable from a hand rubbing its head.
    // The Pat detector only gets to listen while the pet is parked.
    setHoverTrackingEnabled(false);
    // The guard in applySheet() compares the landing sheet against this, so it has to name
    // the sheet the trip is armed against. Left empty it would degrade into "stop on every
    // sheet change" -- safe by accident, wrong in intent.
    walkFile_ = file;
    // Both walking sheets in this pack are annotated Left: they are drawn three-quarter to the
    // left, so a leftward trip uses the art as drawn and a rightward one is flipped. That is the
    // only way to travel right without the moonwalk of a body that clearly looks left. WalkFacing
    // ::Front exists for a sheet nobody annotated, so no row here is ever exempt from mirroring.
    // A vertical trip (walkStepX_ == 0) reads neither condition: the walk rows are never flipped
    // when she walks up or down.
    mirrored_ = (profile.facing == WalkFacing::Left && walkStepX_ > 0)
        || (profile.facing == WalkFacing::Right && walkStepX_ < 0);
    walkCarry_ = 0.0;
    // The stride window travels with the trip: onWalkTick() only integrates while frame_ is
    // inside it, so the wind-up before the first step and the settle after the last one leave
    // the pet standing where it is instead of sliding on planted feet.
    walkStepFirstFrame_ = profile.stepFirstFrame;
    walkStepLastFrame_ = profile.stepLastFrame;
    // Movement starts now, not when the trip was intended: the ~1.4 s a cold decode took is
    // not walking time, and measuring it would let the first tick spend a clamped burst.
    walkLastMs_ = walkClock_.isValid() ? walkClock_.elapsed() : 0;
    // The stride clock is separate from timer_ so a 12 fps sheet still moves at ~60 Hz.
    if (walkMoveTimer_) {
        walkMoveTimer_->start(kWalkTickMs);
    }
}

void Pet::stopWalk()
{
    // A finished trip moved the window, so the resting spot is persisted right here:
    // no saveState() call site used to sit anywhere near a walk end, and the last leg
    // of a trip survived only in RAM until the next drag, scale or quit. Guarded on
    // walking_ so the grab-cleanup calls -- a plain press on a parked pet runs
    // stopWalk() too -- never hammer config.json with an unchanged spot.
    const bool tripMoved = walking_;
    if (walkMoveTimer_) {
        walkMoveTimer_->stop();
    }
    if (walking_) {
        const PetAction* gait = library_ ? library_->find(walkFile_) : nullptr;
        // 用时 spans the whole trip, including the frames the stride window held the pet still
        // for, so on a stroll it is longer than the time the window was open and the pet moved.
        const QString dirWord = walkStepY_ < 0 ? QStringLiteral("向上")
                                : walkStepY_ > 0 ? QStringLiteral("向下")
                                : walkStepX_ < 0 ? QStringLiteral("向左")
                                                 : QStringLiteral("向右");
        qInfo().noquote() << QStringLiteral("行走结束：%1（%2），走了 %3 px，还差 %4 px，用时 %5 ms")
                                 .arg(gait ? gait->id : walkFile_,
                                      dirWord,
                                      QString::number(walkTravelledPx_),
                                      QString::number(qMax(0, walkRemainingPx_)),
                                      QString::number(walkClock_.isValid() ? walkClock_.elapsed() : 0));
    }
    walking_ = false;
    // Async tool-loop report (see PetConversation::toolFinished): a trip that
    // a model call started reports here -- finished, cut at an edge, or
    // interrupted by a grab/pause/menu -- and only then does the loop plan
    // the next step. The numbers are still valid; the resets come below.
    if (walkFromTool_) {
        walkFromTool_ = false;
        const QString dirWord = walkStepY_ < 0 ? QStringLiteral("上")
                                : walkStepY_ > 0 ? QStringLiteral("下")
                                : walkStepX_ < 0 ? QStringLiteral("左")
                                                 : QStringLiteral("右");
        QString note;
        if (walkRemainingPx_ <= 0) {
            note = QStringLiteral("walk 完成：向%1走了 %2 px，已经停在新位置。")
                       .arg(dirWord).arg(walkTravelledPx_);
        } else if (walkTravelledPx_ <= 0) {
            note = QStringLiteral("walk 未完成：向%1 %2 px 的行程还没出发就被打断了。")
                       .arg(dirWord).arg(walkTravelledPx_ + walkRemainingPx_);
        } else {
            note = QStringLiteral("walk 中途结束：向%1走了 %2 px 后停下（还差 %3 px：碰到了屏幕边缘，或者被用户打断）。")
                       .arg(dirWord).arg(walkTravelledPx_).arg(walkRemainingPx_);
        }
        // User requirement 2026-12-12: a finished walk always confirms the
        // position. The model reads where she really stopped and whether an
        // edge blocks further travel, without spending a where call on it.
        const QString position = positionNoteText();
        if (!position.isEmpty()) {
            note += position;
        }
        const QString edge = edgeClampText();
        if (!edge.isEmpty()) {
            note += edge;
        }
        conversation_->appendSystemNote(note, true);
        conversation_->toolFinished();
    }
    // The trip is over, so the head is reachable again: hand the hover stream back to the
    // gesture classifier. Only when the pet is really parked -- a stopWalk() that happens
    // during a throw (an override truncation, say) must not reopen hover while the pet is
    // still crossing a stationary cursor, which is exactly the pattern the Pat detector must
    // not mistake for a rub. mousePressEvent() turns hover off again while a hand is on it.
    if (!flinging_ && !dragging_) {
        setHoverTrackingEnabled(true);
    }
    walkPendingFile_.clear();
    walkFile_.clear();
    mirrored_ = false;
    walkCarry_ = 0.0;
    // Every trip quantity is cleared here as well as set in startWalk(): a walk cut short by
    // the menu, an edge or a drag must not leave distance outstanding for the next one.
    walkSpeedPxPerSecond_ = 0.0;
    walkStepX_ = 1;
    walkStepY_ = 0;
    walkStepFirstFrame_ = 0;
    walkStepLastFrame_ = 0;
    walkRemainingPx_ = 0;
    walkTravelledPx_ = 0;
    walkLastMs_ = 0;
    walkClock_.invalidate();
    // Re-arming belongs here rather than at every caller: a trip cancelled by the tray, a menu,
    // a drag or an action switch would otherwise be the last walk this process ever starts,
    // because the countdown is one-shot and was already spent when startWalk() fired.
    restartWalkCountdown();
    if (tripMoved) {
        saveState();
    }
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
        // A sheet the manifest does not know about can never decode, and the draws would
        // keep re-picking it out of a half-copied pack. A missing file may also be
        // temporary (assets still being written), so it gets the same short window rather
        // than a permanent ban -- §10.9.
        markDecodeFailure(file);
        return;
    }
    SpriteSheet sheet;
    if (takeCached(action->file, &sheet)) {
        // A cache hit resolves the request right here, so it must leave no intent behind:
        // `wanted*` only means "apply this when the decode lands". Leaving it set made a later
        // sheet-decoded callback replay this request long after it was served -- the log showed
        // a 临时动作 line for a gait with no matching 自主行走, and that stale override then
        // squatted on the stage the next trip needed.
        applyWanted(sheet, mode, loopUntilStopped);
        return;
    }
    wantedFile_ = action->file;
    wantedMode_ = mode;
    wantedLoops_ = loopUntilStopped;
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
        markDecodeFailure(file);
        if (wantedFile_ == file) {
            wantedFile_.clear();
            wantedMode_ = Wanted::None;
        }
        // A trip is armed against its gait, so a gait that cannot decode ends the
        // trip. Ending it through stopWalk() is what gives the tool loop its report
        // and writes the honest note; leaving walkPendingFile_ set kept isWalkBusy()
        // true for the rest of the process and leaked walkFromTool_ into whichever
        // trip ended next, fabricating a note about a leg nobody walked.
        if (file == walkPendingFile_) {
            stopWalk();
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

// One line per sheet that goes dark, naming the file so the user can find the asset to
// fix; §12.9 keeps the draws themselves silent. Recovery is silent too -- the sheet just
// becomes eligible again, and the next 切换到动作 / 临时动作 line is the observable proof.
void Pet::markDecodeFailure(const QString& file)
{
    decodeFailures_.markFailed(file, QDateTime::currentMSecsSinceEpoch());
    qWarning().noquote() << QStringLiteral("已列入解码黑名单，%1 分钟内不再抽签：%2")
                                .arg(blacklist::kDecodeTtlMs / 60000)
                                .arg(file);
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
        // No stage, no clock: the next override restarts it when it takes the stage, and an
        // invalid clock is the fail-closed reading of the minHold gate.
        overrideClock_.invalidate();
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
    overrideFile_ = sheet.action().file;
    overrideLoops_ = loopUntilStopped;
    // The minHold clock starts when the sheet actually takes the stage, not when it was
    // asked for: a first decode of a fresh sheet costs over a second and that time must not
    // count as holding the stage. An invalid clock reads zero held, which is the fail-closed
    // side of the gate -- the override then plays its whole round instead of being cut early.
    overrideClock_.restart();
    // Deliberately NOT touching pendingGestureArmed_/pendingGestureFile_ here. A new
    // override taking the stage does not consume a parked reaction: §4.5 defers it, and the
    // only places that clear the slot are endOverride() (it gets served) and the park path's
    // own expiry. Clearing it on every grab would silently drop a tap the user already gave.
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
    // A trip belongs to the gait it was armed against. If a different sheet is taking
    // the stage -- the menu picked a new base, an idle bit slipped in -- the trip ends
    // here. setSheet() clears overrideFile_ without going through endOverride(), so an
    // uncancelled walk would keep translating the new sheet at the previous gait's
    // speed until the screen clamp stopped it. This is the one choke point every sheet
    // change passes through, which is why the guard lives here and not in setSheet().
    if (walking_ && sheet.action().file != walkFile_) {
        stopWalk();
        // The gait this journey was planned against is gone with the trip, so the
        // legs behind it are void -- and every one of them is still owed its report.
        abandonQueuedWalks();
    }
    sheet_ = sheet;
    frame_ = 0;
    resize(displaySize());
    // Every pack has its own opaque bounding box, so the crown the tail points at
    // moves when the sheet changes -- and resize() above is a no-op for a same-sized
    // window, which means no resizeEvent and no re-anchor. Without this the bubble
    // keeps pointing where the previous action's head was.
    if (chatBubble_) {
        chatBubble_->syncWithPet();
    }
    if (!walkPendingFile_.isEmpty()) {
        // The gait is on screen now, so this is where the trip arms -- not in
        // startWalk(). A cold decode takes over a second, and translating during it
        // would slide the previous sheet with its feet planted.
        if (sheet.action().file == walkPendingFile_) {
            const WalkProfile* profile = walkProfileFor(walkPendingFile_);
            walkPendingFile_.clear();
            if (profile) {
                armWalk(*profile, sheet.action().file);
            }
        } else {
            // Something else took the stage before the gait landed (an idle bit, or
            // the user picking an action). Drop the pending trip instead of letting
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

void Pet::playOverride(const QString& file, bool loopUntilStopped, const override_policy::OverridePolicy& policy)
{
    if (file.isEmpty() || !library_ || !playing_) {
        return;
    }
    if (file == sheet_.action().file) {
        return;
    }
    // The policy travels with the request, not with the sheet: onTick() reads it when it
    // decides whether this override may be cut, and §4.4 makes that answer depend on who
    // grabbed the stage. Assigning it here means every grab site states its own terms --
    // including the ones that go through the default argument.
    curOverride_ = policy;
    requestSheet(file, loopUntilStopped ? Wanted::OverrideLoop : Wanted::OverrideOnce, loopUntilStopped);
}

void Pet::endOverride()
{
    // A trip does not ride on the override -- it can be running on the base sheet -- so
    // this only ends it because handing the stage back means the pet is no longer out
    // walking. On the base-walk path overrideFile_ is empty and the early return below
    // leaves the base alone.
    // A trip that ends here ends by force, so the legs still planned behind it are
    // void and every one of them owes the tool loop a report. The guard is what
    // keeps a natural leg end working: that path calls stopWalk() first and then
    // needs its queue intact for startNextQueuedWalk().
    const bool tripCut = walking_ || !walkPendingFile_.isEmpty();
    stopWalk();
    if (tripCut) {
        abandonQueuedWalks();
    }
    // A drag can end before its reaction finished decoding. That pending override
    // has to be dropped, otherwise it would take the stage after the button is
    // already gone.
    if (wantedMode_ == Wanted::OverrideOnce || wantedMode_ == Wanted::OverrideLoop) {
        wantedFile_.clear();
        wantedMode_ = Wanted::None;
        wantedLoops_ = false;
    }
    // A parked reaction survives this call: it was parked because the stage was busy,
    // and the stage stops being busy right here. §4.5 -- the request is deferred, not
    // dropped -- so it is taken out of the slot whether or not there was an override to
    // hand back.
    // Async tool-loop report for display: the performance is over the moment
    // the stage goes back -- played out, or cut short by a grab/pause/menu.
    if (displayFromTool_) {
        displayFromTool_ = false;
        conversation_->appendSystemNote(
            QStringLiteral("display 结束：动作「%1」的表演已经结束。").arg(displayToolName_), true);
        conversation_->toolFinished();
    }
    const bool parkedArmed = pendingGestureArmed_;
    const QString parkedFile = pendingGestureFile_;
    pendingGestureArmed_ = false;
    pendingGestureFile_.clear();
    // The level goes back to Ambient -- the one value that preempts nothing -- because the
    // request it described has just been served or discarded. Leaving a stale Reactive here
    // would make onTick() treat every later ambient show as interruptible by a gesture that
    // already happened.
    pendingGestureLevel_ = override_policy::Level::Ambient;
    if (overrideFile_.isEmpty()) {
        if (parkedArmed && !parkedFile.isEmpty()) {
            playOverride(parkedFile, false, override_policy::OverridePolicy::reactive());
        }
        return;
    }
    // Handing back does not wait on a decode: the base is pinned in the cache.
    requestSheet(baseFile_, Wanted::HandBack);
    // The hand-back is synchronous when the base is cached, which it is, so the reaction
    // issued after it takes the stage as the next override and no idle frame flashes.
    if (parkedArmed && !parkedFile.isEmpty()) {
        qInfo().noquote() << QStringLiteral("补播挂起的手势反应：%1").arg(parkedFile);
        playOverride(parkedFile, false, override_policy::OverridePolicy::reactive());
    }
    // The stage is free again, so the next gesture is judged on its own terms.
    curOverride_ = override_policy::OverridePolicy::reactive();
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
        tray_->setToolTip(QStringLiteral("ai娘 · %1").arg(sheet.action().id));
    }
    applySheet(sheet);
    refreshChecks();
    noteUserAttention();
    // The action page marks this file, so it has to hear about it here and not in the
    // constructor: the seeded base at startup (baseFile_ = sheet_.action().file) predates
    // the window, and the page reads that initial value through currentActionFile() when
    // it is built.
    emit baseActionChanged(baseFile_);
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
    emit displayScaleChanged(displayScale_);
}

QSize Pet::displaySize() const
{
    const PetAction& action = sheet_.action();
    return QSize(std::max(1, int(std::lround(action.frameWidth * displayScale_))),
                 std::max(1, int(std::lround(action.frameHeight * displayScale_))));
}

namespace {

// The fit-and-centre transform SpriteSheet::paintFrame() draws with, in one place so
// the edge clamp and the speech-bubble anchor cannot drift from the pixels by
// rounding. Both readers used to spell the maths out; the second one is the reason
// that is a bug waiting to happen.
struct SpriteFit {
    QPoint origin;
    qreal sx = 1.0;
    qreal sy = 1.0;
    bool valid = false;
};

SpriteFit spriteFit(const QSize& window, const QRect& cell)
{
    SpriteFit fit;
    if (cell.isEmpty() || window.isEmpty()) {
        return fit;
    }
    QSize fitted = cell.size();
    fitted.scale(window, Qt::KeepAspectRatio);
    if (fitted.isEmpty()) {
        return fit;
    }
    fit.origin = QPoint((window.width() - fitted.width()) / 2, (window.height() - fitted.height()) / 2);
    fit.sx = qreal(fitted.width()) / qreal(cell.width());
    fit.sy = qreal(fitted.height()) / qreal(cell.height());
    fit.valid = true;
    return fit;
}

} // namespace

QRect Pet::visibleSpriteRect() const
{
    const QSize window = size();
    const QRect cell = sheet_.frameRect(0);
    const QRect bounds = sheet_.opaqueBounds();
    if (cell.isEmpty() || bounds.isEmpty() || window.isEmpty()) {
        // No sheet (or a fully transparent one): the window is all there is.
        return QRect(QPoint(0, 0), window);
    }

    const SpriteFit fit = spriteFit(window, cell);
    if (!fit.valid) {
        return QRect(QPoint(0, 0), window);
    }
    const QRect out(fit.origin + QPoint(int(std::lround(bounds.x() * fit.sx)), int(std::lround(bounds.y() * fit.sy))),
                    QSize(qMax(1, int(std::lround(bounds.width() * fit.sx))),
                          qMax(1, int(std::lround(bounds.height() * fit.sy)))));
    const QRect clipped = out.intersected(QRect(QPoint(0, 0), window));
    if (mirrored_) {
        // Mirror the box about the window's vertical centre line, so the clamp follows
        // the pixels the user sees rather than the un-mirrored sheet.
        return QRect(QPoint(window.width() - clipped.x() - clipped.width(), clipped.y()), clipped.size());
    }
    return clipped;
}

QPoint Pet::headAnchorGlobal() const
{
    const QSize window = size();
    const QRect cell = sheet_.frameRect(0);
    const SpriteFit fit = spriteFit(window, cell);
    if (!fit.valid) {
        return mapToGlobal(QPoint(window.width() / 2, 0));
    }
    // Her head in THIS frame, not the union of all frames: a sheet that steps
    // sideways has its box centre tens of pixels away from where she is standing.
    const QPointF head = sheet_.headAnchor(frame_);
    const int x = fit.origin.x() + int(std::lround(head.x() * fit.sx));
    const int y = fit.origin.y() + int(std::lround(head.y() * fit.sy));
    if (mirrored_) {
        // The pixmap is flipped about the window's vertical centre line, so the head
        // is on the other side of it than the sheet says.
        return mapToGlobal(QPoint(window.width() - x, y));
    }
    return mapToGlobal(QPoint(x, y));
}

void Pet::onTick()
{
    const int count = sheet_.frameCount();
    if (count <= 0) {
        return;
    }
    const int next = (frame_ + 1) % count;
    // Feed the classifier on its own clock domain: this is the only place a Hold can be
    // noticed while the hand stays still, because nothing else runs between presses. The
    // edge it reports is not logged here -- §4.1 gives the reaction on release, when it is
    // known whether the hand meant "pick me up" or "just resting".
    if (gestureClock_.isValid()) {
        classifier_.tick(gestureClock_.elapsed());
    }
    // A one-shot behaviour bit gives the stage back after exactly one loop. The base action,
    // the drag reaction and a looping gait (overrideLoops_) keep going instead: a stroll trip is
    // a distance, so the frame counter is free to wrap as many times as the stride needs and the
    // wrap must never end the walk. The dash row is deliberately single-round, so for it this
    // seam is the expected hand-back and its budget is short enough to be spent inside one cycle.
    //
    // A full round is no longer the only way out (§4.4). An override that has been on stage
    // past its own minHold and is not flagged as un-yielding hands back early when something
    // higher priority is waiting, which is what stops a 10-second ambient bit from swallowing
    // a tap. pendingGestureLevel_ is reset to Ambient -- the one level that preempts nothing --
    // every time the park slot is drained in endOverride(), so with no interaction waiting the
    // row still plays its whole round.
    if (!overrideFile_.isEmpty() && !overrideLoops_) {
        const bool fullRound = (next == 0);
        const qint64 heldMs = overrideClock_.isValid() ? overrideClock_.elapsed() : 0;
        if (curOverride_.shouldHandOff(heldMs, pendingGestureLevel_, fullRound)) {
            if (!fullRound) {
                qInfo().noquote() << QStringLiteral("截断临时动作（已播 %1 ms，门槛 %2 ms）：%3")
                                         .arg(heldMs)
                                         .arg(curOverride_.minHoldMs)
                                         .arg(overrideFile_);
            }
            endOverride();
            return;
        }
    }
    frame_ = next;
    update();
}

// The stride is integrated on its own ~60 Hz clock instead of riding onTick(): the frame
// timer fires once per animation step -- ~83 ms at this pack's 12 fps -- which would tie how
// far the window travels to how often the picture changes and make a fast trip lurch.
// How far is the semantic table's speed times real elapsed time and is never derived from what
// the frames do: every shipped move-* sheet is a centred loop whose body net-drifts by well
// under a pixel per cycle (the measured spans are quoted with the table above), so reading
// travel out of pixel deltas yielded ~2 px/s and a pet that looked like it was walking on the
// spot. Which frames that speed applies to is the other half of the row, though: the stride
// window below holds the pet still while its feet are together, so a step is only ever paid for
// in frames where a foot is actually on the ground.
void Pet::onWalkTick()
{
    // Each of these already closes the trip through stopWalk(); the guards are here so a
    // stray tick can never move the window behind a drag, a throw or a pause.
    if (!walking_ || !playing_ || dragging_ || flinging_) {
        return;
    }
    const qint64 nowMs = walkClock_.elapsed();
    qint64 dt = nowMs - walkLastMs_;
    // The baseline is refreshed on every tick, standing or stepping. That is the whole point of
    // gating below: if the closed frames skipped this line, the frame the window reopens on
    // would report the entire wind-up as elapsed time and deliver one clamped burst -- the pet
    // standing still and then lurching, which is exactly what the window exists to prevent.
    walkLastMs_ = nowMs;
    // After a suspend or a blocked GUI thread the elapsed gap can be huge; clamping it to one
    // oversized step keeps the pet from teleporting across the screen.
    if (dt > kWalkMaxStepMs) {
        dt = kWalkMaxStepMs;
    }
    if (dt <= 0) {
        return;
    }
    // Stride phase gate. Outside the row's window the character has no foot on the ground --
    // move-crab-walk winds up with the fan until f13 and settles from f103 on -- so nothing is
    // integrated, nothing is charged to the budget and the trip simply waits. A 0-0 window (a
    // row without a stride phase) would gate nothing; no armed trip carries one today.
    // This is NOT the blocked case: the blocked case is a decided step whose clamped target
    // equals the current position, and that test lives further down where only an open gate can
    // reach it. Treating a closed gate as blocked would end every trip on its first wind-up
    // tick, which is the one-tick bug again.
    if (walkStepFirstFrame_ != walkStepLastFrame_
        && (frame_ < walkStepFirstFrame_ || frame_ > walkStepLastFrame_)) {
        return;
    }
    // The carry is a magnitude now: the unit direction (walkStepX_, walkStepY_) is applied
    // where the step is spent, exactly one axis of it.
    walkCarry_ += walkSpeedPxPerSecond_ * (qreal(dt) / 1000.0);
    int step = int(walkCarry_);
    walkCarry_ -= qreal(step);
    if (step == 0) {
        return;
    }
    // The last stride is truncated to what the budget still owes, so a finished trip lands
    // exactly on its distance -- at 511 px/s a full tick is 8 px, and an untruncated last
    // stride used to overshoot by up to that much (measured +5 on a 150 px vertical run).
    // Short is still impossible: the truncation only bites on the final tick.
    if (step > walkRemainingPx_) {
        step = walkRemainingPx_;
    }
    QPoint target = pos() + QPoint(walkStepX_ * step, walkStepY_ * step);
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        // Same clamp the fling bounce and the tray recall use: the character's visible box,
        // not the window rect. Only the MOVING axis is clamped -- the bounds derive from the
        // gait's own sprite rect, and a trip that just switched sheets would otherwise snap
        // the stationary axis by the few pixels the two sheets' opaque boxes differ (measured
        // 3 px between the crab and the run, 2026-12-12: a pure vertical run drifted +3 in x).
        // The stationary coordinate is the user's/window's, not this trip's business.
        const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
        if (walkStepX_ != 0) {
            target.setX(qBound(bounds.left(), target.x(), bounds.right()));
        } else {
            target.setY(qBound(bounds.top(), target.y(), bounds.bottom()));
        }
    }
    // The budget is spent on pixels the window actually covered, so it has to be measured
    // against where the pet stood BEFORE the move. Deriving `moved` from the clamped target
    // and then testing `target == pos()` after move() has run -- which is what this did -- is
    // unconditionally true, so every trip closed on its first non-zero step: one 83 ms tick,
    // 17 px at 211 px/s, 55 px at 669 px/s. That is the "walks one stride and stops" report.
    const QPoint before = pos();
    const int moved = qAbs(target.x() - before.x()) + qAbs(target.y() - before.y());
    walkTravelledPx_ += moved;
    walkRemainingPx_ -= moved;
    if (moved > 0) {
        move(target);
    }
    // Either the screen edge stopped the pet -- a non-zero step that moved nothing -- or the
    // budget is spent. The last stride is applied before the trip closes, so a finished trip
    // is not a pixel short.
    if (walkRemainingPx_ <= 0 || moved == 0) {
        stopWalk();
        endOverride();
        startNextQueuedWalk();  // the next leg of a planned journey, if any
        return;
    }
    update();
}

void Pet::setPlaying(bool playing)
{
    // Pausing hands the stage back first, so the frozen frame is the action the
    // user chose rather than whatever idle bit happened to be mid-cycle.
    if (!playing) {
        endOverride();
        abandonQueuedWalks();  // a paused pet finishes no planned journey
    }
    playing_ = playing;
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    // The countdown lives on its own timer, so resuming has to re-arm it explicitly: pausing
    // ended any trip through endOverride() -> stopWalk(), and without a fresh countdown the
    // walker would stay off for the rest of the session.
    noteUserAttention();
    refreshChecks();
}

void Pet::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter(this);
    if (mirrored_) {
        // Mirror about the window's vertical centre line. Which sheets get flipped is the
        // semantic table's business, not the painter's: both walking rows here are annotated
        // Left because each is drawn three-quarter to the left, so a leftward trip uses the art
        // as drawn and only a rightward one is flipped. armWalk() sets mirrored_ from the row's
        // facing and the chosen direction; visibleSpriteRect() mirrors the ink box the same way
        // so the screen clamp follows the pixels on screen.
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
        // back yet -- the drag loop is armed later, at the Drag boundary in
        // mouseMoveEvent, and only if the hand actually travels far enough.
        stopFling(false);
        // Grabbing the pet cancels a walk in progress: a walk that keeps translating
        // under the user's cursor would fight the drag. The queued legs go with
        // it -- the user took over, the planned journey is void.
        stopWalk();
        abandonQueuedWalks();
        // The classifier runs on its own monotonic clock, armed once for the life of the
        // window (see the constructor) so the hold deadline, the double-tap interval and the
        // 1.5 s rub window all share a zero that never jumps. Re-arming it here would look
        // harmless and would not be: the pending double-tap window is stored as an elapsed
        // value, so restarting the clock at the second press would make the interval negative
        // and turn every later gesture into a double tap.
        const qint64 nowMs = gestureClock_.isValid() ? gestureClock_.elapsed() : 0;
        // §4.1: a press plays nothing. The drag reaction used to be grabbed right here,
        // which is why every single click flashed the "being dragged" sheet; it now waits
        // behind the 6 px boundary in mouseMoveEvent(), so a tap stays a tap. The call is
        // still made on press because that is where the origin and the deadline live.
        // GLOBAL, and that is not a style choice: the window chases the cursor during a
        // drag (see move() below, whose offset is exactly pressGlobal - pressTopLeft), so
        // in local coordinates every sample during a drag is the press point itself -- the
        // 6 px boundary could never be crossed, the fling speed was always 0, and Drag and
        // Fling were unreachable. Hover samples stay LOCAL on purpose: the head zone is
        // about the sprite sliding under a still cursor, which is the other question.
        classifier_.press(gesturePoint(event->globalPosition()), nowMs);
        dragging_ = true;
        dragOverrideStarted_ = false;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        noteUserAttention();
        // Self-motion is not a caress: while the window chases the cursor the sprite slides
        // under it, and the hover stream would read that as a back-and-forth over the head.
        setHoverTrackingEnabled(false);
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
    const qint64 nowMs = gestureClock_.isValid() ? gestureClock_.elapsed() : 0;
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        noteDragSample(event->globalPosition().toPoint());
        // Crossing 6 px is the only thing that promotes a press into a drag (§4.1), and the
        // classifier reports that edge once, so the reaction is grabbed exactly per gesture
        // instead of on every button-down.
        if (!dragOverrideStarted_ &&
            classifier_.move(gesturePoint(event->globalPosition()), nowMs) == gesture::Gesture::Drag) {
            dragOverrideStarted_ = true;
            qInfo().noquote() << QStringLiteral("手势：拖拽");
            // The manifest ships a dedicated "being dragged" reaction; loop it while the
            // button is held and hand back to the base on release. P4: with the hand still on
            // it the pet is not free to give the stage up, so no ambient bit may cut it.
            playOverride(dragFile_, true, override_policy::OverridePolicy::physical());
        }
        event->accept();
        return;
    }
    // Hover is a gesture source and nothing else (§4.3): entering the sprite plays no sheet
    // and starts no timer, it only feeds the head-rub detector. Deciding whether the track was
    // a rub -- reversals, stroke length, the 1.5 s window -- is the classifier's job; this
    // side only says which third of the visible sprite the cursor was over.
    if (hoverTrackingEnabled_) {
        const QRect sprite = visibleSpriteRect();
        const bool inHeadZone =
            gesture::isHeadZoneY(qint64(std::llround(event->position().y())), qint64(sprite.top()),
                                 qint64(sprite.height()));
        if (classifier_.hoverMove(gesturePoint(event->position()), nowMs,
                                  inHeadZone) == gesture::Gesture::Pat) {
            onPat();
        }
    }
    QWidget::mouseMoveEvent(event);
}

void Pet::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const qint64 nowMs = gestureClock_.isValid() ? gestureClock_.elapsed() : 0;
        // One release, one verdict: the classifier grades the six gestures, and the window
        // physics below stays the executor for the two that move the pet.
        const gesture::Gesture result = classifier_.release(nowMs);
        dragging_ = false;
        dragOverrideStarted_ = false;
        setCursor(Qt::OpenHandCursor);
        // The reaction a released gesture earned is decided here but dispatched only after the
        // tail cleanup has handed the stage back. The comment inside endOverride() states the
        // order: the hand-back is synchronous, so a reaction issued after it takes the stage as
        // the next override with no idle flash. Issued before it, the tail endOverride() would
        // cancel the reaction in the same event -- a cached sheet would be on stage for zero
        // frames and a cold one would never be applied at all.
        QString reactionFile;
        // The anti-repeat reads the stage here (§4.2): after the cleanup both overrideFile_ and
        // a still-decoding wanted sheet are gone, so the "wave already on stage" answer -- on
        // stage OR pending -- must be taken before the hand-back.
        const bool waveOnStage =
            overrideFile_ == QString::fromLatin1(kGestureTapSheet) ||
            ((wantedMode_ == Wanted::OverrideOnce || wantedMode_ == Wanted::OverrideLoop) &&
             wantedFile_ == QString::fromLatin1(kGestureTapSheet));
        switch (result) {
        case gesture::Gesture::Fling:
            // A release that still carries speed turns into a throw -- but the throw itself
            // is measured by the existing physics, which needs the samples to survive the
            // 6 px boundary; the classifier's number is logged beside it as the cross-check.
            qInfo().noquote()
                << QStringLiteral("手势：抛掷（分类器 %1 px/s）").arg(classifier_.flingSpeedPxPerSec());
            beginFling();
            break;
        case gesture::Gesture::Drag:
            // Past 6 px but under the fling threshold: an ordinary drag handed back, and
            // explicitly not a tap (§4.1). The spot is written by the tail below.
            qInfo().noquote() << QStringLiteral("手势：拖拽（松手）");
            // Put down without a throw (§10.7 "拖拽轻放"): a gentle hand.
            noteAffinity(affinity::Event::DragGentle);
            break;
        case gesture::Gesture::Hold:
            // A still hand held past 500 ms means "pick me up". It is never speed measured --
            // that would fling the pet the user was just holding -- and it is rewarded with a
            // bounce instead of a silent hand-back (§4.1).
            qInfo().noquote() << QStringLiteral("手势：长按");
            noteAffinity(affinity::Event::HoldRelease);
            reactionFile = QString::fromLatin1(kGestureHoldSheet);
            break;
        case gesture::Gesture::Tap:
            noteAttentionTap();
            qInfo().noquote()
                << QStringLiteral("手势：轻点（好感计数 %1）").arg(attentionDebt_);
            // §10.7: the tap is worth one point of the long-term score as well, and
            // reaching the top tier of the ledger costs one back -- once, on the edge,
            // not on every tap inside it.
            noteAffinity(affinity::Event::Tap);
            if (affinity::crossesAnnoyedTier(attentionDebt_ - 1, attentionDebt_)) {
                noteAffinity(affinity::Event::FatigueTier);
            }
            // §4.2's three tiers: friendly waves, impatient taps a foot, annoyed sulks.
            reactionFile = tapReactionFor(attentionDebt_, waveOnStage);
            break;
        case gesture::Gesture::DoubleTap:
            // §4.1 calls the second tap an upgrade rather than a wait, so whatever the first
            // tap put on stage is dropped by the tail cleanup before the ticklish reaction
            // takes it.
            qInfo().noquote() << QStringLiteral("手势：双击");
            reactionFile = QString::fromLatin1(kGestureDoubleTapSheet);
            break;
        default:
            // None: a stray release with no gesture behind it. Nothing to react to, and the
            // tail still has to run because the window was under the cursor either way.
            break;
        }
        if (!flinging_) {
            // Let go of the drag reaction; the base action takes the stage back. A reaction
            // that had to wait for this loop to be let go is served from inside here.
            endOverride();
            noteUserAttention();
            // Only on release: saving per move event would hammer config.json
            // for a position that is still changing.
            saveState();
            setHoverTrackingEnabled(true);
        }
        if (!reactionFile.isEmpty()) {
            // The stage was just freed by the cleanup above, so this reaction takes it as the
            // next override and plays a whole round: a cached sheet lands now, and the
            // endOverride() that used to cancel it has already run. Cold decodes apply from
            // onSheetDecoded() with the same OverrideOnce mode, handed back by onTick() when
            // the round finishes -- §4.4's one-round override, no zero-frame show.
            serveGestureFile(reactionFile);
        }
        // The drag is the third entry on the §10.2 exception list. The grace window can run out
        // while the button is still held -- the timer then refuses to make the window
        // transparent -- so the question has to be asked again the moment it is let go.
        applyClickThrough(QStringLiteral("拖拽结束"));
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// The cursor leaving the sprite window ends any unfinished hover sequence. The window is
// translucent, so this also fires when the pointer slides into a transparent corner -- the
// exact moment a "rub" stops being a rub. Nothing is played on hover (§4.3), so there is no
// sheet to undo here, only state.
void Pet::leaveEvent(QEvent* event)
{
    classifier_.reset();
    QWidget::leaveEvent(event);
}

// The single monotonic zero for every classifier window: the hold deadline, the double-tap
// interval and the 1.5 s rub window are all differences of this clock. Called once from the
// constructor and never again -- restarting it mid-life would invalidate a stored window. It is
// the only clock the classifier ever sees: the click-through grace window and the decode
// blacklist read QDateTime::currentMSecsSinceEpoch(), and feeding a wall clock into a hold timer
// means a clock adjustment teleports the pet's interaction state.
void Pet::armGestureClock()
{
    gestureClock_.restart();
}

// Hover tracking is not a permanent subscription. A walking or thrown pet crosses the user's
// cursor many times a second, and a rub detector cannot tell that from a hand moving back and
// forth over its head, so only a parked pet listens. Qt needs both flags for the stream to
// arrive at all: setMouseTracking for button-less moves, WA_Hover for enter/leave events.
void Pet::setHoverTrackingEnabled(bool enabled)
{
    hoverTrackingEnabled_ = enabled;
    setMouseTracking(enabled);
    setAttribute(Qt::WA_Hover, enabled);
}

// §4.2 attention ledger, recorded on this side of the seam: a tap is one unit of "I am asking
// you for something" and it decays one unit per interval on a self-rearming single-shot.
// All three tiers are read from it (§10.7): friendly, impatient and annoyed pick different
// sheets through tapReactionFor(). The 20 s cooldown of the upper tiers is not built.
void Pet::noteAttentionTap()
{
    ++attentionDebt_;
    restartAttentionDecay();
}

void Pet::restartAttentionDecay()
{
    attentionDecayMs_ = kAttentionDecayMs;
    if (attentionDecayTimer_) {
        attentionDecayTimer_->start(int(kAttentionDecayMs));
    }
}

// ---- §10.7 long-term affinity ---------------------------------------------------
//
// The rules are behaviour/Affinity.h; this side only hands them the calendar day and
// persists what comes back. Every write to pet/affinity and pet/affinityDays goes through
// persistAffinity(), and nothing else in the app touches those two keys.

int Pet::todayDay() const
{
    return QDate::currentDate().toJulianDay();
}

void Pet::restoreAffinity()
{
    affinity_.score = appConfig::affinity(affinity::kInitial);
    // The switch is the user's and is only ever read here.
    affinity_.enabled = appConfig::affinityEnabled(true);
    affinity_.settledDay = appConfig::affinitySettledDay(affinity::kNoDay);
    affinity_.touchDay = appConfig::affinityTouchDay(affinity::kNoDay);
    // Days missed while the app was not running are settled once, right here. The first
    // launch ever only plants the ledger: a new pet has missed nothing.
    const int before = affinity_.score;
    settleAffinity();
    if (affinity_.score != before) {
        qInfo().noquote() << QStringLiteral("好感度：不在的这些天（分数 %1 -> %2）").arg(before).arg(affinity_.score);
    }
    qInfo().noquote() << QStringLiteral("好感度：%1（开关%2）")
                             .arg(affinity_.score)
                             .arg(affinity_.enabled ? QStringLiteral("开") : QStringLiteral("关"));
    armDayTimer();
}

void Pet::syncAffinitySwitch()
{
    // Read on every entry: appConfig goes to the store each time, so a key flipped while the
    // pet runs takes effect at the next interaction or beat. That is the whole "hot" part.
    const bool wanted = appConfig::affinityEnabled(true);
    if (wanted == affinity_.enabled) {
        return;
    }
    affinity_ = affinity::withEnabled(affinity_, wanted, todayDay());
    // Coming back on moves the ledger; the score itself did not move and is not made up.
    if (affinity_.enabled) {
        persistAffinity();
    }
    qInfo().noquote() << QStringLiteral("好感度开关改为%1（分数 %2）")
                             .arg(affinity_.enabled ? QStringLiteral("开") : QStringLiteral("关"))
                             .arg(affinity_.score);
}

void Pet::persistAffinity() const
{
    appConfig::setAffinity(affinity_.score);
    appConfig::setAffinityDays(affinity_.settledDay, affinity_.touchDay);
}

void Pet::settleAffinity()
{
    syncAffinitySwitch();
    const affinity::State next = affinity::settle(affinity_, todayDay());
    const bool decayed = next.score < affinity_.score;
    const bool ledgerMoved = next.settledDay != affinity_.settledDay;
    affinity_ = next;
    if (decayed) {
        qInfo().noquote() << QStringLiteral("好感度：无互动的日子过去了（分数 %1）").arg(affinity_.score);
    }
    if (decayed || ledgerMoved) {
        persistAffinity();
    }
}

void Pet::noteAffinity(affinity::Event event)
{
    // An interaction may be the first one after a stretch of days away: settle first, so the
    // missed days are charged before today's point is added, never after it.
    settleAffinity();
    const affinity::State next = affinity::touch(affinity_, event, todayDay());
    const bool changed = next.score != affinity_.score || next.touchDay != affinity_.touchDay;
    // While the switch is off touch() is the identity: nothing is logged and nothing is
    // written ("关闭后停止评分及写入").
    if (changed) {
        qInfo().noquote() << QStringLiteral("好感度：%1 -> %2").arg(affinityEventName(event)).arg(next.score);
    }
    affinity_ = next;
    if (changed) {
        persistAffinity();
    }
}

void Pet::armDayTimer()
{
    if (!dayTimer_) {
        dayTimer_ = new QTimer(this);
        dayTimer_->setSingleShot(true);
        connect(dayTimer_, &QTimer::timeout, this, [this] {
            settleAffinity();
            armDayTimer();
        });
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime midnight = QDateTime(now.date().addDays(1), QTime(0, 0));
    // A second past the boundary, so a timer that fires a little early still sees the new day.
    dayTimer_->start(int(std::max<qint64>(now.msecsTo(midnight) + 1000, 1000)));
}

void Pet::noteFlingBounce()
{
    if (flingBounceNoted_) {
        return;
    }
    flingBounceNoted_ = true;
    noteAffinity(affinity::Event::FlingIntoEdge);
}

void Pet::scheduleIdleBeat()
{
    // Shared busy truth plus this beat's one extra: a gait still decoding keeps
    // overrideFile_ empty, and an idle bit landing in that window would steal the
    // stage, so the trip never arms (Pet.h, isBehaviourBusy()).
    const bool busy = isBehaviourBusy() || !walkPendingFile_.isEmpty();
    // Two exclusions, neither logged (§12.9): the sheet already on stage, and anything that
    // recently failed to decode (§10.9). Both leave the pool, so the scheduler can neither
    // draw them nor serve a parked beat that named one.
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    idle_schedule::Pool pool;
    const auto take = [&pool, this, nowMs](const QStringList& from, QStringList& to) {
        for (const QString& file : from) {
            if (file != baseFile_ && !decodeFailures_.isBlocked(file, nowMs)) {
                to.append(file);
            }
        }
    };
    take(idlePool_, pool.neutral);
    take(warmPool_, pool.warm);
    take(aloofPool_, pool.aloof);

    const std::vector<idle_schedule::Candidate> candidates =
        idle_schedule::buildCandidates(pool, affinity::orchestratorScore(affinity_));
    const idle_schedule::Decision decision = idle_schedule::step(
        idleSchedule_, candidates, QRandomGenerator::global()->generateDouble(), busy);
    // Only a performance speaks. A rest -- drawn, forced by the cap, or kept for want of
    // confidence -- is silence (§12.9).
    if (decision.kind == idle_schedule::Decision::Kind::Act) {
        const QString file = idle_schedule::fileNameFor(decision.id, pool);
        qInfo().noquote() << QStringLiteral("自主行为：%1（置信度 %2，连续第 %3 拍%4）")
                                 .arg(file)
                                 .arg(decision.confidence, 0, 'f', 2)
                                 .arg(decision.runLength)
                                 .arg(decision.servedPending ? QStringLiteral("，忙碌时挂起的意图补播")
                                                             : QString());
        // §4.5: an idle bit is ambient (P1). It may be cut once it is past its minimum hold
        // so a real interaction is never made to wait for a 10 s solo, but with nothing
        // waiting it plays its whole round -- that is the point of §4.4.
        playOverride(file, false, override_policy::OverridePolicy::ambient());
    }
    restartIdleCountdown();
}


// The reaction a gesture asked for still has to get past whoever holds the stage. §4.5 is
// explicit that a lower-priority request is not dropped when it cannot interrupt -- it is
// parked, and endOverride() plays it the moment the stage frees up. Parking is also what keeps
// a tap honest during a throw: the pet is mid-flight, not ignoring the user.
void Pet::serveGestureFile(const QString& file)
{
    if (file.isEmpty()) {
        return;
    }
    const bool stageBusy =
        !overrideFile_.isEmpty() || wantedMode_ == Wanted::OverrideOnce || wantedMode_ == Wanted::OverrideLoop;
    const qint64 heldMs = overrideClock_.isValid() ? overrideClock_.elapsed() : 0;
    if (stageBusy && !curOverride_.mayTruncateNow(heldMs, override_policy::Level::Reactive)) {
        pendingGestureArmed_ = true;
        pendingGestureFile_ = file;
        pendingGestureLevel_ = override_policy::Level::Reactive;
        qInfo().noquote() << QStringLiteral("手势反应挂起（临时动作 %1 尚未越过门槛）：%2")
                                 .arg(overrideFile_, file);
        return;
    }
    playOverride(file, false, override_policy::OverridePolicy::reactive());
}

// §10.1 offers the rub two reactions, and alternating them is what keeps a second rub in a row
// from looking like a frozen frame.
void Pet::onPat()
{
    int index = patReaction_ % kGesturePatSheetCount;
    // The counter advances up front: serveGestureFile() may park this one, and the next rub
    // still deserves the other sheet rather than the same parked candidate twice.
    ++patReaction_;
    if (!overrideFile_.isEmpty() && overrideFile_ == QString::fromLatin1(kGesturePatSheets[index])) {
        index = (index + 1) % kGesturePatSheetCount;
    }
    qInfo().noquote() << QStringLiteral("手势：摸头");
    noteAffinity(affinity::Event::Pat);
    serveGestureFile(QString::fromLatin1(kGesturePatSheets[index]));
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
    flingBounceNoted_ = false;
    // Same reason as armWalk(): the pet is the thing moving across the cursor now, and a
    // bounce off a screen edge would look like a reversal to the Pat detector. stopFling()
    // hands hover back once it is parked again.
    setHoverTrackingEnabled(false);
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
    // Parked again, so the head is open for business. When this call comes from a fresh press
    // the handler turns hover straight back off again before it returns, so ordering is safe.
    setHoverTrackingEnabled(true);
    if (settle) {
        // The throw is over: give the animation back and persist the resting spot.
        endOverride();
        noteUserAttention();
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
                noteFlingBounce();
            }
        } else if (next.x() > bounds.right()) {
            next.setX(bounds.right());
            if (flingVelocity_.x() > 0.0) {
                flingVelocity_.setX(-flingVelocity_.x() * kFlingRestitution);
                noteFlingBounce();
            }
        }
        if (next.y() < bounds.top()) {
            next.setY(bounds.top());
            if (flingVelocity_.y() < 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
                noteFlingBounce();
            }
        } else if (next.y() > bounds.bottom()) {
            next.setY(bounds.bottom());
            if (flingVelocity_.y() > 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
                noteFlingBounce();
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
    // The menu is on the §10.2 exception list: while it is open the window must keep receiving
    // input, and it may go transparent again once the menu is gone. The QEvent::Hide filter (see
    // Pet::eventFilter) is used, not QMenu::aboutToHide, because isVisible() is still true there,
    // which is precisely what isClickThroughSuspended() asks. Hide also covers the dismissals
    // that never come back through the blocking exec().
    menu_->installEventFilter(this);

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

    // Click-through, right beside 始终置顶 and deliberately independent of it: that one decides
    // whether the pet covers the window below, this one decides whether a click reaches it. The
    // FluAction ctor gives the row a glyph, so the icon column stays pinned without a separate
    // placeholder (same reason 始终置顶 needs none), and the glyph is the state indicator because
    // FluPMenuStyle draws no check indicator at all.
    clickThroughToggle_ = new FluAction(FluAwesomeType::Click, QStringLiteral("点击穿透"), menu_);
    menu_->addAction(clickThroughToggle_);
    connect(clickThroughToggle_, &QAction::triggered, this,
            [this] { setClickThrough(!clickThrough_.isRequested()); });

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
    if (clickThroughToggle_) {
        // Glyph as the state indicator, like the toggle above it. TouchPointer reads as "the
        // pointer carries on through to what is under the pet", Click as "the pet takes it".
        // isRequested() and not the transient applied flag: the menu marks what the user chose,
        // not whether the grace window happens to be open at this instant.
        clickThroughToggle_->setAwesomeType(clickThrough_.isRequested() ? FluAwesomeType::TouchPointer
                                                                       : FluAwesomeType::Click);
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

void Pet::playAction(const QString& file)
{
    // Thin public façade for the main window's action page. Deliberately no logic of its
    // own: the tray menu and the page must not grow two different notions of "play this",
    // and switchAction() already covers picking the action that is already the base.
    switchAction(file);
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
        noteUserAttention();
        return;
    }
    requestSheet(action->file, Wanted::Base);
}


void Pet::closeEvent(QCloseEvent* event)
{
    saveState();
    QWidget::closeEvent(event);
    // Esc is documented as "exit the app". quitOnLastWindowClosed is disabled
    // (see main.cpp) so that closing the AiGirls window cannot kill the
    // pet, which means the promise has to be kept here explicitly.
    qApp->quit();
}

// The voice path (2026-12-12). Push-to-talk: the first mic click opens the
// microphone, the second closes it and sends the recording through the SAME
// conversation send the keyboard uses -- so voice commands reach the tools and
// the memory exactly like typed ones. Every refusal is a quiet status line in
// the bubble, never a dialog (§13).
void Pet::onBubbleMic()
{
    if (recording_) {
        recording_ = false;
        chatBubble_->setRecording(false);
        recorder_->stop();  // captured() follows into sendRecorded(), on this same stack
        // A push-to-talk with nothing said has no audio to transcribe, and stop()
        // deliberately emits nothing for it. Without this line the bubble would just
        // sit on "正在听…" with no explanation and no way to tell it ended.
        if (!awaitingAsr_) {
            chatBubble_->showStatus(tr("没听到什么，再说一次试试。"));
        }
        return;
    }
    if (awaitingAsr_) {
        chatBubble_->showStatus(tr("还在识别上一句…"));
        return;
    }
    if (conversation_->isBusy()) {
        chatBubble_->showStatus(tr("她还在回话，稍后再说"));
        return;
    }
    const QString baseUrl = appConfig::modelUrl(QString());
    if (baseUrl.isEmpty()) {
        chatBubble_->showStatus(tr("还没有配置模型地址：请先在「设置 → 模型」填写地址、密钥与模型名称。"));
        return;
    }
    if (nativeVoiceBase(baseUrl).isEmpty()) {
        chatBubble_->showStatus(tr("语音识别端点不可用：模型地址需要是 DashScope 兼容地址（…/compatible-mode/v1）。"));
        return;
    }
    player_->stop();  // never talk over the microphone
    if (!recorder_->start()) {
        chatBubble_->showStatus(tr("没有可用的麦克风"));
        return;
    }
    recording_ = true;
    chatBubble_->setRecording(true);
    chatBubble_->showStatus(tr("正在听…"));
}

void Pet::onBubbleSpeak()
{
    const bool next = !appConfig::voiceSpeak(false);
    appConfig::setVoiceSpeak(next);
    chatBubble_->setSpeaking(next);
}

// The bubble is the only surface that ever holds the microphone, so its dismissal
// has to end the capture. This is a cancellation rather than a stop: audio gathered
// behind a window the user already closed is neither worth sending nor worth
// keeping, and the 30 s cap used to deliver it anyway -- a transcript of whatever the
// room said after the user hung the bubble up, sent as if it had just been asked.
void Pet::cancelRecording()
{
    if (!recording_) {
        return;
    }
    recording_ = false;
    recorder_->cancel();
    if (chatBubble_) {
        chatBubble_->setRecording(false);
    }
    qInfo().noquote() << QStringLiteral("语音：气泡收起，本次录音已取消（未发送）");
}

void Pet::sendRecorded(const QByteArray& wav)
{
    // Barge-in: the user spoke, so her voice yields. The synthesis in flight
    // is abandoned and everything waiting to be spoken is dropped -- without
    // this the ASR would hit a busy voice channel and the recording would be
    // lost with no feedback. abort() emits nothing, so the flags are cleared
    // here rather than by a terminal signal.
    player_->stop();
    voiceClient_->abort();
    awaitingTts_ = false;
    speakQueue_.clear();
    awaitingAsr_ = true;
    chatBubble_->showStatus(tr("识别中…"));
    voiceClient_->asr(appConfig::modelUrl(QString()), appConfig::modelKey(),
                      appConfig::voiceName(QStringLiteral("qwen3-asr-flash")), wav);
}

namespace {

// Waiting lines cap for the synthesis queue (see Pet::speakQueue_).
constexpr int kSpeakQueueMax = 4;

// Markdown -> plain speech. The bubble renders Markdown, so that is what the
// user reads; the markup itself must not reach the synthesizer.
QString spokenPlainText(QString text)
{
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]+)\\]\\([^)]*\\)"));
    text.replace(link, QStringLiteral("\\1"));
    static const QRegularExpression lineMarker(
        QStringLiteral("(?m)^\\s*(?:#{1,6}\\s+|>\\s?|[-*+]\\s+|\\d+[.)]\\s+)"));
    text.replace(lineMarker, QString());
    static const QRegularExpression emphasis(QStringLiteral("\\*\\*|__|~~|`|\\*"));
    text.replace(emphasis, QString());
    return text.simplified();
}

// The context-length cap cuts at a sentence boundary when it can: a hard
// left(n) would chop mid-word and the synthesizer would read half a thought.
QString cutAtSentenceBoundary(const QString& text, int limit)
{
    if (limit <= 0 || text.size() <= limit) {
        return limit <= 0 ? QString() : text;
    }
    QString head = text.left(limit);
    int cut = -1;
    for (const QChar mark : QStringLiteral("。！？!?…\n")) {
        cut = qMax(cut, head.lastIndexOf(mark));
    }
    if (cut >= limit / 2) {
        head = head.left(cut + 1);
    }
    return head.trimmed();
}

} // namespace

void Pet::pumpSpeakQueue()
{
    if (awaitingTts_ || speakQueue_.isEmpty()) {
        return;
    }
    speakReply(speakQueue_.takeFirst());
}

void Pet::speakReply(const QString& text)
{
    qInfo().noquote() << QStringLiteral("朗读：回复定稿进入 speakReply（%1 字）").arg(text.size());
    if (!appConfig::voiceSpeak(false)) {
        qInfo().noquote() << QStringLiteral("朗读：开关关闭，跳过");
        return;
    }
    if (awaitingTts_) {
        // Serialize instead of dropping: the reply is kept and spoken right
        // after the synthesis in flight. Cap drops the OLDEST waiting line so
        // the newest words are never the ones lost.
        if (speakQueue_.size() >= kSpeakQueueMax) {
            speakQueue_.removeFirst();
            qInfo().noquote() << QStringLiteral("朗读：排队已满，丢弃最早一条");
        }
        speakQueue_.append(text);
        qInfo().noquote() << QStringLiteral("朗读：合成进行中，排队（队列长 %1）").arg(speakQueue_.size());
        return;
    }
    const QString baseUrl = appConfig::modelUrl(QString());
    const QString native = nativeVoiceBase(baseUrl);
    if (native.isEmpty()) {
        return;  // not a DashScope-compatible URL: the voice half stays off
    }
    // She reads what the user reads: tool-call blocks come out, and so does
    // the markup the bubble renders away -- asterisks and heading hashes read
    // aloud are not her words.
    const QString spokenFull = spokenPlainText(action_tool::displayText(text));
    if (spokenFull.isEmpty()) {
        qInfo().noquote() << QStringLiteral("朗读：剥离工具调用后无正文，跳过");
        return;
    }
    // The default voice belongs to a family: Cherry is a qwen3-tts voice and is
    // INVALID on the qwen-audio-3.0 TTS models (measured: InvalidParameter
    // "Request voice is invalid"). Pick the family-matching default unless the
    // user stored a voice of their own.
    const bool ttsAudioFamily = appConfig::voiceTtsModel(
        QStringLiteral("qwen3-tts-flash")).startsWith(QLatin1String("qwen-audio"));
    const QString fallbackVoice = ttsAudioFamily
        ? QStringLiteral("longanlingxin")   // qwen-audio-3.0 system voice
        : QStringLiteral("Cherry");
    qInfo().noquote() << QStringLiteral("朗读：开始合成（%1 字，端点 %2）")
                              .arg(spokenFull.size()).arg(native);
    awaitingTts_ = true;
    const QString spokenText = cutAtSentenceBoundary(spokenFull, appConfig::voiceContextLen(600));
    voiceClient_->tts(native, appConfig::modelKey(),
                      appConfig::voiceTtsModel(QStringLiteral("qwen3-tts-flash")),
                      appConfig::voiceTtsVoice(fallbackVoice), spokenText);
}

QString Pet::positionNoteText() const
{
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return QString();
    }
    const QPoint topLeft = mapToGlobal(visibleSpriteRect().topLeft());
    const QRect avail = screen->availableGeometry();
    return QStringLiteral("我现在位于桌面坐标 (%1, %2)，所在屏幕工作区为 %3×%4，右下角坐标 (%5, %6)。")
        .arg(topLeft.x()).arg(topLeft.y())
        .arg(avail.width()).arg(avail.height())
        .arg(avail.right()).arg(avail.bottom());
}

QString Pet::edgeClampText() const
{
    QScreen* screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return QString();
    }
    const QRect bounds = visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
    QStringList edges;
    if (pos().x() <= bounds.left()) {
        edges << QStringLiteral("左");
    }
    if (pos().x() >= bounds.right()) {
        edges << QStringLiteral("右");
    }
    if (pos().y() <= bounds.top()) {
        edges << QStringLiteral("上");
    }
    if (pos().y() >= bounds.bottom()) {
        edges << QStringLiteral("下");
    }
    if (edges.isEmpty()) {
        return QString();
    }
    return QStringLiteral("已经贴着屏幕%1边缘，往那边走不动了。").arg(edges.join(QString()));
}

QString Pet::nativeVoiceBase(const QString& baseUrl) const
{
    // The TTS generation endpoint lives on the DashScope-native /api/v1 tree,
    // one level away from the compatible-mode tree the text chat uses. Deriving
    // keeps ONE configured address; a URL without the marker gets no voice at
    // all rather than a guessed endpoint.
    const int marker = baseUrl.lastIndexOf(QLatin1String("/compatible-mode/v1"));
    if (marker < 0) {
        return QString();
    }
    return baseUrl.left(marker) + QLatin1String("/api/v1");
}

// Qt 6.9 has no QWidget::hidden signal, so the surfaces that suspend click-through (tray
// menu, head buttons, speech bubble) report their dismissal through this filter instead.
// QEvent::Hide is dispatched after isVisible() has already turned false, which is the
// state applyClickThrough() re-evaluates.
bool Pet::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Hide) {
        if (watched == menu_) {
            applyClickThrough(QStringLiteral("菜单关闭"));
        } else if (watched == headMenu_) {
            applyClickThrough(QStringLiteral("头顶按钮关闭"));
        } else if (watched == chatBubble_) {
            applyClickThrough(QStringLiteral("对话气泡关闭"));
            // The microphone belongs to this surface and to nothing else: closing it
            // ends the capture, as a cancellation rather than a finished sentence.
            cancelRecording();
            // The walk a model call parked while the bubble was open leaves with the
            // bubble: flushParkedWalk() re-checks everything, so this is a no-op
            // unless she is actually free to walk now.
            flushParkedWalk();
        }
    }
    return QWidget::eventFilter(watched, event);
}

// The one place the sprite window's flags are composed. Both toggles rebuild through here
// because the flag set is shared state: setWindowFlags() with a partially composed set would
// silently drop the other toggle.
void Pet::rebuildWindowFlags()
{
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::Tool;
    if (topmost_) {
        flags |= Qt::WindowStaysOnTopHint;
    }
    if (clickThroughApplied_) {
        flags |= Qt::WindowTransparentForInput;
    }
    // Changing the flags of a visible window destroys and recreates its handle,
    // so the window has to be shown again for the new flags to take effect.
    const bool wasVisible = isVisible();
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground);
    if (wasVisible) {
        show();
        // The handle was destroyed and recreated, which re-parents the native child
        // windows: the bubble keeps its widget geometry but its on-screen position has to
        // be re-derived from the crown.
        if (chatBubble_) {
            chatBubble_->syncWithPet();
        }
    }
}

void Pet::setTopmost(bool topmost)
{
    if (topmost_ == topmost) {
        return;
    }
    topmost_ = topmost;
    rebuildWindowFlags();
    // The bubble shares the pet's z-band or its tail points through a window.
    if (chatBubble_) {
        chatBubble_->applyWindowFlags(topmost);
    }
    // The glyph is the only state indicator this menu has.
    refreshChecks();
    saveState();
    emit topmostChanged(topmost_);
}

// The §10.2 exception list, stated once. A transparent window cannot be operated at all, so
// every one of the pet's own surfaces has to be able to take clicks: the tray/context menu (one
// FluPMenu instance, shared with --menu-shot and --menu-tree), the head buttons, the speech
// bubble (a transparent bubble could not be typed into) and a drag that is still held. All of
// it is the pet's own state -- no global input query anywhere, which is what §13.1 requires.
bool Pet::isClickThroughSuspended() const
{
    return dragging_ || (menu_ && menu_->isVisible()) || (headMenu_ && headMenu_->isVisible())
        || (chatBubble_ && chatBubble_->isVisible());
}

// Re-derives the effective answer and rebuilds the window only when it moved. Called from the
// grace timer, from both popup dismissal paths, from the drag release and from the toggle.
void Pet::applyClickThrough(const QString& reason)
{
    const bool wantTransparent =
        clickThrough_.isTransparentAt(QDateTime::currentMSecsSinceEpoch()) && !isClickThroughSuspended();
    if (wantTransparent == clickThroughApplied_) {
        return;
    }
    clickThroughApplied_ = wantTransparent;
    rebuildWindowFlags();
    qInfo().noquote() << QStringLiteral("点击穿透：%1（%2）")
                             .arg(wantTransparent ? QStringLiteral("点击落到下层窗口") : QStringLiteral("宠物恢复接收点击"),
                                  reason);
}

// The tray toggle. Turning it on arms the grace window; turning it off restores clickability at
// once, which is the recovery path the design keeps for after the window goes transparent.
void Pet::setClickThrough(bool enabled)
{
    if (clickThrough_.isRequested() == enabled) {
        return;
    }
    if (enabled) {
        clickThrough_.enable(QDateTime::currentMSecsSinceEpoch());
        if (clickThroughTimer_) {
            clickThroughTimer_->start(int(clickthrough::kClickThroughGraceMs));
        }
        qInfo().noquote()
            << QStringLiteral("点击穿透已开启：%1 秒宽限窗内仍可点它，超时后点击落到下层窗口。")
                   .arg(int(clickthrough::kClickThroughGraceMs / 1000));
    } else {
        if (clickThroughTimer_) {
            clickThroughTimer_->stop();
        }
        clickThrough_.disable();
        qInfo().noquote() << QStringLiteral("点击穿透已关闭：宠物立刻恢复接收点击。");
    }
    applyClickThrough(QStringLiteral("切换开关"));
    refreshChecks();
    saveState();
    emit clickThroughChanged(clickThrough_.isRequested());
}

// §10.3: the wheel had no binding at all before this. Up zooms in, down zooms out, one rung of
// the 大小 ladder per notch, clamped at both ends instead of wrapping. setDisplayScale() is the
// existing bottom-edge-anchored path, so the feet stay put and its refreshChecks() call is what
// keeps the menu's CheckMark in sync with the wheel -- no second marking code here. No emotion
// animation: resizing is a tool operation, not a social one (§10.3).
void Pet::wheelEvent(QWheelEvent* event)
{
    const int delta = event->angleDelta().y();
    if (delta == 0 || sizeValues_.isEmpty()) {
        // A horizontal-only wheel (and an empty ladder) must not resize anything.
        QWidget::wheelEvent(event);
        return;
    }
    const int current = scrollscale::nearestRung(sizeValues_, displayScale_);
    const int next = scrollscale::stepRung(current, delta, int(sizeValues_.size()));
    // Accept the event either way: at the top or bottom rung the pet swallows the scroll rather
    // than passing it on or looping back to the other end.
    event->accept();
    if (next < 0 || next == current) {
        return;
    }
    setDisplayScale(sizeValues_.at(next));
    qInfo().noquote() << QStringLiteral("滚轮调整大小：%1%").arg(int(qRound(sizeValues_.at(next) * 100.0)));
    // Touching the pet pushes both autonomous beats back, as every other interaction
    // path already does.
    noteUserAttention();
}

bool Pet::captureHeadMenuTo(const QString& path)
{
    HeadMenu* menu = ensureHeadMenu();
    // No layout on this widget, so adjustSize() would leave it at 0x0 and the grab
    // would come back empty. arrange() is the same maths popUp() uses.
    menu->arrange();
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
    // bit right after the user dismissed them. Same for a trip -- the popup is in the
    // busy list, and the countdown has to be pushed past it or it would fire on every
    // click while the menu is up and never arm a walk again.
    noteUserAttention();
}

void Pet::keyPressEvent(QKeyEvent* event)
{
    noteUserAttention();
    if (event->key() == Qt::Key_Escape) {
        // Esc still exits the app -- but not while a surface the user is looking at is up.
        // Dismissing that comes first and the next press does what the documentation
        // promises. The head buttons and the tray menu need no handling here: they are
        // Qt::Popup and already close themselves on this click-free key.
        if (chatBubble_ && chatBubble_->isVisible()) {
            chatBubble_->closeBubble();
            return;
        }
        close();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        setPlaying(!playing_);
        return;
    }
    QWidget::keyPressEvent(event);
}

// The bubble hangs off the crown, so every geometry change of the sprite has to be
// mirrored there. Dragging the pet, a fling settling, a walk translating, a wheel step on
// the size ladder and bringPetToView() all end up in one of these two handlers, which is
// why they are overridden here rather than a sync call at each move site.
void Pet::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    if (chatBubble_) {
        chatBubble_->syncWithPet();
    }
}

void Pet::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (chatBubble_) {
        chatBubble_->syncWithPet();
    }
}

bool Pet::captureChatBubbleTo(const QString& path)
{
    return ensureChatBubble()->captureTo(path);
}

// The one translator in the application. Installing it here rather than in AiGirls
// is what makes an en-US session English before the main window has ever been
// opened -- the speech bubble is a translated surface that can appear on its own.
// installTranslator() ignores a duplicate, so a later call from the settings page
// with the same code is harmless.
void Pet::applyLanguage(const QString& code)
{
    if (!translator_) {
        translator_ = new QTranslator(qApp);
    }
    if (code == QLatin1String("en-US")) {
        if (translator_->load(QStringLiteral(":/i18n/ai-girls_en_US.qm"))) {
            qApp->installTranslator(translator_);
        } else {
            qWarning().noquote() << QStringLiteral("翻译资源加载失败，界面保持中文。");
        }
    } else {
        // Removing a translator that was never installed is harmless.
        qApp->removeTranslator(translator_);
    }
}
