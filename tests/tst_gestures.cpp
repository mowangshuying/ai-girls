// tst_gestures -- the six-level gesture machine of the design doc, sections 4.1 and 10.1.
//
// ASCII-only on purpose (same discipline as tst_blacklist.cpp): the assertions are
// developer-facing and must not depend on the /utf-8 flag.
//
// Everything here is arithmetic over an injected millisecond clock. No window, no
// Qt event, no sleep: a 500 ms hold threshold costs one call with nowMs = 500.
//
// What is pinned down below, and why each case is the one worth having:
// - the four release outcomes are mutually exclusive and total (Drag wins Fling or
//   not, Hold wins without measuring, otherwise Tap or its DoubleTap upgrade), so
//   the section 4.1 tree has no gap for a real interaction to fall through;
// - both sides of every documented threshold: 5 px versus 6 px, 499 ms versus
//   500 ms, 247.5 px/s versus exactly 250 px/s, 349 ms versus exactly 350 ms;
// - section 4.1's two explicit refusals: no 220 ms minimum for a Tap (so there is no
//   "neither Tap nor Hold" band), and an explicit fling short-circuit on the Tap
//   branch (so a slow wiggle cannot manufacture samples and become a fling);
// - the three section 10.1 Pat conditions independently: too few reversals, too short a
//   stroke, sampling noise, and too slow a rub each get their own rejection case
//   against one positive case, so a passing test proves the classifier needs all
//   three rather than merely not rejecting;
// - the state machine is resettable, and entering Drag or Hold cancels an open
//   double-tap window (section 4.5's P4 Held refusing P3).

#include "TestHarness.h"

#include <cstdint>

#include "behaviour/GestureClassifier.h"
#include "behaviour/AttentionRules.h"

