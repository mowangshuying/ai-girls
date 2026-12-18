#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QIcon>
#include <QPair>
#include <QPoint>
#include <QPointF>
#include <QRunnable>
#include <QThreadPool>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "behaviour/Affinity.h"
#include "behaviour/ClickThrough.h"
#include "behaviour/DecodeBlacklist.h"
#include "behaviour/Farewell.h"
#include "behaviour/IdleSchedule.h"
#include "behaviour/GestureClassifier.h"
#include "behaviour/OverridePolicy.h"
#include "behaviour/Proactive.h"
#include "behaviour/RestSchedule.h"
#include "behaviour/SpeechStage.h"
#include "SpriteSheet.h"

class ActionLibrary;
class FluAction;
class FluPMenu;
class HeadMenu;
class AiGirls;
class PetChatBubble;
class AudioPlayer;
class AudioRecorder;
class VoiceClient;
class PetConversation;
class QTranslator;
class QScreen;
class QTimer;
class QSystemTrayIcon;

// How a sheet moves, decided by looking at it (docs/ai-girls-design.md:131 -- motion is a
// human verdict, never a pixel guess). Only Translate may translate the window:
// InPlace performs on the spot, Pivot turns around its own axis and goes nowhere.
enum class WalkMotion {
    InPlace,
    Translate,
    Pivot,
};

// Which way the character is drawn. Front is symmetric to the camera and must never be
// mirrored (docs/ai-girls-design.md:132); a side-facing sheet is mirrored only when it has to
// travel against its own facing. A three-quarter view counts as the side it is turned
// towards, not as Front -- both shipped walking sheets are annotated Left for that reason,
// so Front is vocabulary for a sheet this pack does not have yet.
enum class WalkFacing {
    None,
    Front,
    Left,
    Right,
};

// One row of the walk semantic table: the single source of truth for who walks, which way
// it faces and how fast. Keyed by the manifest `file` slug. The table itself lives in
// Pet.cpp; the accessors exist so the --gait-metrics report can print the same rows the
// runtime uses instead of a second copy that could drift.
struct WalkProfile {
    const char* file;
    const char* name;              // manifest Chinese name, for the report only
    WalkMotion motion;
    WalkFacing facing;
    // Travel speed as multiples of the displayed sprite width per second; 0 for a sheet
    // that does not translate. Defined this way so it follows displayScale_ by itself.
    qreal widthsPerSecond;
    // The inclusive frame range in which the character actually strides. Outside this window
    // the animation shows a body standing its ground -- a wind-up or a settle -- and the window
    // must not slide across the screen either, however fast the tier says it walks. The pair is
    // a human verdict confirmed by measuring the per-frame body alpha centroid on the shipped
    // sheets: the planted frames drift under ~0.4 px per frame while the stepping ones reach
    // 1.4-3.0 px. It cannot be derived from SpriteSheet::motionWindow(), which reads whole-frame
    // RGB energy and therefore counts move-crab-walk's fan wave as motion (it reports 2-105).
    // The numbers are frame indices of THIS asset pack (manifest frames=120): re-measure them
    // whenever the pack changes, which is why the row is keyed by the file slug.
    int stepFirstFrame;
    int stepLastFrame;
    // How far one trip reaches, as a fraction of the work area width. The pair belongs to
    // the row's speed tier: a stroll crosses the screen, a dash is a short burst. Carrying
    // it per row (instead of picking a group from the speed at the call site) is what keeps
    // a run-tier row from silently inheriting the stroll distance. Since the autonomous
    // walk was removed (2026-12-12) the pair is consumed by the --gait-metrics report
    // only; a model-called trip's budget is the distance the model names.
    qreal tripMinFraction;
    qreal tripMaxFraction;
    // Whether the gait may keep the stage across a round seam while its trip is still open.
    // A looping stride sheet can be held indefinitely -- the stride gate's cycle seam
    // (settle + wind-up) reads as a pause between stretches, so a trip longer than one round
    // becomes run-pause-run instead of being cut. The tool-triggered trips need this: their
    // budgets are the model's, not tuned to fit one cycle like the random draw's.
    bool loops;
};

// The pet: a borderless, transparent, always-on-top sprite window.
//
// The sprite itself stays a plain QWidget so the character is not tied to any
// widget styling. The context menu however is FluentUI's own FluPMenu (with
// FluAction items), which is what pulls FluentUI::Controls into the binary.
class Pet : public QWidget {
    Q_OBJECT
public:
    // displayScale maps one manifest frame (640x360) to on-screen pixels.
    // library may be null; without it the menu offers no action switching.
    // menuMaxRows overrides the per-screen menu row budget (0 = derive from the
    // primary screen); it exists so the pagination self-check can exercise the
    // split paths on a large developer display.
    explicit Pet(const SpriteSheet& sheet, const ActionLibrary* library = nullptr, qreal displayScale = 0.32,
                       qreal decodeScale = 0.5, int menuMaxRows = 0, QWidget* parent = nullptr);
    // Waits for the decode worker, which captures this pointer to report back.
    ~Pet() override;

    // Frame rate and geometry always come from the manifest, never from here.
    void setSheet(const SpriteSheet& sheet);
    void setDisplayScale(qreal displayScale);
    // Current scale and the ladder behind it, read-only for pages: the 角色 page's
    // radio buttons mirror the ladder and the tray submenu builds from it, so the
    // table stays here as the single source of truth.
    qreal displayScale() const { return displayScale_; }
    QVector<qreal> sizeValues() const { return sizeValues_; }
    // The user's click-through preference (the applied state follows the grace
    // window and exception suspensions inside Pet), mirrored by the 角色 page's
    // checkbox via clickThroughChanged().
    bool isClickThroughRequested() const { return clickThrough_.isRequested(); }
    QSize displaySize() const;

    // The walk semantic table, exposed read-only for the --gait-metrics cross-check so the
    // report and the runtime cannot disagree about what was annotated.
    static const WalkProfile* walkProfileTable(int* count);
    // Row for one manifest `file` slug, or null when the sheet is unannotated -- which
    // means InPlace: an unlisted sheet never moves the window.
    static const WalkProfile* walkProfileFor(const QString& file);
    static const char* walkMotionName(WalkMotion motion);
    static const char* walkFacingName(WalkFacing facing);

