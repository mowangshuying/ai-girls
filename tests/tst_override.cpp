// Unit tests for src/behaviour/OverridePolicy.h: the truncatable override from
// design doc section 4.4 and the truncate/defer split of section 4.5.
//
// Pure: no clocks, no files, no Qt GUI. heldMs is a parameter, so the whole
// 3000 ms / 1200 ms gate is exercised by integer arguments.
//
// Registered by tests/main.cpp (kSuites) during integration; this file does not
// own a main().

#include "TestHarness.h"

#include <cstdint>

#include "behaviour/OverridePolicy.h"

namespace {

using override_policy::Level;
using override_policy::OverridePolicy;

// The five levels in matrix order, for the exhaustive loops.
const Level kAllLevels[] = {Level::Ambient, Level::Scheduled, Level::Reactive,
                            Level::Physical, Level::Explicit};
const int kLevelCount = 5;

// The four doc 4.4 rows, in table order.
OverridePolicy rowAmbient() { return OverridePolicy::ambient(); }
OverridePolicy rowScheduled() { return OverridePolicy::scheduled(); }
OverridePolicy rowReactive() { return OverridePolicy::reactive(); }
OverridePolicy rowPhysical() { return OverridePolicy::physical(); }

// A number comfortably past every minHold in the table.
const qint64 kHeld = 100000;

// ---------------------------------------------------------------------------
// The level ladder
// ---------------------------------------------------------------------------

void testLevelNumbers()
{
    CHECK(static_cast<int>(Level::Ambient) == 1);
    CHECK(static_cast<int>(Level::Scheduled) == 2);
    CHECK(static_cast<int>(Level::Reactive) == 3);
    CHECK(static_cast<int>(Level::Physical) == 4);
    CHECK(static_cast<int>(Level::Explicit) == 5);
}

void testLevelOrdering()
{
    CHECK(Level::Ambient < Level::Scheduled);
    CHECK(Level::Scheduled < Level::Reactive);
    CHECK(Level::Reactive < Level::Physical);
    CHECK(Level::Physical < Level::Explicit);
}

// ---------------------------------------------------------------------------
// The doc 4.4 value table
// ---------------------------------------------------------------------------

void testAmbientRow()
{
    const OverridePolicy p = rowAmbient();
    CHECK(p.level == Level::Ambient);
    CHECK(p.minHoldMs == 3000);
    CHECK(p.minHoldMs == override_policy::kAmbientMinHoldMs);
    CHECK(p.interruptible == true);
}

void testScheduledRow()
{
    const OverridePolicy p = rowScheduled();
    CHECK(p.level == Level::Scheduled);
    CHECK(p.minHoldMs == 3000);
    CHECK(p.minHoldMs == override_policy::kScheduledMinHoldMs);
    CHECK(p.interruptible == true);
}

void testReactiveRow()
{
    const OverridePolicy p = rowReactive();
    CHECK(p.level == Level::Reactive);
    CHECK(p.minHoldMs == 1200);
    CHECK(p.minHoldMs == override_policy::kReactiveMinHoldMs);
    CHECK(p.interruptible == true);
}

void testPhysicalRow()
{
    // The drag loop: the hand is still on the pet, so it is not interruptible.
    const OverridePolicy p = rowPhysical();
    CHECK(p.level == Level::Physical);
    CHECK(p.interruptible == false);
    CHECK(p.willNeverYield() == true);
    CHECK(p.minHoldMs == override_policy::kPhysicalMinHoldMs);
}

void testExplicitRow()
{
    // P5 is base rather than an override; the row exists for completeness.
    const OverridePolicy p = OverridePolicy::explicitChoice();
    CHECK(p.level == Level::Explicit);
    CHECK(p.minHoldMs == override_policy::kExplicitMinHoldMs);
    CHECK(p.interruptible == true);
}

void testDefaultConstructedRow()
{
    // A policy nobody filled in behaves like a P3 reaction, and in particular is
    // not accidentally non-interruptible.
    const OverridePolicy p;
    CHECK(p.level == Level::Reactive);
    CHECK(p.minHoldMs == 1200);
    CHECK(p.interruptible == true);
}

void testPatRowMatchesSectionTenOne()
{
    // Section 10.1 pins Pat to P3, 1200 ms, interruptible.
    CHECK(override_policy::kPatLevel == Level::Reactive);
    CHECK(override_policy::kPatMinHoldMs == 1200);
    CHECK(override_policy::kPatInterruptible == true);
    CHECK(override_policy::kPatMinHoldMs == override_policy::kReactiveMinHoldMs);

    const OverridePolicy p = OverridePolicy{override_policy::kPatLevel,
                                           override_policy::kPatMinHoldMs,
                                           override_policy::kPatInterruptible};
    CHECK(p.level == rowReactive().level);
    CHECK(p.minHoldMs == rowReactive().minHoldMs);
    CHECK(p.interruptible == rowReactive().interruptible);
}

// ---------------------------------------------------------------------------
// fullRound: the non-interrupting exit, always available
// ---------------------------------------------------------------------------

void testFullRoundHandsOffForEveryRow()
{
    const OverridePolicy rows[] = {rowAmbient(), rowScheduled(), rowReactive(),
                                   rowPhysical()};
    for (int i = 0; i < 4; ++i) {
        // Even at zero held time, and even for the row that can never be cut off.
        CHECK_MSG(rows[i].shouldHandOff(0, Level::Explicit, true),
                  "a completed round hands the stage back");
        // Even with nothing waiting and no rank advantage.
        CHECK(rows[i].shouldHandOff(0, Level::Ambient, true));
        CHECK(rows[i].shouldHandOff(kHeld, Level::Ambient, true));
    }
}

void testFullRoundIsNotAnInterruption()
{
    // The distinguishing case: the same held time and the same pending level,
    // which only fullRound can let through.
    CHECK(rowAmbient().shouldHandOff(0, Level::Ambient, true) == true);
    CHECK(rowAmbient().shouldHandOff(0, Level::Explicit, false) == false);
    CHECK(rowPhysical().shouldHandOff(kHeld, Level::Explicit, true) == true);
    CHECK(rowPhysical().shouldHandOff(kHeld, Level::Explicit, false) == false);
}

// ---------------------------------------------------------------------------
// The minHold gate
// ---------------------------------------------------------------------------

void testAmbientGateIsThreeSeconds()
{
    CHECK(rowAmbient().heldEnough(2999) == false);
    CHECK(rowAmbient().heldEnough(3000) == true);
    CHECK(rowAmbient().heldEnough(3001) == true);
    CHECK(rowAmbient().shouldHandOff(2999, Level::Explicit, false) == false);
    CHECK(rowAmbient().shouldHandOff(3000, Level::Explicit, false) == true);
    CHECK(rowAmbient().mayTruncateNow(2999, Level::Explicit) == false);
    CHECK(rowAmbient().mayTruncateNow(3000, Level::Explicit) == true);
}

void testScheduledGateIsThreeSeconds()
{
    CHECK(rowScheduled().heldEnough(2999) == false);
    CHECK(rowScheduled().heldEnough(3000) == true);
    CHECK(rowScheduled().shouldHandOff(2999, Level::Explicit, false) == false);
    CHECK(rowScheduled().shouldHandOff(3000, Level::Explicit, false) == true);
}

void testReactiveGateIsTwelveHundredMs()
{
    CHECK(rowReactive().heldEnough(1199) == false);
    CHECK(rowReactive().heldEnough(1200) == true);
    CHECK(rowReactive().heldEnough(1201) == true);
    CHECK(rowReactive().shouldHandOff(1199, Level::Physical, false) == false);
    CHECK(rowReactive().shouldHandOff(1200, Level::Physical, false) == true);
    CHECK(rowReactive().mayTruncateNow(1199, Level::Physical) == false);
    CHECK(rowReactive().mayTruncateNow(1200, Level::Physical) == true);
}

void testPhysicalGateIsOpenAtOnceButIrrelevant()
{
    // minHold 0 means heldEnough never blocks; what blocks is interruptible.
    CHECK(rowPhysical().heldEnough(0) == true);
    // A negative elapsed (clock rewind) never opens the gate: fail closed.
    // Behaviorally moot here because physical is not interruptible anyway.
    CHECK(rowPhysical().heldEnough(-1) == false);
    CHECK(rowPhysical().mayTruncateNow(kHeld, Level::Explicit) == false);
    CHECK(rowPhysical().shouldHandOff(kHeld, Level::Explicit, false) == false);
}

// ---------------------------------------------------------------------------
// minHold is a gate, not a deadline
// ---------------------------------------------------------------------------

void testReachingMinHoldDoesNotEndTheOverride()
{
    // Nothing waiting above it: the override runs its full round even long past
    // the gate. This is the bug the header exists to prevent.
    CHECK(rowAmbient().shouldHandOff(3000, Level::Ambient, false) == false);
    CHECK(rowAmbient().shouldHandOff(kHeld, Level::Ambient, false) == false);
    // Once the gate is open, a request strictly above the current level DOES
    // truncate — that is §4.4, not a violation of "minHold is not a deadline".
    CHECK(rowAmbient().shouldHandOff(kHeld, Level::Scheduled, false) == true);
    CHECK(rowScheduled().shouldHandOff(kHeld, Level::Scheduled, false) == false);
    CHECK(rowScheduled().shouldHandOff(kHeld, Level::Ambient, false) == false);
    CHECK(rowReactive().shouldHandOff(kHeld, Level::Reactive, false) == false);
    CHECK(rowReactive().shouldHandOff(kHeld, Level::Ambient, false) == false);
    CHECK(rowReactive().shouldHandOff(kHeld, Level::Scheduled, false) == false);
}

// ---------------------------------------------------------------------------
// preempted(): strictly greater, never greater-or-equal
// ---------------------------------------------------------------------------

void testSameLevelNeverPreempts()
{
    for (int i = 0; i < kLevelCount; ++i) {
        CHECK_MSG(OverridePolicy::preempted(kAllLevels[i], kAllLevels[i]) == false,
                  "a same-level request waits for the round instead of cutting in");
    }
}

void testTopLevelIsNeverPreempted()
{
    for (int i = 0; i < kLevelCount; ++i) {
        CHECK(OverridePolicy::preempted(Level::Explicit, kAllLevels[i]) == false);
    }
}

void testStrictlyHigherPreempts()
{
    CHECK(OverridePolicy::preempted(Level::Ambient, Level::Scheduled) == true);
    CHECK(OverridePolicy::preempted(Level::Ambient, Level::Explicit) == true);
    CHECK(OverridePolicy::preempted(Level::Scheduled, Level::Reactive) == true);
    CHECK(OverridePolicy::preempted(Level::Reactive, Level::Physical) == true);
    CHECK(OverridePolicy::preempted(Level::Physical, Level::Explicit) == true);
    // And lower never does.
    CHECK(OverridePolicy::preempted(Level::Explicit, Level::Ambient) == false);
    CHECK(OverridePolicy::preempted(Level::Physical, Level::Reactive) == false);
    CHECK(OverridePolicy::preempted(Level::Reactive, Level::Scheduled) == false);
    CHECK(OverridePolicy::preempted(Level::Scheduled, Level::Ambient) == false);
}

void testLowerPendingNeverTruncates()
{
    // For each interruptible row, every pending level at or below its own must not
    // truncate, no matter how long it has held. The table is written out flat -- one
    // row per (owner, pending) pair -- so the number of assertions here is exactly
    // 2 per pair and never depends on a branch.
    struct Pair {
        OverridePolicy owner;
        Level pending;
    };
    const Pair pairs[] = {
        {rowAmbient(), Level::Ambient},
        {rowScheduled(), Level::Ambient},
        {rowScheduled(), Level::Scheduled},
        {rowReactive(), Level::Ambient},
        {rowReactive(), Level::Scheduled},
        {rowReactive(), Level::Reactive},
    };
    CHECK_MSG((int)(sizeof(pairs) / sizeof(pairs[0])) == 6,
              "P1 covers one rank, P2 two, P3 three");
    for (int i = 0; i < 6; ++i) {
        // The gate is wide open at kHeld for all three rows, so the only thing that
        // can save these overrides is the strict ranking.
        CHECK(pairs[i].owner.mayTruncateNow(kHeld, pairs[i].pending) == false);
        CHECK(pairs[i].owner.mustDefer(kHeld, pairs[i].pending) == false);
    }
}

void testHigherPendingTruncatesOnceGateOpens()
{
    const OverridePolicy rows[] = {rowAmbient(), rowScheduled(), rowReactive()};
    for (int i = 0; i < 3; ++i) {
        CHECK_MSG(rows[i].shouldHandOff(rows[i].minHoldMs, Level::Explicit, false),
                  "gate open plus higher rank truncates");
        CHECK(rows[i].shouldHandOff(rows[i].minHoldMs - 1, Level::Explicit, false) == false);
    }
}

// ---------------------------------------------------------------------------
// P4 is the fail-closed row
// ---------------------------------------------------------------------------

void testPhysicalNeverTruncatesAtAnyPendingLevel()
{
    for (int i = 0; i < kLevelCount; ++i) {
        CHECK(rowPhysical().shouldHandOff(kHeld, kAllLevels[i], false) == false);
        CHECK(rowPhysical().mayTruncateNow(kHeld, kAllLevels[i]) == false);
        CHECK(rowPhysical().mustDefer(kHeld, kAllLevels[i]) == false);
    }
}

void testPhysicalStillYieldsOnAFullRound()
{
    // "Never interruptible" is about cutting a round short, not about holding the
    // stage forever.
    for (int i = 0; i < kLevelCount; ++i) {
        CHECK(rowPhysical().shouldHandOff(kHeld, kAllLevels[i], true) == true);
    }
}

// ---------------------------------------------------------------------------
// section 4.5: truncate now, or park the request -- never drop it
// ---------------------------------------------------------------------------

void testTruncateAndDeferPartition()
{
    // Exactly one of {may truncate now, must defer} for an interruptible row, and
    // neither for a row that will never yield. Three unconditional assertions per
    // iteration so the total is a plain product: 4 rows x 5 levels x 6 holds x 3.
    const OverridePolicy rows[] = {rowAmbient(), rowScheduled(), rowReactive(),
                                   rowPhysical()};
    const qint64 holds[] = {0, 1199, 1200, 2999, 3000, kHeld};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < kLevelCount; ++j) {
            for (int k = 0; k < 6; ++k) {
                const bool yields = !rows[i].willNeverYield();
                const bool higher = OverridePolicy::preempted(rows[i].level, kAllLevels[j]);
                const bool gate = rows[i].heldEnough(holds[k]);
                const bool now = rows[i].mayTruncateNow(holds[k], kAllLevels[j]);
                const bool defer = rows[i].mustDefer(holds[k], kAllLevels[j]);
                CHECK(!(now && defer));
                CHECK_MSG(now == (yields && higher && gate), "truncate iff all three");
                CHECK_MSG(defer == (yields && higher && !gate), "defer iff gate still shut");
            }
        }
    }
}

