#include "Pet.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QRunnable>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTime>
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
#include "behaviour/AttentionRules.h"
#include "behaviour/IdleSchedule.h"
#include "behaviour/Proactive.h"
#include "behaviour/RestSchedule.h"
#include "behaviour/ScrollScale.h"

#include <functional>

// The Pet implementation is split by theme across sibling files, all the
// same class on the same Pet.h: Pet_voice.cpp (mic/ASR/TTS pipeline),
// Pet_menu.cpp (tray, menus, surfaces, CLI capture probes) and
// Pet_fling.cpp (throw physics). This file keeps the core: constructor
// assembly, frame clock, walking, decode plumbing, gesture dispatch, idle
// beats, click-through, geometry and persistence.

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
// faces, how fast and during which frames (docs/ai-girls-design.md:131 makes motion a human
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
// (docs/ai-girls-design.md §3.4), so it carries Facing::Left and is mirrored on rightward trips,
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
// The pending gait's watchdog window: a trip whose gait has not landed within this
// window is closed through stopWalk(). A cold decode is ~1.4 s, so this only fires
// when the sheet never arrives.
constexpr qint64 kWalkPendingTimeoutMs = 6000;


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
// 主动搭话的本地语料(2026-12-15):她的口吻,固定中文(与人格一致——角色
// 语言不是 UI 文案,不进 tr(),英文界面下她也说自己的语言)。每类几句,由
// proactive::pickIndex 按毫秒时钟确定性挑选;单测里 seed 是显式的。
constexpr int kProactiveLinesPerCategory = 3;
const char *const kMorningLines[kProactiveLinesPerCategory] = {
    "早上好呀,新的一天也请多指教啦。",
    "早安~今天的你也很棒哦。",
    "起床啦?要记得好好吃早饭哦。",
};
const char *const kAfternoonLines[kProactiveLinesPerCategory] = {
    "下午好呀,累了就休息一下,我一直都在哦。",
    "喝口水,休息一会儿再忙吧。",
    "下午的时光最适合发会儿呆啦。",
};
const char *const kEveningLines[kProactiveLinesPerCategory] = {
    "晚上好呀,今天辛苦啦。",
    "记得吃晚饭哦,不要忙忘了。",
    "晚上想做什么呢?我陪着你。",
};
const char *const kNightLines[kProactiveLinesPerCategory] = {
    "夜深了,早点休息哦,我会一直在的。",
    "这么晚还不睡吗?要照顾好自己呀。",
    "睡前别想太多,明天又是新的一天。",
};
const char *const kMissLines[kProactiveLinesPerCategory] = {
    "好久没听你说话啦,在忙什么呢?",
    "你最近过得好吗?我有点想你了。",
    "我一直在这儿等你哦,有空来陪我聊聊。",
};
const char *const kReunionLines[kProactiveLinesPerCategory] = {
    "你终于来啦!我好想你呀。",
    "好久不见!这几天过得怎么样?",
    "见到你太开心啦,快和我说说话。",
};
// 初见语料(2026-12-18 调研 P0,Coopanion 首次运行引导的一句话版):全新安装、
// 从未互动时说的第一句——自我介绍 + 问名字。用户一回答,模型自然会调
// {{profile:}} 把称呼记进档案,不需要专门的引导 UI。打过招呼却没等到回应的,
// 走想念语料,不当久别重逢。
const char *const kFirstMeetLines[kProactiveLinesPerCategory] = {
    "初次见面,我是ai娘,请多指教啦。你叫什么名字呀?",
    "你好呀,我是ai娘,今天开始就住在你桌面啦。该怎么称呼你呢?",
    "呀,第一次见到你!我是ai娘。可以告诉我你的名字吗?",
};

// Same seed, same line: the deterministic draw the unit test pins; the runtime
// seed is the millisecond clock, so she varies in the wild.
template <std::size_t N>
QString pickProactiveLine(const char *const (&lines)[N])
{
    const int index = proactive::pickIndex(int(N), QDateTime::currentMSecsSinceEpoch());
    return index < 0 ? QString() : QString::fromUtf8(lines[index]);
}

// 跟进语料模板(2026-12-15):拼接待跟进条目文本——她问的是那件具体的事。
// %1 = 条目文本。固定中文(角色语言,不进 tr)。
constexpr int kFollowUpTemplateCount = 3;
const char *const kFollowUpTemplates[kFollowUpTemplateCount] = {
    "\u5bf9\u4e86\uff0c%1\u2014\u2014\u540e\u6765\u600e\u4e48\u6837\u4e86\uff1f",
    "\u6211\u4e00\u76f4\u8bb0\u7740\u4f60\u8bf4\u7684%1\uff0c\u8fdb\u5c55\u987a\u5229\u5417\uff1f",
    "\u60f3\u8d77\u4f60\u63d0\u8fc7%1\uff0c\u73b0\u5728\u600e\u4e48\u6837\u5566\uff1f",
};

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

    setupBaseTimers();
    setupGestureAttention();
    sizeValues_ = {0.20, 0.26, 0.32, 0.42, 0.55};

    seedDecodePipeline();
    setupIdleWalkTimers();
    resize(displaySize());
    if (sheet_.frameCount() > 1) {
        timer_->start(qMax(1, 1000 / qMax(1, sheet_.action().fps)));
    }
    setupConversation();
    setupVoice();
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

// ---- Constructor assembly. The six methods below are the constructor's own
// lines moved verbatim; the constructor calls them in this exact order -- base
// timers, gesture clock + attention, decode/affinity seed, idle/walk timers,
// conversation, voice. Nothing else about the construction sequence moved:
// resize and the frame-clock start still run between the walk timers and the
// conversation setup, and applyLanguage()/ensureTray() still come last.

// Frame clock, fling clock and the click-through grace timer: pure timers, no behaviour state yet.
void Pet::setupBaseTimers()
{
    timer_ = new QTimer(this);
    // D-16 (2026-12-17): an 83 ms frame clock needs no multimedia resolution.
    // PreciseTimer maps to timeSetEvent(..., 1, ...) on Win32 -- a 1 ms system timer
    // held for the whole process life for an animation whose frames are 80 ms apart.
    // Coarse is +/-5 % (+/-4 ms), invisible at this rate. The 16 ms fling/walk clocks
    // keep Precise, which is where resolution actually shows.
    timer_->setTimerType(Qt::CoarseTimer);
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
}

// Must run before the first event can reach the classifier: this arms the gesture clock zero and the attention decay.
void Pet::setupGestureAttention()
{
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
}