    // Where the character actually is, in window coordinates: the sheet frame's
    // opaque bounding box mapped through the same fit-and-centre transform
    // paintEvent() uses. Equal to rect() when the sheet carries no bounds, so
    // callers can always use it as a rect. This is what the fling bounce clamps
    // against -- clamping the window rect instead makes the pet reverse ~90 px
    // short of the screen edge, because that much of the frame is transparent.
    QRect visibleSpriteRect() const;

    // The point the speech bubble's tail points at, in global screen coordinates:
    // the head's own midline (see SpriteSheet::headCentreOffset) at the crown's y.
    // The x is not the box centre -- a sheet whose character leans or holds a prop
    // has its body centroid away from her head -- and it flips with `mirrored_`,
    // because a mirrored sheet shows the mirrored head.
    QPoint headAnchorGlobal() const;

    // Renders the FluentUI context menu into a PNG without exec(). Used by the
    // offscreen self-check so QSS loading and glyph rendering are verifiable
    // without a screen capture.
    bool captureMenuTo(const QString& path);

    // Renders the three head shortcut buttons into a PNG without popping them
    // up. Used by --head-menu so the discs and glyphs are verifiable without a
    // screen capture (the shell-independent pattern the menu/tray checks use).
    bool captureHeadMenuTo(const QString& path);

    // Plain-text outline of the built menu (titles + child counts, one line per
    // entry). Used by --menu-tree to prove the small-screen pagination without
    // a screen capture and without depending on font fallback.
    QString menuTreeText();

    // The tray icon built from a sheet (first frame, cropped to the character's
    // opaque bounding box). Public so --tray-icon can export it for pixel checks
    // without depending on the shell's tray rendering (Win11 hides tray icons in
    // an overflow flyout, see AGENTS.md).
    static QIcon trayIconFor(const SpriteSheet& sheet);

    // Session state that outlives a run. restoreState() applies the saved position
    // and topmost flag, falling back to the documented bottom-right spot when
    // nothing was saved or the saved spot is no longer on any screen; saveState()
    // is called on every change rather than only at exit, so a crash or a kill
    // from the tray still keeps the last settled state.
    void restoreState();
    void saveState() const;

    // Public entry point for the main window's action page (src/ActionsPage.cpp). It
    // means the same thing as picking the action in the tray menu: the file becomes the
    // looping base and any override that was borrowing the stage is dropped. It delegates
    // to switchAction(), which matches the manifest file name (with its .webp suffix) and
    // does the async decode, so the page owns no playback path of its own.
    void playAction(const QString& file);
    // The file of the looping base action, i.e. the tile the page has to mark. Empty only
    // before the first sheet is loaded.
    QString currentActionFile() const { return baseFile_; }

    // Whether the sprite is in the topmost z-band. The speech bubble mirrors this into
    // its own window flags: a bubble on top of a pet that is behind, or behind a pet
    // that is on top, points at nothing.
    bool isTopmost() const { return topmost_; }
    // §10.7 mirrors for the 角色 page value line: the last known score and the
    // switch state. While the switch is off the score returned is the frozen
    // last value -- the neutral 50 of affinity::orchestratorScore() is what the
    // idle draw must read, the user is allowed to see what is being kept.
    int affinityScore() const { return affinity_.score; }
    bool isAffinityEnabled() const { return affinity_.enabled; }

    // Her own daily rhythm (2026-12-18, behaviour/RestSchedule.h): asleep is a
    // TOTAL quiet state -- no idle beat, no proactive speech, the sleep pose
    // (idle-dozing) looping on stage. Only the user's own hand ends it: the
    // tray menu's 叫醒 row, or a tap on her.
    bool isAsleep() const { return sleepState_ == rest_schedule::SleepState::Asleep; }

    // Her voice is reading a reply aloud right now (synthesis in flight, a
    // segment waiting, or the player busy). The bubble holds while this is
    // true (2026-12-18 survey, P0: the words never leave before the voice does).
    bool isSpeaking() const { return speaking_; }

    // Leaving is a gesture (2026-12-18 survey, P0): every quit entry -- Esc,
    // the head menu's button, the tray row -- lands here. When the moment
    // allows she waves first (behaviour/Farewell.h); every escape hatch quits
    // at once, and a second request during the farewell ends it immediately.
    void requestQuit();

    // The single conversation the pet has, shared by the 会话 page and the speech
    // bubble (see PetConversation). Created with the pet, so it outlives both views:
    // closing the main window forgets nothing, and the bubble is just another surface
    // on the same turns.
    PetConversation* conversation() const { return conversation_; }

    // Renders the speech bubble's two states into PNGs for the --chat-bubble
    // self-check (see PetChatBubble::captureTo). Canned text, no network.
    bool captureChatBubbleTo(const QString& path);

    // 主动搭话(2026-12-15,insoulforge 的置信度门思想 + 定时问候,规则版):
    // 每个周期评估一次"现在开口是否合适"(behaviour/Proactive.h 的置信度,
    // 全本地),达标就从本地语料挑一句说出去(零网络,走与流式回复同一套
    // 信号链)。任何打扰豁免(暂停/忙/气泡或菜单开着/冷却/深夜硬顶)都让她安静。
    void maybeProactive();
    QString proactiveLineFor(proactive::Category category) const;
    // 跟进语料(2026-12-15):模板拼接待跟进条目——她问的是那件具体的事,
    // 不是泛泛的"怎么样了"。
    QString followUpLineFor(const QString& what) const;

