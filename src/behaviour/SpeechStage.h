#pragma once

#include <QString>
#include <QtGlobal>

// ---------------------------------------------------------------------------
// SpeechStage.h -- her body while she talks (2026-12-18 survey, P0). Three of
// the five surveyed pets give her a visible THINKING state before the first
// word (VPet Think, dsh-pet 思考冒泡, clawd thinking) and a talking posture
// while she speaks (VPet Say, dsh-pet 碎碎念动画); before this she kept
// idling through the whole reply, so a slow model looked like a frozen pet.
//
// The stage machine is the pure half: a reply's signals in, the stage out.
// Pet owns the sheets -- the stage takes the stage as a loop that ONLY this
// machine ends (the sleep pose's mechanism), so nothing else ever hands it
// back on a frame boundary:
//
//   replyStarted  -> Think (Talk at once for a proactive line: she already
//                    knows the words)        [asleep / hands on / paused: None]
//   first delta   -> Think becomes Talk
//   text settled  -> Talk stays while her voice still reads it or the
//                    proactive bubble holds it; otherwise None
//   reply settled -> a Think that never became Talk (a failure before any
//                    word) is released; a held Talk outlives the turn
//   speech ended  -> a Talk held by the voice is released; a proactive one
//                    waits for its bubble
//
// Ownership is the caller's question: endOverride() must only run when the
// stage is really on the speech sheets -- a tap reaction that took the stage
// mid-reply is the USER's and must play its round.
//
// Qt6::Core only, header-only, no clock: tests/tst_speech.cpp pins every row.
// ---------------------------------------------------------------------------

namespace speech_stage {

enum class Stage { None, Think, Talk };

// The pack's own sheets (manifest file names). The thinking loop and the
// three 碎碎念 clips are the only talking postures the pack has; all four are
// 10-second clips, which is why they ride as loops and never as one-shots.
constexpr char kThinkSheet[] = "work-thinking-bubbles.webp";

constexpr int kTalkSheetCount = 3;
inline const char* talkSheetAt(int index)
{
    static const char* const kTalkSheets[kTalkSheetCount] = {
        "mutter-screen.webp",       // 碎碎念-对屏碎碎念
        "mutter-wiping-desk.webp",  // 碎碎念-擦桌碎碎念
        "idle-blank-mutter.webp",   // 碎碎念-发呆碎碎念
    };
    return (index >= 0 && index < kTalkSheetCount) ? kTalkSheets[index] : nullptr;
}

inline bool isThinkSheet(const QString& file)
{
    return file == QLatin1String(kThinkSheet);
}

inline bool isTalkSheet(const QString& file)
{
    for (int i = 0; i < kTalkSheetCount; ++i) {
        if (file == QLatin1String(talkSheetAt(i))) {
            return true;
        }
    }
    return false;
}

inline bool isSpeechSheet(const QString& file)
{
    return isThinkSheet(file) || isTalkSheet(file);
}

// Deterministic draw among the talking clips: same seed, same sheet -- the
// property the unit test pins (the runtime seed is the millisecond clock).
inline int pickTalkIndex(qint64 seed)
{
    if (seed < 0) {
        seed = -seed;
    }
    return int(seed % kTalkSheetCount);
}

// What the moment allows. A sleeping pet answers in her sleep -- the pose
// stays (2026-12-18: sleep only ever changes by an explicit hand); hands on
// (a drag, a throw) own the stage; a paused pet shows nothing new.
struct Gate {
    bool asleep = false;
    bool handsOn = false;
    bool paused = false;
};

inline Stage onReplyStarted(Stage cur, const Gate& gate, bool proactive)
{
    if (gate.asleep || gate.handsOn || gate.paused) {
        return Stage::None;
    }
    return proactive ? Stage::Talk : Stage::Think;
}

inline Stage onFirstDelta(Stage cur)
{
    return cur == Stage::Think ? Stage::Talk : cur;
}

// `speaking`: her voice is still reading this reply on a visible surface.
// `proactiveHeld`: a proactive line's talk pose belongs to its bubble.
inline Stage onReplyTextSettled(Stage cur, bool speaking, bool proactiveHeld)
{
    if (cur == Stage::None) {
        return Stage::None;
    }
    return (cur == Stage::Talk && (speaking || proactiveHeld)) ? Stage::Talk : Stage::None;
}

// `held`: the talk pose still has a keeper (voice or bubble) after the turn.
inline Stage onReplySettled(Stage cur, bool held)
{
    return (cur == Stage::Talk && held) ? Stage::Talk : Stage::None;
}

inline Stage onSpeechEnded(Stage cur, bool proactiveHeld)
{
    return (cur == Stage::Talk && proactiveHeld) ? Stage::Talk : Stage::None;
}

// The stage is on the speech sheets only when the override actually on stage
// -- or still waiting to land -- is one of them.
inline bool ownsStage(const QString& overrideFile, const QString& wantedFile)
{
    return isSpeechSheet(overrideFile) || isSpeechSheet(wantedFile);
}

} // namespace speech_stage
