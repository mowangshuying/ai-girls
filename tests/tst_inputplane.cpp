// tst_inputplane -- the two input-surface rules of phase 3: the click-through grace window
// (design doc 10.2) and the wheel size ladder (10.3), acceptance rows 11.2.
//
// This file is deliberately ASCII-only, like tst_blacklist.cpp: the assertions are
// developer-facing, and staying ASCII keeps them independent of the /utf-8 flag.
//
// Zero file IO and no widgets, which is the whole point of the split: both headers answer
// questions about an injected clock or an index, so the promises that actually hurt when they
// break -- "15 seconds, not 14999, not 15001", "the ends clamp, they never wrap" -- are
// checkable here without a window, a screen, a real timer or a mouse. The rendering and the
// window-stack side stay on the CLI channels (--menu-tree, synthetic wheel + GetWindowRect).
//
// What is pinned down below:
// - both sides of the grace boundary, including the exact 15000 ms instant, because an
//   off-by-one there either strands the pet unclickable early or never makes it click-through
//   at all, and neither is recoverable from inside a transparent window;
// - the clock-rollback fail-safe, and INT64_MAX, so the arithmetic cannot overflow into
//   "transparent";
// - that disabling restores clickability at once, and that a re-enable starts a FRESH window
//   instead of inheriting a stale deadline;
// - the ladder's clamping contract in both directions, plus the number of events that change
//   anything, which is what proves there is no wrap-around hiding in the loop.

#include "TestHarness.h"

#include <cstdint>

#include <QtGlobal>
#include <QVector>

#include "behaviour/ClickThrough.h"
#include "behaviour/ScrollScale.h"

