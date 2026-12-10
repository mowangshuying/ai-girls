// tst_schedule -- one beat of the pet's own decision making (design doc sections 5.2,
// 10.6 and 10.8).
//
// ASCII-only on purpose, like every other suite.
//
// The scheduler is a pure state machine over an injected random number, so every outcome
// is reachable without a seed and without sleeping. What is pinned down here:
// - confidence: the heaviest share of the draw, rest included; an empty pool is a certain
//   rest, not an unsure one;
// - the weighted draw: rest owns the first slice of the roll, non-positive weights are
//   invisible, and an out-of-range random number is pulled back in;
// - convergence: three self-initiated acts in a row, then a forced rest; a drawn rest
//   breaks the chain too; a parked beat may not extend a run past the cap;
// - the confidence floor: a draw smeared over a huge pool keeps still;
// - parking: a busy beat is parked, not dropped; one slot, newest wins; it expires after
//   two beats of waiting; it is re-judged against the current pool before it is served;
// - the pool builder: group shares, the mood tilt, the minimum weight, and the id/file
//   round trip;
// - a long deterministic run: whatever the random stream, never four acts in a row, and
//   never an act that is not in the pool.

#include "TestHarness.h"

#include "behaviour/IdleSchedule.h"

#include <cmath>
#include <cstdint>

