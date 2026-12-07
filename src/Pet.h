#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QIcon>
#include <QPair>
#include <QPoint>
#include <QPointF>
#include <QThreadPool>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "SpriteSheet.h"

class ActionLibrary;
class FluAction;
class FluPMenu;
class HeadMenu;
class AiGirlsGarden;
class QTimer;
class QSystemTrayIcon;

// QSettings keys shared between main() and Pet: main() must read the
// scale before any window exists, so the two sides cannot own separate copies
// of the key names.
namespace petsettings {
inline constexpr char kDisplayScale[] = "displayScale";
inline constexpr char kWindowPos[] = "windowPos";
inline constexpr char kTopmost[] = "topmost";
// UI language of the main window ("zh-CN" default / "en-US"), read by
// AiGirlsGarden before it builds any tr() string and written by SettingsPage.
inline constexpr char kLanguage[] = "language";
}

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
    QSize displaySize() const;

    // Where the character actually is, in window coordinates: the sheet frame's
    // opaque bounding box mapped through the same fit-and-centre transform
    // paintEvent() uses. Equal to rect() when the sheet carries no bounds, so
    // callers can always use it as a rect. This is what the fling bounce clamps
    // against -- clamping the window rect instead makes the pet reverse ~90 px
    // short of the screen edge, because that much of the frame is transparent.
    QRect visibleSpriteRect() const;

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

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onTick();
    // Integrates one fling step: move, bounce off the work area, bleed speed.
    void onFlingTick();
    // Loads another action from the library; keeps the current one on failure.
    void switchAction(const QString& key);
    void setTopmost(bool topmost);

private:
    void setPlaying(bool playing);
    // Builds the FluentUI menu once, then only refreshes its state markers.
    FluPMenu* ensureMenu();
    void refreshChecks();

    // Behaviour layers. The base action loops forever; an override (the drag
    // reaction or a random idle bit) plays on top of it and then hands back.
    // Precedence: explicit user choice > drag > seasonal/idle.
    void playOverride(const QString& file, bool loopUntilStopped);
    void endOverride();
    void applySheet(const SpriteSheet& sheet);
    void collectBehaviourActions();
    void restartIdleCountdown();
    // Autonomous walking. The pet picks a gait sheet, faces the direction it is
    // heading (mirrored when going right, because the gait sheets face left) and
    // translates the window in step with the animation. The walk arms in
    // applySheet(), the only moment the gait is actually on screen and its real
    // frame count is known, so the feet never slide over the ground.
    void startWalk();
    void stopWalk();
    void restartWalkCountdown();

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
    // The AiGirlsGarden application window opened by the 设置 button (an empty
    // shell today, filled later by user decision).
    AiGirlsGarden* ensureMainWindow();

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
    bool dragging_ = false;
    bool topmost_ = true;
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
    // Decoded sheets cost about 26 MB each, so the cache is tiny and pins the two
    // files the behaviour layers actually bounce between. QImage is implicitly
    // shared, so handing a sheet out of the hash does not copy the pixels.
    QHash<QString, SpriteSheet> sheetCache_;
    QStringList cacheOrder_;

    QString dragFile_;
    QStringList idlePool_;
    QTimer* idleTimer_ = nullptr;
    // Walking. The pool holds every move-* sheet as a CANDIDATE and each one is judged by
    // its own pixels when it lands (see kWalkMinStanceRatio), so an in-place performance is
    // vetoed at that moment rather than excluded by a hardcoded file list that would also
    // veto a future real walk. walkDir_ is 1 for right, -1 for left, and mirrored_ follows
    // it so the character faces where it is going.
    // walkPendingFile_ is the gait chosen but not yet on screen: a cold decode takes
    // over a second, and the walk must not run during it.
    QStringList walkPool_;
    QTimer* walkTimer_ = nullptr;
    QString walkPendingFile_;
    // The gait the current walk was armed against. walkPendingFile_ is empty once
    // the walk is running, so it cannot answer "is the sheet on screen still the one
    // this walk belongs to?" -- without this, picking another action from the menu
    // mid-walk leaves the old envelope translating an unrelated sheet, and because
    // setSheet() clears overrideFile_ the round-end test never fires, so the slide
    // only stops at the screen edge.
    QString walkFile_;
    bool walking_ = false;
    bool mirrored_ = false;
    int walkDir_ = 1;
    // How many gait rounds this walk lasts. Chosen in startWalk(). There is deliberately no
    // distance and no per-frame step member: onTick moves the window by the planted foot's
    // own displacement from SpriteSheet::stanceShift(), so neither is declared anywhere.
    // More rounds means a longer stroll at the feet's own speed, which is the only way to
    // lengthen a walk without the feet starting to skate.
    int walkRounds_ = 1;
    // Rounds still owed by the current walk, counted down in onTick() at each gait wrap.
    int walkRoundsLeft_ = 0;
    // Sub-pixel remainder of the foot-following translation, so a slow stance still
    // accumulates whole pixels instead of truncating to zero on every frame.
    qreal walkCarry_ = 0.0;
    QSystemTrayIcon* tray_ = nullptr;
    HeadMenu* headMenu_ = nullptr;
    AiGirlsGarden* mainWindow_ = nullptr;

    // Decode plumbing. One worker thread: two concurrent decodes would double the
    // ~105 MB transient peak for no gain, since only the newest intent is applied.
    // Everything below is touched by the GUI thread only; the worker gets a copy
    // of the PetAction and returns a finished sheet.
    QThreadPool decodePool_;
    QString wantedFile_;
    Wanted wantedMode_ = Wanted::None;
    bool wantedLoops_ = false;
    QString decodingFile_;

    FluPMenu* menu_ = nullptr;
    FluAction* playToggle_ = nullptr;
    FluAction* topmostToggle_ = nullptr;
    FluAction* quitAction_ = nullptr;
    QVector<FluAction*> sizeItems_;
    QVector<qreal> sizeValues_;
    // Action key (manifest slug) -> its menu item, so the 106 items are built once.
    QHash<QString, FluAction*> actionItems_;
    // Self-check override for the per-screen menu row budget (0 = derive from screen).
    int menuMaxRows_ = 0;
};
