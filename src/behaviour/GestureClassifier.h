#pragma once

#include <QtGlobal>

#include <cmath>
#include <initializer_list>

// ---------------------------------------------------------------------------
// GestureClassifier.h -- the gesture state machine of docs/ai-girls-design.md §4.1,
// extended with the Pat gesture of §10.1 (five levels become six: Tap /
// DoubleTap / Pat / Hold / Drag / Fling).
//
// WHAT THIS FILE IS
//   Events in, one gesture out. It decides what the user MEANT. It never picks
//   a sheet, never moves a window, never owns a timer: §4.1 says the press must
//   play nothing, and the reaction mapping is §4.2, arbitration §4.5, the
//   scheduler section 5. None of that belongs here.
//
//   Constraints (identical to src/behaviour/ActionSemantics.h, repeated rather
//   than assumed because tests/ includes this header):
//     * no QObject / Q_OBJECT / QWidget / QTimer, no I/O, no logging, no
//       globals with constructors -- inline functions and value state only;
//     * links against Qt6::Core alone. Not even QPoint is used: the caller
//       converts at the boundary, so this keeps no dependency on a widget
//       coordinate system;
//     * nothing here is a QObject, so AUTOMOC adds no unit to the test target.
//
// THE CLOCK IS INJECTED
//   Every event carries `nowMs`, a monotonic MILLISECOND reading the caller owns
//   (Pet runs on QElapsedTimer, whose elapsed() is already milliseconds -- do NOT
//   divide it, and do not reach for nsecsElapsed()/1000 either). Two thresholds
//   are stated in these units and nothing else: dividing here would turn a 500 ms
//   hold into 500 s, a 350 ms double-tap window into 350 s and the 1.5 s rub
//   window into 25 minutes, with no compile error and no log line to show for it.
//   Two intentional consequences:
//     - the caller keeps its QTimers. A real timer is what has to fire to enter
//       Hold mid-press with no mouse traffic, so it calls tick(nowMs), which is
//       idempotent and cheap. The classifier holds no timer of its own;
//     - a test can walk all 500 ms of the hold threshold without sleeping.
//
// EDGE VERSUS COMPLETION
//   Drag and Hold are reported twice by design, and the two reports feed two
//   different caller reactions:
//     - entering them (move() crossing 6 px, tick() reaching 500 ms) starts the
//       drag-by-cursor loop and, for Drag, tells the caller to follow the hand;
//     - releasing them hands the stage back: §4.1's hand-off plus saveState() for
//       a Drag, hand-off plus the happy-bounce reaction for a Hold.
//   release() never returns None for a real interaction, so the caller cannot
//   leak an override by missing a hand-off: Fling replaces Drag when the trailing
//   speed passes 250 px/s, and Hold releases as Hold.
//
//   Hover is tracked separately because §10.1 draws that line explicitly: while
//   a button is held, hoverMove() answers None and touches nothing.
// ---------------------------------------------------------------------------