    // The model-called trip ({{walk:方向,像素[,步态]}}, user request 2026-12-12): the same
    // trip machinery the old autonomous walk shared, with the gait picked by the call --
    // the stroll or the fast row,
    // for every direction: she walks or runs up and down with the same gaits she walks left
    // and right with (user decisions 2026-12-12: 上/下 supported, and no floating -- the
    // word and the drift are both out) -- and the direction/distance taken from the call
    // instead of drawn. Never interrupts anything: busy, a pending decode or no room
    // means the call is dropped with a log line -- she answers with words and stays put.
    // THE BUBBLE IS THE ONE EXCEPTION (2026-12-12, after two real calls were lost): a call
    // that lands while her reply bubble is open is PARKED in the single slot below and
    // flushes from the bubble's Hide event. Returns true when a trip was accepted or
    // parked; public so the --walk-tool self-check drives the exact entry the model path
    // uses.
    bool walkToolRequested(int dx, int dy, int distancePx, bool run);

    // The voice controls behind the bubble (2026-12-12). Pet owns the recorder,
    // the player and the endpoint client, so the bubble and the 会话 page drive
    // the same voice path. The mic toggles a push-to-talk capture: the
    // microphone opens on the click and closes on the next one -- never at
    // launch, never in the background.
    void onBubbleMic();
    void onBubbleSpeak();
    void sendRecorded(const QByteArray& wav);
    // Drops a capture that nobody is waiting for any more: the bubble the user
    // held the microphone in has been dismissed. Nothing is sent and no request
    // is made -- a recording taken after the surface went away is not a message.
    void cancelRecording();
    // Speaks a settled reply when the speak-back toggle is on. Tool-call
    // blocks are stripped first: she reads what the user reads.
    void speakReply(const QString& text);
    void pumpSpeakQueue();
    // The one barge-in (D-24): stop playback, abandon the synthesis in flight, drop
    // the waiting lines, and take the "朗读中…" line down with them.
    void bargeInVoice();
    // The voice features need the DashScope-native generation path, which is
    // derived from the configured compatible-mode URL; empty when the URL does
    // not carry that marker.
    QString nativeVoiceBase(const QString& baseUrl) const;
    // The measured position sentence shared by the where note and the walk
    // result: the window geometry read RIGHT NOW, never a prediction -- a
    // walk result has to say where she really stopped (user requirement
    // 2026-12-12: after a walk, always confirm the position).
    QString positionNoteText() const;
    // Non-empty when she sits flush against a work-area edge: the model
    // learns that that direction is exhausted instead of walking into it.
    QString edgeClampText() const;

    // The parked intent's flush: re-runs the trip request now that the bubble is gone,
    // with everything re-checked (a drag, another trip, a pending decode or a pause may
    // own the stage instead -- a refusal at flush time is the plain drop, not an error).
    // Newest intent wins: parking over an existing parked trip just overwrites it.
    void flushParkedWalk();
    // Starts the next queued leg after a trip ends naturally (see walkQueue_).
    void startNextQueuedWalk();
    // The walkRequested handler body: dispatch one model-called leg and, when
    // it is refused, report the result to the conversation right away (an
    // accepted leg reports from stopWalk when the trip ends). Shared by the
    // signal handler, the queue and the parked slot so no path can drop a
    // report and leave the tool loop waiting for ever.
    void dispatchToolWalk(int dx, int dy, int px, bool run);
    // Reports every queued leg as not executed and empties the queue -- the loop
    // must hear about each leg it is still waiting for. The reason names who
    // killed the legs: a grab, a pause, a stage takeover by another performance,
    // or the pending gait's watchdog.
    void abandonQueuedWalks(
        const QString& reason = QStringLiteral("walk 未执行：用户接管了她（被抓起或暂停），计划中的这段行程取消。"));

    // True while a trip is armed or a chosen gait is still decoding for one. The
    // --walk-tool self-check waits on this to know when the window has stopped moving
    // and the displacement can be measured.
    bool isWalkBusy() const
    {
        return walking_ || !walkPendingFile_.isEmpty();
    }

