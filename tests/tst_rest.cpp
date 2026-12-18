// The rest schedule (behaviour/RestSchedule.h, 2026-12-18): her own daily
// rhythm. Two halves: the MANUAL sleep/wake switch (the 精华 of dsh-pet's
// 「睡觉」 and Mate-Engine's Sleep from the 2026-12-18 desktop-pet survey --
// asleep means TOTAL quiet, a tap wakes her up) and the deep-night lean for
// the idle draw, the runtime 时段编排 that stage 7 left unbuilt. Pure logic:
// an hour in, a decision out -- no clock, no widget, no art.
//
// The rules this suite pins:
//   * quiet hours ARE the proactive speech cap's window ([0, 6)) --
//     referenced, not redefined, so deep night cannot drift apart;
//   * the sleep state machine is idempotent from both sides, and a sleeping
//     pet blocks both the idle beat and the proactive speech;
//   * the idle beat stretches with exact integer maths (150 % wind-down,
//     200 % deep night);
//   * the night tilt multiplies the sleepy sheets, divides the lively ones
//     (floor 1), leaves every other sheet alone, and rest --
//     idle_schedule's own 300 -- stays the heaviest candidate, so the
//     confidence floor is never tripped by the tilt itself;
//   * disabled candidates (weight <= 0) stay disabled through any tilt.

#include "TestHarness.h"

#include "behaviour/RestSchedule.h"