// Sheet cache seed, decode pool and behaviour pools; affinity is restored here so the first draw already sees the right lean.
void Pet::seedDecodePipeline()
{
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
    // The proactive-speech clock (2026-12-15): one evaluation a few minutes in
    // (the greeting wants to happen soon, not on the launch tick itself), then
    // every 25 minutes. The confidence gate does the restraint; this timer only
    // offers the moments.
    lastProactiveSecs_ = -1;
    lastUserInteractionSecs_ = -1;
    QTimer::singleShot(3 * 60 * 1000, this, [this] { maybeProactive(); });
    proactiveTimer_ = new QTimer(this);
    proactiveTimer_->setInterval(25 * 60 * 1000);
    connect(proactiveTimer_, &QTimer::timeout, this, [this] { maybeProactive(); });
    proactiveTimer_->start();
    // The drag reaction is the one override a person is actually waiting on, so
    // it is decoded in the background while the pet is still settling in.
    prefetch(dragFile_);
}

// The self re-arming idle countdown and the walk stride and pending-watchdog timers.
void Pet::setupIdleWalkTimers()
{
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

    // The pet does not walk on her own any more (2026-12-12 user decision): the
    // autonomous walk countdown is gone, and the only walk entry is the model-called
    // {{walk}} tool through walkToolRequested(). The stride clock below and the rest
    // of the trip machinery serve that path.
    // The stride clock, stopped again by stopWalk(). It is repeating and it is not
    // timer_: the animation may run at 12 fps while the walk still integrates at ~60 Hz,
    // which is what keeps a fast trip smooth instead of lurching once per frame.
    walkMoveTimer_ = new QTimer(this);
    walkMoveTimer_->setTimerType(Qt::PreciseTimer);
    connect(walkMoveTimer_, &QTimer::timeout, this, &Pet::onWalkTick);

    // The pending gait's watchdog. The old autonomous countdown used to police the
    // decode window; with it gone, this single-shot timer closes a trip whose gait
    // never lands -- stopWalk() reports the leg through the tool loop and clears
    // the pending file, so isWalkBusy() cannot wedge permanently.
    walkPendingTimer_ = new QTimer(this);
    walkPendingTimer_->setSingleShot(true);
    connect(walkPendingTimer_, &QTimer::timeout, this, [this] {
        if (walkPendingFile_.isEmpty()) {
            return;
        }
        qWarning().noquote() << QStringLiteral("行走动作未在 %1 ms 内就位，取消本次行程：%2")
                                    .arg(kWalkPendingTimeoutMs).arg(walkPendingFile_);
        stopWalk();
        abandonQueuedWalks(
            QStringLiteral("walk 未执行：步态解码超时，计划中的这段行程取消。"));
    });
}

// The conversation is created here; its two surfaces (the chat page and the bubble) stay lazy. The display, position and walk tool signals are wired once.
void Pet::setupConversation()
{
    // The conversation exists from the first moment. Both of its surfaces -- the
    // 会话 page inside the main window and the speech bubble over the head -- are
    // created lazily, so whichever opens first has to find the same turns.
    conversation_ = new PetConversation(this);
    // The display tool (docs/ai-girls-design.md §13.2-D, user decision 2026-12-10): the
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
            QScreen* screen = activeScreen();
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
    // The proactive clock's "user was around" marker (2026-12-15): a real
    // message resets the longing factor of the confidence gate.
    connect(conversation_, &PetConversation::userTurn, this, [this] {
        lastUserInteractionSecs_ = QDateTime::currentSecsSinceEpoch();
        // D-5 (2026-12-16): a typed message opens a new topic exactly like a
        // spoken one, so her voice yields here too -- without this the new reply
        // waited behind lines read for the PREVIOUS topic. The voice path already
        // clears in sendRecorded/asrFinished; clearing again is idempotent.
        bargeInVoice();
    });
    // The speech stage (2026-12-18 survey, P0): she thinks while the model
    // works and talks while the words arrive. The text-settled edge is
    // connected in setupVoice() AFTER speakReply, so it sees whether the
    // voice just took over the reply.
    connect(conversation_, &PetConversation::replyStarted, this, &Pet::onReplyStageStarted);
    connect(conversation_, &PetConversation::replyDelta, this, &Pet::onReplyStageDelta);
    connect(conversation_, &PetConversation::replySettled, this, &Pet::onReplyStageSettled);
}

void Pet::bargeInVoice()
{
    // stop() emits nothing, so the "朗读中…" line cannot ride on finished() -- the
    // clear is explicit here, once, for every path that silences her.
    player_->stop();
    voiceClient_->abort();
    awaitingTts_ = false;
    speakQueue_.clear();
    conversation_->postStatus(QString());
    updateSpeaking();  // the silence is an edge too: the bubble and the talk pose both release
}