    // Install (en-US) or remove (zh-CN) the ONE application translator. Owned here
    // rather than by the main window because the pet is alive from the first moment
    // while AiGirls is created on demand: the speech bubble is a translated surface
    // that can appear before the window ever opens, and it must not be the one thing
    // that still speaks Chinese in an English session. Called from the constructor
    // with the saved choice, and again whenever SettingsPage switches the language.
    // zh-CN is the source language: removing the translator makes tr() return the
    // Chinese literals.
    void applyLanguage(const QString& code);

signals:
    // Emitted when the looping base really moved (Pet::setSheet). A temporary override is
    // deliberately not announced: it borrows the stage and hands it back, so the base the
    // page marks never changed and a highlight flicker would be a lie.
    void baseActionChanged(const QString& file);
    // Emitted from setDisplayScale() after the resize+save, so pages (the 角色
    // page's radio buttons) and other listeners re-read the applied scale. The
    // value is the clamped scale, not the ladder rung.
    void displayScaleChanged(qreal scale);
    // Emitted from setClickThrough() only when the preference really flips
    // (an equal-value call returns early). Grace-window expiry and exception
    // suspends re-apply the flags without touching the preference, so they
    // deliberately do not emit.
    void clickThroughChanged(bool enabled);
    // Emitted from setTopmost() after rebuildWindowFlags() and the bubble
    // z-band sync; the 角色 page's checkbox follows it (the tray glyph is
    // refreshed by refreshChecks() on the same path).
    void topmostChanged(bool enabled);
    // Emitted whenever the 角色 page's affinity value line can move: the score
    // moved (noteAffinity / settleAffinity decay) or the hot switch flipped
    // (syncAffinitySwitch). restoreAffinity() deliberately does not emit -- at
    // construction time no mirror is connected yet, the page reads the initial
    // value directly.
    void affinityChanged();
    // Emitted from applySleepState() when the sleep state really moved (a
    // tuck-in and a wake-up each fire once); the tray row reads the state on
    // refresh, so this is for any future surface that wants to react.
    void asleepChanged(bool asleep);
    // Emitted whenever isSpeaking() really flips (updateSpeaking()). The bubble
    // holds its reply while the voice reads it and gives it a short extra hold
    // when the sound stops (behaviour/BubbleLayout.h kPostSpeechHoldMs); the
    // speech stage machine (behaviour/SpeechStage.h) releases the talk pose
    // on the same edge.
    void speakingChanged(bool speaking);

private:
    // The speech stage machine (behaviour/SpeechStage.h, 2026-12-18 survey):
    // the conversation's signals in, one stage out, and the stage work --
    // a looping override only the machine ends. finishSpeechStage() hands the
    // stage back ONLY when it is still on the speech sheets: a tap reaction
    // that took them mid-reply plays its round.
    void onReplyStageStarted();
    void onReplyStageDelta();
    void onReplyStageTextSettled();
    void onReplyStageSettled();
    void onSpeechStageEnded();
    void applySpeechStage(speech_stage::Stage next);
    bool ownsSpeechStage() const;
    // The talk pose that outlived its turn (a proactive line, or a reply the
    // voice kept reading) ends when its bubble goes away.
    void endTalkForBubble();
    // One place that recomputes isSpeaking() and emits on a real flip; every
    // path that touches the synthesis/queue/player state calls it.
    void updateSpeaking();
    // The bounded goodbye (behaviour/Farewell.h): wave, fade, quit.
    void beginFarewell();
    // The welcome-back greeting (2026-12-18 survey, P1-9): the pet-side gates
    // (paused, asleep, busy, a menu or bubble on screen) around the pure
    // rule proactive::returnGreeting(), which decides whether the first touch
    // after a long absence is answered with a Miss or Reunion line at once.
    bool returnGreetingFor(proactive::Category* out) const;
    // The one speaking path every self-initiated line shares -- the proactive
    // timer's and the welcome-back greeting's: stamp her last line, mark the
    // introduction done, open the reply bubble and ride the standard signal
    // chain. The pending flag makes the speech stage take Talk at once.
    void speakProactiveLine(const QString& line);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    // Hover is only a gesture source here (docs/ai-girls-design.md §10.1). The window is
    // WA_TranslucentBackground, so Qt delivers hover against the opaque bounds and
    // leaveEvent fires when the cursor slides into a transparent corner -- which is
    // exactly when an unfinished hover sequence must be dropped. §4.3 deliberately plays
    // nothing on hover-enter, so there is no sheet to undo here, only state.
    void leaveEvent(QEvent* event) override;
    // The wheel adjusts the size across the 大小 ladder (docs/ai-girls-design.md §10.3). It used to be
    // the one input surface with no binding at all.
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    // The bubble is anchored to the crown, so every path that moves or resizes the
    // sprite has to re-anchor it: drag, fling, walk, bringPetToView, restoreState and
    // setDisplayScale all end up here. Overriding the two events covers all of them in
    // one place instead of a sync call at each move site.
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    // Catches QEvent::Hide on the two popups (tray menu, head buttons) so the click-through
    // suspension lifts exactly when they are gone. Qt 6.9 has no QWidget::hidden signal.
    bool eventFilter(QObject* watched, QEvent* event) override;

public slots:
    // The two window-flag toggles. They used to be private because only the tray and
    // head menus reached them, but the 角色 page carries the same two preferences and a
    // page may not call into a private slot -- a checkbox that cannot write its own
    // value is a dead control, which is exactly what the two on that page were. Both
    // still operate on the pet's OWN window only (§13.1), so widening access widens
    // nothing the boundary cares about.
    void setTopmost(bool topmost);
    // Click-through toggle (docs/ai-girls-design.md §10.2). Orthogonal to setTopmost(): this decides
    // whether a click lands on the pet or passes to the window under it.
    void setClickThrough(bool enabled);
    // §10.7 hot switch, the user-facing write path (the 角色 page checkbox).
    // Persists pet/affinityEnabled, then syncAffinitySwitch() applies
    // affinity::withEnabled() -- re-enabling moves the ledger to yesterday and
    // the score comes back as it was; nothing here ever touches the score.
    void setAffinityEnabled(bool enabled);
    // The manual sleep switch (2026-12-18): the tray menu's 哄睡/叫醒 row and
    // the --sleep self-check entry both land here. Idempotent; the rules live
    // in behaviour/RestSchedule.h.
    void setAsleep(bool asleep);

private slots:
    void onTick();
    // Integrates one walk step on its own ~60 Hz clock, independent of the animation
    // frame rate: see the walk block above.
    void onWalkTick();
    // Integrates one fling step: move, bounce off the work area, bleed speed.
    void onFlingTick();
    // Loads another action from the library; keeps the current one on failure.
    void switchAction(const QString& key);

private:
    // ---- Constructor assembly: six blocks the constructor calls in this order.
    // The order is load-bearing (gesture clock before any classifier event,
    // affinity restore before the first idle beat) and each block is the
    // constructor's own lines moved verbatim -- see the definitions in Pet.cpp.
    void setupBaseTimers();
    void setupGestureAttention();
    void seedDecodePipeline();
    void setupIdleWalkTimers();
    void setupConversation();
    void setupVoice();
    // The screen the sprite's centre sits on, else the primary screen; null when
    // no screen resolves (call sites check). One copy of the fallback that every
    // geometry site used to hand-roll.
    QScreen* activeScreen() const;
    // Work-area bounds for the visible sprite box on the active screen
    // (visibleOriginBounds against availableGeometry()); an invalid QRect when no
    // screen resolves. Shared by the walk clamp, the fling bounce, the walk-tool
    // entry and the edge-trip note, which each kept their own copy.
    QRect visibleBounds() const;
    void setPlaying(bool playing);
    // Composes the window flags from topmost_ and clickThroughApplied_ and re-applies them.
    // Changing the flags of a visible window destroys and recreates its native handle, so the
    // show() has to follow; both toggles go through here or they drift apart.
    void rebuildWindowFlags();
    // Re-derives whether the window must be transparent right now (grace elapsed, exception
    // list clear) and rebuilds the flags only when that answer actually moved. `reason` is the
    // Chinese log suffix naming what asked.
    void applyClickThrough(const QString& reason);
    // The §10.2 exception list: an interactive surface of the pet is on screen, or a drag is
    // still held, so the window may not stop receiving input. Pet's own state only -- nothing
    // here looks at global input (§13.1).
    bool isClickThroughSuspended() const;
    // Builds the FluentUI menu once, then only refreshes its state markers.
    FluPMenu* ensureMenu();
// Tears the tray menu down and rebuilds it through ensureMenu(): manifest action
// names follow the UI language (2026-12-14) and the menu is built once and
// reused. Repopulates every menu member and re-points the tray context menu.
void rebuildMenu();
    void refreshChecks();