namespace {

using gesture::Gesture;
using gesture::GestureClassifier;
using gesture::Point;

inline Point pt(qint64 x, qint64 y)
{
    return Point{x, y};
}

// press + release with no qualifying motion: exactly one Tap, or its upgrade.
Gesture feedTap(GestureClassifier& cls, qint64 pressMs, qint64 releaseMs,
              qint64 x = 200, qint64 y = 200)
{
    cls.press(pt(x, y), pressMs);
    return cls.release(releaseMs);
}

// The section 10.1 rub: 100 -> 160 -> 100 -> 110 at y = 20, sampled every 10 px.
// That is three strokes of 60/60/10 px with two confirmed turns, so the confirming
// sample is the 14th; at 25 ms per sample the whole thing takes 325 ms, comfortably
// inside the 1.5 s budget. Returns how many times Pat came out.
int feedRub(GestureClassifier& cls, qint64 msPerStep, bool inHeadZone)
{
    const qint64 xs[] = {100, 110, 120, 130, 140, 150, 160,
                         150, 140, 130, 120, 110, 100,
                         110};
    const int count = int(sizeof(xs) / sizeof(xs[0]));
    int pats = 0;
    for (int i = 0; i < count; ++i) {
        if (cls.hoverMove(pt(xs[i], 20), qint64(i) * msPerStep, inHeadZone) == Gesture::Pat) {
            ++pats;
        }
    }
    return pats;
}

// The mirror half of a rub: 150 -> 100 -> 110. From a restarted sequence that is one
// stroke and one turn, i.e. exactly one reversal short of a Pat.
int feedRubTail(GestureClassifier& cls, qint64 msPerStep = 25)
{
    const qint64 xs[] = {150, 140, 130, 120, 110, 100, 110};
    const int count = int(sizeof(xs) / sizeof(xs[0]));
    int pats = 0;
    for (int i = 0; i < count; ++i) {
        if (cls.hoverMove(pt(xs[i], 20), qint64(i) * msPerStep, true) == Gesture::Pat) {
            ++pats;
        }
    }
    return pats;
}

// ---- parameters -----------------------------------------------------------

void testConstants()
{
    CHECK((gesture::kDragThresholdPx) == (6));
    CHECK((gesture::kHoldDelayMs) == (500));
    CHECK((gesture::kFlingSpeedPxPerSec) == (250));
    CHECK((gesture::kDoubleTapWindowMs) == (350));
    CHECK((gesture::kPatMinReversals) == (2));
    CHECK((gesture::kPatMinStrokePx) == (20));
    CHECK((gesture::kPatMaxDurationMs) == (1500));
    CHECK((gesture::kHeadZoneDivisor) == (3));
    // The two constants the document does not fix must still be sane relative to the
    // ones it does: the turn hysteresis has to stay noise, i.e. well under one
    // qualifying stroke, and the fling window has to be a fraction of a second.
    CHECK(gesture::kPatTurnHysteresisPx > 0);
    CHECK(gesture::kPatTurnHysteresisPx < gesture::kPatMinStrokePx);
    CHECK(gesture::kFlingWindowMs >= 1 && gesture::kFlingWindowMs <= 1000);
    CHECK(gesture::kFlingMaxSamples >= 2);
}

void testInitialState()
{
    const GestureClassifier cls;
    CHECK((cls.lastGesture()) == (Gesture::None));
    CHECK(!cls.isPressed());
    CHECK(!cls.isDragging());
    CHECK(!cls.isHolding());
    CHECK((cls.flingSpeedPxPerSec()) == (0));
    CHECK((cls.patReversalCount()) == (0));
}

// Events that arrive without a press must not invent a gesture. A stray release in
// particular must not be read as a hand-off, or the caller would end an override it
// never started.
void testStrayEventsWithoutPress()
{
    GestureClassifier cls;
    CHECK((cls.move(pt(50, 50), 10)) == (Gesture::None));
    CHECK((cls.release(20)) == (Gesture::None));
    CHECK((cls.tick(900)) == (Gesture::None));
    CHECK((cls.hoverMove(pt(50, 50), 900, true)) == (Gesture::None));
    CHECK(!cls.isHolding());
}

// section 4.1: pressing plays nothing. The origin and the hold deadline are the only
// things a press produces.
void testPressPlaysNothing()
{
    GestureClassifier cls;
    CHECK((cls.press(pt(100, 100), 0)) == (Gesture::None));
    CHECK(cls.isPressed());
    CHECK((cls.pressOrigin().x) == (100));
    CHECK((cls.pressOrigin().y) == (100));
    CHECK((cls.holdDeadlineMs()) == (gesture::kHoldDelayMs));
    CHECK((cls.pressElapsedMs(120)) == (120));
}

// ---- Tap and DoubleTap ----------------------------------------------------

// A Tap is reported at once (the doc's zero delay for a single click),
// and its fling short-circuit is
// the interesting part: by the time of the release there are three samples with a
// positive span, which is precisely the situation section 4.1 says must not be allowed to
// produce a fling.
void testTapIsImmediateAndShortCircuitsFling()
{
    GestureClassifier cls;
    cls.press(pt(300, 300), 0);
    CHECK((cls.move(pt(303, 302), 100)) == (Gesture::None));
    CHECK((cls.move(pt(298, 301), 200)) == (Gesture::None));
    CHECK((cls.release(300)) == (Gesture::Tap));
    CHECK(!cls.isPressed());
    CHECK((cls.flingSpeedPxPerSec()) == (0));
    CHECK((cls.lastGesture()) == (Gesture::Tap));
}

// the doc's holding 300 ms without moving and releasing still being a Tap:
// 220 ms is not a rejection condition, and
// a still press that has not reached 500 ms must not fall into a dead band.
void testTapAfterStillnessBelowHoldThreshold()
{
    GestureClassifier cls;
    cls.press(pt(400, 400), 0);
    CHECK((cls.tick(300)) == (Gesture::None));
    CHECK(!cls.isHolding());
    CHECK((cls.release(300)) == (Gesture::Tap));
    CHECK((cls.flingSpeedPxPerSec()) == (0));

    // The other side: 499 ms is still a Tap, 500 ms is a Hold.
    GestureClassifier later;
    later.press(pt(400, 400), 0);
    CHECK((later.tick(499)) == (Gesture::None));
    CHECK((later.release(499)) == (Gesture::Tap));
}

void testDoubleTapUpgradesWithinWindow()
{
    GestureClassifier cls;
    CHECK((feedTap(cls, 0, 100)) == (Gesture::Tap));
    CHECK((feedTap(cls, 200, 400)) == (Gesture::DoubleTap));
    // The upgrade consumes the window: a burst of three is one reaction, not two.
    CHECK(!cls.doubleTapWindowOpen(401));
    CHECK((feedTap(cls, 500, 600)) == (Gesture::Tap));
    CHECK((feedTap(cls, 650, 700)) == (Gesture::DoubleTap));
}

void testDoubleTapWindowIsStrict()
{
    GestureClassifier inside;
    CHECK((feedTap(inside, 0, 100)) == (Gesture::Tap));
    CHECK((feedTap(inside, 200, 449)) == (Gesture::DoubleTap)); // interval 349 ms

    GestureClassifier outside;
    CHECK((feedTap(outside, 0, 100)) == (Gesture::Tap));
    CHECK((feedTap(outside, 200, 450)) == (Gesture::Tap));      // interval exactly 350 ms

    // The upgrade consumed inside's window: no query time reopens it.
    CHECK(!inside.doubleTapWindowOpen(449));
    CHECK(!inside.doubleTapWindowOpen(800));
    // outside's second tap was a plain Tap released at 450, so it opened a fresh
    // window; the window is half-open [450, 800), strict at exactly +350 ms.
    CHECK(outside.doubleTapWindowOpen(451));
    CHECK(!outside.doubleTapWindowOpen(800));
}

void testDoubleTapWindowQuery()
{
    GestureClassifier cls;
    feedTap(cls, 0, 100);
    CHECK(cls.doubleTapWindowOpen(100));
    CHECK(cls.doubleTapWindowOpen(449));
    CHECK(!cls.doubleTapWindowOpen(450));
    CHECK(!cls.doubleTapWindowOpen(100000));
    // Never tapped at all: nothing to upgrade.
    GestureClassifier fresh;
    CHECK(!fresh.doubleTapWindowOpen(1000));
}

// ---- Drag -----------------------------------------------------------------

// 6 px is the whole point of the threshold: a shaky hand and a trackpad twitch must
// not pick the pet up. Both sides of the circle are checked, and the diagonal case
// (3,2) proves the test is a distance, not an axis comparison.
void testDragNeedsSixPixels()
{
    GestureClassifier cls;
    cls.press(pt(200, 200), 0);
    CHECK((cls.move(pt(203, 202), 200)) == (Gesture::None)); // 3.6 px
    CHECK(!cls.isDragging());
    CHECK((cls.move(pt(205, 200), 400)) == (Gesture::None)); // 5 px
    CHECK(!cls.isDragging());
    CHECK((cls.move(pt(206, 200), 600)) == (Gesture::Drag)); // exactly 6 px
    CHECK(cls.isDragging());
    CHECK((cls.move(pt(208, 200), 700)) == (Gesture::None)); // edge-triggered, then quiet
    CHECK(cls.isDragging());
    CHECK((cls.pressOrigin().x) == (200));
    CHECK((cls.release(900)) == (Gesture::Drag));
}

// the doc's displacement >= 6 px at any moment: once dragging, coming back over the origin does not
// un-drag the pet. Without this the caller would see the loop start and then a
// gesture-free state while the button is still down.
void testDragIsStickyAcrossTheOrigin()
{
    GestureClassifier cls;
    cls.press(pt(300, 300), 0);
    CHECK((cls.move(pt(306, 300), 100)) == (Gesture::Drag));
    CHECK((cls.move(pt(300, 300), 200)) == (Gesture::None));
    CHECK(cls.isDragging());
    CHECK((cls.release(2000)) == (Gesture::Drag));
    CHECK(!cls.isDragging());
    CHECK((cls.flingSpeedPxPerSec()) == (0));
}

// ---- Hold -----------------------------------------------------------------

void testHoldNeedsFiveHundredMilliseconds()
{
    GestureClassifier cls;
    cls.press(pt(100, 100), 0);
    CHECK((cls.tick(499)) == (Gesture::None));
    CHECK(!cls.isHolding());
    CHECK((cls.tick(500)) == (Gesture::Hold));
    CHECK(cls.isHolding());
    CHECK((cls.tick(900)) == (Gesture::None)); // already entered: idempotent
    CHECK((cls.release(1200)) == (Gesture::Hold));
    CHECK(!cls.isHolding());
    CHECK((cls.flingSpeedPxPerSec()) == (0)); // Hold is never measured
}

// section 4.1's Hold row carries displacement < 6 px: sub-threshold motion must not cost the
// user the long press, and the release must not start measuring speed.
void testHoldSurvivesSubThresholdMotion()
{
    GestureClassifier cls;
    cls.press(pt(100, 100), 0);
    CHECK((cls.move(pt(105, 100), 300)) == (Gesture::None));
    CHECK((cls.tick(500)) == (Gesture::Hold));
    CHECK(!cls.isDragging());
    CHECK((cls.release(560)) == (Gesture::Hold));
    CHECK((cls.flingSpeedPxPerSec()) == (0));
}

// the doc's displacement >= 6 px at any moment also means a Hold can still
// turn into a Drag when the
// hand starts moving, and Drag wins from then on.
void testHoldGivesWayToDrag()
{
    GestureClassifier cls;
    cls.press(pt(100, 100), 0);
    CHECK((cls.tick(500)) == (Gesture::Hold));
    CHECK((cls.move(pt(120, 100), 700)) == (Gesture::Drag));
    CHECK(!cls.isHolding());
    CHECK(cls.isDragging());
    CHECK((cls.release(1600)) == (Gesture::Drag));
}

// ---- Fling ----------------------------------------------------------------

// 250 px/s is a threshold with a unit, so the arithmetic is worth pinning: 100 px
// across 400 ms is exactly 250 px/s and counts; 99 px across the same 400 ms is
// 247.5 px/s and does not.
void testFlingNeedsTwoHundredFiftyPixelsPerSecond()
{
    GestureClassifier fast;
    fast.press(pt(0, 0), 0);
    CHECK((fast.move(pt(100, 0), 400)) == (Gesture::Drag));
    CHECK((fast.release(400)) == (Gesture::Fling));
    CHECK((fast.flingSpeedPxPerSec()) == (250));

    GestureClassifier slow;
    slow.press(pt(0, 0), 0);
    CHECK((slow.move(pt(99, 0), 400)) == (Gesture::Drag));
    CHECK((slow.release(400)) == (Gesture::Drag));
    CHECK((slow.flingSpeedPxPerSec()) == (0));
}

// A drag that is merely fast for its whole life is a fling, and the caller needs the
// origin and the speed after the release to run the existing physics.
void testFlingCarriesCompanionData()
{
    GestureClassifier cls;
    cls.press(pt(50, 60), 0);
    CHECK((cls.move(pt(150, 60), 100)) == (Gesture::Drag));
    cls.move(pt(250, 60), 150);
    cls.move(pt(350, 60), 200);
    CHECK((cls.release(210)) == (Gesture::Fling));
    CHECK((cls.flingSpeedPxPerSec()) >= (gesture::kFlingSpeedPxPerSec));
    CHECK((cls.pressOrigin().x) == (50));
    CHECK((cls.pressOrigin().y) == (60));
    CHECK((cls.lastPoint().x) == (350));
    CHECK(!cls.isDragging());
}

// The trailing-window measurement is what makes "drag slowly, then let go" NOT a
// fling. Measured over the whole drag instead, this same motion is 300 px/s.
void testSlowDragReleaseIsNotFling()
{
    GestureClassifier cls;
    cls.press(pt(0, 0), 0);
    CHECK((cls.move(pt(100, 0), 1000)) == (Gesture::Drag));
    CHECK((cls.release(1010)) == (Gesture::Drag));
    CHECK(!cls.isDragging());
    CHECK((cls.flingSpeedPxPerSec()) == (0));

    // And a fling must not survive from an earlier release into a later Tap.
    cls.press(pt(0, 0), 2000);
    cls.move(pt(300, 0), 2100);
    CHECK((cls.release(2110)) == (Gesture::Fling));
    cls.press(pt(400, 400), 3000);
    CHECK((cls.release(3010)) == (Gesture::Tap));
    CHECK((cls.flingSpeedPxPerSec()) == (0));
}

// ---- double-tap window cancelled by a physical gesture -------------------

void testEnterDragCancelsDoubleTapWindow()
{
    GestureClassifier cls;
    CHECK((feedTap(cls, 0, 100)) == (Gesture::Tap));
    CHECK((cls.press(pt(200, 200), 200)) == (Gesture::None));
    CHECK((cls.move(pt(210, 200), 300)) == (Gesture::Drag));
    CHECK(!cls.doubleTapWindowOpen(300));
    CHECK((cls.release(400)) == (Gesture::Drag));
    // 440 ms is 340 ms after the first Tap: inside the window, so this is only a
    // plain Tap because the drag invalidated it.
    CHECK((feedTap(cls, 420, 440)) == (Gesture::Tap));
}

void testEnterHoldCancelsDoubleTapWindow()
{
    GestureClassifier cls;
    CHECK((feedTap(cls, 0, 100)) == (Gesture::Tap));
    CHECK(cls.doubleTapWindowOpen(200));
    cls.press(pt(100, 100), 150);
    CHECK((cls.tick(650)) == (Gesture::Hold));
    CHECK(!cls.doubleTapWindowOpen(650));
    CHECK((cls.release(700)) == (Gesture::Hold));
    CHECK((feedTap(cls, 720, 760)) == (Gesture::Tap));
}

// ---- Pat (section 10.1) --------------------------------------------------------

// The zone maths is a predicate rather than a call-site re-derivation, so it is
// worth its own boundaries: the top edge inclusive, the 1/3 line exclusive, and a
// degenerate rect having no head at all.
void testHeadZonePredicate()
{
    CHECK(gesture::isHeadZoneY(100, 100, 360));
    CHECK(gesture::isHeadZoneY(219, 100, 360));
    CHECK(!gesture::isHeadZoneY(220, 100, 360));
    CHECK(!gesture::isHeadZoneY(99, 100, 360));
    CHECK(!gesture::isHeadZoneY(459, 100, 360));
    CHECK(!gesture::isHeadZoneY(0, 0, 0));
    CHECK(!gesture::isHeadZoneY(0, 0, -40));
}

void testPatPositiveTrajectory()
{
    GestureClassifier cls;
    CHECK((feedRub(cls, 25, true)) == (1));
    CHECK((cls.lastGesture()) == (Gesture::Pat));
    // One emission per completed rub: the counters are consumed, so continuous
    // back-and-forth has to build another two turns before the next reaction.
    CHECK((cls.patReversalCount()) == (0));
    CHECK(!cls.isPatTracking());
    CHECK((cls.hoverMove(pt(120, 20), 400, true)) == (Gesture::None));
    CHECK(cls.isPatTracking());
}

void testPatRejectedWithoutHeadZone()
{
    GestureClassifier cls;
    CHECK((feedRub(cls, 25, false)) == (0));
    CHECK(!cls.isPatTracking());
    CHECK((cls.patReversalCount()) == (0));
    CHECK((cls.lastGesture()) == (Gesture::None));
}

// Fails ONLY the reversal count: both strokes are long enough and the whole motion
// is 325 ms, so one turn out and back is not a rub.
void testPatRejectedByTooFewReversals()
{
    GestureClassifier cls;
    int pats = 0;
    qint64 t = 0;
    for (qint64 x = 100; x <= 160; x += 10) {
        if (cls.hoverMove(pt(x, 20), t, true) == Gesture::Pat) {
            ++pats;
        }
        t += 25;
    }
    for (qint64 x = 150; x >= 100; x -= 10) {
        if (cls.hoverMove(pt(x, 20), t, true) == Gesture::Pat) {
            ++pats;
        }
        t += 25;
    }
    CHECK((pats) == (0));
    CHECK((cls.patReversalCount()) == (1));
    CHECK((cls.lastGesture()) == (Gesture::None));
}

// Fails ONLY the stroke length: turns are confirmed (15 px clears the 8 px
// hysteresis) but no stroke is longer than 20 px, so none of them counts.
void testPatRejectedByShortStrokes()
{
    GestureClassifier cls;
    int pats = 0;
    qint64 t = 0;
    for (int round = 0; round < 3; ++round) {
        for (qint64 x = 100; x <= 115; x += 5) {
            if (cls.hoverMove(pt(x, 20), t, true) == Gesture::Pat) {
                ++pats;
            }
            t += 25;
        }
        for (qint64 x = 110; x >= 100; x -= 5) {
            if (cls.hoverMove(pt(x, 20), t, true) == Gesture::Pat) {
                ++pats;
            }
            t += 25;
        }
    }
    CHECK((pats) == (0));
    CHECK((cls.patReversalCount()) == (0));
    CHECK((cls.patStrokeLengthPx()) < (gesture::kPatMinStrokePx));
}

// Sub-hysteresis jitter must not even register as a direction change; this is the
// case the 8 px constant exists for.
void testPatRejectedBySamplingNoise()
{
    GestureClassifier cls;
    int pats = 0;
    for (int i = 0; i < 20; ++i) {
        const qint64 x = (i % 2 == 0) ? 100 : 104;
        if (cls.hoverMove(pt(x, 20), qint64(i) * 25, true) == Gesture::Pat) {
            ++pats;
        }
    }
    CHECK((pats) == (0));
    CHECK((cls.patReversalCount()) == (0));
    CHECK((cls.lastGesture()) == (Gesture::None));
}

// Fails ONLY the time budget: the identical trajectory at 120 ms per sample runs
// 1560 ms, over the 1.5 s limit, and the stale window restarts the count instead of
// vetoing forever.
void testPatRejectedByTimeout()
{
    GestureClassifier slow;
    CHECK((feedRub(slow, 120, true)) == (0));
    CHECK((slow.patReversalCount()) < (gesture::kPatMinReversals));
    CHECK(slow.isPatTracking());

    GestureClassifier fast;
    CHECK((feedRub(fast, 25, true)) == (1));
}

// section 10.1's key separation: Pat is the hover-state gesture, Drag is the pressed one.
// Rubbing while holding the button down is a drag, never a pat.
void testPatIgnoredWhilePressed()
{
    GestureClassifier cls;
    cls.press(pt(100, 20), 0);
    CHECK((feedRub(cls, 25, true)) == (0));
    CHECK((cls.patReversalCount()) == (0));
    CHECK((cls.release(400)) == (Gesture::Tap));
    CHECK((feedRub(cls, 25, true)) == (1));
    CHECK((cls.lastGesture()) == (Gesture::Pat));
}

// A press interrupts the hover statistics, so the second half of a broken-off rub
// cannot complete a gesture on its own.
void testInterruptedRubDoesNotChain()
{
    GestureClassifier cls;
    int pats = 0;
    qint64 t = 0;
    for (qint64 x = 100; x <= 160; x += 10) {
        if (cls.hoverMove(pt(x, 20), t, true) == Gesture::Pat) {
            ++pats;
        }
        t += 25;
    }
    cls.press(pt(160, 20), t);
    CHECK((pats) == (0));
    CHECK((cls.patReversalCount()) == (0));
    CHECK(!cls.isPatTracking());
    cls.release(t + 10);
    // Now the mirror of the first half: one stroke back and one turn. That is a
    // single reversal from a restarted sequence, not the second of a chain.
    CHECK((feedRubTail(cls)) == (0));
}

// ---- reset ---------------------------------------------------------------

void testResetClearsEveryInteraction()
{
    GestureClassifier cls;
    cls.press(pt(100, 100), 0);
    cls.move(pt(200, 100), 100);
    feedTap(cls, 300, 350);
    cls.hoverMove(pt(100, 20), 400, true);
    cls.reset();
    CHECK(!cls.isPressed());
    CHECK(!cls.isDragging());
    CHECK(!cls.isHolding());
    CHECK(!cls.isPatTracking());
    CHECK((cls.patReversalCount()) == (0));
    CHECK((cls.flingSpeedPxPerSec()) == (0));
    CHECK((cls.release(500)) == (Gesture::None));
    CHECK(!cls.doubleTapWindowOpen(500));
}

// ---- section 4.2 upper-tier cooldown (behaviour/AttentionRules.h) ----------
// After a tier sheet has played, taps inside the 20 s window do not re-trigger
// the tier reaction: the ledger keeps counting, only the theatrical repeat is
// suppressed. Both edges of the window are pinned, the "never cooled" sentinel
// and the clock-re-arm case (now < last: released, not stuck cooling), and the
// no-extension semantics Pet relies on (the stamp stays at the sheet, so the
// first tap past 20 s always releases the cooldown no matter how many taps
// landed inside the window).
void testTierCooldown()
{
    using attention::kTierReactionCooldownMs;
    using attention::tierCooldownActive;

    CHECK((kTierReactionCooldownMs) == (20000));

    const qint64 sheetAt = 100000;
    // no tier reaction has ever played: never cooling
    CHECK(!tierCooldownActive(sheetAt, -1));
    CHECK(!tierCooldownActive(sheetAt, -200000));

    // the window is strictly less than 20 s after the sheet
    CHECK(tierCooldownActive(sheetAt, sheetAt));
    CHECK(tierCooldownActive(sheetAt + 1, sheetAt));
    CHECK(tierCooldownActive(sheetAt + 19999, sheetAt));
    CHECK(!tierCooldownActive(sheetAt + 20000, sheetAt));  // boundary: released
    CHECK(!tierCooldownActive(sheetAt + 20001, sheetAt));

    // the stamp stays at the sheet: later taps neither extend nor restart it
    CHECK(!tierCooldownActive(sheetAt + 45000, sheetAt));

    // clock re-armed between sheet and now: released, not stuck cooling forever
    CHECK(!tierCooldownActive(0, sheetAt));
}

} // namespace