namespace gesture {

// The six outcomes. None means "this event is not a gesture boundary"; the
// caller still reads isDragging() for the level state.
enum class Gesture {
    None,      // not a gesture edge
    Tap,       // §4.1 released without Drag or Hold
    DoubleTap, // §4.1 a second Tap inside kDoubleTapWindowMs
    Drag,      // §4.1 6 px crossed, and again on release below the fling speed
    Fling,     // §4.1 released while dragging at >= 250 px/s
    Hold,      // §4.1 held >= 500 ms under 6 px, and again on release
    Pat,       // §10.1 hover back-and-forth over the head, no button held
};

// A pointer sample in whatever global coordinate space the caller uses. Integer
// pixels: every threshold here is a whole pixel, and a qint64 delta cannot
// overflow at real screen sizes.
struct Point {
    qint64 x = 0;
    qint64 y = 0;
};

// ---- §4.1 parameters ------------------------------------------------------

// 6 px: trackpad jitter and a shaky hand must not read as "move that window".
inline constexpr qint64 kDragThresholdPx = 6;
// 500 ms of pressing without crossing kDragThresholdPx -> Hold ("pick it up").
inline constexpr qint64 kHoldDelayMs = 500;
// Drag release at or above 250 px/s -> Fling.
inline constexpr qint64 kFlingSpeedPxPerSec = 250;
// Two Taps closer than 350 ms -> DoubleTap. §4.1 rejects a click that is not a
// Tap only because 220 ms passed, so there is deliberately no minimum press
// duration and no maximum one: press 300 ms, still, release -> Tap.
inline constexpr qint64 kDoubleTapWindowMs = 350;

// ---- §10.1 Pat parameters -------------------------------------------------

// The head is the upper third of the visible sprite rect, not the whole window.
inline constexpr qint64 kHeadZoneDivisor = 3;
// Two direction changes, i.e. three strokes.
inline constexpr qint64 kPatMinReversals = 2;
// One stroke must be LONGER than 20 px (a reversal does not count below this).
inline constexpr qint64 kPatMinStrokePx = 20;
// Whole rub under 1.5 s, strictly.
inline constexpr qint64 kPatMaxDurationMs = 1500;
// NOT from the document: sampling noise must not fake a direction change, so a
// turn only counts once the cursor has come back this far from the stroke tip.
// 8 px is under half the stroke threshold, which keeps it strictly noise.
inline constexpr qint64 kPatTurnHysteresisPx = 8;

// ---- Fling measurement ----------------------------------------------------

// NOT from the document, and not a tuning knob to fight over: a release-time
// speed must reflect the last moment of the hand, not the whole drag, or a
// 300 px drag slowly ended becomes a fling. 120 ms is about 7 frames at 60 Hz,
// which reliably contains the last several samples on a 1060 px workspace.
inline constexpr qint64 kFlingWindowMs = 120;
// Only the freshest samples matter; this bounds the state and says so.
inline constexpr qint64 kFlingMaxSamples = 8;

// §10.1's detection zone as a pure predicate, so the zone maths is unit tested instead
// of being re-derived at each call site. spriteTopY and spriteHeight are the
// visible frame the caller paints (Pet::visibleSpriteRect(): top + height).
// The zone is [top, top + height/3); height < 3 therefore has an empty zone,
// which is the safe direction -- the pet stops being patted rather than being
// patted through its feet.
inline bool isHeadZoneY(qint64 y, qint64 spriteTopY, qint64 spriteHeight)
{
    if (spriteHeight <= 0) {
        return false;
    }
    const qint64 headBottom = spriteTopY + spriteHeight / kHeadZoneDivisor;
    return y >= spriteTopY && y < headBottom;
}

// ---------------------------------------------------------------------------

class GestureClassifier {
public:
    // ---- events -----------------------------------------------------------

    // §4.1: pressing plays no sheet at all. Records the origin and opens the hold countdown.
    // Also cancels any in-progress Pat statistics: a button going down means the
    // interaction is no longer a hover rub (§10.1 separates the two).
    Gesture press(const Point& pos, qint64 nowMs)
    {
        // clearInteraction(), NOT reset(): the double-tap window has to survive the
        // second press, or the upgrade could never happen at all. §4.1 arms the
        // window at the first Tap and the second interaction only reveals itself as
        // a Tap when its release arrives.
        clearInteraction();
        pressed_ = true;
        origin_ = pos;
        last_ = pos;
        originMs_ = nowMs;
        holdDeadlineMs_ = nowMs + kHoldDelayMs;
        pushSample(pos, nowMs);
        return Gesture::None;
    }

    // Motion while the button is held. Drag starts on the FIRST sample at or
    // beyond 6 px from pressOrigin_ -- squared comparison, so 6 px diagonally
    // counts and 5 px does not. Drag is sticky: §4.1's Drag row says the
    // displacement may come "at any time", so coming back to the origin does not
    // un-drag it, and neither does it demote a Hold already entered.
    Gesture move(const Point& pos, qint64 nowMs)
    {
        if (!pressed_) {
            return Gesture::None; // stray motion: hover, not a drag candidate
        }
        last_ = pos;
        pushSample(pos, nowMs);

        const qint64 dx = pos.x - origin_.x;
        const qint64 dy = pos.y - origin_.y;
        if (dx * dx + dy * dy >= kDragThresholdPx * kDragThresholdPx) {
            if (!dragging_) {
                return enterDrag();
            }
        }
        return Gesture::None;
    }