    // Behaviour layers. The base action loops forever; an override (the drag
    // reaction or a random idle bit) plays on top of it and then hands back.
    // Precedence: explicit user choice > drag > seasonal/idle.
    //
    // The policy is stated at the grab site rather than inferred downstream, because §4.4 makes
    // the hand-back decision depend on it: a drag loop is P4 and never yields, an ambient
    // performance is P1 and may be cut once it has had its minHold, a gesture reaction is P3.
    // The default is the reactive row, which is what every gesture reaction asks for.
    void playOverride(const QString& file, bool loopUntilStopped,
                     const override_policy::OverridePolicy& policy = override_policy::OverridePolicy::reactive());
    void endOverride();
    // Gesture routing (docs/ai-girls-design.md §4.1 / §10.1). armGestureClock() starts gestureClock_,
    // the ONLY clock the classifier ever sees: a monotonic millisecond reading, never the wall
    // clock click-through and the decode blacklist use. It is armed once from the constructor and
    // never re-armed, because the classifier stores its open windows (the double-tap interval) as
    // elapsed values and moving the zero underneath them makes a stale window look brand new. The
    // two domains must not be cross-fed -- a wall-clock jump would teleport a hold past its 500 ms
    // deadline or freeze a double-tap window shut, and nothing about that is visible in the
    // picture. Each handler reads the elapsed value once and passes it to the classifier, which
    // returns a gesture; the release handler dispatches that result directly, because every §4.2
    // reaction it can ask for is one serveGestureFile() call. A gesture that arrives while a
    // non-yielding override owns the stage (§4.5) is parked as pendingGesture* instead of being
    // dropped, and served the moment the stage is free.
    void armGestureClock();
    // A finished 摸头 sequence (§10.1): picks one of the two documented reactions so a long
    // rub does not repeat the same sheet twice in a row.
    void onPat();
    void serveGestureFile(const QString& file);
    // §4.2 attention ledger, Pet-side slice only: taps accumulate and decay one step per
    // attentionDecayMs_. Which reaction a tap gets is read from the ledger through
    // affinity::temperFor() (all three tiers are wired, §10.7); the 20 s cooldown of the
    // upper tiers is still not built, so an annoyed streak stays annoyed until it decays.
    void noteAttentionTap();
    void restartAttentionDecay();

    // §10.7 long-term affinity, Pet-side slice. The rules live in behaviour/Affinity.h;
    // this side feeds them the calendar day, re-reads the hot switch on every entry
    // (appConfig has no cache, which is what makes the switch hot) and persists the
    // result. Only these functions write pet/affinity and pet/affinityDays.
    void restoreAffinity();
    void syncAffinitySwitch();
    void settleAffinity();
    void noteAffinity(affinity::Event event);
    // The rest layer (2026-12-18, behaviour/RestSchedule.h): the state flip
    // (idempotent, logged, re-arms the idle countdown, refreshes the menu row,
    // emits asleepChanged) lives here; the STAGE work differs by caller -- the
    // menu path uses setAsleep(), a tap on her goes through the gesture tail so
    // the wake reaction is never cancelled by a double hand-back, and an
    // explicit action pick wakes her before taking the pick.
    bool applySleepState(bool asleep);
    void persistAffinity() const;
    int todayDay() const;
    // Single-shot, re-armed to the next midnight: the day ledger is settled while the
    // pet is running, not only at launch.
    void armDayTimer();
    // One throw costs at most one FlingIntoEdge, however many edges it ricochets off.
    void noteFlingBounce();
    // One idle beat: builds the pool, asks the scheduler and plays what it decided.
    void scheduleIdleBeat();
    // Hover tracking is a gesture input, not a permanent subscription: while the pet walks or
    // is thrown its own motion crosses the cursor many times per second, which a Pat detector
    // cannot tell from a hand rubbing its head. Only a parked pet listens.
    void setHoverTrackingEnabled(bool enabled);
    void applySheet(const SpriteSheet& sheet);
    void collectBehaviourActions();
    // The one busy truth both walk entries read: the idle beat and the model-called
    // walk tool (walkToolRequested) check it before either starts anything. They used
    // to keep their own hand-copied condition lists -- the same disease that once
    // made the two visibleOriginBounds clamp copies drift apart. Every condition means
    // the stage is owned right now: a drag or a throw in flight, another override on
    // stage, a trip already walking (two trips cannot share one pet), the tray menu, the
    // head buttons (a Qt::Popup without a nested loop of its own, so it must be named
    // explicitly), or the speech bubble (a trip would carry the tail across the screen).
    // Scheduler-specific extras stay at the call sites: the idle beat adds the
    // pending-gait window (overrideFile_ is still empty while a trip's sheet decodes,
    // and an idle bit landing there would steal the stage so the trip never arms).
    bool isBehaviourBusy() const;
    // One user touch pushes the idle countdown back. It used to push the autonomous
    // walk countdown as well -- the pet no longer walks on her own (2026-12-12 user
    // decision), so attention is just the idle beat now. The walk tool is not
    // autonomous rhythm: it is dispatched and reported through the tool loop, and a
    // user touch during a trip simply interrupts it like any other grab.
    void noteUserAttention();
    void restartIdleCountdown();
    // Ends the trip: stops the stride clock, reports the tool-loop leg (a model-called
    // walk always reports where she stopped), hands the hover stream back and persists
    // the resting spot. There is no countdown to re-arm -- the autonomous walk was
    // removed (2026-12-12 user decision), so an interrupted trip is simply over.
    void stopWalk();
    // Begins the translation once the gait sheet is on screen: takes the facing/speed row,
    // sets the mirroring and the trip budget, and logs the trip in Chinese.
    void armWalk(const WalkProfile& profile, const QString& file);
    // Shared tail of both walk entries: clamps the nominal distance to the room in
    // the unit direction (stepX, stepY) -- horizontal rooms off the work-area edges,
    // vertical off top/bottom --, refuses when wedged (kWalkMinRoomPx), then sets the
    // trip quantities and arms the gait -- directly when it is the base sheet,
    // otherwise through the pending window applySheet() completes. Returns false when
    // there is no room for even one step; the log line stays with the caller, which
    // knows the source of the trip.
    bool beginTrip(const QString& gait, const WalkProfile& profile, int stepX,
                   int stepY, int nominalPx, const QRect& bounds);

