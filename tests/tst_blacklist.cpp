// tst_blacklist -- decode-failure blacklist (design doc section 10.9, acceptance row 12.3).
//
// This file is deliberately ASCII-only: the ai-girls-tests target does set /utf-8 per
// target, but a suite that needs no non-ASCII literal should still not depend on it.
//
// The blacklist is the third exclusion in the idle and walk draws, and its whole promise
// is a time window: a sheet that failed to decode stays out of the draw for 10 minutes
// and then comes back on its own. That promise is pure arithmetic over an injected
// clock, so it is testable here without a window, without an asset pack and without
// sleeping: every call passes `now` explicitly.
//
// What is pinned down below:
// - both sides of the TTL boundary (kDecodeTtlMs - 1 still blocks, kDecodeTtlMs does not),
//   because an off-by-one there either strands a good action forever or lets a broken
//   one back into every draw;
// - marking the same file twice keeps ONE record and keeps the FIRST deadline, so a
//   retry cannot push recovery out indefinitely;
// - records are independent: one file expiring must not unblock its neighbours;
// - the revival path (blocked -> expired -> blocked again) starts a fresh window;
// - pathological clocks: an empty container, an unknown file, an empty file name, a
//   clock stepping backwards and INT64_MAX.
//
// ASCII-only on purpose: the assertions are developer-facing, and staying ASCII keeps
// them independent of the /utf-8 flag (which ai-girls-tests does set per target).

#include "TestHarness.h"

#include <cstdint>

#include "behaviour/DecodeBlacklist.h"

namespace {

using blacklist::DecodeFailures;

// The design fixes the window at 10 minutes; a stray edit to the constant would
// otherwise pass every behavioural assertion below.
void testTtlConstant()
{
    CHECK_MSG(blacklist::kDecodeTtlMs == 600000, "TTL is 10 minutes (600000 ms)");
}

void testEmptyContainer()
{
    const DecodeFailures failures;
    CHECK_MSG(failures.size(0) == 0, "empty container counts zero blocked files");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("idle-humming.webp"), 0),
                       "empty container blocks nothing");

    DecodeFailures marked;
    marked.markFailed(QStringLiteral("idle-humming.webp"), 0);
    CHECK_MSG(!marked.isBlocked(QStringLiteral("idle-breathing.webp"), 0),
                       "an unmarked file is not blocked by a neighbour's failure");
}

void testBlocksImmediately()
{
    const qint64 now = 1700000000000;
    DecodeFailures failures;
    failures.markFailed(QStringLiteral("idle-humming.webp"), now);
    CHECK_MSG(failures.isBlocked(QStringLiteral("idle-humming.webp"), now),
                       "blocked at the very millisecond it failed");
    CHECK_MSG(failures.isBlocked(QStringLiteral("idle-humming.webp"), now + 1),
                       "blocked one millisecond later");
    CHECK_MSG(failures.size(now) == 1, "one failure counts as one blocked file");
}

void testTtlBoundary()
{
    const qint64 ttl = blacklist::kDecodeTtlMs;
    const qint64 failedAt = 5000;
    DecodeFailures failures;
    failures.markFailed(QStringLiteral("walk-stroll.webp"), failedAt);

    CHECK_MSG(failures.isBlocked(QStringLiteral("walk-stroll.webp"), failedAt + ttl - 1),
                       "still blocked one millisecond before the TTL runs out");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("walk-stroll.webp"), failedAt + ttl),
                       "not blocked exactly at the TTL");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("walk-stroll.webp"), failedAt + ttl + 1),
                       "not blocked one millisecond after the TTL");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("walk-stroll.webp"), failedAt + ttl * 4),
                       "not blocked long after the TTL");
    CHECK_MSG(failures.size(failedAt + ttl) == 0,
                       "an expired record is not counted as blocked");
}

void testMarkIsIdempotent()
{
    const qint64 ttl = blacklist::kDecodeTtlMs;
    const qint64 first = 1000;
    const qint64 second = 5000;
    DecodeFailures failures;
    failures.markFailed(QStringLiteral("idle-stretching.webp"), first);
    failures.markFailed(QStringLiteral("idle-stretching.webp"), second);
    failures.markFailed(QStringLiteral("idle-stretching.webp"), second + 1);

    CHECK_MSG(failures.size(second + 1) == 1,
                       "repeated marks for one file leave a single record");
    CHECK_MSG(failures.isBlocked(QStringLiteral("idle-stretching.webp"), first + ttl - 1),
                       "the window still ends at the first failure, not the last");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("idle-stretching.webp"), first + ttl),
                       "a retry inside the window does not extend it");
}

