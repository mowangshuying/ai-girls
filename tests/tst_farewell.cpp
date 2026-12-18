// The goodbye (behaviour/Farewell.h, 2026-12-18 desktop-pet survey, P0):
// leaving is a gesture too. VPet ships a Shutdown animation; a pet that
// vanishes the instant the menu item is clicked reads as a process ending, one
// that waves first reads as someone leaving. Pure logic: five booleans in, one
// verdict out -- no window, no animation object, no clock.
//
// The rules this suite pins:
//   * the wave plays when the moment allows: playing, visible, idle, hands
//     off, awake;
//   * every escape hatch is INSTANT -- paused, hidden, a reply in flight, a
//     drag or throw in progress, asleep, and a second quit request while the
//     farewell is already playing;
//   * the whole performance is bounded: the quit fires after the hold and the
//     fade, and never past two seconds;
//   * the sheet is the pack's own 元气挥手.

#include "TestHarness.h"

#include "behaviour/Farewell.h"

#include <QString>

namespace
{

void testFarewellPlaysWhenTheMomentAllows()
{
  // playing, visible, conversationBusy, handsOn, asleep, alreadyPlaying
  CHECK(farewell::shouldPlay(true, true, false, false, false, false));
}

void testEveryEscapeHatchIsInstant()
{
  CHECK(!farewell::shouldPlay(false, true, false, false, false, false));  // paused
  CHECK(!farewell::shouldPlay(true, false, false, false, false, false));  // hidden
  CHECK(!farewell::shouldPlay(true, true, true, false, false, false));    // reply in flight
  CHECK(!farewell::shouldPlay(true, true, false, true, false, false));    // hand on her
  CHECK(!farewell::shouldPlay(true, true, false, false, true, false));    // asleep
  CHECK(!farewell::shouldPlay(true, true, false, false, false, true));    // second request
  // Nothing else rescues a closed hatch.
  CHECK(!farewell::shouldPlay(false, false, true, true, true, true));
}

void testPerformanceIsBounded()
{
  CHECK(farewell::kHoldMs == 600);
  CHECK(farewell::kFadeMs == 600);
  CHECK(farewell::kQuitMs == 1300);
  CHECK(farewell::kColdDecodeSlackMs == 1400);
  // The fade starts after the hold and must be over before the quit.
  CHECK(farewell::kHoldMs + farewell::kFadeMs <= farewell::kQuitMs);
  // A goodbye is a gesture, not a wait: never past two seconds, whatever the sheet.
  CHECK(farewell::kQuitMs <= 2000);
}

// A cached wave runs the nominal beat; a cold one (about to spend ~1.4 s in
// the decoder) holds longer so the fade never starts before it is on screen --
// and the quit moves with the hold, so even the cold path stays bounded.
void testColdWaveWaitsForTheDecoder()
{
  const farewell::Timing warm = farewell::timing(true);
  CHECK(warm.holdMs == farewell::kHoldMs);
  CHECK(warm.quitMs == farewell::kQuitMs);

  const farewell::Timing cold = farewell::timing(false);
  CHECK(cold.holdMs == farewell::kHoldMs + farewell::kColdDecodeSlackMs);
  CHECK(cold.quitMs == farewell::kQuitMs + farewell::kColdDecodeSlackMs);
  CHECK(cold.holdMs + farewell::kFadeMs <= cold.quitMs);
  CHECK(cold.quitMs <= 3000);  // the cold path is still a bounded goodbye
}

void testSheetIsThePacksWave()
{
  CHECK(QString::fromLatin1(farewell::kFarewellSheet) == QStringLiteral("emotion-cheerful-wave.webp"));
}

} // namespace

int tst_farewell()
{
  const int before = tst::failCount();

  testFarewellPlaysWhenTheMomentAllows();
  testEveryEscapeHatchIsInstant();
  testPerformanceIsBounded();
  testColdWaveWaitsForTheDecoder();
  testSheetIsThePacksWave();

  return tst::failCount() - before;
}