    // Fling. A drag that is released while still moving keeps its velocity: the
    // sprite skitters across the desktop, bounces off the work area and bleeds
    // speed until it settles. beginFling() decides from the recent drag samples
    // whether the release was fast enough to count as a throw; stopFling() ends
    // it, and `settle` says whether this is the natural stop (hand the animation
    // back and persist the spot) or an interruption (grabbed mid-flight).
    void noteDragSample(const QPoint& globalPos);
    void beginFling();
    void stopFling(bool settle);

    // Tray entry point. The sprite is a Qt::Tool window with no task bar entry, so
    // once it is behind an exclusive-fullscreen window or left outside every
    // monitor there is no way back in; the tray is that way.
    void ensureTray();
    void bringPetToView();
    // The three round buttons that replaced the direct right-click menu.
    HeadMenu* ensureHeadMenu();
    // The speech bubble the 对话 button opens. Built once, like the menus: it holds the
    // composer and the current exchange, and it is the surface the click-through
    // exception list has to keep typeable.
    PetChatBubble* ensureChatBubble();
    // The AiGirls application window opened by the 设置 button (an empty
    // shell today, filled later by user decision).
    AiGirls* ensureMainWindow();
    // The shared "bring the main window back" path used by both entry points (the
    // 设置 disc and the bubble's expand control). See the comment on its definition.
    void presentMainWindow();

    // Sheet acquisition. A cold decode costs about 1.6 s, so it must not run on
    // the GUI thread: the worker decodes and the finished sheet is handed back
    // through a queued call. Only one intent is live at a time and the newest
    // wins, so a slow decode can never overwrite a fresher choice.
    enum class Wanted { None, Base, HandBack, OverrideOnce, OverrideLoop };
    void requestSheet(const QString& file, Wanted mode, bool loopUntilStopped = false);
    void applyWanted(const SpriteSheet& sheet, Wanted mode, bool loopUntilStopped);
    void beginOverride(const SpriteSheet& sheet, bool loopUntilStopped);
    void startBackgroundDecode(const PetAction& action);
    void onSheetDecoded(const QString& file, const SpriteSheet& sheet, bool ok, const QString& error, qint64 elapsedMs);
    // A sheet that cannot be decoded is recorded here so the idle and walk draws step
    // over it for blacklist::kDecodeTtlMs instead of paying a cold ~1.4 s decode on
    // every hit (docs/ai-girls-design.md §10.9). Both failure entries funnel through it, which
    // is also the one place that announces a sheet going dark.
    void markDecodeFailure(const QString& file);
    bool takeCached(const QString& file, SpriteSheet* out);
    void cacheSheet(const SpriteSheet& sheet);
    void prefetch(const QString& file);

    SpriteSheet sheet_;
    const ActionLibrary* library_ = nullptr;
    qreal decodeScale_ = 0.5;
    QTimer* timer_ = nullptr;
    qreal displayScale_ = 0.32;
    int frame_ = 0;
    bool playing_ = true;
    // Asleep is quieter than paused: nothing schedules, nothing speaks, the
    // sleep pose loops on stage (2026-12-18, behaviour/RestSchedule.h).
    rest_schedule::SleepState sleepState_ = rest_schedule::SleepState::Awake;
    bool dragging_ = false;
    bool topmost_ = true;
    // Click-through (docs/ai-girls-design.md §10.2). clickThrough_ holds the user's preference plus the
    // instant it was granted, which is what the pure grace-window predicate reads; `applied`
    // records whether Qt::WindowTransparentForInput is in the flags right now, so
    // applyClickThrough() can tell a real change from a no-op instead of rebuilding the handle
    // on every exception-list transition. The timer is the pet's own: it is armed on enable and
    // nothing here polls global input state (§13.1).
    clickthrough::ClickThrough clickThrough_;
    bool clickThroughApplied_ = false;
    QTimer* clickThroughTimer_ = nullptr;
    QPoint dragOffset_;

    // Fling plumbing. The drag records where the cursor was over the last
    // ~120 ms; at release that window is turned into a px/s velocity, and the
    // timer integrates the throw (friction + edge bounce) until it settles.
    // No gravity: the pet has always been free-floating and its saved spot can
    // be anywhere on the desktop, so a throw settles where momentum dies out
    // rather than falling to the taskbar.
    QElapsedTimer dragClock_;
    QVector<QPair<qint64, QPoint>> dragSamples_;
    QTimer* flingTimer_ = nullptr;
    QElapsedTimer flingClock_;
    QPointF flingVelocity_;
    qint64 flingLastMs_ = 0;
    bool flinging_ = false;