// One recorder, one player, one endpoint client, plus the settled-reply-to-speech wiring.
void Pet::setupVoice()
{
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
        // B-3: the user may have typed a message while the recognition was in
        // flight -- when the result arrives, send() would silently return on a
        // busy conversation and the spoken words would be lost with no bubble
        // and no trace. Hand the text back through the status line instead of
        // dropping it; the user can say it again once she has finished.
        if (conversation_->isBusy()) {
            if (chatBubble_) {
                chatBubble_->showStatus(tr("她还在回话，这句没送到：") + text);
            }
            return;
        }
        // The user opened a new topic: her voice yields, exactly like the
        // microphone barge-in above. Without this she keeps reading lines from
        // the PREVIOUS conversation long after the new message went out.
        bargeInVoice();
        // The mic lives on the bubble, so a rejection of a spoken line returns there.
        conversation_->send(text, PetConversation::Surface::Bubble);
    });
    connect(voiceClient_, &VoiceClient::asrFailed, this, [this](const QString& reason) {
        awaitingAsr_ = false;
        if (chatBubble_) {
            chatBubble_->showStatus(tr("识别失败：%1").arg(reason));
        }
    });
    connect(voiceClient_, &VoiceClient::ttsFinished, this, [this](const QByteArray& pcm) {
        awaitingTts_ = false;
        if (!player_->play(pcm)) {
            // D-8 (2026-12-16): a failed playback is fail-closed. Pumping here
            // would synthesise the remaining segments one by one into a device
            // that cannot play any of them -- money spent on audio nobody hears.
            speakQueue_.clear();
            // D-23: through the conversation's status channel, so the 会话 page sees
            // it too when the bubble is hidden (the old showStatus was silent there).
            conversation_->postStatus(tr("播放失败：没有可用的扬声器"));
            updateSpeaking();  // nothing will ever play: release the held bubble and pose now
            return;
        }
        updateSpeaking();  // the player is busy: the bubble holds from this edge
        // D-5 (2026-12-16): the next segment is synthesised when the queue runs
        // dry (AudioPlayer::finished below), not when the PREVIOUS synthesis
        // returned -- synthesising ahead of playback filled the clip queue and
        // the "drop oldest" caps threw paid-for audio away.
    });
    connect(voiceClient_, &VoiceClient::ttsFailed, this, [this](const QString& reason) {
        awaitingTts_ = false;
        conversation_->postStatus(tr("语音合成失败：%1").arg(reason));  // D-23
        pumpSpeakQueue();
        updateSpeaking();
    });
    connect(conversation_, &PetConversation::replyTextSettled, this, &Pet::speakReply);
    // The stage reads the voice's decision: connected after speakReply, so by
    // the time it runs the synthesis this reply just started is already counted
    // in isSpeaking() -- a talk pose held by the voice outlives the turn.
    connect(conversation_, &PetConversation::replyTextSettled, this, &Pet::onReplyStageTextSettled);
    // D-5 (2026-12-16): pump on playback end. stop() emits nothing (barge-in has
    // already cleared the queue), so this can never resurrect a dropped line.
    connect(player_, &AudioPlayer::finished, this, [this] {
        pumpSpeakQueue();
        // D-24: "朗读中…" leaves when the queue really ran dry -- pump FIRST, so a
        // next segment re-raises the line instead of being wiped right after.
        if (!awaitingTts_ && speakQueue_.isEmpty()) {
            conversation_->postStatus(QString());
        }
        updateSpeaking();  // after the status line: the held bubble gets its post-speech hold last
    });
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
    // Click-through is re-persisted as it stands: saveState() never decides this, only the
    // toggle does (§13.1 lists the switch among the settings autonomous behaviour may not
    // touch).
    // D-12 (2026-12-17): one logical write, one sync. Four setters meant four full-file
    // rewrites per drag end, per wheel notch, per toggle.
    appConfig::saveWindowState(pos(), displayScale_, topmost_, clickThrough_.isRequested());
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
            saveState();  // the recall moved her: persist it (saveState runs on every change)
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
            // Standby draws only standby-kind sheets (2026-12-12 user decision): the
            // mood groups (play-petting-cat / emotion-*) are NOT collected any more,
            // so the idle beat can never put them on stage.
            idlePool_.append(action.file);
        } else if (const WalkProfile* profile = walkProfileFor(action.file)) {
            // The walk pool is the table's Translate rows -- nothing else may move the
            // window (docs/ai-girls-design.md:131). An unannotated sheet is InPlace by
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
    // Attention pushes the idle beat back. It used to restart the autonomous walk
    // countdown as well; the pet no longer walks on her own (2026-12-12 user
    // decision), and a model-called trip is dispatched and reported through the tool
    // loop, so there is no rhythm left to re-arm beyond the idle beat.
    restartIdleCountdown();
    // The proactive clock's "user was around" marker (2026-12-15): any attention
    // event means life is still going on, and the longing factor of the
    // confidence gate counts from the last one.
    lastUserInteractionSecs_ = QDateTime::currentSecsSinceEpoch();
}

// 主动搭话(2026-12-15,置信度门 + 定时问候,insoulforge 思想的规则版):全本地。
// 每个打扰豁免都是刻意的:暂停 = 安静;真实对话在途 = 她的话不打断交流;气泡
// 或菜单开着 = 用户正在互动;剩下的交给 confidence() 的冷却/时段/想念/好感
// 四因子与深夜硬顶。达标才开口:先开回复态气泡(隐藏的气泡对回复装聋,是
// 「空转不发声」纪律;主动开口是显式的例外),再说出去。
void Pet::maybeProactive()
{
    if (rest_schedule::blocksProactive(sleepState_)) {
        return;  // 睡着 = 不开口（哄睡是完全安静，2026-12-18）
    }
    if (!playing_) {
        return;  // 暂停 = 安静
    }
    if (conversation_->isBusy()) {
        return;  // 真实回复在途,她自己的话不插队
    }
    if (chatBubble_ && chatBubble_->isVisible()) {
        return;  // 气泡开着 = 正在交流
    }
    if (headMenu_ && headMenu_->isVisible()) {
        return;  // 菜单开着 = 正在操作
    }

    proactive::Context context;
    context.hourOfDay = QTime::currentTime().hour();
    context.affinity = affinity_.score;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    // 从未互动(全新安装后的第一晚)按"很久没见"算——想念是真的,不是异常值。
    context.secsSinceLastInteraction = lastUserInteractionSecs_ < 0
        ? qint64(30) * 24 * 60 * 60
        : now - lastUserInteractionSecs_;
    context.secsSinceLastProactive = lastProactiveSecs_ < 0 ? -1 : now - lastProactiveSecs_;
    // 跟进因子(2026-12-15):账本里有没问过的事 = 想开口的诚实理由之一,
    // 置信度门里的"想念"因子会为它加分(仍受深夜硬顶约束)。
    context.pendingFollowUp = conversation_->hasPendingFollowUp();
    // 初见(2026-12-18 调研 P0):从未互动过的新用户听到的是自我介绍,
    // 不是「我好想你」;打过一次招呼后按「想念」走,不当久别重逢。
    context.everInteracted = lastUserInteractionSecs_ >= 0;
    context.introduced = introduced_;

    if (proactive::confidence(context) < proactive::kConfidenceThreshold) {
        return;
    }
    // 跟进优先(2026-12-15):有没问过的事,闲聊语料让位——她记得你的约定,
    // 用模板把那件具体的事自然地问出口。takeFollowUp 即消费(标记完成并落盘)。
    QString line;
    const QString followUp = conversation_->takeFollowUp();
    if (!followUp.isEmpty()) {
        line = followUpLineFor(followUp);
    } else {
        line = proactiveLineFor(proactive::categoryFor(context));
    }
    if (line.isEmpty()) {
        return;
    }
    speakProactiveLine(line);
}

// 她自己开口的唯一路径(定时问候与久别重逢共用):记下"最后一句"的时间(冷却从
// 这里算)、初见已打过招呼、打开回复态气泡、走标准信号链;pending 标记让舞台
// 机器直接进说话态,说话姿态随气泡收起而结束。
void Pet::speakProactiveLine(const QString& line)
{
    lastProactiveSecs_ = QDateTime::currentSecsSinceEpoch();
    introduced_ = true;
    // 这一句是主动搭话:replyStarted 是 sayProactive 同步发出的,舞台机器据这个
    // 标记直接进说话态。sayProactive 在忙时会丢弃这一句,标记随之清掉,不留痕。
    proactiveLinePending_ = true;
    ensureChatBubble()->openForProactive();
    conversation_->sayProactive(line);
    proactiveLinePending_ = false;
}