    // The caller's hold timer. The ONLY way to enter Hold while the hand stays
    // still -- that is why it takes no position. Idempotent: once Hold is
    // entered it never re-enters.
    Gesture tick(qint64 nowMs)
    {
        if (!pressed_ || dragging_ || holding_) {
            return Gesture::None;
        }
        if (nowMs - originMs_ >= kHoldDelayMs) {
            return enterHold();
        }
        return Gesture::None;
    }

    // §4.1's release tree, read bottom-up. `nowMs` only ages the double-tap
    // window and ends the fling speed sample: the hand is where the last move
    // said it was.
    Gesture release(qint64 nowMs)
    {
        if (!pressed_) {
            resetPat();
            return Gesture::None;
        }
        pressed_ = false;

        Gesture result = Gesture::None;
        if (dragging_) {
            // §4.1: already Drag -> beginFling() with the existing speed measurement;
            // below the threshold it is a plain hand-off plus saveState().
            const double pxPerSec = measuredSpeedPxPerSec(nowMs);
            if (pxPerSec >= double(kFlingSpeedPxPerSec)) {
                flingSpeedPxPerSec_ = qint64(pxPerSec);
                result = Gesture::Fling;
            } else {
                flingSpeedPxPerSec_ = 0;
                result = Gesture::Drag;
            }
        } else if (holding_) {
            // §4.1: already Hold -> never measured. A palm that is picking the pet up
            // is still,
            // and measuring it would only invent a number. The caller owes the
            // reaction (§4.1's happy-bounce); this only says the Hold ended.
            flingSpeedPxPerSec_ = 0;
            result = Gesture::Hold;
        } else {
            // §4.1: neither Drag nor Hold -> the Tap branch, with fling explicitly
            // short-circuited. A Tap has no speed at all: a slow 5 px wiggle can produce
            // two samples with a positive
            // span, and letting arithmetic turn that into a fling is exactly what
            // the doc calls out as the bug to refuse.
            flingSpeedPxPerSec_ = 0;
            if (doubleTapWindowOpen(nowMs)) {
                // Second Tap inside 350 ms: the upgrade. Clearing the window stops
                // a third Tap becoming a second DoubleTap; a burst is one tease.
                result = Gesture::DoubleTap;
                lastTapMs_ = -1;
            } else {
                result = Gesture::Tap;
                lastTapMs_ = nowMs;
            }
        }

        // The interaction is over; only origin_, flingSpeedPxPerSec_ and
        // lastGesture_ survive as companion data for the caller.
        dragging_ = false;
        holding_ = false;
        resetPat();
        lastGesture_ = result;
        return result;
    }