namespace {

using idle_schedule::Candidate;
using idle_schedule::Decision;
using idle_schedule::Pool;
using idle_schedule::State;

// Three equal sheets: 300 units of acts against 300 units of rest. Rest is the first
// half of the roll, sheet 10 the slice [0.50, 0.66), sheet 20 [0.66, 0.83), sheet 30 the
// rest of it.
std::vector<Candidate> threeSheets()
{
    return {{10, 100}, {20, 100}, {30, 100}};
}

// A pool so flat that no single candidate holds a quarter of the mass (??10.8).
std::vector<Candidate> flatPool()
{
    std::vector<Candidate> out;
    for (int i = 0; i < 13; ++i) {
        out.push_back(Candidate{i, 100});
    }
    return out;
}

void testValueTable()
{
    CHECK_EQ(idle_schedule::kRestId, -1);
    CHECK_EQ(idle_schedule::kRestWeight, 300);
    CHECK_EQ(idle_schedule::kNeutralGroupWeight, 200);
    CHECK_EQ(idle_schedule::kWarmGroupWeight, 100);
    CHECK_EQ(idle_schedule::kAloofGroupWeight, 60);
    CHECK_EQ(idle_schedule::kMaxSelfInitiated, 3);
    CHECK_EQ(idle_schedule::kPendingTtlBeats, 2);
    CHECK(idle_schedule::kMinConfidence == 0.25);

    const State fresh;
    CHECK_EQ(fresh.runLength, 0);
    CHECK(!fresh.pending);
    CHECK_EQ(fresh.pendingId, idle_schedule::kRestId);
    CHECK_EQ(fresh.pendingAge, 0);

    const Decision untouched;
    CHECK(untouched.kind == Decision::Kind::Rest);
    CHECK_EQ(untouched.id, idle_schedule::kRestId);
    CHECK_EQ(untouched.confidence, 0.0);
    CHECK_EQ(untouched.runLength, 0);
    CHECK(!untouched.forcedByCap);
    CHECK(!untouched.forcedByConfidence);
    CHECK(!untouched.servedPending);
    CHECK(!untouched.droppedPending);
}

void testConfidence()
{
    CHECK(idle_schedule::confidenceOf({}) == 1.0);
    CHECK(idle_schedule::confidenceOf(threeSheets()) == 0.5);
    CHECK(idle_schedule::confidenceOf({{1, 900}}) == 0.75);
    // Weights that do not take part are invisible to the share as well.
    CHECK(idle_schedule::confidenceOf({{1, 0}, {2, -5}}) == 1.0);
    CHECK(idle_schedule::confidenceOf(flatPool()) == 0.1875);
    CHECK(idle_schedule::confidenceOf(flatPool()) < idle_schedule::kMinConfidence);

    CHECK_EQ(idle_schedule::totalWeight({}), 0);
    CHECK_EQ(idle_schedule::totalWeight(threeSheets()), 300);
    CHECK_EQ(idle_schedule::totalWeight({{1, 40}, {2, 0}, {3, -7}, {4, 60}}), 100);
}


void testTheDraw()
{
    const auto pool = threeSheets();
    CHECK_EQ(idle_schedule::pick(pool, 0.0), idle_schedule::kRestId);
    CHECK_EQ(idle_schedule::pick(pool, 0.4999), idle_schedule::kRestId);
    CHECK_EQ(idle_schedule::pick(pool, 0.5), 10);
    CHECK_EQ(idle_schedule::pick(pool, 0.6), 10);
    CHECK_EQ(idle_schedule::pick(pool, 0.67), 20);
    CHECK_EQ(idle_schedule::pick(pool, 0.8), 20);
    CHECK_EQ(idle_schedule::pick(pool, 0.9), 30);
    CHECK_EQ(idle_schedule::pick(pool, 0.9999), 30);
    // Out of range: pulled back in instead of trusted, so rest stays reachable and the
    // last sheet can never be picked "twice".
    CHECK_EQ(idle_schedule::pick(pool, -1.0), idle_schedule::kRestId);
    CHECK_EQ(idle_schedule::pick(pool, 1.0), 30);
    CHECK_EQ(idle_schedule::pick(pool, 5.0), 30);

    // A zero-weight sheet is stepped over: its slice does not exist.
    const std::vector<Candidate> gappy = {{1, 100}, {2, 0}, {3, 100}};
    CHECK_EQ(idle_schedule::pick(gappy, 0.65), 1);
    CHECK_EQ(idle_schedule::pick(gappy, 0.85), 3);

    CHECK_EQ(idle_schedule::pick({}, 0.99), idle_schedule::kRestId);

    CHECK(idle_schedule::isLegal(pool, 10));
    CHECK(!idle_schedule::isLegal(pool, 99));
    CHECK(!idle_schedule::isLegal(pool, idle_schedule::kRestId));
    CHECK(!idle_schedule::isLegal(gappy, 2));
    CHECK(!idle_schedule::isLegal({}, 1));
}

void testTheRunLengthCap()
{
    const auto pool = threeSheets();
    State state;
    // u = 0.99 always draws sheet 30.
    Decision d = idle_schedule::step(state, pool, 0.99, false);
    CHECK(d.kind == Decision::Kind::Act);
    CHECK_EQ(d.id, 30);
    CHECK_EQ(d.runLength, 1);
    CHECK_EQ(state.runLength, 1);
    CHECK(d.confidence == 0.5);
    CHECK(!d.servedPending);

    d = idle_schedule::step(state, pool, 0.99, false);
    CHECK_EQ(d.runLength, 2);
    d = idle_schedule::step(state, pool, 0.99, false);
    CHECK_EQ(d.runLength, 3);

    // The fourth act in a row is refused no matter what the random number says.
    d = idle_schedule::step(state, pool, 0.99, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(d.forcedByCap);
    CHECK(!d.forcedByConfidence);
    CHECK_EQ(d.runLength, 0);
    CHECK_EQ(state.runLength, 0);

    // ... and the chain starts over.
    d = idle_schedule::step(state, pool, 0.99, false);
    CHECK(d.kind == Decision::Kind::Act);
    CHECK_EQ(d.runLength, 1);

    // A drawn rest is still a rest: it breaks the chain the same way.
    State tired;
    tired.runLength = 2;
    d = idle_schedule::step(tired, pool, 0.1, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(!d.forcedByCap);
    CHECK_EQ(tired.runLength, 0);
    CHECK_EQ(idle_schedule::step(tired, pool, 0.99, false).runLength, 1);

    // A run exactly at the cap that starts from a non-empty counter: the cap counts acts,
    // not beats.
    State nearly;
    nearly.runLength = 3;
    d = idle_schedule::step(nearly, pool, 0.1, false);
    CHECK(d.forcedByCap);
    CHECK_EQ(nearly.runLength, 0);
}

void testStillness()
{
    State state;
    // An empty pool is the fallback: rest, and certain about it.
    Decision d = idle_schedule::step(state, {}, 0.99, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(!d.forcedByConfidence);
    CHECK(!d.forcedByCap);
    CHECK(d.confidence == 1.0);
    CHECK_EQ(state.runLength, 0);

    // A flat pool is "unsure": keep still, whatever the random number says.
    state.runLength = 2;
    d = idle_schedule::step(state, flatPool(), 0.99, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(d.forcedByConfidence);
    CHECK(!d.forcedByCap);
    CHECK_EQ(state.runLength, 0);
    d = idle_schedule::step(state, flatPool(), 0.01, false);
    CHECK(d.forcedByConfidence);

    // The floor sits exactly where the table says: with rest at 300 the acts may hold up
    // to 900 units before the draw goes flat.
    std::vector<Candidate> edge;
    for (int i = 0; i < 9; ++i) {
        edge.push_back(Candidate{i, 100});
    }
    CHECK(idle_schedule::confidenceOf(edge) == 0.25);
    d = idle_schedule::step(state, edge, 0.99, false);
    CHECK(d.kind == Decision::Kind::Act);
    CHECK(!d.forcedByConfidence);
}


void testParking()
{
    const auto pool = threeSheets();
    State state;

    // A busy beat is parked, not dropped, and it does not count as a performance.
    Decision d = idle_schedule::step(state, pool, 0.99, true);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(state.pending);
    CHECK_EQ(state.pendingId, 30);
    CHECK_EQ(state.pendingAge, 0);
    CHECK_EQ(state.runLength, 0);
    CHECK_EQ(d.runLength, 0);

    // The first free beat serves it -- even when that beat's own draw would have been rest.
    d = idle_schedule::step(state, pool, 0.1, false);
    CHECK(d.kind == Decision::Kind::Act);
    CHECK(d.servedPending);
    CHECK_EQ(d.id, 30);
    CHECK_EQ(d.runLength, 1);
    CHECK(!state.pending);

    // A busy beat that would have rested parks nothing.
    State quiet;
    d = idle_schedule::step(quiet, pool, 0.1, true);
    CHECK(!quiet.pending);
    CHECK(!d.droppedPending);

    // One slot, newest wins.
    State slot;
    idle_schedule::step(slot, pool, 0.6, true);
    CHECK_EQ(slot.pendingId, 10);
    idle_schedule::step(slot, pool, 0.9, true);
    CHECK_EQ(slot.pendingId, 30);
    CHECK_EQ(slot.pendingAge, 0);
    CHECK_EQ(idle_schedule::step(slot, pool, 0.1, false).id, 30);

    // While busy and not replaced, the parked beat ages; two beats of waiting still serve.
    State patient;
    idle_schedule::step(patient, pool, 0.9, true);
    idle_schedule::step(patient, pool, 0.1, true);
    CHECK_EQ(patient.pendingAge, 1);
    d = idle_schedule::step(patient, pool, 0.1, true);
    CHECK_EQ(patient.pendingAge, 2);
    CHECK(!d.droppedPending);
    d = idle_schedule::step(patient, pool, 0.1, false);
    CHECK(d.servedPending);
    CHECK_EQ(d.id, 30);

    // The third beat of waiting discards it, and the next free beat draws afresh.
    State stale;
    idle_schedule::step(stale, pool, 0.9, true);
    idle_schedule::step(stale, pool, 0.1, true);
    idle_schedule::step(stale, pool, 0.1, true);
    d = idle_schedule::step(stale, pool, 0.1, true);
    CHECK(d.droppedPending);
    CHECK(!stale.pending);
    CHECK_EQ(stale.pendingId, idle_schedule::kRestId);
    CHECK_EQ(stale.pendingAge, 0);
    d = idle_schedule::step(stale, pool, 0.99, false);
    CHECK(d.kind == Decision::Kind::Act);
    CHECK(!d.servedPending);

    // A busy beat that keeps re-parking never ages the slot: it is being replaced.
    State replaced;
    idle_schedule::step(replaced, pool, 0.9, true);
    idle_schedule::step(replaced, pool, 0.6, true);
    idle_schedule::step(replaced, pool, 0.7, true);
    CHECK_EQ(replaced.pendingAge, 0);
    CHECK_EQ(replaced.pendingId, 20);

    // The run length is not touched by a busy beat.
    State midRun;
    midRun.runLength = 2;
    d = idle_schedule::step(midRun, pool, 0.99, true);
    CHECK_EQ(d.runLength, 2);
    CHECK_EQ(midRun.runLength, 2);

    // Re-judging the context: a parked sheet that left the pool is not served.
    State gone;
    idle_schedule::step(gone, pool, 0.9, true);
    d = idle_schedule::step(gone, {{10, 100}, {20, 100}}, 0.1, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(d.droppedPending);
    CHECK(!d.servedPending);

    // ... and one that lost its weight is gone too.
    State faded;
    idle_schedule::step(faded, pool, 0.9, true);
    d = idle_schedule::step(faded, {{10, 100}, {20, 100}, {30, 0}}, 0.1, false);
    CHECK(d.droppedPending);
    CHECK(d.kind == Decision::Kind::Rest);

    // A parked beat may not extend a run past the cap.
    State capped;
    capped.runLength = 3;
    idle_schedule::step(capped, pool, 0.9, true);
    d = idle_schedule::step(capped, pool, 0.99, false);
    CHECK(d.kind == Decision::Kind::Rest);
    CHECK(d.forcedByCap);
    CHECK(d.droppedPending);
    CHECK_EQ(capped.runLength, 0);
    // The beat after the refusal starts a new chain; the refused intent is not kept.
    CHECK_EQ(idle_schedule::step(capped, pool, 0.99, false).runLength, 1);
}


void testThePoolBuilder()
{
    Pool pool;
    pool.neutral << "a.webp" << "b.webp" << "c.webp";
    pool.warm << "d.webp" << "e.webp";
    pool.aloof << "f.webp";

    const auto flat = idle_schedule::buildCandidates(pool, 50);
    CHECK_EQ(int(flat.size()), 6);
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(flat.at(size_t(i)).id, i);
    }
    // Group weights split evenly: 200 / 3, 100 / 2, 60 / 1.
    CHECK_EQ(flat.at(0).weight, 66);
    CHECK_EQ(flat.at(2).weight, 66);
    CHECK_EQ(flat.at(3).weight, 50);
    CHECK_EQ(flat.at(4).weight, 50);
    CHECK_EQ(flat.at(5).weight, 60);

    CHECK_EQ(idle_schedule::fileNameFor(0, pool), QString("a.webp"));
    CHECK_EQ(idle_schedule::fileNameFor(2, pool), QString("c.webp"));
    CHECK_EQ(idle_schedule::fileNameFor(3, pool), QString("d.webp"));
    CHECK_EQ(idle_schedule::fileNameFor(4, pool), QString("e.webp"));
    CHECK_EQ(idle_schedule::fileNameFor(5, pool), QString("f.webp"));
    CHECK(idle_schedule::fileNameFor(-1, pool).isNull());
    CHECK(idle_schedule::fileNameFor(6, pool).isNull());
    CHECK(idle_schedule::fileNameFor(99, pool).isNull());

    // The tilt: warm rises with the score, aloof falls, neutral does not move.
    const auto low = idle_schedule::buildCandidates(pool, 5);
    const auto high = idle_schedule::buildCandidates(pool, 95);
    CHECK_EQ(low.at(0).weight, flat.at(0).weight);
    CHECK_EQ(high.at(0).weight, flat.at(0).weight);
    CHECK_LT(low.at(3).weight, flat.at(3).weight);
    CHECK_LT(flat.at(3).weight, high.at(3).weight);
    CHECK_LT(high.at(5).weight, flat.at(5).weight);
    CHECK_LT(flat.at(5).weight, low.at(5).weight);
    CHECK_EQ(high.at(3).weight, 100);
    CHECK_EQ(low.at(3).weight, 25);
    CHECK_EQ(low.at(5).weight, 120);
    CHECK_EQ(high.at(5).weight, 30);
    // A disfavoured group fades but keeps one unit, so it never vanishes (see the crowd
    // below for the case where the share would truncate to zero).

    // Empty groups contribute nothing; an all-empty pool is an empty list.
    Pool onlyNeutral;
    onlyNeutral.neutral << "a.webp";
    const auto one = idle_schedule::buildCandidates(onlyNeutral, 50);
    CHECK_EQ(int(one.size()), 1);
    CHECK_EQ(one.at(0).weight, 200);
    Pool lone;
    lone.aloof << "f.webp";
    CHECK_EQ(idle_schedule::buildCandidates(lone, 50).at(0).weight, 60);
    CHECK(idle_schedule::buildCandidates(Pool(), 80).empty());
    // The mood tilt never removes a sheet from the list.
    CHECK_EQ(int(idle_schedule::buildCandidates(pool, 0).size()), 6);
    CHECK_EQ(int(idle_schedule::buildCandidates(pool, 100).size()), 6);

    // The minimum weight also holds for a large disfavoured group.
    Pool crowd;
    for (int i = 0; i < 100; ++i) {
        crowd.aloof << QString("aloof-%1.webp").arg(i);
    }
    CHECK_EQ(idle_schedule::buildCandidates(crowd, 95).at(0).weight, 1);
}

void testTheMoodSheets()
{
    CHECK_EQ(idle_schedule::kWarmSheetCount, 3);
    CHECK_EQ(idle_schedule::kAloofSheetCount, 2);
    for (int i = 0; i < idle_schedule::kWarmSheetCount; ++i) {
        const QString sheet = QString::fromLatin1(idle_schedule::kWarmSheets[i]);
        CHECK(idle_schedule::isWarmSheet(sheet));
        CHECK(!idle_schedule::isAloofSheet(sheet));
        CHECK(sheet.endsWith(QStringLiteral(".webp")));
    }
    for (int i = 0; i < idle_schedule::kAloofSheetCount; ++i) {
        const QString sheet = QString::fromLatin1(idle_schedule::kAloofSheets[i]);
        CHECK(idle_schedule::isAloofSheet(sheet));
        CHECK(!idle_schedule::isWarmSheet(sheet));
        CHECK(sheet.endsWith(QStringLiteral(".webp")));
    }
    // The two lists do not overlap, and the shipped lists have no duplicate.
    for (int i = 0; i < idle_schedule::kWarmSheetCount; ++i) {
        for (int j = 0; j < idle_schedule::kAloofSheetCount; ++j) {
            CHECK(QString::fromLatin1(idle_schedule::kWarmSheets[i])
                  != QString::fromLatin1(idle_schedule::kAloofSheets[j]));
        }
    }
    for (int i = 0; i < idle_schedule::kWarmSheetCount; ++i) {
        for (int j = i + 1; j < idle_schedule::kWarmSheetCount; ++j) {
            CHECK(QString::fromLatin1(idle_schedule::kWarmSheets[i])
                  != QString::fromLatin1(idle_schedule::kWarmSheets[j]));
        }
    }
    CHECK(!idle_schedule::isWarmSheet(QStringLiteral("idle-breathing.webp")));
    CHECK(!idle_schedule::isAloofSheet(QStringLiteral("idle-breathing.webp")));
    CHECK(!idle_schedule::isWarmSheet(QStringLiteral("emotion-cheerful-wave")));
    CHECK(!idle_schedule::isWarmSheet(QString()));
}


// A tiny linear generator: the point is reproducibility, not quality. It returns [0, 1).
struct Lcg {
    quint32 x = 0;
    double next()
    {
        x = x * 1664525u + 1013904223u;
        return double(x >> 8) / 16777216.0;
    }
};

// 4000 beats over a pool shaped like the shipped one, with the score wandering through
// all three bands and every seventh beat busy. The stream is fixed, so a regression shows
// up as a changed count; the invariants are what matter and they hold for ANY stream.
void testLongRun()
{
    Pool pool;
    for (int i = 0; i < 8; ++i) {
        pool.neutral << QString("idle-%1.webp").arg(i);
    }
    for (int i = 0; i < idle_schedule::kWarmSheetCount; ++i) {
        pool.warm << QString::fromLatin1(idle_schedule::kWarmSheets[i]);
    }
    for (int i = 0; i < idle_schedule::kAloofSheetCount; ++i) {
        pool.aloof << QString::fromLatin1(idle_schedule::kAloofSheets[i]);
    }

    State state;
    Lcg rng;
    rng.x = 20261210u;
    const int kBeats = 4000;
    const int kScoreBands[3] = {5, 50, 95};
    int acts = 0;
    int rests = 0;
    int served = 0;
    int dropped = 0;
    int capDrops = 0;  // parked beats the run-length cap refused
    int capped = 0;
    int unsure = 0;
    int longest = 0;
    int illegal = 0;
    int runNow = 0;
    for (int beat = 0; beat < kBeats; ++beat) {
        const int score = kScoreBands[(beat / 400) % 3];
        const auto candidates = idle_schedule::buildCandidates(pool, score);
        const bool busy = (beat % 7 == 0);
        const Decision d = idle_schedule::step(state, candidates, rng.next(), busy);
        if (d.kind == Decision::Kind::Act) {
            ++acts;
            ++runNow;
            longest = std::max(longest, runNow);
            if (!idle_schedule::isLegal(candidates, d.id) || idle_schedule::fileNameFor(d.id, pool).isNull()) {
                ++illegal;
            }
            if (d.servedPending) {
                ++served;
            }
        } else {
            ++rests;
            runNow = 0;
        }
        dropped += d.droppedPending ? 1 : 0;
        capped += d.forcedByCap ? 1 : 0;
        capDrops += (d.droppedPending && d.forcedByCap) ? 1 : 0;
        unsure += d.forcedByConfidence ? 1 : 0;
        CHECK(state.runLength <= idle_schedule::kMaxSelfInitiated);
    }

    CHECK_EQ(acts + rests, kBeats);
    CHECK_EQ(illegal, 0);
    CHECK(longest <= idle_schedule::kMaxSelfInitiated);
    CHECK(longest == idle_schedule::kMaxSelfInitiated); // the cap was actually reached
    CHECK(acts > kBeats / 4);
    CHECK(rests > kBeats / 4);
    CHECK(served > 0);    // busy beats were parked and later served
    CHECK(capped > 0);    // the forced rest really happened
    CHECK_EQ(unsure, 0);  // the shipped pool is never too flat to draw from
    // Nothing expires (one busy beat in seven never waits three) and nothing is re-judged
    // away (every sheet stays in the pool): the only way a parked beat is discarded in
    // this run is the run-length cap refusing it.
    CHECK_EQ(dropped, capDrops);
    CHECK_LT(0, dropped);  // ... and that path was actually exercised
    CHECK_EQ(state.runLength <= idle_schedule::kMaxSelfInitiated, 1);
}
} // namespace

int tst_schedule()
{
    const int before = tst::failCount();
    testValueTable();
    testConfidence();
    testTheDraw();
    testTheRunLengthCap();
    testStillness();
    testParking();
    testThePoolBuilder();
    testTheMoodSheets();
    testLongRun();
    return tst::failCount() - before;
}
