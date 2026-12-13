#pragma once

#include <QtGlobal>

#include <algorithm>

// ---------------------------------------------------------------------------
// Affinity.h -- the long-term half of the two-layer mood of docs/ai?????????.md ??10.7.
//
// The short-term layer is the attention ledger in Pet (attentionDebt_: seconds, decays on
// its own, "you poked me too much"). This header is the other layer: a score that moves by
// whole interactions, is remembered across restarts, and tilts what the pet does on its own.
//
// The rules come from the reference project (insoulforge, read-only under 3rdparty/), taken
// as ideas only -- no code was copied (it is AGPL-3.0-only, see the compliance chapter):
//   - a score with a hard range, changed by bounded deltas and clamped on every write;
//   - a hot switch: while off nothing is scored, nothing is written, the history stays,
//     and the days spent off are NEVER made up for when it comes back on;
//   - a daily ledger: the missed days are settled in one pass, and settling twice on the
//     same day changes nothing (the second pass has no day left to look at).
//
// CONSTRAINTS -- same list as src/behaviour/OverridePolicy.h: no QObject, no Q_OBJECT, no
// QWidget, no QTimer, no I/O, no logging. Header-only, Qt6::Core-only. The calendar is the
// caller's: every function takes `today` as a day number (QDate::toJulianDay()), so a test
// can skip a pet across a week without sleeping.
// ---------------------------------------------------------------------------