    // Hover motion, i.e. mouseMoveEvent with no button pressed. §10.1 splits the
    // pixel maths (Pet::visibleSpriteRect() decides the head zone) from the
    // trajectory: this class only ever sees `inHeadZone`.
    Gesture hoverMove(const Point& pos, qint64 nowMs, bool inHeadZone)
    {
        if (pressed_) {
            return Gesture::None; // §10.1: while pressed this is a Drag candidate
        }
        if (!inHeadZone) {
            resetPat(); // a stroke that leaves the head is not a head rub
            return Gesture::None;
        }
        if (!patTracking_ || nowMs - patStartMs_ >= kPatMaxDurationMs) {
            startPat(pos, nowMs); // a stale window is a new attempt, not a veto
            return Gesture::None;
        }

        const qint64 dx = pos.x - patExtremeX_;
        if (dx == 0) {
            return Gesture::None;
        }
        const qint64 absDx = dx < 0 ? -dx : dx;
        if (patDirection_ == 0) {
            patDirection_ = dx > 0 ? 1 : -1;
            patExtremeX_ = pos.x;
            return Gesture::None;
        }
        if (dx * patDirection_ > 0) {
            patExtremeX_ = pos.x; // still going the same way: the stroke grows
            return Gesture::None;
        }
        // Going back. Only a turn of at least the hysteresis counts as a
        // direction change, which is what keeps a few pixels of jitter from
        // looking like a fast back-and-forth.
        if (absDx < kPatTurnHysteresisPx) {
            return Gesture::None;
        }
        const qint64 stroke = strokeLengthPx();
        if (stroke > kPatMinStrokePx) {
            ++patReversals_;
        }
        patAnchorX_ = patExtremeX_; // the turning point opens the next stroke
        patDirection_ = -patDirection_;
        patExtremeX_ = pos.x;

        if (patReversals_ >= kPatMinReversals) {
            // Total duration is < kPatMaxDurationMs by the stale check above, so
            // all three §10.1 conditions hold at this instant.
            lastGesture_ = Gesture::Pat;
            resetPat(); // one emission per completed rub; a new one must build up
            return Gesture::Pat;
        }
        return Gesture::None;
    }

    // Drop every piece of state. §4.2 and §4.6 give the caller several reasons
    // (sleep, click-through, window capture), and a gesture machine that cannot
    // be reset while a button is notionally held is a machine that leaks a stuck
    // Drag into the next interaction.
    void reset()
    {
        clearInteraction();
        lastTapMs_ = -1; // negative: outside every window
    }

    // ---- queries (companion data for the caller) --------------------------

    bool isPressed() const { return pressed_; }
    bool isDragging() const { return dragging_; }
    bool isHolding() const { return holding_; }

    // Where the press happened, kept after release so the caller can anchor a
    // fling trajectory or a window move.
    Point pressOrigin() const { return origin_; }
    Point lastPoint() const { return last_; }

    // What the last event produced.
    Gesture lastGesture() const { return lastGesture_; }

    // Fling speed in px/s: nonzero only for a release() that returned Fling.
    qint64 flingSpeedPxPerSec() const { return flingSpeedPxPerSec_; }

    qint64 pressElapsedMs(qint64 nowMs) const { return nowMs - originMs_; }
    qint64 holdDeadlineMs() const { return holdDeadlineMs_; }

    // True while a first Tap can still be upgraded to DoubleTap. §4.1 arms a
    // 350 ms timer for exactly this; deriving it from lastTapMs_ keeps the
    // classifier timer-free.
    bool doubleTapWindowOpen(qint64 nowMs) const
    {
        if (lastTapMs_ < 0) {
            return false;
        }
        return nowMs - lastTapMs_ < kDoubleTapWindowMs;
    }

    // Diagnostics for tests and for the log line §10.1's verification channel asks
    // for (the log must show the pat line): which of the three conditions failed is
    // the question a developer has when a rub goes unrecognised.
    qint64 patReversalCount() const { return patReversals_; }
    qint64 patStrokeLengthPx() const { return strokeLengthPx(); }
    bool isPatTracking() const { return patTracking_; }

private:
    // Everything that belongs to one pointer interaction, and not the double-tap
    // memory. press() uses this; reset() adds the window on top.
    void clearInteraction()
    {
        pressed_ = false;
        dragging_ = false;
        holding_ = false;
        originMs_ = 0;
        holdDeadlineMs_ = 0;
        sampleCount_ = 0;
        flingSpeedPxPerSec_ = 0;
        resetPat();
    }

    // Opens a head-zone sequence at this sample. `patTracking_` is what separates
    // "no rub in progress" from "a rub that has not turned twice yet", which is the
    // question a rejection log has to answer.
    void startPat(const Point& pos, qint64 nowMs)
    {
        patTracking_ = true;
        patStartMs_ = nowMs;
        patAnchorX_ = pos.x;
        patExtremeX_ = pos.x;
        patDirection_ = 0;
        patReversals_ = 0;
    }