namespace
{

// The real 待机 pool as the manifest ships it (8 idle-* sheets); tests build
// it the way Pet::scheduleIdleBeat() does, minus whichever sheet is the base.
idle_schedule::Pool realPool()
{
  idle_schedule::Pool pool;
  pool.neutral << QStringLiteral("idle-looking-around.webp")
               << QStringLiteral("idle-dozing.webp")
               << QStringLiteral("idle-yawning.webp")
               << QStringLiteral("idle-breathing.webp")
               << QStringLiteral("idle-humming.webp")
               << QStringLiteral("idle-startled-awake.webp")
               << QStringLiteral("idle-blank-mutter.webp")
               << QStringLiteral("idle-stretching.webp");
  return pool;
}

int weightOf(const std::vector<idle_schedule::Candidate>& candidates,
             const idle_schedule::Pool& pool, const QString& file)
{
  for (const idle_schedule::Candidate& candidate : candidates) {
    if (idle_schedule::fileNameFor(candidate.id, pool) == file) {
      return candidate.weight;
    }
  }
  return -1;
}

// The thresholds, the multipliers and the two pose file names are the
// behaviour contract; pin them so a change is a conscious decision, not a
// drive-by edit. Deep night itself is pinned through the proactive constants
// it is defined by.
void testConstantsPinned()
{
  CHECK(rest_schedule::kSleepyHoursBegin == 23);
  CHECK(rest_schedule::kAwakeIdleBeatPercent == 100);
  CHECK(rest_schedule::kSleepyIdleBeatPercent == 150);
  CHECK(rest_schedule::kQuietIdleBeatPercent == 200);
  CHECK(rest_schedule::kQuietSleepyTiltPercent == 400);
  CHECK(rest_schedule::kQuietLivelyTiltPercent == 25);
  CHECK(rest_schedule::kSleepySleepyTiltPercent == 200);
  CHECK(rest_schedule::kSleepyLivelyTiltPercent == 50);
  CHECK(QString::fromLatin1(rest_schedule::kSleepSheet) == QStringLiteral("idle-dozing.webp"));
  CHECK(QString::fromLatin1(rest_schedule::kWakeSheet) == QStringLiteral("idle-startled-awake.webp"));
  CHECK(proactive::kNightHoursBegin == 0);
  CHECK(proactive::kNightHoursEnd == 6);
}

// The hour boundary is exact on both sides: 5 is deep night, 6 is morning;
// 22 is daytime, 23 is the wind-down.
void testQuietHourBoundaries()
{
  CHECK(rest_schedule::isQuietHours(0));
  CHECK(rest_schedule::isQuietHours(3));
  CHECK(rest_schedule::isQuietHours(5));
  CHECK(!rest_schedule::isQuietHours(6));
  CHECK(!rest_schedule::isQuietHours(12));
  CHECK(!rest_schedule::isQuietHours(22));
  CHECK(!rest_schedule::isQuietHours(23));
}

void testSleepyHourBoundaries()
{
  CHECK(!rest_schedule::isSleepyHours(12));
  CHECK(!rest_schedule::isSleepyHours(22));
  CHECK(rest_schedule::isSleepyHours(23));
  CHECK(rest_schedule::isSleepyHours(0));
  CHECK(rest_schedule::isSleepyHours(3));
  CHECK(rest_schedule::isSleepyHours(5));
  CHECK(!rest_schedule::isSleepyHours(6));
}

// Idempotent from both sides: a double tuck-in and a wake after the wake do
// nothing. The asleep gates are the whole contract the two call sites read.
void testSleepStateMachine()
{
  using rest_schedule::SleepState;
  CHECK(rest_schedule::fallAsleep(SleepState::Awake) == SleepState::Asleep);
  CHECK(rest_schedule::fallAsleep(SleepState::Asleep) == SleepState::Asleep);
  CHECK(rest_schedule::wakeUp(SleepState::Asleep) == SleepState::Awake);
  CHECK(rest_schedule::wakeUp(SleepState::Awake) == SleepState::Awake);
  CHECK(rest_schedule::blocksIdleBeat(SleepState::Asleep));
  CHECK(!rest_schedule::blocksIdleBeat(SleepState::Awake));
  CHECK(rest_schedule::blocksProactive(SleepState::Asleep));
  CHECK(!rest_schedule::blocksProactive(SleepState::Awake));
}

// Exact integer maths: the base delay the pet ships with is 45-90 s, so the
// wind-down runs it at 67.5-135 s and deep night at 90-180 s.
void testIdleBeatStretch()
{
  CHECK(rest_schedule::idleBeatPercent(12) == 100);
  CHECK(rest_schedule::idleBeatPercent(18) == 100);
  CHECK(rest_schedule::idleBeatPercent(22) == 100);
  CHECK(rest_schedule::idleBeatPercent(23) == 150);
  CHECK(rest_schedule::idleBeatPercent(0) == 200);
  CHECK(rest_schedule::idleBeatPercent(5) == 200);
  CHECK(rest_schedule::idleBeatPercent(6) == 100);
  CHECK(rest_schedule::scaleIdleDelayMs(45000, 12) == 45000);
  CHECK(rest_schedule::scaleIdleDelayMs(45000, 23) == 67500);
  CHECK(rest_schedule::scaleIdleDelayMs(45000, 0) == 90000);
  CHECK(rest_schedule::scaleIdleDelayMs(90000, 23) == 135000);
  CHECK(rest_schedule::scaleIdleDelayMs(90000, 3) == 180000);
  CHECK(rest_schedule::scaleIdleDelayMs(0, 3) == 0);
}

// The two sides of the 待机 pool, plus the sheets that lean neither way:
// the startled wake exists to be interrupted and mood/drag sheets never
// belong to the idle draw at all.
void testSheetLists()
{
  CHECK(rest_schedule::isSleepySheet(QStringLiteral("idle-dozing.webp")));
  CHECK(rest_schedule::isSleepySheet(QStringLiteral("idle-yawning.webp")));
  CHECK(rest_schedule::isSleepySheet(QStringLiteral("idle-breathing.webp")));
  CHECK(rest_schedule::isSleepySheet(QStringLiteral("idle-stretching.webp")));
  CHECK(rest_schedule::isLivelySheet(QStringLiteral("idle-humming.webp")));
  CHECK(rest_schedule::isLivelySheet(QStringLiteral("idle-looking-around.webp")));
  CHECK(rest_schedule::isLivelySheet(QStringLiteral("idle-blank-mutter.webp")));
  CHECK(!rest_schedule::isSleepySheet(QStringLiteral("idle-startled-awake.webp")));
  CHECK(!rest_schedule::isLivelySheet(QStringLiteral("idle-startled-awake.webp")));
  CHECK(!rest_schedule::isSleepySheet(QStringLiteral("idle-humming.webp")));
  CHECK(!rest_schedule::isLivelySheet(QStringLiteral("idle-dozing.webp")));
  CHECK(!rest_schedule::isSleepySheet(QStringLiteral("emotion-cheerful-wave.webp")));
  CHECK(!rest_schedule::isLivelySheet(QStringLiteral("drag-by-cursor.webp")));
  CHECK(!rest_schedule::isSleepySheet(QString()));
  CHECK(!rest_schedule::isLivelySheet(QString()));
}

// Outside the wind-down the tilt is the identity, so the caller can apply it
// unconditionally.
void testTiltIdentityOutsideWindDown()
{
  const idle_schedule::Pool pool = realPool();
  const std::vector<idle_schedule::Candidate> base = idle_schedule::buildCandidates(pool, 50);
  CHECK(int(base.size()) == pool.neutral.size());
  const std::vector<idle_schedule::Candidate> day = rest_schedule::tiltByNight(base, pool, 12);
  CHECK(int(day.size()) == int(base.size()));
  for (size_t i = 0; i < base.size(); ++i) {
    CHECK(day[i].id == base[i].id);
    CHECK(day[i].weight == base[i].weight);
  }
  // Spot hours on both sides of each boundary keep the draw untouched.
  for (const int hour : {6, 18, 22}) {
    const std::vector<idle_schedule::Candidate> same = rest_schedule::tiltByNight(base, pool, hour);
    int total = 0;
    for (const idle_schedule::Candidate& candidate : same) {
      total += candidate.weight;
    }
    int baseTotal = 0;
    for (const idle_schedule::Candidate& candidate : base) {
      baseTotal += candidate.weight;
    }
    CHECK(int(same.size()) == int(base.size()));
    CHECK(total == baseTotal);
  }
}

// Deep night: sleepy sheets quadruple (25 -> 100), lively sheets divide by
// four (25 -> 6, above the floor), the neutral one stays, and rest -- the
// 300 that lives in idle_schedule, not in this table -- stays the heaviest
// candidate of the whole draw, so the confidence floor holds at 3am.
void testDeepNightTiltWeights()
{
  const idle_schedule::Pool pool = realPool();
  const std::vector<idle_schedule::Candidate> base = idle_schedule::buildCandidates(pool, 50);
  CHECK(int(base.size()) == 8);
  const std::vector<idle_schedule::Candidate> night = rest_schedule::tiltByNight(base, pool, 3);
  CHECK(int(night.size()) == 8);
  CHECK(weightOf(night, pool, QStringLiteral("idle-dozing.webp")) == 100);
  CHECK(weightOf(night, pool, QStringLiteral("idle-yawning.webp")) == 100);
  CHECK(weightOf(night, pool, QStringLiteral("idle-breathing.webp")) == 100);
  CHECK(weightOf(night, pool, QStringLiteral("idle-stretching.webp")) == 100);
  CHECK(weightOf(night, pool, QStringLiteral("idle-humming.webp")) == 6);
  CHECK(weightOf(night, pool, QStringLiteral("idle-looking-around.webp")) == 6);
  CHECK(weightOf(night, pool, QStringLiteral("idle-blank-mutter.webp")) == 6);
  CHECK(weightOf(night, pool, QStringLiteral("idle-startled-awake.webp")) == 25);
  CHECK(idle_schedule::confidenceOf(night) >= idle_schedule::kMinConfidence);
}

// The wind-down leans, but gently: double the sleepy, halve the lively.
void testWindDownTiltWeights()
{
  const idle_schedule::Pool pool = realPool();
  const std::vector<idle_schedule::Candidate> base = idle_schedule::buildCandidates(pool, 50);
  const std::vector<idle_schedule::Candidate> dusk = rest_schedule::tiltByNight(base, pool, 23);
  CHECK(int(dusk.size()) == 8);
  CHECK(weightOf(dusk, pool, QStringLiteral("idle-dozing.webp")) == 50);
  CHECK(weightOf(dusk, pool, QStringLiteral("idle-humming.webp")) == 12);
  CHECK(weightOf(dusk, pool, QStringLiteral("idle-startled-awake.webp")) == 25);
  CHECK(idle_schedule::confidenceOf(dusk) >= idle_schedule::kMinConfidence);
}

// A weight of 1 survives the division (fade, never vanish); weights <= 0 are
// never revived by a multiplier; an id outside the pool maps to no file name
// and keeps its weight; the empty pool tilts to the empty table.
void testTiltFloorsAndDisabled()
{
  idle_schedule::Pool pool;
  pool.neutral << QStringLiteral("idle-humming.webp") << QStringLiteral("idle-dozing.webp");
  std::vector<idle_schedule::Candidate> base;
  base.push_back(idle_schedule::Candidate{0, 1});
  base.push_back(idle_schedule::Candidate{1, 1});
  const std::vector<idle_schedule::Candidate> night = rest_schedule::tiltByNight(base, pool, 3);
  CHECK(int(night.size()) == 2);
  CHECK(night[0].id == 0);
  CHECK(night[0].weight == 1);
  CHECK(night[1].weight == 4);

  std::vector<idle_schedule::Candidate> mixed;
  mixed.push_back(idle_schedule::Candidate{0, 0});
  mixed.push_back(idle_schedule::Candidate{1, -5});
  const std::vector<idle_schedule::Candidate> tilted = rest_schedule::tiltByNight(mixed, pool, 3);
  CHECK(tilted[0].weight == 0);
  CHECK(tilted[1].weight == -5);

  std::vector<idle_schedule::Candidate> stray;
  stray.push_back(idle_schedule::Candidate{99, 7});
  const std::vector<idle_schedule::Candidate> kept = rest_schedule::tiltByNight(stray, pool, 3);
  CHECK(int(kept.size()) == 1);
  CHECK(kept[0].weight == 7);

  idle_schedule::Pool empty;
  const std::vector<idle_schedule::Candidate> emptyBase = idle_schedule::buildCandidates(empty, 50);
  CHECK(emptyBase.empty());
  CHECK(rest_schedule::tiltByNight(emptyBase, empty, 3).empty());
}

// The mood groups (empty in the live pool since 2026-12-12) are neither
// sleepy nor lively: if a pack ever re-fills them the tilt must leave the
// sheets alone and only shift the balance through the idle rows.
void testTiltLeavesMoodSheetsAlone()
{
  idle_schedule::Pool pool;
  pool.warm << QStringLiteral("play-petting-cat.webp");
  pool.aloof << QStringLiteral("emotion-tsundere-angry.webp");
  const std::vector<idle_schedule::Candidate> base = idle_schedule::buildCandidates(pool, 50);
  CHECK(int(base.size()) == 2);
  const std::vector<idle_schedule::Candidate> night = rest_schedule::tiltByNight(base, pool, 3);
  CHECK(int(night.size()) == 2);
  for (size_t i = 0; i < base.size(); ++i) {
    CHECK(night[i].id == base[i].id);
    CHECK(night[i].weight == base[i].weight);
  }
}

} // namespace

int tst_rest()
{
  const int before = tst::failCount();
  testConstantsPinned();
  testQuietHourBoundaries();
  testSleepyHourBoundaries();
  testSleepStateMachine();
  testIdleBeatStretch();
  testSheetLists();
  testTiltIdentityOutsideWindDown();
  testDeepNightTiltWeights();
  testWindDownTiltWeights();
  testTiltFloorsAndDisabled();
  testTiltLeavesMoodSheetsAlone();

  return tst::failCount() - before;
}
