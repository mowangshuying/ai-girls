#pragma once

#include <QtGlobal>

// ---------------------------------------------------------------------------
// Farewell.h -- leaving is a gesture too (2026-12-18 survey, P0). VPet ships a
// Shutdown animation and a StartUP one: a pet that vanishes the instant the
// menu item is clicked reads as a process ending, one that waves first reads
// as someone leaving. The pack has 元气挥手 (emotion-cheerful-wave), so the
// goodbye costs no new art.
//
// The whole performance is bounded by kQuitMs: the wave loops under a short
// full-opacity hold, the window fades over the last stretch, and the app quits
// whether or not the animation landed (a cold decode, a hidden window, a
// compositor that ignores windowOpacity -- none of them may keep the process
// alive). Every escape hatch stays instant: a reply in flight, a hand on her,
// a paused or sleeping pet, an invisible window, or a second quit request
// while the farewell is already playing all quit NOW.
//
// Qt6::Core only, header-only: tests/tst_farewell.cpp pins every row.
// ---------------------------------------------------------------------------

namespace farewell {

constexpr char kFarewellSheet[] = "emotion-cheerful-wave.webp";

// The wave holds at full opacity, then the window fades out; the quit fires a
// little after the fade so the last frame is never cut mid-transition.
constexpr int kHoldMs = 600;
constexpr int kFadeMs = 600;
constexpr int kQuitMs = 1300;

// A sheet that is not in the decode cache yet costs about 1.4 s to land
// (measured, see docs §10.9). On a cold wave the hold is stretched by that
// slack so the fade does not start before the wave is on screen; the quit
// clock moves with it and stays bounded either way.
constexpr int kColdDecodeSlackMs = 1400;

struct Timing {
    int holdMs;  // full opacity, from the request
    int quitMs;  // the process is gone by here, wave or no wave
};

inline Timing timing(bool sheetCached)
{
    if (sheetCached) {
        return Timing{kHoldMs, kQuitMs};
    }
    return Timing{kHoldMs + kColdDecodeSlackMs, kQuitMs + kColdDecodeSlackMs};
}

inline bool shouldPlay(bool playing, bool visible, bool conversationBusy, bool handsOn, bool asleep,
                       bool alreadyPlaying)
{
    if (alreadyPlaying) {
        return false;  // the second quit request ends the farewell at once
    }
    return playing && visible && !conversationBusy && !handsOn && !asleep;
}

} // namespace farewell