int tst_gestures()
{
    const int before = tst::failCount();
    testConstants();
    testInitialState();
    testStrayEventsWithoutPress();
    testPressPlaysNothing();
    testTapIsImmediateAndShortCircuitsFling();
    testTapAfterStillnessBelowHoldThreshold();
    testDoubleTapUpgradesWithinWindow();
    testDoubleTapWindowIsStrict();
    testDoubleTapWindowQuery();
    testDragNeedsSixPixels();
    testDragIsStickyAcrossTheOrigin();
    testHoldNeedsFiveHundredMilliseconds();
    testHoldSurvivesSubThresholdMotion();
    testHoldGivesWayToDrag();
    testFlingNeedsTwoHundredFiftyPixelsPerSecond();
    testFlingCarriesCompanionData();
    testSlowDragReleaseIsNotFling();
    testEnterDragCancelsDoubleTapWindow();
    testEnterHoldCancelsDoubleTapWindow();
    testHeadZonePredicate();
    testPatPositiveTrajectory();
    testPatRejectedWithoutHeadZone();
    testPatRejectedByTooFewReversals();
    testPatRejectedByShortStrokes();
    testPatRejectedBySamplingNoise();
    testPatRejectedByTimeout();
    testPatIgnoredWhilePressed();
    testInterruptedRubDoesNotChain();
    testResetClearsEveryInteraction();
    testTierCooldown();
    return tst::failCount() - before;
}