void testDeferExampleIsParkedNotLost()
{
    // A tap (P3) arrives 2 s into a P1 ambient performance: gate closed, so the
    // request is parked, and the same request truncates once the gate opens.
    CHECK(rowAmbient().mustDefer(2000, Level::Reactive) == true);
    CHECK(rowAmbient().mayTruncateNow(2000, Level::Reactive) == false);
    CHECK(rowAmbient().mustDefer(3000, Level::Reactive) == false);
    CHECK(rowAmbient().mayTruncateNow(3000, Level::Reactive) == true);
}

// ---------------------------------------------------------------------------
// Selected doc 4.5 matrix answers
// ---------------------------------------------------------------------------

void testMatrixAnswersFromTheDoc()
{
    // P4 Held refuses P3: the tap neither cuts in nor parks.
    CHECK(rowPhysical().shouldHandOff(1200, Level::Reactive, false) == false);
    CHECK(rowPhysical().mustDefer(1200, Level::Reactive) == false);
    // P4 (drag loop) refuses P3 the same way however long it has held.
    CHECK(rowPhysical().shouldHandOff(kHeld, Level::Reactive, false) == false);
    // P3 yields to P4 at the gate, and parks the P4 request before it.
    CHECK(rowReactive().shouldHandOff(1200, Level::Physical, false) == true);
    CHECK(rowReactive().shouldHandOff(1199, Level::Physical, false) == false);
    CHECK(rowReactive().mustDefer(1199, Level::Physical) == true);
    // P2 yields to P3 only after 3 s.
    CHECK(rowScheduled().shouldHandOff(2999, Level::Reactive, false) == false);
    CHECK(rowScheduled().shouldHandOff(3000, Level::Reactive, false) == true);
}

