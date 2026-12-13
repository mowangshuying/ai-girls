// tst_affinity -- the long-term relationship layer (design doc section 10.7).
//
// ASCII-only on purpose, like every other suite: the assertions are developer-facing and
// must not depend on the /utf-8 flag.
//
// The score is pure arithmetic over an injected calendar, so everything below runs without
// a window, without a clock and without a config file: every call passes the day number.
//
// What is pinned down here:
// - the value table of section 10.7 and the bound no single event may exceed;
// - the three short-term tiers of section 4.2 and the edge on which the fatigue penalty is
//   charged (entering the top tier, not living in it);
// - the range: a long streak of gifts stops at 100, a long streak of throws stops at 0;
// - the daily ledger: a missed day costs one point, a day with an interaction costs none,
//   many missed days are settled in one pass, settling twice changes nothing, the first
//   call ever makes up for nothing, a clock that runs backwards unsettles nothing, and a
//   clock that runs far FORWARDS costs the bound rather than the whole gap -- no burst in
//   either direction;
// - the hot switch: off freezes score AND bookkeeping, on restores the score without
//   replaying the days spent off;
// - the tilt: which group gains at which score, that the two mood groups never both gain,
//   and that the orchestrator is handed a neutral score while the switch is off.

#include "TestHarness.h"

#include "behaviour/Affinity.h"