    // Behaviour layers. baseFile_ loops forever and is what the menu marks with
    // the CheckMark glyph; overrideFile_ is a transient action (the drag reaction
    // or a random idle bit) that hands back to the base when it finishes.
    QString baseFile_;
    QString overrideFile_;
    bool overrideLoops_ = false;
    // ---- 阶段 4 wiring: gesture grading (§4.1 / §10.1) + truncatable override (§4.4) ----
    // classifier_ is pure logic: raw events in, one Gesture out, no timer and no clock of its
    // own. gestureClock_ (monotonic, armed once in the constructor) is the only thing it is fed --
    // one reading per event, reused across the whole handler, so a stalled GUI thread inflates a
    // duration but can never make a wall-clock jump do it.
    gesture::GestureClassifier classifier_;
    QElapsedTimer gestureClock_;
    // curOverride_ is the §4.4 row for whatever currently owns the stage; pendingGestureLevel_
    // is the priority of the request waiting behind it. onTick() asks only
    // curOverride_.shouldHandOff(held, pending, fullRound), so the truncation rule lives in one
    // place and is the same expression the override suite pins.
    override_policy::OverridePolicy curOverride_;
    override_policy::Level pendingGestureLevel_ = override_policy::Level::Reactive;
    bool pendingGestureArmed_ = false;
    QString pendingGestureFile_;
    // Whether the press in progress already reached the drag loop. §4.1: a press plays nothing,
    // so the grab reaction may only start once the cursor moved 6 px. Without this flag a plain
    // click would arm a looping override that no release path could ever hand back.
    bool dragOverrideStarted_ = false;
    // §4.2 attention ledger, Pet-side slice: attentionDebt_ is the tap count and
    // attentionDecayMs_ the interval between two -1 steps (0 = no timer armed, the settled
    // state). It lives here rather than in the classifier because the debt is a mood, not a
    // gesture. All three tiers are read from it (§4.2 / §10.7).
    int attentionDebt_ = 0;
    // §4.2 upper-tier cooldown (behaviour/AttentionRules.h): monotonic-ms timestamp
    // of the last impatient/annoyed sheet, -1 = none played yet. Gesture-clock domain.
    qint64 lastTierReactionMs_ = -1;
    qint64 attentionDecayMs_ = 0;
    QTimer* attentionDecayTimer_ = nullptr;
    // §10.7: the long-term score and its day ledger. A plain value -- every change goes
    // through noteAffinity()/settleAffinity() and is persisted right there.
    affinity::State affinity_;
    QTimer* dayTimer_ = nullptr;
    // 主动搭话(2026-12-15,置信度门 + 定时问候):评估计时器与两个墙钟
    // 时间戳(epoch 秒;-1 = 尚未发生)。
    QTimer* proactiveTimer_ = nullptr;
    qint64 lastUserInteractionSecs_ = -1;
    qint64 lastProactiveSecs_ = -1;
    // The first-meeting split (2026-12-18): she introduces herself once before
    // any interaction exists, and never again. In-memory on purpose -- a
    // restart before the user ever answered is a new hello, which is honest.
    bool introduced_ = false;
    // The speech stage (behaviour/SpeechStage.h): Think while the model works,
    // Talk while the words arrive or the voice reads them. The proactive flag
    // marks a talk pose that belongs to its bubble; the pending flag hands the
    // "this reply is a proactive line" fact from maybeProactive() to the
    // synchronous replyStarted that sayProactive() emits.
    speech_stage::Stage speechStage_ = speech_stage::Stage::None;
    bool speechIsProactive_ = false;
    bool proactiveLinePending_ = false;
    // isSpeaking()'s stored value, so updateSpeaking() emits only on a flip.
    bool speaking_ = false;
    // True from the first farewell's first frame until quit; a second quit
    // request in that window ends the goodbye at once.
    bool farewellActive_ = false;
    // Set by beginFling(), cleared by the first bounce of that throw.
    bool flingBounceNoted_ = false;
    // §10.6 / §10.8: the idle scheduler's memory (run length and the parking slot).
    idle_schedule::State idleSchedule_;
    // Alternates the two §10.1 rub reactions so repeated pets are not the same sheet forever.
    int patReaction_ = 0;
    // How long the override currently on stage has held the stage, in the SAME monotonic domain as
    // gestureClock_. §4.4's heldEnough() term needs an elapsed time; without this the truncation
    // gate could only ever compare against zero.
    QElapsedTimer overrideClock_;
    // Mirror of the hover subscription, so mouseMoveEvent() can tell a real hover from a stray
    // move while the pet is self-translating (see setHoverTrackingEnabled()).
    bool hoverTrackingEnabled_ = false;
    // Decoded sheets cost about 26 MB each, so the cache is tiny and pins the two
    // files the behaviour layers actually bounce between. QImage is implicitly
    // shared, so handing a sheet out of the hash does not copy the pixels.
    QHash<QString, SpriteSheet> sheetCache_;
    QStringList cacheOrder_;

