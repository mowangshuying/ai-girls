#pragma once

#include <QtGlobal>

// ---------------------------------------------------------------------------
// OverridePolicy.h -- the truncatable override of docs/ai-girls-design.md §4.4, plus the
// truncate/defer split §4.5 derives from it.
//
// THE PROBLEM (§4.4): all 106 sheets are 10.0 s per round and onTick() only hands
// the stage back at a round boundary, so one tap owns the pet for ten seconds and
// every interaction during a long performance is drowned.
//
// THE FIX: an override declares three things -- who it is (§4.5 level), how long
// it must own the stage before it may be cut off, and whether it may be cut off at
// all -- and onTick() consults them instead of waiting for frame 0.
//
// THE SEMANTIC THAT IS EASIEST TO GET WRONG, stated twice because the cost of
// forgetting it is the exact bug this header exists to fix:
//
//   minHoldMs is the EARLIEST MOMENT AN INTERRUPTION IS ALLOWED.
//   It is not a playback duration and not a deadline.
//
// Reaching minHoldMs must never end an override by itself. Uninterrupted, an
// override runs its full round, because otherwise the assets are only ever seen
// for their first 3 s and §4.4's complaint about wasted content comes right back.
//
// CONSTRAINTS -- the same list as src/behaviour/GestureClassifier.h: no QObject,
// no Q_OBJECT, no QWidget, no QTimer, no I/O, no logging. Header-only and
// Qt6::Core-only, so tests/tst_override.cpp compiles it with nothing to link.
//
// The clock stays the caller's: heldMs is a parameter, and a test can sit an
// override at 2999 ms forever without sleeping for a second.
// ---------------------------------------------------------------------------

namespace override_policy {

// §4.5's five levels, numbered P1..P5 so the comparisons read the way the
// document's matrix reads them. "pending > current" means the request may cut in.
enum class Level {
    Ambient = 1,   // P1: idle / play / talent / walk
    Scheduled = 2, // P2: time-of-day, festival, meal window
    Reactive = 3,  // P3: Tap / DoubleTap / Pat emotional reactions
    Physical = 4,  // P4: Drag / Hold / Fling -- the hand is on the pet
    Explicit = 5,  // P5: the user picked this action from the menu
};

// ---- §4.4's value table ---------------------------------------------------

inline constexpr qint64 kAmbientMinHoldMs = 3000;   // P1 long performance
inline constexpr qint64 kScheduledMinHoldMs = 3000; // P2 seasonal / meal
inline constexpr qint64 kReactiveMinHoldMs = 1200;  // P3 reaction
// P4 leaves minHold blank in §4.4's table because it is never interruptible. Zero
// sentinel: held >= 0 is always true, so a policy that was built by mistake can
// still never truncate -- the fail-closed half is interruptible, not the number.
inline constexpr qint64 kPhysicalMinHoldMs = 0;
// P5 is base (baseFile_), not an override, so §4.4 gives it no row. Should a
// caller ever want one, it yields last and only on a full round.
inline constexpr qint64 kExplicitMinHoldMs = 3000;

// §10.1 pins Pat to P3 with these two values; naming them keeps the wiring
// session from re-deriving them from the table by hand.
inline constexpr Level kPatLevel = Level::Reactive;
inline constexpr qint64 kPatMinHoldMs = kReactiveMinHoldMs;
inline constexpr bool kPatInterruptible = true;

// A set of §4.4 attributes for the override currently holding the stage.
struct OverridePolicy {
    Level level = Level::Reactive;
    qint64 minHoldMs = kReactiveMinHoldMs;
    bool interruptible = true;

    // ---- the §4.4 rows, by source -----------------------------------------

    // P1 ambient long performance (play / talent).
    static OverridePolicy ambient()
    {
        return {Level::Ambient, kAmbientMinHoldMs, true};
    }
    // P2 scheduled (seasonal / meal window).
    static OverridePolicy scheduled()
    {
        return {Level::Scheduled, kScheduledMinHoldMs, true};
    }
    // P3 reactive emotion sheet, and §10.1's Pat.
    static OverridePolicy reactive()
    {
        return {Level::Reactive, kReactiveMinHoldMs, true};
    }
    // P4 the drag loop: the hand is still on the pet. Never cut off.
    static OverridePolicy physical()
    {
        return {Level::Physical, kPhysicalMinHoldMs, false};
    }
    // P5, for completeness (see kExplicitMinHoldMs above).
    static OverridePolicy explicitChoice()
    {
        return {Level::Explicit, kExplicitMinHoldMs, true};
    }

    // ---- the three names from §4.4's pseudo-code --------------------------

    // "heldEnough": the minHold gate is open. NOT "time to hand back".
    bool heldEnough(qint64 heldMs) const { return heldMs >= minHoldMs; }

    // "preempted": the waiting request outranks this one. Strictly greater -- the
    // matrix truncates only for a higher level, so a same-level request waits for
    // the round to end (otherwise one tap could cancel the tap already playing).
    static bool preempted(Level current, Level pending) { return pending > current; }

    // ---- the decision ----------------------------------------------------

    // The single core predicate: given how long the stage has been held, what is
    // waiting, and whether the sheet just completed a round -- hand the stage
    // back?
    //
    //   fullRound || (heldEnough && preempted && interruptible)
    //
    // fullRound dominates because it is not an interruption at all: frame 0 of
    // base is reached anyway, so handing off there is the normal path and costs
    // nothing (§4.4's closing note: the switch reads as a cut, not a jump, so no
    // frame alignment is required).
    bool shouldHandOff(qint64 heldMs, Level pending, bool fullRound) const
    {
        if (fullRound) {
            return true;
        }
        if (!interruptible) {
            return false;
        }
        return heldEnough(heldMs) && preempted(level, pending);
    }

    // §4.5 splits truncation into two outcomes, and the caller must know which one
    // it is holding:
    //   mayTruncateNow -> hand back this tick, then start the request;
    //   mustDefer      -> do NOT drop the request; park it and run it as soon as
    //                     minHold is satisfied (§4.5 parks the request and runs it once
    //                     the gate opens). Dropping it would silently eat a tap.
    bool mayTruncateNow(qint64 heldMs, Level pending) const
    {
        return interruptible && heldEnough(heldMs) && preempted(level, pending);
    }

    bool mustDefer(qint64 heldMs, Level pending) const
    {
        return interruptible && preempted(level, pending) && !heldEnough(heldMs);
    }

    // A request that cannot truncate and cannot be deferred can only be refused
    // (P4 Held / P4 Flying rejecting P1..P3 in §4.5's matrix).
    bool willNeverYield() const { return !interruptible; }
};

} // namespace override_policy