namespace {

using clickthrough::ClickThrough;
using clickthrough::kClickThroughGraceMs;

// The size ladder Pet currently ships. Kept here as the arithmetic's input, not as a second
// source of truth: ScrollScale owns no table, so a change to Pet's sizeValues_ cannot silently
// invalidate any assertion below -- it only changes the numbers fed in.
const QVector<qreal> kLadder = {0.20, 0.26, 0.32, 0.42, 0.55};
const int kRungs = 5;

// ---------------------------------------------------------------- ClickThrough

void testGraceConstant()
{
    CHECK_MSG(kClickThroughGraceMs == 15000, "grace window is 15 seconds (15000 ms)");
    CHECK_MSG(clickthrough::kNotEnabled < 0, "the never-enabled sentinel is negative, so it cannot alias a timestamp");
}

void testNeverEnabledIsOpaque()
{
    const ClickThrough state;
    CHECK_MSG(!state.isRequested(), "a fresh state is not requested");
    CHECK_MSG(state.enabledAtMs() == clickthrough::kNotEnabled, "a fresh state records no enable time");
    CHECK_MSG(!state.isTransparentAt(0), "never enabled is not transparent at time zero");
    CHECK_MSG(!state.isTransparentAt(kClickThroughGraceMs * 100), "never enabled is not transparent much later either");
    CHECK_MSG(state.graceRemainingAt(0) == 0, "never enabled has no grace left to arm a timer for");
    CHECK_MSG(!clickthrough::isTransparentFor(clickthrough::kNotEnabled, 1000000),
              "predicate: never enabled never blocks input");
}

void testGraceBoundary()
{
    const qint64 start = 1700000000000;
    CHECK_MSG(!clickthrough::isTransparentFor(start, start), "transparent at the very instant of enabling: no");
    CHECK_MSG(!clickthrough::isTransparentFor(start, start + 1), "one millisecond in, still clickable");
    CHECK_MSG(!clickthrough::isTransparentFor(start, start + kClickThroughGraceMs - 1),
              "14999 ms in, still clickable");
    CHECK_MSG(clickthrough::isTransparentFor(start, start + kClickThroughGraceMs),
              "15000 ms in, transparent: the window is half-open");
    CHECK_MSG(clickthrough::isTransparentFor(start, start + kClickThroughGraceMs + 1),
              "15001 ms in, transparent");
    CHECK_MSG(!clickthrough::isTransparentFor(start, start - 1),
              "a clock rolled back one millisecond stays clickable");
    CHECK_MSG(!clickthrough::isTransparentFor(start, 0), "a clock far in the past stays clickable");
    CHECK_MSG(clickthrough::isTransparentFor(start, INT64_MAX), "INT64_MAX is transparent without overflowing");
}

void testStateFollowsClock()
{
    const qint64 start = 1700000000000;
    ClickThrough state;
    state.enable(start);
    CHECK_MSG(state.isRequested(), "an enabled state is requested");
    CHECK_MSG(state.enabledAtMs() == start, "an enabled state remembers when it was turned on");
    CHECK_MSG(!state.isTransparentAt(start), "not transparent at the enable instant");
    CHECK_MSG(!state.isTransparentAt(start + kClickThroughGraceMs - 1),
              "not transparent one millisecond before the deadline");
    CHECK_MSG(state.isTransparentAt(start + kClickThroughGraceMs), "transparent exactly at the deadline");
    CHECK_MSG(state.graceRemainingAt(start) == kClickThroughGraceMs, "the full window is left at the enable instant");
    CHECK_MSG(state.graceRemainingAt(start + 5000) == kClickThroughGraceMs - 5000, "the grace countdown moves");
    CHECK_MSG(state.graceRemainingAt(start + kClickThroughGraceMs - 1) == 1, "one millisecond left at the edge");
    CHECK_MSG(state.graceRemainingAt(start + kClickThroughGraceMs) == 0, "no grace left at the deadline");
    CHECK_MSG(state.graceRemainingAt(start - 1000) == kClickThroughGraceMs, "a rolled-back clock reads the full window");
}

void testDisableRestoresClicks()
{
    const qint64 start = 1700000000000;
    ClickThrough state;
    state.enable(start);
    CHECK_MSG(state.isTransparentAt(start + kClickThroughGraceMs + 1), "transparent while enabled past the deadline");
    state.disable();
    CHECK_MSG(!state.isRequested(), "a disabled state is not requested");
    CHECK_MSG(!state.isTransparentAt(start + kClickThroughGraceMs + 1), "disabling restores clicks at once");
    CHECK_MSG(state.enabledAtMs() == clickthrough::kNotEnabled, "a disabled state forgets the deadline");
    CHECK_MSG(state.graceRemainingAt(start) == 0, "a disabled state has nothing for a timer to wait for");
    // Re-enabling is a fresh request to be touchable, not a continuation of the old one.
    state.enable(start + kClickThroughGraceMs * 2);
    CHECK_MSG(state.isRequested(), "re-enabling is requested again");
    CHECK_MSG(!state.isTransparentAt(start + kClickThroughGraceMs * 2), "re-enabling starts a fresh grace window");
    CHECK_MSG(state.isTransparentAt(start + kClickThroughGraceMs * 3 + 1), "and the fresh window ends on its own deadline");
}

// ---------------------------------------------------------------- ScrollScale

void testStepUpAndDown()
{
    CHECK_MSG(scrollscale::stepRung(2, +1, kRungs) == 3, "stepping up moves one rung");
    CHECK_MSG(scrollscale::stepRung(2, -1, kRungs) == 1, "stepping down moves one rung");
    CHECK_MSG(scrollscale::stepRung(2, 120, kRungs) == 3, "a full wheel notch still steps exactly one rung");
    CHECK_MSG(scrollscale::stepRung(2, -120, kRungs) == 1, "a full notch down still steps exactly one rung");
    CHECK_MSG(scrollscale::stepRung(2, 0, kRungs) == 2, "a zero delta is a no-op");
    CHECK_MSG(scrollscale::stepRung(0, +1, 1) == 0, "a single-rung ladder never moves");
}

void testEndsClamp()
{
    // The rule the design insists on: the ends stop, they do not loop.
    CHECK_MSG(scrollscale::stepRung(4, +1, kRungs) == 4, "the top rung stays at the top");
    CHECK_MSG(scrollscale::stepRung(4, 100000, kRungs) == 4, "a hundred notches at the top stay at the top");
    CHECK_MSG(scrollscale::stepRung(0, -1, kRungs) == 0, "the bottom rung stays at the bottom");
    CHECK_MSG(scrollscale::stepRung(0, -100000, kRungs) == 0, "a hundred notches at the bottom stay at the bottom");

    // Walking the whole ladder is where a wrap would hide. 20 events from the middle of a
    // 5-rung ladder: 2 of them change anything (2 -> 3, 3 -> 4), the other 18 are no-ops.
    int index = 2;
    int changes = 0;
    for (int i = 0; i < 20; ++i) {
        const int next = scrollscale::stepRung(index, +1, kRungs);
        if (next != index) {
            ++changes;
        }
        index = next;
    }
    CHECK_MSG(index == 4, "twenty upward steps end on the top rung");
    CHECK_MSG(changes == 2, "and change the rung exactly twice: 2 -> 3 -> 4");

    // 20 events back down from the top: 4 of them change anything (4 -> 3 -> 2 -> 1 -> 0),
    // the other 16 are no-ops, and the last one is the bottom rung, not the top.
    int downs = 0;
    for (int i = 0; i < 20; ++i) {
        const int next = scrollscale::stepRung(index, -1, kRungs);
        if (next != index) {
            ++downs;
        }
        index = next;
    }
    CHECK_MSG(index == 0, "twenty downward steps end on the bottom rung, never wrapping to the top");
    CHECK_MSG(downs == 4, "and change the rung exactly four times: 4 -> 3 -> 2 -> 1 -> 0");
}

void testInvalidIndexAndCount()
{
    // nearestRung() answers -1 when it finds nothing, and an index can go stale if the table
    // ever changes size. Both must produce a valid rung rather than an out-of-range read.
    CHECK_MSG(scrollscale::stepRung(-1, +1, kRungs) == 1, "an unknown rung stepping up is clamped to the bottom first, then steps");
    CHECK_MSG(scrollscale::stepRung(-1, -1, kRungs) == 0, "an unknown rung stepping down lands on the bottom rung");
    CHECK_MSG(scrollscale::stepRung(-7, +1, kRungs) == 1, "a deeply negative index is repaired the same way");
    CHECK_MSG(scrollscale::stepRung(99, -1, kRungs) == 3, "an index past the top is clamped, then stepped down");
    CHECK_MSG(scrollscale::stepRung(99, +1, kRungs) == 4, "an index past the top stepping up lands on the top");
    CHECK_MSG(scrollscale::stepRung(0, 0, 0) == -1, "an empty ladder has no rung");
    CHECK_MSG(scrollscale::stepRung(2, +1, 0) == -1, "stepping up an empty ladder stays unset");
    CHECK_MSG(scrollscale::stepRung(2, +1, -5) == -1, "a negative count is treated as no ladder");
}

void testNearestRung()
{
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.20) == 0, "an exact hit on the first rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.32) == 2, "the default persisted scale finds its own rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.55) == 4, "an exact hit on the top rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.0) == 0, "a scale below the ladder clamps to the bottom rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 5.0) == 4, "a scale above the ladder clamps to the top rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.24) == 1, "an off-ladder 0.24 reads as the 0.26 rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.30) == 2, "an off-ladder 0.30 reads as the 0.32 rung");
    CHECK_MSG(scrollscale::nearestRung(kLadder, 0.50) == 4, "an off-ladder 0.50 reads as the 0.55 rung");
    CHECK_MSG(scrollscale::nearestRung(QVector<qreal>(), 0.32) == -1, "an empty ladder has no nearest rung");
}