    QString dragFile_;
    // The idle beat draws ONLY from the pack's own idle sheets (2026-12-12 user
    // decision: standby plays standby-kind actions) -- IdleSchedule.h's two mood
    // groups stay wired but are no longer filled from the manifest.
    QStringList idlePool_;
    QTimer* idleTimer_ = nullptr;
    // Walking. The pool is exactly the Translate rows of the semantic table, so who can walk
    // is an annotation rather than a guess from pixels; a base action that is itself Translate
    // stays in the pool and can be walked without grabbing an override at all. walkStepX_ is 1
    // for right and -1 for left, while mirrored_ follows the sheet's own facing: both walking
    // sheets in this pack are drawn three-quarter to the left, so each is flipped only on the
    // trips that go right. walkPendingFile_ is the gait chosen but not yet on screen: a cold
    // decode takes over a second, and a trip must not be armed during it.
    QStringList walkPool_;
    // Repeating ~60 Hz integration clock, running only while a trip is armed. Separate from
    // the animation timer_ on purpose: how often a stride is computed must not depend on
    // how often a frame changes.
    QTimer* walkMoveTimer_ = nullptr;
    QString walkPendingFile_;
    // Watchdog for the window above: a gait that neither decodes nor fails within
    // kWalkPendingTimeoutMs closes its trip through stopWalk(). The old autonomous
    // countdown used to police this window; since it is gone, this single-shot
    // timer owns it.
    QTimer* walkPendingTimer_ = nullptr;
    // The gait the current walk was armed against. walkPendingFile_ is empty once
    // the walk is running, so it cannot answer "is the sheet on screen still the one
    // this walk belongs to?" -- without this, picking another action from the menu
    // mid-walk leaves the old trip translating an unrelated sheet, and because
    // setSheet() clears overrideFile_ the trip would only stop at the screen edge.
    QString walkFile_;
    bool walking_ = false;
    bool mirrored_ = false;
    // The trip's unit direction: exactly one of the two is non-zero. Horizontal trips
    // keep walkStepY_ at 0; a vertical hover keeps walkStepX_ at 0 (and, with the float
    // sheet's Facing::None, never mirrors). walkStepX_ = 1 is right, -1 left;
    // walkStepY_ = 1 is down, -1 up -- screen y grows downward.
    int walkStepX_ = 1;
    int walkStepY_ = 0;
    // Trip parameters, decided in beginTrip(): pixels per second (the table's speed tier
    // times the displayed sprite width, so displayScale_ rescales the walk for free), the
    // distance still owed, and the distance covered so far. A trip ends when the budget is
    // spent or an edge is reached -- never when the animation happens to wrap, which is what
    // cut every walk short before.
    qreal walkSpeedPxPerSecond_ = 0.0;
    // The stride window, copied from the armed row by armWalk(). onWalkTick() integrates
    // displacement only while frame_ is inside it, so the frames where the character stands its
    // ground -- a wind-up before the first step, a settle after the last one -- do not slide the
    // window across the floor. Inclusive indices of the gait actually on stage (walkFile_). A
    // 0-0 window (a row with no stride phase) would gate nothing; no armed trip carries one.
    int walkStepFirstFrame_ = 0;
    int walkStepLastFrame_ = 0;
    int walkRemainingPx_ = 0;
    int walkTravelledPx_ = 0;
    // Real elapsed time drives the displacement, so the animation fps cannot change how far
    // the pet travels. walkClock_ runs from arming; walkLastMs_ is the previous reading.
    QElapsedTimer walkClock_;
    qint64 walkLastMs_ = 0;
    // Sub-pixel remainder of the integration, so a modest speed still accumulates whole
    // pixels instead of truncating to zero on every tick.
    qreal walkCarry_ = 0.0;
    // The model-called trip parked because her reply bubble was open (§10.2 -- a trip
    // would drag the bubble's tail across the screen). One slot, newest intent wins;
    // the bubble's Hide event flushes it through flushParkedWalk(). hasParkedWalk_ is
    // the truth; the other four fields only matter while it is set.
    VoiceClient* voiceClient_ = nullptr;
    AudioRecorder* recorder_ = nullptr;
    AudioPlayer* player_ = nullptr;
    // The mic capture and the ASR round trip are one at a time: a second click
    // while recording stops the capture, and a click while recognising is a
    // polite refusal, not a queue.
    bool recording_ = false;
    bool awaitingAsr_ = false;
    bool awaitingTts_ = false;
    // Replies that settled while a synthesis was in flight, oldest first;
    // drained by pumpSpeakQueue() as each synthesis finishes. With the tool
    // loop every round speaks, and two rounds can settle inside one request.
    QStringList speakQueue_;
    // Sequential walk legs from ONE model reply (2026-12-12, with the bounded
    // continuation): a reply that plans "right 300 then down 200" dispatches
    // both calls back to back, and the second used to die on the busy check.
    // Legs queue here (cap kWalkQueueMax) and start when the previous trip
    // ends naturally; a user grab or pause clears the queue -- the user took
    // over, the plan is void.
    struct QueuedWalk
    {
        int dx = 0;
        int dy = 0;
        int px = 0;
        bool run = false;
    };
    QVector<QueuedWalk> walkQueue_;
    // Async tool-loop bookkeeping (see PetConversation::toolFinished). A trip
    // or a performance started by a model call reports its result exactly once
    // -- the walk flag when the trip ends (stopWalk), the display flag when the
    // stage is handed back (endOverride) -- including interruptions.
    bool walkFromTool_ = false;
    bool displayFromTool_ = false;
    QString displayToolName_;
    bool hasParkedWalk_ = false;
    int parkedWalkDx_ = 0;
    int parkedWalkDy_ = 0;
    int parkedWalkPx_ = 0;
    bool parkedWalkRun_ = false;
    QSystemTrayIcon* tray_ = nullptr;
    HeadMenu* headMenu_ = nullptr;
    AiGirls* mainWindow_ = nullptr;
    // The conversation and its two surfaces. conversation_ is created in the
    // constructor because the 会话 page is built by AiGirls, which can be opened long
    // after the pet starts and must find the same turns; chatBubble_ stays lazy like the
    // menus, since most runs never open it.
    PetConversation* conversation_ = nullptr;
    PetChatBubble* chatBubble_ = nullptr;
    // The single QTranslator for the whole application. Only one may ever be
    // installed: two instances would both answer the same lookup, and removing one
    // of them would leave the other silently translating a session the user already
    // switched back to Chinese.
    QTranslator* translator_ = nullptr;

    // Decode plumbing. One worker thread: two concurrent decodes would double the
    // ~105 MB transient peak for no gain, since only the newest intent is applied.
    // Everything below is touched by the GUI thread only; the worker gets a copy
    // of the PetAction and returns a finished sheet.
    QThreadPool decodePool_;
 // D-13 (2026-12-17): one runnable per queued decode, keyed by file, so a
 // superseded request can be pulled back out of the pool with tryTake().
 QHash<QString, QRunnable*> decodePending_;
    QString wantedFile_;
    Wanted wantedMode_ = Wanted::None;
    bool wantedLoops_ = false;
    QString decodingFile_;
    // Sheets that failed to decode, kept out of both draws for blacklist::kDecodeTtlMs
    // (docs/ai-girls-design.md §10.9). Memory only -- never written to config.json, because a
    // ten minute transient is not a user preference -- and touched by the GUI thread
    // only, like everything else in this block: a worker reports failure through a
    // queued call, so the record is always made here.
    blacklist::DecodeFailures decodeFailures_;

    FluPMenu* menu_ = nullptr;
    FluAction* playToggle_ = nullptr;
    FluAction* sleepToggle_ = nullptr;
    FluAction* topmostToggle_ = nullptr;
    FluAction* clickThroughToggle_ = nullptr;
    FluAction* quitAction_ = nullptr;
    QVector<FluAction*> sizeItems_;
    QVector<qreal> sizeValues_;
    // Action key (manifest slug) -> its menu item, so the 106 items are built once.
    QHash<QString, FluAction*> actionItems_;
    // Self-check override for the per-screen menu row budget (0 = derive from screen).
    int menuMaxRows_ = 0;
};