// 久别重逢即时问候(2026-12-18 调研 P1-9):离开足够久之后的第一次触摸,当场说
// 一句想念/重逢。由用户动作触发,没有打断风险,所以不走置信度门;但暂停/睡着
// (叫醒的点击是闹钟)/回复在途/菜单或气泡开着时仍然安静。规则本体是纯函数
// proactive::returnGreeting(Miss/Reunion 才问候,自己刚说过话的静默窗内不重复)。
bool Pet::returnGreetingFor(proactive::Category* out) const
{
    if (!playing_ || isAsleep() || conversation_->isBusy()) {
        return false;
    }
    if ((headMenu_ && headMenu_->isVisible()) || (chatBubble_ && chatBubble_->isVisible())) {
        return false;  // 正在操作菜单,或她正在和你说话
    }
    proactive::Context context;
    context.hourOfDay = QTime::currentTime().hour();
    context.affinity = affinity_.score;
    context.everInteracted = lastUserInteractionSecs_ >= 0;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    context.secsSinceLastInteraction = context.everInteracted ? now - lastUserInteractionSecs_ : 0;
    context.secsSinceLastProactive = lastProactiveSecs_ < 0 ? -1 : now - lastProactiveSecs_;
    return proactive::returnGreeting(context, out);
}

QString Pet::proactiveLineFor(proactive::Category category) const
{
    switch (category) {
        case proactive::Category::Morning:
            return pickProactiveLine(kMorningLines);
        case proactive::Category::Afternoon:
            return pickProactiveLine(kAfternoonLines);
        case proactive::Category::Evening:
            return pickProactiveLine(kEveningLines);
        case proactive::Category::Night:
            return pickProactiveLine(kNightLines);
        case proactive::Category::Miss:
            return pickProactiveLine(kMissLines);
        case proactive::Category::Reunion:
            return pickProactiveLine(kReunionLines);
        case proactive::Category::FirstMeet:
            return pickProactiveLine(kFirstMeetLines);
    }
    return QString();
}

QString Pet::followUpLineFor(const QString& what) const
{
    const int index =
        proactive::pickIndex(kFollowUpTemplateCount, QDateTime::currentMSecsSinceEpoch());
    return index < 0 ? QString() : QString::fromUtf8(kFollowUpTemplates[index]).arg(what);
}

// ---- 舞台:她说话时的身体(2026-12-18 调研 P0,behaviour/SpeechStage.h)------------
//
// 思考冒泡循环在模型工作时上台,首个增量到达换成随机一条碎碎念循环;回复
// 定稿后,若她的声音还在念(且气泡露着她的字)、或这是随气泡停留的主动搭话,
// 说话姿态留到声音结束/气泡收起,否则立刻交还舞台。舞台只以循环覆盖(与
// 睡姿同一机制)的形式借用,只有这台机器结束它;睡着、手里有人(拖拽/抛掷)、
// 暂停时都不接管。四段素材都是 10 秒整段,冷解码约 1.4 s——首 token 比解码
// 快时思考段自然被说话段顶掉,它恰好在模型慢时才有戏。
namespace {
// 主动搭话的说话姿态随气泡收起而结束;气泡最长停 6 s,再给一句朗读留余量。
// 兜底时钟:气泡的 Hide 事件才是正常出口,这条只在它因故没来时收尾。
constexpr int kProactiveTalkMaxMs = 12000;
} // namespace

void Pet::onReplyStageStarted()
{
    speech_stage::Gate gate;
    gate.asleep = isAsleep();
    gate.handsOn = dragging_ || flinging_;
    gate.paused = !playing_;
    speechIsProactive_ = proactiveLinePending_;
    applySpeechStage(speech_stage::onReplyStarted(speechStage_, gate, speechIsProactive_));
}

void Pet::onReplyStageDelta()
{
    applySpeechStage(speech_stage::onFirstDelta(speechStage_));
}

void Pet::onReplyStageTextSettled()
{
    // 她的声音接手了这条回复、且气泡露着她的字时,说话姿态留给声音;否则此刻
    // 交还——必须早于工具派发,派发的 display 走它自己的覆盖,不能被这里切掉。
    const bool voiceOnStage = isSpeaking() && chatBubble_ && chatBubble_->isVisible();
    applySpeechStage(speech_stage::onReplyTextSettled(speechStage_, voiceOnStage, speechIsProactive_));
}

void Pet::onReplyStageSettled()
{
    // A Think that never became a word (a failure before any delta) is released here;
    // a held Talk keeps its keeper.
    const bool voiceOnStage = isSpeaking() && chatBubble_ && chatBubble_->isVisible();
    applySpeechStage(speech_stage::onReplySettled(speechStage_, speechIsProactive_ || voiceOnStage));
}

void Pet::onSpeechStageEnded()
{
    applySpeechStage(speech_stage::onSpeechEnded(speechStage_, speechIsProactive_));
}

void Pet::applySpeechStage(speech_stage::Stage next)
{
    if (next == speechStage_) {
        return;
    }
    speechStage_ = next;
    if (next == speech_stage::Stage::None) {
        const bool ours = ownsSpeechStage();
        speechIsProactive_ = false;
        if (ours) {
            endOverride();  // only when the speech sheets really hold the stage
        }
        return;
    }
    const bool think = next == speech_stage::Stage::Think;
    const QString file = think
        ? QString::fromLatin1(speech_stage::kThinkSheet)
        : QString::fromLatin1(speech_stage::talkSheetAt(
              speech_stage::pickTalkIndex(QDateTime::currentMSecsSinceEpoch())));
    qInfo().noquote() << QStringLiteral("舞台：%1（%2 循环上台）")
                             .arg(think ? QStringLiteral("思考中") : QStringLiteral("说话中"), file);
    playOverride(file, /*loopUntilStopped=*/true, override_policy::OverridePolicy::ambient());
    if (!think && speechIsProactive_) {
        QTimer::singleShot(kProactiveTalkMaxMs, this, [this] { endTalkForBubble(); });
    }
}

bool Pet::ownsSpeechStage() const
{
    const QString wanted = (wantedMode_ == Wanted::OverrideOnce || wantedMode_ == Wanted::OverrideLoop)
        ? wantedFile_
        : QString();
    return speech_stage::ownsStage(overrideFile_, wanted);
}

void Pet::endTalkForBubble()
{
    if (speechStage_ == speech_stage::Stage::Talk && speechIsProactive_) {
        applySpeechStage(speech_stage::Stage::None);
    }
}