namespace affinity {

// ---- the range (??10.7: 0-100, starts in the middle) ---------------------------

inline constexpr int kMin = 0;
inline constexpr int kMax = 100;
inline constexpr int kInitial = 50;

// "No day recorded yet". QDate::toJulianDay() of a real date is always positive.
inline constexpr int kNoDay = -1;

// ---- what moves the score (the ??10.7 table) ----------------------------------

enum class Event {
    Tap,            // a light tap
    Pat,            // a rub on the head
    HoldRelease,    // a long press let go
    DragGentle,     // dragged and put down without a throw
    FlingIntoEdge,  // thrown, and it bounced off a screen edge
    FatigueTier,    // the taps reached the annoyed tier of ??4.2
    MissedDay,      // a whole calendar day went by without any interaction
};

inline constexpr int kImpatientDebt = 3; // ??4.2: 3-5 taps in the ledger
inline constexpr int kAnnoyedDebt = 6;   // ??4.2: 6 and above

// The short-term tier a given ledger depth reads as. It belongs here because ??10.7 is the
// chapter that defines the two layers together; the ledger itself stays in Pet.
enum class Temper {
    Friendly = 0,
    Impatient = 1,
    Annoyed = 2,
};

inline Temper temperFor(int debt)
{
    if (debt >= kAnnoyedDebt) {
        return Temper::Annoyed;
    }
    return debt >= kImpatientDebt ? Temper::Impatient : Temper::Friendly;
}

// The fatigue penalty is charged when the ledger ENTERS the top tier, not on every tap
// inside it -- otherwise one annoyed streak would cost far more than the table says.
inline bool crossesAnnoyedTier(int debtBefore, int debtAfter)
{
    return debtBefore < kAnnoyedDebt && debtAfter >= kAnnoyedDebt;
}


// No single event may move the score by more than this, whatever the table says later.
inline constexpr int kMaxAbsDelta = 5;

inline int deltaFor(Event event)
{
    switch (event) {
    case Event::Tap:
        return 1;
    case Event::Pat:
        return 3;
    case Event::HoldRelease:
        return 2;
    case Event::DragGentle:
        return 1;
    case Event::FlingIntoEdge:
        return -2;
    case Event::FatigueTier:
        return -1;
    case Event::MissedDay:
        return -1;
    }
    return 0;
}

inline int boundedDelta(Event event)
{
    return std::clamp(deltaFor(event), -kMaxAbsDelta, kMaxAbsDelta);
}

inline int clampScore(int value)
{
    return std::clamp(value, kMin, kMax);
}

// ---- the state ----------------------------------------------------------------
//
// A plain value: every function below takes it by value and returns the next one, so a
// caller that wants to discard a change simply keeps the old one.

struct State {
    int score = kInitial;
    // The hot switch. Off means frozen: no scoring, no bookkeeping, nothing to persist.
    bool enabled = true;
    // Day ledger. Every day strictly before settledDay has already been looked at.
    int settledDay = kNoDay;
    // The most recent day on which the user interacted. A day equal to this one is not a
    // missed day, whatever else happened.
    int touchDay = kNoDay;
};

// ---- the two moves ------------------------------------------------------------

// One interaction on day `today`. While the switch is off this is the identity: the
// history keeps its value and nothing is written.
inline State touch(const State& state, Event event, int today)
{
    if (!state.enabled) {
        return state;
    }
    State next = state;
    next.score = clampScore(state.score + boundedDelta(event));
    next.touchDay = today;
    return next;
}

// Settles every day in (settledDay, today): a day without an interaction costs one point,
// a day that had one costs nothing. Call it whenever the calendar may have moved (launch,
// midnight, before recording an interaction) -- it is safe to call too often, because a
// second call on the same day finds no unsettled day and returns an equal state.
//
// The first call ever only plants the ledger at yesterday: a fresh install has missed
// nothing. A clock that went backwards unsettles nothing either.
//
// The bound below is what makes the promise in the header hold in BOTH directions: a
// wrong clock may cost the pet a day of decay at worst, never a burst of it. Without
// it, a ledger left months behind -- a dead CMOS battery corrected by NTP, a hand-set
// date, or a corrupted pet/affinityDays pair that reads back as some small integer --
// charges one point per missing day and walks the score from 50 down to kMin in a
// single call, permanently and with nothing in the log to explain it.
//
// Undercharging a genuinely long holiday is the deliberate cost of that bound: she
// comes back a little warmer than pure decay would leave her, rather than a stranger.
// The ledger still advances to the present, so normal decay resumes the next day.
inline constexpr int kMaxSettleDays = 7;

inline State settle(const State& state, int today)
{
    if (!state.enabled) {
        return state;
    }
    State next = state;
    if (next.settledDay == kNoDay) {
        next.settledDay = today - 1;
        return next;
    }
    int charged = 0;
    for (int day = next.settledDay + 1; day < today && charged < kMaxSettleDays; ++day) {
        if (day != next.touchDay) {
            next.score = clampScore(next.score + boundedDelta(Event::MissedDay));
            ++charged;
        }
    }
    if (today - 1 > next.settledDay) {
        next.settledDay = today - 1;
    }
    return next;
}

// ---- the hot switch -----------------------------------------------------------

// Turning it off freezes everything. Turning it back on restores the old score AND moves
// the ledger to yesterday, so the days just spent switched off are not replayed as a run
// of missed days -- the switch-off period is simply not made up for.
inline State withEnabled(const State& state, bool enabled, int today)
{
    State next = state;
    if (next.enabled == enabled) {
        return next;
    }
    next.enabled = enabled;
    if (enabled) {
        next.settledDay = std::max(next.settledDay, today - 1);
    }
    return next;
}


// What the orchestrator may read. While the switch is off it must not read the score at all
// (??10.7: "????????? ... ???????????????"), so it is handed the neutral middle instead.
inline int orchestratorScore(const State& state)
{
    return state.enabled ? state.score : kInitial;
}

// ---- the tilt: what the score does to the draw ---------------------------------
//
// The idle draw weighs three groups of sheets (see behaviour/IdleSchedule.h). The neutral
// group never moves. The warm group gains when the score is high, the aloof group gains
// when it is low, and the two never both gain: a pet cannot be clingy and standoffish in
// the same draw. The middle band (34..66) is deliberately flat -- the relationship has no
// lean yet, and a pet whose mood changed on every single point would read as random.

enum class Group {
    Neutral,
    Warm,
    Aloof,
};

inline constexpr int kLowScore = 33;   // at or below: the aloof lean
inline constexpr int kHighScore = 67;  // at or above: the warm lean

// Percent: 100 is flat, 200 doubles the group's weight, 50 halves it.
inline constexpr int kFlatPercent = 100;
inline constexpr int kFavoredPercent = 200;
inline constexpr int kDisfavoredPercent = 50;

inline int weightPercent(Group group, int score)
{
    const bool high = score >= kHighScore;
    const bool low = score <= kLowScore;
    switch (group) {
    case Group::Warm:
        return high ? kFavoredPercent : low ? kDisfavoredPercent : kFlatPercent;
    case Group::Aloof:
        return low ? kFavoredPercent : high ? kDisfavoredPercent : kFlatPercent;
    case Group::Neutral:
        break;
    }
    return kFlatPercent;
}

} // namespace affinity