// ---------------------------------------------------------------------------
// The pseudo-code itself, transcribed
// ---------------------------------------------------------------------------

void testMatchesTheOnTickExpression()
{
    // Section 4.4's onTick() decision, written out exactly as the document writes
    // it, must agree with shouldHandOff() on every combination.
    struct Case {
        OverridePolicy policy;
        qint64 heldMs;
        Level pending;
        bool fullRound;
    };
    const Case cases[] = {
        {rowAmbient(), 0, Level::Explicit, false},
        {rowAmbient(), 2999, Level::Explicit, false},
        {rowAmbient(), 3000, Level::Explicit, false},
        {rowAmbient(), 3000, Level::Reactive, false},
        {rowAmbient(), 3000, Level::Ambient, false},
        {rowAmbient(), 10, Level::Explicit, true},
        {rowScheduled(), 3000, Level::Physical, false},
        {rowScheduled(), 100, Level::Explicit, false},
        {rowReactive(), 1199, Level::Physical, false},
        {rowReactive(), 1200, Level::Physical, false},
        {rowReactive(), 1200, Level::Reactive, false},
        {rowPhysical(), 0, Level::Explicit, false},
        {rowPhysical(), kHeld, Level::Explicit, false},
        {rowPhysical(), kHeld, Level::Explicit, true},
    };
    for (int i = 0; i < 14; ++i) {
        const Case &c = cases[i];
        const bool heldEnough = c.policy.heldEnough(c.heldMs);
        const bool preempted = OverridePolicy::preempted(c.policy.level, c.pending);
        const bool expected = c.fullRound ||
            (heldEnough && preempted && c.policy.interruptible);
        CHECK_MSG(c.policy.shouldHandOff(c.heldMs, c.pending, c.fullRound) == expected,
                  "shouldHandOff matches the onTick() expression");
    }
}

} // namespace

int tst_override()
{
    const int before = tst::failCount();

    testLevelNumbers();
    testLevelOrdering();
    testAmbientRow();
    testScheduledRow();
    testReactiveRow();
    testPhysicalRow();
    testExplicitRow();
    testDefaultConstructedRow();
    testPatRowMatchesSectionTenOne();

    testFullRoundHandsOffForEveryRow();
    testFullRoundIsNotAnInterruption();

    testAmbientGateIsThreeSeconds();
    testScheduledGateIsThreeSeconds();
    testReactiveGateIsTwelveHundredMs();
    testPhysicalGateIsOpenAtOnceButIrrelevant();

    testReachingMinHoldDoesNotEndTheOverride();

    testSameLevelNeverPreempts();
    testTopLevelIsNeverPreempted();
    testStrictlyHigherPreempts();
    testLowerPendingNeverTruncates();
    testHigherPendingTruncatesOnceGateOpens();

    testPhysicalNeverTruncatesAtAnyPendingLevel();
    testPhysicalStillYieldsOnAFullRound();

    testTruncateAndDeferPartition();
    testDeferExampleIsParkedNotLost();

    testMatrixAnswersFromTheDoc();
    testMatchesTheOnTickExpression();

    return tst::failCount() - before;
}