void testLadderWalkMatchesTheMenu()
{
    // End to end on the shipped numbers: what the wheel does from the default scale must be
    // the same walk the size submenu offers, one rung at a time, stopping at the ends.
    int index = scrollscale::nearestRung(kLadder, 0.32);
    index = scrollscale::stepRung(index, +1, kRungs);
    CHECK_MSG(qAbs(kLadder.at(index) - 0.42) < 1e-9, "one notch up from the default is 42%");
    index = scrollscale::stepRung(index, +1, kRungs);
    CHECK_MSG(qAbs(kLadder.at(index) - 0.55) < 1e-9, "two notches up from the default is the top size");
    index = scrollscale::stepRung(index, +1, kRungs);
    CHECK_MSG(qAbs(kLadder.at(index) - 0.55) < 1e-9, "a third notch up does not loop back to the smallest");
    for (int i = 0; i < 10; ++i) {
        index = scrollscale::stepRung(index, -1, kRungs);
    }
    CHECK_MSG(qAbs(kLadder.at(index) - 0.20) < 1e-9, "ten notches down end at the smallest size");
    CHECK_MSG(scrollscale::stepRung(index, -1, kRungs) == index, "and stay there");
}

} // namespace

int tst_inputplane()
{
    const int before = tst::failCount();

    testGraceConstant();
    testNeverEnabledIsOpaque();
    testGraceBoundary();
    testStateFollowsClock();
    testDisableRestoresClicks();

    testStepUpAndDown();
    testEndsClamp();
    testInvalidIndexAndCount();
    testNearestRung();
    testLadderWalkMatchesTheMenu();

    return tst::failCount() - before;
}