void Pet::updateSpeaking()
{
    const bool next = awaitingTts_ || !speakQueue_.isEmpty() || (player_ && player_->isPlaying());
    if (speaking_ == next) {
        return;
    }
    speaking_ = next;
    emit speakingChanged(next);
    if (!next) {
        onSpeechStageEnded();  // the voice let go: a talk pose it kept is released
    }
}

void Pet::restartIdleCountdown()
{
    if (!idleTimer_) {
        return;
    }
    const int span = kIdleDelayMaxMs - kIdleDelayMinMs;
    const int delay = kIdleDelayMinMs + int(QRandomGenerator::global()->bounded(span + 1));
    // The beat stretches at night (2026-12-18, behaviour/RestSchedule.h):
    // fewer beats, not louder ones -- the wind-down hour runs at 150 %, deep
    // night at 200 %, daytime untouched.
    idleTimer_->start(rest_schedule::scaleIdleDelayMs(delay, QTime::currentTime().hour()));
}

bool Pet::beginTrip(const QString& gait, const WalkProfile& profile, int stepX,
                    int stepY, int nominalPx, const QRect& bounds)
{
    // The room is measured from where she stands, so a call that names more
    // pixels than the desktop has simply ends at the edge -- the clamp every
    // trip entry applies. A wedge (less than one step of room) is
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
        // Arm the watchdog: from here the only exits are a successful landing
        // (applySheet arms the trip and stops the clock), a decode failure
        // (onSheetDecoded closes through stopWalk()), or this window expiring.
        walkPendingTimer_->start(kWalkPendingTimeoutMs);
        // Looping for the stroll and the run: an override that hands the stage back after one
        // round would end a trip that outlives that round -- endOverride() stops the walk, so
        // the model's distance would silently truncate at ~one cycle (~3100 px for a run).
        // With the loop the stride gate's own cycle seam (settle + wind-up, 32 frames) turns
        // a longer trip into run-pause-run, the exact pattern the crab's long-trip trace
        // verified.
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
    const QRect bounds = visibleBounds();
    if (!bounds.isValid()) {
        return false;
    }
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
    // idle beat must not land on top of it.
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

void Pet::abandonQueuedWalks(const QString& reason)
{
    // Every leg still in the queue is dead, and each one owes the loop a report --
    // the reason names who killed them: a grab, a pause, a stage takeover by
    // another performance, a watchdog timeout.
    for (int i = 0; i < walkQueue_.size(); ++i) {
        conversation_->appendSystemNote(reason, true);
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
    // The gait is on stage: the pending watchdog's window is closed by the landing
    // itself, so its clock has nothing left to guard.
    if (walkPendingTimer_) {
        walkPendingTimer_->stop();
    }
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
        // An aborted turn (the stop button) cleared busy_ while this trip was
        // still in flight; the trip then ends after the abort, and the note would
        // land in a turn nobody asked for. The position was still saved above --
        // only the report is dropped. (Residual: a note may still reach a NEW
        // turn if the user stops her and sends a fresh message before the trip
        // ends; that path needs an abort signal into Pet and is recorded as a
        // known gap.)
        if (conversation_->isBusy()) {
            conversation_->appendSystemNote(note, true);
            conversation_->toolFinished();
        }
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
    // The watchdog has nothing left to guard: the pending file it watched is gone
    // (consumed by a successful arm, or closed by this very call).
    if (walkPendingTimer_) {
        walkPendingTimer_->stop();
    }
    walkFile_.clear();
    mirrored_ = false;
    walkCarry_ = 0.0;
    // Every trip quantity is cleared here as well as set in beginTrip(): a walk cut short by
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
    // No countdown to re-arm: the pet does not walk on her own (2026-12-12 user
    // decision), so a cancelled trip is simply over. The model can call the walk tool
    // again whenever it wants.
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

namespace {

// D-13 (2026-12-17): one runnable per queued decode, tracked by file in
// decodePending_, so QThreadPool::tryTake() can pull a superseded request back
// out of the queue before it costs its ~1.5 s on the single worker. The worker
// gets a copy of the action: ActionLibrary belongs to the GUI thread, and
// SpriteSheet::load() only ever touches QImage/QImageReader, which are
// reentrant. Nothing here may create a QPixmap or paint.
class DecodeRunnable : public QRunnable
{
public:
    using Done = std::function<void(const QString&, const SpriteSheet&, bool, const QString&, qint64)>;

    DecodeRunnable(const PetAction& action, qreal scale, QObject* context, Done done)
        : action_(action), scale_(scale), context_(context), done_(std::move(done))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        QElapsedTimer clock;
        clock.start();
        SpriteSheet sheet;
        QString error;
        const bool ok = sheet.load(action_, scale_, &error);
        const qint64 elapsedMs = clock.elapsed();
        const PetAction action = action_;
        // The context is the pet: a queued call to a destroyed context is dropped
        // by Qt, so a pet that goes away mid-decode never receives this.
        QMetaObject::invokeMethod(context_, [done = done_, action, sheet, ok, error, elapsedMs]() {
            done(action.file, sheet, ok, error, elapsedMs);
        }, Qt::QueuedConnection);
    }

private:
    PetAction action_;
    qreal scale_;
    QObject* context_;
    Done done_;
};

} // namespace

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
    if (!decodePending_.contains(action->file)) {
        startBackgroundDecode(*action);
    }
    // D-13 (2026-12-17): everything queued behind the newest intent is superseded.
    // tryTake() reaches only runnables that have not started; the one already
    // running is left alone and still lands in the cache. Ownership comes back
    // with a successful take, so the runnable is deleted here -- autoDelete no
    // longer applies to a runnable the pool never ran.
    for (auto it = decodePending_.begin(); it != decodePending_.end();) {
        if (it.key() != action->file && decodePool_.tryTake(it.value())) {
            QRunnable* taken = it.value();
            it = decodePending_.erase(it);
            delete taken;
        } else {
            ++it;
        }
    }
}

void Pet::startBackgroundDecode(const PetAction& action)
{
    // D-13 (2026-12-17): tracked in decodePending_ so requestSheet() can tryTake()
    // it back when a newer intent supersedes it. The thread-safety notes moved
    // onto DecodeRunnable.
    decodingFile_ = action.file;
    auto* runnable = new DecodeRunnable(action, decodeScale_, this,
        [this](const QString& file, const SpriteSheet& sheet, bool ok, const QString& error, qint64 elapsedMs) {
            onSheetDecoded(file, sheet, ok, error, elapsedMs);
        });
    decodePending_.insert(action.file, runnable);
    decodePool_.start(runnable);
}

void Pet::onSheetDecoded(const QString& file, const SpriteSheet& sheet, bool ok, const QString& error, qint64 elapsedMs)
{
    decodePending_.remove(file);
    if (decodingFile_ == file) {
        decodingFile_.clear();
    }
    if (!ok) {
        qWarning().noquote() << QStringLiteral("解码精灵图失败：%1（%2）").arg(file, error);
        markDecodeFailure(file);
        if (wantedFile_ == file) {
            // P2-3 (2026-12-17): the actions page checks the radio on click and only
            // confirms through baseActionChanged once the sheet is on stage. A base
            // switch that failed to decode must re-announce the base still standing,
            // or the page keeps a check on a sheet that never appeared while the tray
            // still shows the real one.
            const bool wasBase = wantedMode_ == Wanted::Base;
            wantedFile_.clear();
            wantedMode_ = Wanted::None;
            if (wasBase) {
                emit baseActionChanged(baseFile_);
            }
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
        // The gait decoded, but a later request (a display round, a gesture
        // reaction) owns the wanted slot now -- this leg never arms. Close it
        // properly instead of silently dropping it: stopWalk() reports the leg
        // through the tool loop and clears the pending file, and the legs queued
        // behind it are voided with their own reports. Without this the report
        // was fabricated later by an unrelated endOverride(), or never sent at
        // all -- pendingTools_ would not drain and the tool loop stalled.
        if (file == walkPendingFile_) {
            stopWalk();
            abandonQueuedWalks(
                QStringLiteral("walk 未执行：行程被其它表演抢占，计划中的这段行程取消。"));
        }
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
    // ONLY place that clears the slot is endOverride() (it gets served). There is
    // deliberately no expiry on this slot, unlike the idle-beat slot's TTL of two beats:
    // a parked reaction is the USER's and must be played back, however long it waits.
    // Clearing it on every grab would silently drop a tap the user already gave.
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
        // The gait is on screen now, so this is where the trip arms. A cold decode
        // takes over a second, and translating during it would slide the previous
        // sheet with its feet planted.
        if (sheet.action().file == walkPendingFile_) {
            const WalkProfile* profile = walkProfileFor(walkPendingFile_);
            walkPendingFile_.clear();
            if (profile) {
                armWalk(*profile, sheet.action().file);
            }
        } else {
            // Something else took the stage before the gait landed (an idle bit, or
            // the user picking an action). The leg must still be reported instead of
            // silently dropped: stopWalk() sends the tool-loop note and clears the
            // pending file, and the legs queued behind it are voided with their own
            // reports -- otherwise pendingTools_ never drains and the loop stalls.
            stopWalk();
            abandonQueuedWalks(
                QStringLiteral("walk 未执行：行程被其它表演抢占，计划中的这段行程取消。"));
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
    // A sleeping pet hands back to the SLEEP pose instead of the base (2026-
    // 12-18): a grab, a throw or a cut ambient bit must not wake her visually
    // while the state stays asleep. The pose enters the cache the first time
    // it is decoded and -- with the idle beats stopped -- nothing else evicts
    // it, so the hand-back stays synchronous in practice; a cold decode just
    // leaves the current sheet looping until the pose arrives.
    requestSheet(isAsleep() ? QString::fromLatin1(rest_schedule::kSleepSheet) : baseFile_,
                 Wanted::HandBack);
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
        tray_->setToolTip(QStringLiteral("ai-girls · %1").arg(sheet.action().id));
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

QScreen* Pet::activeScreen() const
{
    // The one copy of the screen fallback that used to be hand-rolled at every
    // geometry site: the screen under the sprite's centre, else the primary one.
    if (QScreen* screen = QGuiApplication::screenAt(frameGeometry().center())) {
        return screen;
    }
    return QGuiApplication::primaryScreen();
}

QRect Pet::visibleBounds() const
{
    // Work-area bounds measured against the character's visible box, not the
    // window rect (a 16:9 frame is mostly transparent padding). Invalid when no
    // screen resolves -- call sites branch on isValid().
    const QScreen* screen = activeScreen();
    if (!screen) {
        return QRect();
    }
    return visibleOriginBounds(screen->availableGeometry(), visibleSpriteRect());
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
    // A popup opened mid-trip (the reply bubble, the head buttons, the tray menu)
    // pauses the integration instead of ending the trip: the tail must not be
    // dragged across the screen while the user reads. Refreshing the baseline
    // here freezes the clock for the popup's duration, so the budget is spent
    // only while she walks -- closing the popup resumes the same trip without a
    // clamped burst.
    if ((menu_ && menu_->isVisible()) || (headMenu_ && headMenu_->isVisible())
        || (chatBubble_ && chatBubble_->isVisible())) {
        walkLastMs_ = walkClock_.elapsed();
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
    const QRect bounds = visibleBounds();
    if (bounds.isValid()) {
        // Same clamp the fling bounce and the tray recall use: the character's visible box,
        // not the window rect. Only the MOVING axis is clamped -- the bounds derive from the
        // gait's own sprite rect, and a trip that just switched sheets would otherwise snap
        // the stationary axis by the few pixels the two sheets' opaque boxes differ (measured
        // 3 px between the crab and the run, 2026-12-12: a pure vertical run drifted +3 in x).
        // The stationary coordinate is the user's/window's, not this trip's business.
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
        // The parked trip is void for the same reason: the user took over, and a
        // journey planned while the bubble was up must not fire after the pause.
        if (hasParkedWalk_) {
            hasParkedWalk_ = false;
            conversation_->appendSystemNote(
                QStringLiteral("walk 未执行：用户接管了她（被抓起或暂停），停靠的这段行程取消。"), true);
            conversation_->toolFinished();
        }
    }
    playing_ = playing;
    if (playing_ && sheet_.frameCount() > 1) {
        timer_->start();
    } else {
        timer_->stop();
    }
    // noteUserAttention() re-arms the idle beat for this fresh stretch of
    // attention; pausing had already ended any trip through
    // endOverride() -> stopWalk() on the way in.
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
        // The parked trip is void too: she was grabbed while her reply bubble was
        // up, so the journey parked behind that bubble is cancelled with its own
        // report instead of firing when the bubble next hides.
        if (hasParkedWalk_) {
            hasParkedWalk_ = false;
            conversation_->appendSystemNote(
                QStringLiteral("walk 未执行：用户接管了她（被抓起或暂停），停靠的这段行程取消。"), true);
            conversation_->toolFinished();
        }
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
        // 久别重逢(2026-12-18 调研 P1-9):这次松手要不要以一句问候作答。必须在下面的
        // 尾部之前量好——尾部的 noteUserAttention() 会把这次触摸记成"最近一次互动",
        // 离开时长就归零了。问候在尾部与舞台交还之后才说出口。
        bool greetAfterRelease = false;
        proactive::Category greetWith = proactive::Category::Reunion;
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
            // Long-pressing a sleeping pet wakes her: a still hand is "pick me up",
            // not a request for the bounce.
            if (isAsleep()) {
                qInfo().noquote() << QStringLiteral("手势：长按（睡着 → 叫醒）");
                applySleepState(false);
                reactionFile = QString::fromLatin1(rest_schedule::kWakeSheet);
                break;
            }
            // A still hand held past 500 ms means "pick me up". It is never speed measured --
            // that would fling the pet the user was just holding -- and it is rewarded with a
            // bounce instead of a silent hand-back (§4.1).
            qInfo().noquote() << QStringLiteral("手势：长按");
            noteAffinity(affinity::Event::HoldRelease);
            reactionFile = QString::fromLatin1(kGestureHoldSheet);
            break;
        case gesture::Gesture::Tap:
            // A tap on a sleeping pet is the alarm clock, not attention: it
            // wakes her (the startled round plays via the shared tail below)
            // and touches neither the ledger nor the long-term score
            // (2026-12-18, behaviour/RestSchedule.h).
            if (isAsleep()) {
                qInfo().noquote() << QStringLiteral("手势：轻点（睡着 → 叫醒）");
                applySleepState(false);
                reactionFile = QString::fromLatin1(rest_schedule::kWakeSheet);
                break;
            }
            // 久别重逢(P1-9):量在账本与尾部之前——这次触摸之后"离开时长"就没了。
            greetAfterRelease = returnGreetingFor(&greetWith);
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
            // Upper tiers carry the §4.2 cooldown (attention::tierCooldownActive,
            // behaviour/AttentionRules.h): inside the 20 s window after a tier sheet
            // has played, the tap falls back to the plain wave -- the ledger keeps
            // counting and decaying, only the theatrical repeat is suppressed.
            // gestureClock_ is the only clock the gesture paths feed.
            reactionFile = tapReactionFor(attentionDebt_, waveOnStage);
            if (attentionDebt_ >= affinity::kImpatientDebt) {
                const qint64 nowMs = gestureClock_.isValid() ? gestureClock_.elapsed() : qint64(0);
                if (attention::tierCooldownActive(nowMs, lastTierReactionMs_)) {
                    reactionFile = QString::fromLatin1(waveOnStage ? kGestureTapAltSheet : kGestureTapSheet);
                } else {
                    lastTierReactionMs_ = nowMs;
                }
            }
            if (greetAfterRelease) {
                // The greeting IS the reaction: her talking posture takes the stage
                // with the line, so the wave is not served only to be replaced.
                reactionFile.clear();
            }
            break;
        case gesture::Gesture::DoubleTap:
            // A sleeping pet wakes to a double tap too; the ledger and the ticklish
            // reaction both stay out of it.
            if (isAsleep()) {
                qInfo().noquote() << QStringLiteral("手势：双击（睡着 → 叫醒）");
                applySleepState(false);
                reactionFile = QString::fromLatin1(rest_schedule::kWakeSheet);
                break;
            }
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
        if (greetAfterRelease) {
            // 久别重逢(P1-9):舞台已交还、这次触摸已记为最近互动,现在说出口。
            const QString line = proactiveLineFor(greetWith);
            if (!line.isEmpty()) {
                qInfo().noquote() << QStringLiteral("久别重逢：轻点得到一句问候（%1）")
                                         .arg(greetWith == proactive::Category::Reunion
                                                  ? QStringLiteral("重逢")
                                                  : QStringLiteral("想念"));
                speakProactiveLine(line);
            }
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
    emit affinityChanged();
    qInfo().noquote() << QStringLiteral("好感度开关改为%1（分数 %2）")
                             .arg(affinity_.enabled ? QStringLiteral("开") : QStringLiteral("关"))
                             .arg(affinity_.score);
}

void Pet::setAffinityEnabled(bool enabled)
{
    // Persist the preference first, then apply: syncAffinitySwitch() re-reads the key
    // on every entry (appConfig has no cache), so the write has to land before it runs,
    // or it would read the old value back and treat the call as a no-op. The score is
    // never touched here -- withEnabled() freezes or resumes it, nothing more.
    appConfig::setAffinityEnabled(enabled);
    syncAffinitySwitch();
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
        emit affinityChanged();
    }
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
        emit affinityChanged();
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

// ---- 作息（2026-12-18, behaviour/RestSchedule.h） --------------------------------
//
// The state flip and the stage work are separate on purpose. applySleepState()
// is the idempotent flip (log, countdown re-arm, menu refresh, signal); the
// stage work differs by caller:
//   * the tray menu goes through setAsleep(): a tuck-in ends whatever borrowed
//     the stage and loops the sleep pose; a wake hands the stage back and
//     plays the startled round;
//   * a tap on a sleeping pet goes through mouseReleaseEvent's shared tail
//     (endOverride() then serveGestureFile()) -- the SAME order every gesture
//     reaction uses -- so the wake reaction can never be cancelled by a
//     double hand-back (the self-cancellation bug the §4.2 fix removed);
//   * an explicit action pick (switchAction) wakes her first, then takes the
//     pick: an order to do something is not a lullaby.
// No affinity and no attention-debt entry on any of these paths: a tap that
// only wakes her is the alarm clock, not attention.
bool Pet::applySleepState(bool asleep)
{
    const rest_schedule::SleepState next =
        asleep ? rest_schedule::fallAsleep(sleepState_) : rest_schedule::wakeUp(sleepState_);
    if (next == sleepState_) {
        return false;  // idempotent: a double tuck-in / wake-after-the-wake is a no-op
    }
    sleepState_ = next;
    if (asleep) {
        qInfo().noquote() << QStringLiteral("哄睡：睡下，%1 循环上台")
                                 .arg(QString::fromLatin1(rest_schedule::kSleepSheet));
    } else {
        qInfo().noquote() << QStringLiteral("醒来：交还舞台后补播 %1")
                                 .arg(QString::fromLatin1(rest_schedule::kWakeSheet));
    }
    restartIdleCountdown();
    refreshChecks();
    emit asleepChanged(isAsleep());
    return true;
}

void Pet::setAsleep(bool asleep)
{
    if (!applySleepState(asleep)) {
        return;
    }
    if (asleep) {
        endOverride();  // whatever borrowed the stage hands it back before she lies down
        playOverride(QString::fromLatin1(rest_schedule::kSleepSheet), /*loopUntilStopped=*/true,
                     override_policy::OverridePolicy::ambient());
    } else {
        endOverride();  // ends the sleep loop; the base takes the stage back
        serveGestureFile(QString::fromLatin1(rest_schedule::kWakeSheet));
    }
}

void Pet::scheduleIdleBeat()
{
    // D-4 (2026-12-16): a hidden window keeps its schedule running -- draws,
    // webp decodes and the "自主行为" line all happen for a window nobody can
    // see. Hidden is quiet like paused (same re-arm: the countdown keeps
    // running, the beat itself is dropped), and deliberately unlike a parked
    // sprite off-screen -- that is a resting spot that stays alive. The gate is
    // visibility, not position: an off-screen pet still breathes.
    if (!isVisible()) {
        restartIdleCountdown();
        return;
    }
    // Asleep is TOTAL quiet (2026-12-18, behaviour/RestSchedule.h): the beat
    // is not parked for later -- a sleeping pet owes no performances, and the
    // sleep pose is already looping on stage.
    if (rest_schedule::blocksIdleBeat(sleepState_)) {
        restartIdleCountdown();
        return;
    }
    // Shared busy truth plus this beat's extras: a gait still decoding keeps
    // overrideFile_ empty, and an idle bit landing in that window would steal the
    // stage, so the trip never arms (Pet.h, isBehaviourBusy()). wantedMode_ covers
    // the same window for EVERY pending decode -- a display round or a gesture
    // reaction decoding for ~1.4 s used to be stolen by an idle bit the same way
    // (2026-12-12 defect review, F6).
    const bool busy = isBehaviourBusy() || !walkPendingFile_.isEmpty()
        || wantedMode_ != Wanted::None;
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
    // The mood groups stay empty since 2026-12-12 (user decision: standby plays
    // standby-kind actions only) -- an empty group contributes zero candidates in
    // buildCandidates(), so the draw is idle sheets plus rest, nothing else.

    // The deep-night lean (2026-12-18, behaviour/RestSchedule.h): the hour
    // tilts the sleepy sheets up and the lively ones down; outside the
    // wind-down tiltByNight is the identity, so daytime draws exactly as
    // before.
    const std::vector<idle_schedule::Candidate> candidates = rest_schedule::tiltByNight(
        idle_schedule::buildCandidates(pool, affinity::orchestratorScore(affinity_)), pool,
        QTime::currentTime().hour());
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
    // 久别重逢(P1-9):一次抚摸就是"我回来了",当场以一句问候作答,害羞/咯咯笑的
    // 常规反应让位——说话姿态会随那句一起上台。这次抚摸同时记为最近互动。
    proactive::Category greetWith = proactive::Category::Reunion;
    if (returnGreetingFor(&greetWith)) {
        qInfo().noquote() << QStringLiteral("手势：摸头（久别重逢，一句问候）");
        noteAffinity(affinity::Event::Pat);
        lastUserInteractionSecs_ = QDateTime::currentSecsSinceEpoch();
        const QString line = proactiveLineFor(greetWith);
        if (!line.isEmpty()) {
            speakProactiveLine(line);
        }
        return;
    }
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

void Pet::closeEvent(QCloseEvent* event)
{
    // Esc is documented as "exit the app" (see main.cpp: quitOnLastWindowClosed is
    // disabled so that closing the AiGirls window cannot kill the pet, which means
    // the promise has to be kept here explicitly). Since 2026-12-18 the exit has a
    // goodbye in front of it (behaviour/Farewell.h): the farewell needs the window
    // on screen, so the close is refused and the quit arrives from the farewell's
    // own clock; every instant path -- busy, hands on, asleep, hidden, already
    // leaving -- still quits right here.
    if (!farewellActive_
        && farewell::shouldPlay(playing_, isVisible(), conversation_ && conversation_->isBusy(),
                                dragging_ || flinging_, isAsleep(), false)) {
        event->ignore();
        requestQuit();  // saves state, waves, quits
        return;
    }
    saveState();
    QWidget::closeEvent(event);
    qApp->quit();
}

void Pet::requestQuit()
{
    if (farewellActive_) {
        qApp->quit();  // a second ask ends the goodbye at once
        return;
    }
    saveState();
    if (!farewell::shouldPlay(playing_, isVisible(), conversation_->isBusy(), dragging_ || flinging_,
                              isAsleep(), false)) {
        qApp->quit();
        return;
    }
    beginFarewell();
}

// 告别(2026-12-18 调研 P0,behaviour/Farewell.h):元气挥手循环上台,先停一下再
// 渐隐,kQuitMs 到点无论动画有没有落地都退出——冷解码、隐藏窗口、合成器不吃
// windowOpacity,都不能把进程留在桌上。气泡不能活得比她久,借出去的舞台先收回,
// 让挥手是台上唯一的东西。
void Pet::beginFarewell()
{
    farewellActive_ = true;
    // 冷表(还没解码过的挥手表)要 ~1.4 s 才上台:停留把这段算进去,否则窗口在
    // 挥手出现前就淡掉了;热表走标称节拍。退出时钟始终独立、有界。
    const farewell::Timing timing =
        farewell::timing(sheetCache_.contains(QString::fromLatin1(farewell::kFarewellSheet)));
    qInfo().noquote() << QStringLiteral("告别：%1 循环上台，%2 ms 后退出")
                             .arg(QString::fromLatin1(farewell::kFarewellSheet))
                             .arg(timing.quitMs);
    if (chatBubble_) {
        chatBubble_->closeBubble();
    }
    speechStage_ = speech_stage::Stage::None;
    speechIsProactive_ = false;
    endOverride();
    playOverride(QString::fromLatin1(farewell::kFarewellSheet), /*loopUntilStopped=*/true,
                 override_policy::OverridePolicy::ambient());
    QTimer::singleShot(timing.holdMs, this, [this] {
        auto* fade = new QPropertyAnimation(this, "windowOpacity", this);
        fade->setDuration(farewell::kFadeMs);
        fade->setStartValue(1.0);
        fade->setEndValue(0.0);
        fade->start(QAbstractAnimation::DeleteWhenStopped);
    });
    QTimer::singleShot(timing.quitMs, this, [this] { qApp->quit(); });
}

QString Pet::positionNoteText() const
{
    QScreen* screen = activeScreen();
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
    const QRect bounds = visibleBounds();
    if (!bounds.isValid()) {
        return QString();
    }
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
            // A proactive line's talk pose belongs to this bubble: it leaves with it.
            endTalkForBubble();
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
    // The tray menu shows manifest action names, which follow the UI language
    // (2026-12-14); a live menu must be rebuilt after the flip. Skipped when no
    // menu exists yet (construction path, CLI probes).
    if (menu_) {
        rebuildMenu();
    }
}