void testRecordsAreIndependent()
{
    const qint64 ttl = blacklist::kDecodeTtlMs;
    DecodeFailures failures;
    failures.markFailed(QStringLiteral("a.webp"), 0);
    failures.markFailed(QStringLiteral("b.webp"), 100000);
    failures.markFailed(QStringLiteral("c.webp"), 200000);

    CHECK_MSG(failures.size(200000) == 3, "three failures count as three blocked files");
    const bool allBlocked = failures.isBlocked(QStringLiteral("a.webp"), 200000)
        && failures.isBlocked(QStringLiteral("b.webp"), 200000)
        && failures.isBlocked(QStringLiteral("c.webp"), 200000);
    CHECK_MSG(allBlocked, "all three are blocked while all three windows are open");

    // 0 + ttl: only `a` has run out.
    CHECK_MSG(failures.size(ttl) == 2, "one expiry drops the count by exactly one");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("a.webp"), ttl),
                       "the earliest failure recovers first");
    const bool othersHold = failures.isBlocked(QStringLiteral("b.webp"), ttl)
        && failures.isBlocked(QStringLiteral("c.webp"), ttl);
    CHECK_MSG(othersHold, "one file recovering does not unblock its neighbours");

    // 100000 + ttl: `b` runs out too.
    CHECK_MSG(failures.size(100000 + ttl) == 1, "two expiries leave one blocked file");
    CHECK_MSG(failures.isBlocked(QStringLiteral("c.webp"), 100000 + ttl)
                           && !failures.isBlocked(QStringLiteral("b.webp"), 100000 + ttl),
                       "only the newest failure is still blocked");

    // Past every window: nothing is blocked any more.
    CHECK_MSG(failures.size(200000 + ttl) == 0, "all windows closed counts zero");
    const bool noneBlocked = !failures.isBlocked(QStringLiteral("a.webp"), 200000 + ttl)
        && !failures.isBlocked(QStringLiteral("b.webp"), 200000 + ttl)
        && !failures.isBlocked(QStringLiteral("c.webp"), 200000 + ttl);
    CHECK_MSG(noneBlocked, "nothing stays blocked once every window has run out");
}

void testRevivalAfterExpiry()
{
    const qint64 ttl = blacklist::kDecodeTtlMs;
    DecodeFailures failures;
    failures.markFailed(QStringLiteral("idle-yawning.webp"), 0);
    CHECK_MSG(!failures.isBlocked(QStringLiteral("idle-yawning.webp"), ttl),
                       "recovered once the first window ran out");

    // The pack is still broken, so the next attempt fails again at `ttl`.
    failures.markFailed(QStringLiteral("idle-yawning.webp"), ttl);
    CHECK_MSG(failures.isBlocked(QStringLiteral("idle-yawning.webp"), ttl),
                       "blocked again by a failure after recovery");
    CHECK_MSG(failures.size(ttl) == 1, "the revived record replaces the expired one");
    CHECK_MSG(failures.isBlocked(QStringLiteral("idle-yawning.webp"), ttl + ttl - 1),
                       "the fresh window spans a full TTL from the new failure");
    CHECK_MSG(!failures.isBlocked(QStringLiteral("idle-yawning.webp"), ttl + ttl),
                       "the fresh window closes a full TTL later");
}

void testPathologicalClocks()
{
    const qint64 ttl = blacklist::kDecodeTtlMs;
    const qint64 maxNow = static_cast<qint64>(INT64_MAX);

    DecodeFailures failures;
    failures.markFailed(QStringLiteral("a.webp"), 0);
    CHECK_MSG(!failures.isBlocked(QStringLiteral("a.webp"), maxNow),
                       "an astronomically late clock reads as expired, not as overflow");

    // A wall clock that steps backwards must not hand a just-failed sheet back to the draw.
    failures.markFailed(QStringLiteral("b.webp"), 5000);
    CHECK_MSG(failures.isBlocked(QStringLiteral("b.webp"), 4000),
                       "a clock stepping backwards keeps the file blocked");
    CHECK_MSG(failures.size(4000) == 2,
                       "a backwards clock keeps both live failures counted");

    // Marks near the top of the range still get a full window.
    failures.markFailed(QStringLiteral("c.webp"), maxNow - 1000);
    CHECK_MSG(failures.isBlocked(QStringLiteral("c.webp"), maxNow),
                       "a failure marked near INT64_MAX is blocked at INT64_MAX");
    failures.markFailed(QStringLiteral("d.webp"), maxNow - ttl);
    CHECK_MSG(!failures.isBlocked(QStringLiteral("d.webp"), maxNow),
                       "a failure exactly one TTL below INT64_MAX has expired");
}

void testEmptyFileNameIsIgnored()
{
    DecodeFailures failures;
    failures.markFailed(QString(), 0);
    CHECK_MSG(failures.size(0) == 0, "an empty file name records nothing");
    CHECK_MSG(!failures.isBlocked(QString(), 0), "an empty file name is never blocked");
}

} // namespace

int tst_blacklist()
{
    const int before = tst::failCount();
    testTtlConstant();             // 1
    testEmptyContainer();          // 3
    testBlocksImmediately();       // 3
    testTtlBoundary();             // 5
    testMarkIsIdempotent();        // 3
    testRecordsAreIndependent();   // 9
    testRevivalAfterExpiry();      // 5
    testPathologicalClocks();      // 5
    testEmptyFileNameIsIgnored();  // 2
    return tst::failCount() - before;
}