namespace {

using affinity::Event;
using affinity::Group;
using affinity::State;
using affinity::Temper;

constexpr int kToday = 1000;

void testValueTable()
{
    CHECK_EQ(affinity::kMin, 0);
    CHECK_EQ(affinity::kMax, 100);
    CHECK_EQ(affinity::kInitial, 50);
    CHECK_EQ(affinity::kNoDay, -1);
    CHECK_EQ(affinity::kMaxAbsDelta, 5);
    CHECK_EQ(affinity::kImpatientDebt, 3);
    CHECK_EQ(affinity::kAnnoyedDebt, 6);
    CHECK_EQ(affinity::kLowScore, 33);
    CHECK_EQ(affinity::kHighScore, 67);

    CHECK_EQ(affinity::deltaFor(Event::Tap), 1);
    CHECK_EQ(affinity::deltaFor(Event::Pat), 3);
    CHECK_EQ(affinity::deltaFor(Event::HoldRelease), 2);
    CHECK_EQ(affinity::deltaFor(Event::DragGentle), 1);
    CHECK_EQ(affinity::deltaFor(Event::FlingIntoEdge), -2);
    CHECK_EQ(affinity::deltaFor(Event::FatigueTier), -1);
    CHECK_EQ(affinity::deltaFor(Event::MissedDay), -1);

    // Every row of the table is inside the bound, so bounding it is a no-op today -- the
    // bound exists for the rows someone adds later.
    const Event events[] = {Event::Tap,         Event::Pat,          Event::HoldRelease,
                            Event::DragGentle,  Event::FlingIntoEdge, Event::FatigueTier,
                            Event::MissedDay};
    for (const Event event : events) {
        CHECK_EQ(affinity::boundedDelta(event), affinity::deltaFor(event));
    }
}

void testShortTermTiers()
{
    CHECK(affinity::temperFor(0) == Temper::Friendly);
    CHECK(affinity::temperFor(2) == Temper::Friendly);
    CHECK(affinity::temperFor(3) == Temper::Impatient);
    CHECK(affinity::temperFor(5) == Temper::Impatient);
    CHECK(affinity::temperFor(6) == Temper::Annoyed);
    CHECK(affinity::temperFor(99) == Temper::Annoyed);
    CHECK(affinity::temperFor(-4) == Temper::Friendly);

    CHECK(affinity::crossesAnnoyedTier(5, 6));   // the edge itself
    CHECK(!affinity::crossesAnnoyedTier(6, 7));  // already inside the tier
    CHECK(!affinity::crossesAnnoyedTier(5, 5));  // no movement
    CHECK(affinity::crossesAnnoyedTier(4, 9));   // a jump over the edge still counts once
    CHECK(!affinity::crossesAnnoyedTier(7, 6));  // leaving the tier is not entering it
}


void testTouchMovesTheScore()
{
    State fresh;
    CHECK_EQ(fresh.score, affinity::kInitial);
    CHECK(fresh.enabled);
    CHECK_EQ(fresh.settledDay, affinity::kNoDay);
    CHECK_EQ(fresh.touchDay, affinity::kNoDay);

    const State tapped = affinity::touch(fresh, Event::Tap, kToday);
    CHECK_EQ(tapped.score, 51);
    CHECK_EQ(tapped.touchDay, kToday);
    // Recording an interaction is not settling: the day ledger is a separate move.
    CHECK_EQ(tapped.settledDay, affinity::kNoDay);
    CHECK(tapped.enabled);

    CHECK_EQ(affinity::touch(fresh, Event::Pat, kToday).score, 53);
    CHECK_EQ(affinity::touch(fresh, Event::HoldRelease, kToday).score, 52);
    CHECK_EQ(affinity::touch(fresh, Event::DragGentle, kToday).score, 51);
    CHECK_EQ(affinity::touch(fresh, Event::FlingIntoEdge, kToday).score, 48);
    CHECK_EQ(affinity::touch(fresh, Event::FatigueTier, kToday).score, 49);

    // The range is hard on both ends.
    State loved = fresh;
    for (int i = 0; i < 60; ++i) {
        loved = affinity::touch(loved, Event::Pat, kToday);
    }
    CHECK_EQ(loved.score, affinity::kMax);
    State thrown = fresh;
    for (int i = 0; i < 100; ++i) {
        thrown = affinity::touch(thrown, Event::FlingIntoEdge, kToday);
    }
    CHECK_EQ(thrown.score, affinity::kMin);

    CHECK_EQ(affinity::clampScore(-3), affinity::kMin);
    CHECK_EQ(affinity::clampScore(140), affinity::kMax);
    CHECK_EQ(affinity::clampScore(50), 50);
}

void testTheDailyLedger()
{
    const State fresh;

    // First call ever: the ledger is planted at yesterday and nothing is made up.
    const State planted = affinity::settle(fresh, kToday);
    CHECK_EQ(planted.settledDay, kToday - 1);
    CHECK_EQ(planted.score, affinity::kInitial);

    // One missed day costs exactly one point.
    const State missedOne = affinity::settle(planted, kToday + 1);
    CHECK_EQ(missedOne.score, affinity::kInitial - 1);
    CHECK_EQ(missedOne.settledDay, kToday);

    // Settling twice on the same day changes nothing: no day is left to look at.
    const State again = affinity::settle(missedOne, kToday + 1);
    CHECK_EQ(again.score, affinity::kInitial - 1);
    CHECK_EQ(again.settledDay, kToday);

    // A week away is one pass over six days, not one point and not seven.
    const State week = affinity::settle(again, kToday + 7);
    CHECK_EQ(week.score, affinity::kInitial - 7);
    CHECK_EQ(week.settledDay, kToday + 6);

    // A day that had an interaction is not a missed day, wherever it falls in the gap.
    State away = affinity::settle(planted, kToday + 2);   // two missed days
    CHECK_EQ(away.score, affinity::kInitial - 2);
    away = affinity::touch(away, Event::Tap, kToday + 2); // today: 48 + 1
    CHECK_EQ(away.score, affinity::kInitial - 1);
    away = affinity::settle(away, kToday + 3);            // yesterday had the tap
    CHECK_EQ(away.score, affinity::kInitial - 1);
    away = affinity::settle(away, kToday + 4);            // the day after had nothing
    CHECK_EQ(away.score, affinity::kInitial - 2);

    // The floor holds under a long absence.
    State low = planted;
    low.score = 1;
    CHECK_EQ(affinity::settle(low, kToday + 40).score, affinity::kMin);

    // A gap up to the cap is honest decay: nothing legal is forgiven.
    CHECK_EQ(affinity::settle(planted, kToday + affinity::kMaxSettleDays).score,
             affinity::kInitial - affinity::kMaxSettleDays);

    // Past the cap a gap is treated as a wrong clock, not as forty missed days: the
    // score stops at the bound and the ledger still lands on yesterday, so ordinary
    // decay resumes the next day instead of the relationship being erased in one call.
    const State months = affinity::settle(planted, kToday + 40);
    CHECK_EQ(months.score, affinity::kInitial - affinity::kMaxSettleDays);
    CHECK_EQ(months.settledDay, kToday + 39);
    // The forgiven days are forgiven once: the ledger still lands on yesterday, so
    // decay resumes on the FOLLOWING day and never comes back to collect the gap.
    CHECK_EQ(affinity::settle(months, kToday + 40).score, months.score);
    CHECK_EQ(affinity::settle(months, kToday + 41).score, months.score - 1);

    // The same case at Julian-day magnitude: a day pair written by an older build or
    // edited by hand reads back as some small integer, and an uncapped pass over the
    // two million days since would empty the score (and spin that long on every call).
    State broken;
    broken.settledDay = 0;
    const State healed = affinity::settle(broken, kToday);
    CHECK_EQ(healed.score, affinity::kInitial - affinity::kMaxSettleDays);
    CHECK_EQ(healed.settledDay, kToday - 1);

    // A clock that went backwards unsettles nothing and does not move the ledger back.
    const State back = affinity::settle(planted, kToday - 5);
    CHECK_EQ(back.score, planted.score);
    CHECK_EQ(back.settledDay, planted.settledDay);
}


void testTheHotSwitch()
{
    const State fresh;
    const State on = affinity::settle(fresh, kToday);
    const State warmed = affinity::touch(on, Event::Pat, kToday);
    CHECK_EQ(warmed.score, 53);

    // Off: score and bookkeeping both freeze; the history is kept, nothing is written.
    const State off = affinity::withEnabled(warmed, false, kToday);
    CHECK(!off.enabled);
    CHECK_EQ(off.score, 53);
    CHECK_EQ(off.settledDay, on.settledDay);
    const State untouched = affinity::touch(off, Event::Pat, kToday);
    CHECK_EQ(untouched.score, 53);
    CHECK_EQ(untouched.touchDay, warmed.touchDay);
    const State unsettled = affinity::settle(off, kToday + 30);
    CHECK_EQ(unsettled.score, 53);
    CHECK_EQ(unsettled.settledDay, on.settledDay);

    // On again ten days later: the old score comes back and the ten days are NOT replayed.
    const State back = affinity::withEnabled(unsettled, true, kToday + 10);
    CHECK(back.enabled);
    CHECK_EQ(back.score, 53);
    CHECK_EQ(back.settledDay, kToday + 9);
    CHECK_EQ(affinity::settle(back, kToday + 10).score, 53);
    // The very next quiet day does cost a point again: the freeze is over.
    CHECK_EQ(affinity::settle(back, kToday + 11).score, 52);

    // Asking for the position it is already in is a no-op.
    CHECK_EQ(affinity::withEnabled(back, true, kToday + 90).settledDay, back.settledDay);
    CHECK(!affinity::withEnabled(off, false, kToday + 90).enabled);

    // A pet that was switched off before its first day ever: turning on plants the ledger
    // at yesterday, exactly like the first settle() would.
    State never;
    never.enabled = false;
    const State firstOn = affinity::withEnabled(never, true, 500);
    CHECK(firstOn.enabled);
    CHECK_EQ(firstOn.settledDay, 499);

    // Clock backwards across the switch: the ledger is never moved to an earlier day.
    State late = on;
    late.settledDay = 900;
    const State lateOff = affinity::withEnabled(late, false, 950);
    CHECK_EQ(affinity::withEnabled(lateOff, true, 800).settledDay, 900);
}

void testTheTilt()
{
    // Neutral never moves.
    const int scores[] = {0, 33, 50, 67, 100};
    for (const int score : scores) {
        CHECK_EQ(affinity::weightPercent(Group::Neutral, score), affinity::kFlatPercent);
    }

    // Warm gains only in the high band.
    CHECK_EQ(affinity::weightPercent(Group::Warm, 0), affinity::kDisfavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Warm, affinity::kLowScore), affinity::kDisfavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Warm, affinity::kLowScore + 1), affinity::kFlatPercent);
    CHECK_EQ(affinity::weightPercent(Group::Warm, affinity::kHighScore - 1), affinity::kFlatPercent);
    CHECK_EQ(affinity::weightPercent(Group::Warm, affinity::kHighScore), affinity::kFavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Warm, 100), affinity::kFavoredPercent);

    // Aloof gains only in the low band.
    CHECK_EQ(affinity::weightPercent(Group::Aloof, 0), affinity::kFavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Aloof, affinity::kLowScore), affinity::kFavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Aloof, affinity::kLowScore + 1), affinity::kFlatPercent);
    CHECK_EQ(affinity::weightPercent(Group::Aloof, affinity::kHighScore - 1), affinity::kFlatPercent);
    CHECK_EQ(affinity::weightPercent(Group::Aloof, affinity::kHighScore), affinity::kDisfavoredPercent);
    CHECK_EQ(affinity::weightPercent(Group::Aloof, 100), affinity::kDisfavoredPercent);

    // The two mood bands and the flat middle add up to the whole range.
    int flat = 0;
    for (int score = affinity::kMin; score <= affinity::kMax; ++score) {
        const int warm = affinity::weightPercent(Group::Warm, score);
        const int aloof = affinity::weightPercent(Group::Aloof, score);
        CHECK(!(warm == affinity::kFavoredPercent && aloof == affinity::kFavoredPercent));
        CHECK(!(warm == affinity::kDisfavoredPercent && aloof == affinity::kDisfavoredPercent));
        if (warm == affinity::kFlatPercent) {
            ++flat;
        }
    }
    CHECK_EQ(flat, affinity::kHighScore - affinity::kLowScore - 1);

    // While the switch is off the orchestrator is not shown the score.
    State off;
    off.enabled = false;
    off.score = 91;
    CHECK_EQ(affinity::orchestratorScore(off), affinity::kInitial);
    CHECK_EQ(affinity::orchestratorScore(affinity::withEnabled(off, true, kToday)), 91);
}

} // namespace

int tst_affinity()
{
    const int before = tst::failCount();
    testValueTable();
    testShortTermTiers();
    testTouchMovesTheScore();
    testTheDailyLedger();
    testTheHotSwitch();
    testTheTilt(); // 203 of its assertions are the band sweep over the whole range
    return tst::failCount() - before;
}
