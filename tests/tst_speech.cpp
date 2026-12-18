// The speech stage (behaviour/SpeechStage.h, 2026-12-18 desktop-pet survey,
// P0): her body while she talks. Three of the five surveyed pets show a
// THINKING state before the first word and a talking posture while she
// speaks; before this she idled through every reply. Pure logic, like every
// suite in here: a signal in, a stage out -- no sheet, no window, no clock.
//
// The rules this suite pins:
//   * a real reply starts as Think, a proactive line as Talk (she already
//     knows the words); a real reply replaces a proactive pose still waiting;
//   * asleep, hands on (drag/throw) and paused refuse the stage -- the sleep
//     pose only ever changes by an explicit hand;
//   * the first delta turns Think into Talk; nothing else does;
//   * text settled keeps Talk only while the voice reads it or the proactive
//     bubble holds it; a Think that never became a word is released;
//   * reply settled releases a Think, keeps a held Talk (the voice outlives
//     the turn); speech ended releases everything the bubble does not hold;
//   * the sheets are the pack's own (one thinking clip, three 碎碎念 clips),
//     the draw is deterministic and covers every slot;
//   * ownership is only ever on the speech sheets -- a tap reaction or the
//     sleep pose must never be ended by the stage machine;
//   * the bubble's post-speech hold: 1.5 s from the voice's falling edge.

#include "TestHarness.h"

#include "behaviour/BubbleLayout.h"
#include "behaviour/SpeechStage.h"

#include <QString>

