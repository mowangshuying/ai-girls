// The proactive-speech confidence gate (behaviour/Proactive.h, 2026-12-15):
// whether SHE opens her mouth on her own. Pure logic, like every suite in
// here: synthetic contexts, no clock, no endpoint, no widget.
//
// The rules this suite pins:
//   * the cooldown is a HARD GATE -- inside 30 minutes of her last line the
//     score is zero, whatever else the moment looks like (a 25-minute
//     evaluation period must never become a back-to-back monologue);
//   * deep night caps the whole score at 20 -- no combination of factors
//     wakes her up at 3am;
//   * the first ten minutes after a real interaction belong to the user, the
//     longing factor is linear between the quiet window and two hours, and
//     never-spoken counts as fully cooled;
//   * a long separation outranks the time of day when picking the corpus;
//   * the line draw is deterministic in the seed and covers every slot.

#include "TestHarness.h"

#include "behaviour/Proactive.h"

namespace
{

proactive::Context ctx(int hour, int affinity, qint64 sinceInteraction, qint64 sinceProactive)
{
  proactive::Context c;
  c.hourOfDay = hour;
  c.affinity = affinity;
  c.secsSinceLastInteraction = sinceInteraction;
  c.secsSinceLastProactive = sinceProactive;
  return c;
}

// The thresholds and caps are the behaviour contract; pin the exact numbers so
// a change of them is a conscious decision, not a drive-by edit.
void testConstantsPinned()
{
  CHECK(proactive::kConfidenceThreshold == 65);
  CHECK(proactive::kNightMaxConfidence == 20);
  CHECK(proactive::kNightHoursBegin == 0);
  CHECK(proactive::kNightHoursEnd == 6);
  CHECK(proactive::kCooldownStartSecs == 30 * 60);
  CHECK(proactive::kQuietAfterInteractionSecs == 10 * 60);
}

// The cooldown is a hard gate, not a discount: inside 30 minutes of her last
// line the score is zero, however loud the other factors are.
void testCooldownIsAHardGate()
{
  CHECK(proactive::confidence(ctx(20, 100, 3 * 3600, 25 * 60)) == 0);
  CHECK(proactive::confidence(ctx(20, 100, 3 * 3600, 30 * 60)) == 0);
  // One second past the gate the other factors apply again (0 + 30 + 35 + 10).
  CHECK(proactive::confidence(ctx(20, 100, 3 * 3600, 30 * 60 + 1)) == 75);
  // Never having spoken up (-1) is not inside any cooldown.
  CHECK(proactive::confidence(ctx(20, 100, 3 * 3600, -1)) == 100);
}

// Deep night: every factor at maximum still caps at 20 -- below the threshold.
// The hour boundary is exact: 5 is capped, 6 is a normal morning.
void testNightHardCap()
{
  CHECK(proactive::confidence(ctx(3, 100, 30 * 3600, 10 * 3600)) == proactive::kNightMaxConfidence);
  CHECK(proactive::confidence(ctx(0, 100, 30 * 3600, 10 * 3600)) == proactive::kNightMaxConfidence);
  CHECK(proactive::confidence(ctx(5, 100, 30 * 3600, 10 * 3600)) == proactive::kNightMaxConfidence);
  CHECK(proactive::confidence(ctx(6, 100, 30 * 3600, 10 * 3600)) >= proactive::kConfidenceThreshold);
}

// The daypart weight differs by exactly its own spread (30 evening vs 12 at
// 23:00) when every other factor is pinned to the same value.
void testDaypartWeights()
{
  const int evening = proactive::confidence(ctx(20, 0, 2 * 3600 + 1, 5 * 3600));
  const int late = proactive::confidence(ctx(23, 0, 2 * 3600 + 1, 5 * 3600));
  CHECK(evening - late == 30 - 12);
}

// The longing factor: zero inside the quiet window, linear to full at two
// hours, and the whole score lands under the threshold while the user is
// recently around even with everything else at maximum.
void testLongingRespectsQuietWindow()
{
  CHECK(proactive::confidence(ctx(8, 100, 5 * 60, 10 * 3600)) == 25 + 28 + 0 + 10);  // 63 < 65
  CHECK(proactive::confidence(ctx(8, 100, 2 * 3600, 10 * 3600)) == 25 + 28 + 35 + 10);
  // Linear midpoint: one hour apart -> (3600-600)*35/6600 = 15.
  CHECK(proactive::confidence(ctx(8, 100, 3600, 10 * 3600)) == 25 + 28 + 15 + 10);
}

// The bond factor adds exactly ten, from affinity 0 to affinity 100.
void testBondAddsUpToTen()
{
  const int low = proactive::confidence(ctx(12, 0, 3 * 3600, 5 * 3600));
  const int high = proactive::confidence(ctx(12, 100, 3 * 3600, 5 * 3600));
  CHECK(high - low == 10);
}

// Never having spoken up draws the same fully-cooled score as hours of silence.
void testNeverSpokeGetsFullCooldown()
{
  CHECK(proactive::confidence(ctx(12, 50, 3 * 3600, -1)) ==
        proactive::confidence(ctx(12, 50, 3 * 3600, 5 * 3600)));
}

// The corpus choice: a long separation outranks the time of day.
void testCategoryReunionBeatsDaypart()
{
  CHECK(proactive::categoryFor(ctx(8, 50, 25 * 3600, -1)) == proactive::Category::Reunion);
  CHECK(proactive::categoryFor(ctx(20, 50, 25 * 3600, -1)) == proactive::Category::Reunion);
}

void testCategoryBoundaries()
{
  // Miss starts exactly at two hours apart (>=), Reunion at 24 hours (>=).
  CHECK(proactive::categoryFor(ctx(8, 50, 2 * 3600, -1)) == proactive::Category::Miss);
  CHECK(proactive::categoryFor(ctx(8, 50, 2 * 3600 - 1, -1)) == proactive::Category::Morning);
  CHECK(proactive::categoryFor(ctx(8, 50, 24 * 3600, -1)) == proactive::Category::Reunion);
  CHECK(proactive::categoryFor(ctx(8, 50, 24 * 3600 - 1, -1)) == proactive::Category::Miss);
  // The daypart boundaries, with the user recently around: 6 morning, 11
  // afternoon, 17 evening, 23 and 5 night.
  CHECK(proactive::categoryFor(ctx(6, 50, 60, -1)) == proactive::Category::Morning);
  CHECK(proactive::categoryFor(ctx(10, 50, 60, -1)) == proactive::Category::Morning);
  CHECK(proactive::categoryFor(ctx(11, 50, 60, -1)) == proactive::Category::Afternoon);
  CHECK(proactive::categoryFor(ctx(16, 50, 60, -1)) == proactive::Category::Afternoon);
  CHECK(proactive::categoryFor(ctx(17, 50, 60, -1)) == proactive::Category::Evening);
  CHECK(proactive::categoryFor(ctx(22, 50, 60, -1)) == proactive::Category::Evening);
  CHECK(proactive::categoryFor(ctx(23, 50, 60, -1)) == proactive::Category::Night);
  CHECK(proactive::categoryFor(ctx(5, 50, 60, -1)) == proactive::Category::Night);
}

// The first-meeting split (2026-12-18 survey, P0): a user she has never met
// gets the introduction, never "I missed you"; once she has said hello without
// an answer she misses them (not a reunion); and the default context -- every
// existing caller -- reads as post-meeting. The gate is untouched by the split:
// the hello is actually spoken in the daytime.
void testFirstMeetingSplit()
{
  CHECK(proactive::Context().everInteracted == true);
  CHECK(proactive::Context().introduced == false);

  proactive::Context first = ctx(8, 50, 30 * 24 * 3600, -1);
  first.everInteracted = false;
  CHECK(proactive::categoryFor(first) == proactive::Category::FirstMeet);
  CHECK(proactive::confidence(first) >= proactive::kConfidenceThreshold);

  proactive::Context helloUnanswered = first;
  helloUnanswered.introduced = true;
  CHECK(proactive::categoryFor(helloUnanswered) == proactive::Category::Miss);

  // A met user is unaffected by the introduced flag: long apart is still a reunion.
  proactive::Context met = first;
  met.everInteracted = true;
  met.introduced = true;
  CHECK(proactive::categoryFor(met) == proactive::Category::Reunion);
}

// The welcome-back greeting (2026-12-18 survey, P1-9): the first touch after a
// long absence answers at once -- only for somebody she has met, only when the
// absence already reads as Miss or Reunion, and never inside the quiet window
// after her own last line. No confidence gate: the touch is the user's.
void testReturnGreeting()
{
  proactive::Category out = proactive::Category::Morning;

  // Three hours apart: a Miss line, on the touch.
  proactive::Context back = ctx(15, 50, 3 * 3600, -1);
  CHECK(proactive::returnGreeting(back, &out));
  CHECK(out == proactive::Category::Miss);

  // Days apart: a Reunion line.
  back.secsSinceLastInteraction = 3 * 24 * 3600;
  CHECK(proactive::returnGreeting(back, &out));
  CHECK(out == proactive::Category::Reunion);

  // A short absence is no absence: the touch gets its ordinary reaction.
  back.secsSinceLastInteraction = 2 * 3600 - 1;
  CHECK(!proactive::returnGreeting(back, &out));
  back.secsSinceLastInteraction = 0;
  CHECK(!proactive::returnGreeting(back, &out));

  // She just spoke up: the user may have heard it; not twice.
  back.secsSinceLastInteraction = 3 * 24 * 3600;
  back.secsSinceLastProactive = 600;  // == kQuietAfterInteractionSecs
  CHECK(!proactive::returnGreeting(back, &out));
  back.secsSinceLastProactive = 601;
  CHECK(proactive::returnGreeting(back, &out));

  // A stranger gets no reunion: the introduction has its own clock.
  back.secsSinceLastProactive = -1;
  back.everInteracted = false;
  back.introduced = true;
  CHECK(!proactive::returnGreeting(back, &out));

  // A null out is allowed; deep night does not silence a touch the user made.
  back.everInteracted = true;
  CHECK(proactive::returnGreeting(back, nullptr));
  back.hourOfDay = 3;
  CHECK(proactive::returnGreeting(back, &out));
  CHECK(out == proactive::Category::Reunion);
}

// The draw is deterministic in the seed, tolerates a negative one, refuses an
// empty corpus, and reaches every slot.
void testPickIndexDeterministic()
{
  CHECK(proactive::pickIndex(3, 7) == proactive::pickIndex(3, 7));
  CHECK(proactive::pickIndex(3, 7) == 1);
  CHECK(proactive::pickIndex(3, 9) == 0);
  CHECK(proactive::pickIndex(3, -4) == 1);  // a negative seed mirrors, not wraps
  CHECK(proactive::pickIndex(0, 5) == -1);
  CHECK(proactive::pickIndex(-1, 5) == -1);
  for (int slot = 0; slot < 3; ++slot)
  {
    bool hit = false;
    for (qint64 seed = 0; seed < 9 && !hit; ++seed)
    {
      hit = proactive::pickIndex(3, seed) == slot;
    }
    CHECK(hit);
  }
}

// A pending follow-up is an honest reason to want to speak: +15 inside the
// longing cap (35), and deep night still caps the WHOLE score afterwards.
void testPendingFollowUpBoostsLonging()
{
  // One hour apart: longing is 15 by decay, 30 with the follow-up boost.
  const int base = proactive::confidence(ctx(12, 0, 3600, 5 * 3600));
  proactive::Context with = ctx(12, 0, 3600, 5 * 3600);
  with.pendingFollowUp = true;
  const int boosted = proactive::confidence(with);
  CHECK(boosted == base + 15);
  // Already-full longing cannot grow further (the cap is per factor).
  proactive::Context cappedWith = ctx(12, 0, 3 * 3600, 5 * 3600);
  cappedWith.pendingFollowUp = true;
  const int capped = proactive::confidence(ctx(12, 0, 3 * 3600, 5 * 3600));
  CHECK(proactive::confidence(cappedWith) == capped);
  // Deep night still wins: a follow-up never wakes her at 3am.
  proactive::Context night = ctx(3, 100, 3 * 3600, 5 * 3600);
  night.pendingFollowUp = true;
  CHECK(proactive::confidence(night) == proactive::kNightMaxConfidence);
}

} // namespace

int tst_proactive()
{
  const int before = tst::failCount();

  testConstantsPinned();
  testCooldownIsAHardGate();
  testNightHardCap();
  testDaypartWeights();
  testLongingRespectsQuietWindow();
  testBondAddsUpToTen();
  testNeverSpokeGetsFullCooldown();
  testCategoryReunionBeatsDaypart();
  testCategoryBoundaries();
  testFirstMeetingSplit();
  testReturnGreeting();
  testPickIndexDeterministic();
  testPendingFollowUpBoostsLonging();

  return tst::failCount() - before;
}