    void resetPat()
    {
        patTracking_ = false;
        patStartMs_ = 0;
        patAnchorX_ = 0;
        patExtremeX_ = 0;
        patDirection_ = 0;
        patReversals_ = 0;
    }

    qint64 strokeLengthPx() const
    {
        const qint64 s = patExtremeX_ - patAnchorX_;
        return s < 0 ? -s : s;
    }

    // §4.1 enterDrag(): stops the hold countdown and takes the stage. §4.5's P4
    // beats P3, so an open double-tap window is cancelled rather than left armed.
    Gesture enterDrag()
    {
        dragging_ = true;
        holding_ = false;
        lastTapMs_ = -1;
        resetPat();
        lastGesture_ = Gesture::Drag;
        return Gesture::Drag;
    }

    // §4.1 enterHold(): same loop, window NOT moved. It also blocks further
    // double-tap upgrades, because §4.5's matrix has P4 Held refusing P3.
    Gesture enterHold()
    {
        holding_ = true;
        lastTapMs_ = -1;
        resetPat();
        lastGesture_ = Gesture::Hold;
        return Gesture::Hold;
    }

    // Oldest logical entry first. The array is 8 entries and the shift is a
    // handful of int64 copies per mouse event -- on a per-event path whose whole
    // cost is one distance test, that is cheaper than the ring bookkeeping it
    // would replace.
    void pushSample(const Point& pos, qint64 ms)
    {
        const int cap = int(kFlingMaxSamples);
        for (int i = 0; i + 1 < cap; ++i) {
            samplePos_[i] = samplePos_[i + 1];
            sampleMs_[i] = sampleMs_[i + 1];
        }
        samplePos_[cap - 1] = pos;
        sampleMs_[cap - 1] = ms;
        if (sampleCount_ < cap) {
            ++sampleCount_;
        }
    }

    // Speed over the freshest samples, anchored on the newest one already
    // OUTSIDE kFlingWindowMs. If a pause preceded the release, the last sample is
    // that far back and the distance is 0, which is the answer we want.
    // Two samples and a positive span are required, matching the §4.1 note about
    // beginFling()'s existing preconditions.
    double measuredSpeedPxPerSec(qint64 nowMs) const
    {
        const int cap = int(kFlingMaxSamples);
        if (sampleCount_ < 2) {
            return 0.0;
        }
        const int oldest = cap - sampleCount_;
        const int newest = cap - 1;
        int anchor = oldest;
        for (int i = oldest; i < newest; ++i) {
            if (nowMs - sampleMs_[i] > kFlingWindowMs) {
                anchor = i;
            } else {
                break; // timestamps are monotonic, so the rest are inside too
            }
        }
        const qint64 spanMs = nowMs - sampleMs_[anchor];
        if (spanMs <= 0) {
            return 0.0;
        }
        const double dx = double(samplePos_[newest].x - samplePos_[anchor].x);
        const double dy = double(samplePos_[newest].y - samplePos_[anchor].y);
        return std::sqrt(dx * dx + dy * dy) * 1000.0 / double(spanMs);
    }

    bool pressed_ = false;
    bool dragging_ = false;
    bool holding_ = false;

    Point origin_ = {};
    Point last_ = {};
    qint64 originMs_ = 0;
    qint64 holdDeadlineMs_ = 0;

    // sampleMs_[] is paired with samplePos_[]; entries are valid from
    // kFlingMaxSamples - sampleCount_ to the end.
    Point samplePos_[int(kFlingMaxSamples)] = {};
    qint64 sampleMs_[int(kFlingMaxSamples)] = {};
    int sampleCount_ = 0;

    qint64 flingSpeedPxPerSec_ = 0;
    qint64 lastTapMs_ = -1;
    Gesture lastGesture_ = Gesture::None;

    bool patTracking_ = false;
    qint64 patStartMs_ = 0;
    qint64 patAnchorX_ = 0;
    qint64 patExtremeX_ = 0;
    int patDirection_ = 0; // +1 rightward, -1 leftward, 0 not yet known
    qint64 patReversals_ = 0;
};

} // namespace gesture