namespace
{

using speech_stage::Stage;

void testReplyStartsThinking()
{
  speech_stage::Gate open;
  CHECK(speech_stage::onReplyStarted(Stage::None, open, false) == Stage::Think);
  // A real reply replaces a proactive pose that is still waiting for its bubble.
  CHECK(speech_stage::onReplyStarted(Stage::Talk, open, false) == Stage::Think);
  CHECK(speech_stage::onReplyStarted(Stage::Think, open, false) == Stage::Think);
}

void testProactiveLineStartsTalking()
{
  speech_stage::Gate open;
  CHECK(speech_stage::onReplyStarted(Stage::None, open, true) == Stage::Talk);
  CHECK(speech_stage::onReplyStarted(Stage::Think, open, true) == Stage::Talk);
}

void testGatesRefuseTheStage()
{
  speech_stage::Gate gate;
  gate.asleep = true;
  CHECK(speech_stage::onReplyStarted(Stage::None, gate, false) == Stage::None);
  CHECK(speech_stage::onReplyStarted(Stage::None, gate, true) == Stage::None);
  // A pose that is on stage when the gate closes is released too.
  CHECK(speech_stage::onReplyStarted(Stage::Talk, gate, true) == Stage::None);

  gate = speech_stage::Gate();
  gate.handsOn = true;
  CHECK(speech_stage::onReplyStarted(Stage::None, gate, false) == Stage::None);

  gate = speech_stage::Gate();
  gate.paused = true;
  CHECK(speech_stage::onReplyStarted(Stage::None, gate, false) == Stage::None);

  CHECK(!speech_stage::Gate().asleep);
  CHECK(!speech_stage::Gate().handsOn);
  CHECK(!speech_stage::Gate().paused);
}

void testFirstDeltaTurnsThinkIntoTalk()
{
  CHECK(speech_stage::onFirstDelta(Stage::Think) == Stage::Talk);
  CHECK(speech_stage::onFirstDelta(Stage::Talk) == Stage::Talk);
  CHECK(speech_stage::onFirstDelta(Stage::None) == Stage::None);
}

void testTextSettledKeepsTalkOnlyWhileHeld()
{
  CHECK(speech_stage::onReplyTextSettled(Stage::Talk, false, false) == Stage::None);
  CHECK(speech_stage::onReplyTextSettled(Stage::Talk, true, false) == Stage::Talk);
  CHECK(speech_stage::onReplyTextSettled(Stage::Talk, false, true) == Stage::Talk);
  CHECK(speech_stage::onReplyTextSettled(Stage::Talk, true, true) == Stage::Talk);
  // No word ever arrived: there is nothing for the voice to read.
  CHECK(speech_stage::onReplyTextSettled(Stage::Think, true, false) == Stage::None);
  CHECK(speech_stage::onReplyTextSettled(Stage::Think, false, true) == Stage::None);
  CHECK(speech_stage::onReplyTextSettled(Stage::None, true, true) == Stage::None);
}

void testReplySettledReleasesThinkAndKeepsHeldTalk()
{
  CHECK(speech_stage::onReplySettled(Stage::Think, true) == Stage::None);
  CHECK(speech_stage::onReplySettled(Stage::Think, false) == Stage::None);
  CHECK(speech_stage::onReplySettled(Stage::Talk, true) == Stage::Talk);
  CHECK(speech_stage::onReplySettled(Stage::Talk, false) == Stage::None);
  CHECK(speech_stage::onReplySettled(Stage::None, true) == Stage::None);
}

void testSpeechEndedReleasesWhatTheBubbleDoesNotHold()
{
  CHECK(speech_stage::onSpeechEnded(Stage::Talk, false) == Stage::None);
  CHECK(speech_stage::onSpeechEnded(Stage::Talk, true) == Stage::Talk);
  CHECK(speech_stage::onSpeechEnded(Stage::Think, false) == Stage::None);
  CHECK(speech_stage::onSpeechEnded(Stage::None, true) == Stage::None);
}

void testSheetsAreThePacksOwn()
{
  CHECK(speech_stage::kTalkSheetCount == 3);
  CHECK(speech_stage::isThinkSheet(QStringLiteral("work-thinking-bubbles.webp")));
  CHECK(!speech_stage::isThinkSheet(QStringLiteral("idle-dozing.webp")));
  CHECK(!speech_stage::isTalkSheet(QStringLiteral("work-thinking-bubbles.webp")));
  CHECK(speech_stage::isSpeechSheet(QStringLiteral("work-thinking-bubbles.webp")));
  for (int i = 0; i < speech_stage::kTalkSheetCount; ++i) {
    const QString sheet = QString::fromLatin1(speech_stage::talkSheetAt(i));
    CHECK(!sheet.isEmpty());
    CHECK(speech_stage::isTalkSheet(sheet));
    CHECK(speech_stage::isSpeechSheet(sheet));
    // Distinct from every earlier slot: a repeated clip would make the draw a lie.
    for (int j = 0; j < i; ++j) {
      CHECK(sheet != QString::fromLatin1(speech_stage::talkSheetAt(j)));
    }
  }
  CHECK(speech_stage::talkSheetAt(-1) == nullptr);
  CHECK(speech_stage::talkSheetAt(speech_stage::kTalkSheetCount) == nullptr);
  // The sleep pose and the wave are nobody's speech.
  CHECK(!speech_stage::isSpeechSheet(QStringLiteral("idle-dozing.webp")));
  CHECK(!speech_stage::isSpeechSheet(QStringLiteral("emotion-cheerful-wave.webp")));
}

void testTalkDrawIsDeterministicAndCoversEverySlot()
{
  bool seen[speech_stage::kTalkSheetCount] = {false, false, false};
  for (qint64 seed = 0; seed < speech_stage::kTalkSheetCount; ++seed) {
    const int index = speech_stage::pickTalkIndex(seed);
    CHECK(index == speech_stage::pickTalkIndex(seed));  // same seed, same sheet
    CHECK(index >= 0 && index < speech_stage::kTalkSheetCount);
    seen[index] = true;
  }
  for (int i = 0; i < speech_stage::kTalkSheetCount; ++i) {
    CHECK(seen[i]);
  }
  // Negative seeds (a clock that reads before its epoch) still land in range.
  for (qint64 seed = -1; seed > -6; --seed) {
    const int index = speech_stage::pickTalkIndex(seed);
    CHECK(index >= 0 && index < speech_stage::kTalkSheetCount);
  }
  CHECK(speech_stage::pickTalkIndex(0) == speech_stage::pickTalkIndex(speech_stage::kTalkSheetCount));
}

void testOwnershipIsOnlyEverOnTheSpeechSheets()
{
  CHECK(speech_stage::ownsStage(QStringLiteral("work-thinking-bubbles.webp"), QString()));
  CHECK(speech_stage::ownsStage(QString(), QStringLiteral("mutter-screen.webp")));
  CHECK(speech_stage::ownsStage(QStringLiteral("idle-blank-mutter.webp"),
                                QStringLiteral("mutter-wiping-desk.webp")));
  // The user's tap reaction, the sleep pose, the base: not the machine's to end.
  CHECK(!speech_stage::ownsStage(QStringLiteral("emotion-cheerful-wave.webp"),
                                 QStringLiteral("emotion-cheerful-wave.webp")));
  CHECK(!speech_stage::ownsStage(QStringLiteral("idle-dozing.webp"), QString()));
  CHECK(!speech_stage::ownsStage(QStringLiteral("idle-breathing.webp"), QString()));
  CHECK(!speech_stage::ownsStage(QString(), QString()));
}

void testPostSpeechHold()
{
  CHECK(bubble::kPostSpeechHoldMs == 1500);
  // While the voice reads, the deadline is the "nothing is due" value.
  CHECK(!bubble::shouldDismiss(100000, -1));
  CHECK(!bubble::shouldDismiss(0, -1));
  // After the voice ends the hold runs from THAT edge, not from the settle.
  const qint64 deadline = bubble::postSpeechDeadline(10000);
  CHECK(deadline == 11500);
  CHECK(!bubble::shouldDismiss(11499, deadline));
  CHECK(bubble::shouldDismiss(11500, deadline));
  CHECK(bubble::postSpeechDeadline(0) == bubble::kPostSpeechHoldMs);
}

} // namespace

int tst_speech()
{
  const int before = tst::failCount();

  testReplyStartsThinking();
  testProactiveLineStartsTalking();
  testGatesRefuseTheStage();
  testFirstDeltaTurnsThinkIntoTalk();
  testTextSettledKeepsTalkOnlyWhileHeld();
  testReplySettledReleasesThinkAndKeepsHeldTalk();
  testSpeechEndedReleasesWhatTheBubbleDoesNotHold();
  testSheetsAreThePacksOwn();
  testTalkDrawIsDeterministicAndCoversEverySlot();
  testOwnershipIsOnlyEverOnTheSpeechSheets();
  testPostSpeechHold();

  return tst::failCount() - before;
}
