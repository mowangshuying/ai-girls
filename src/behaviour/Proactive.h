#pragma once

// Proactive speech (user request 2026-12-15: 主动搭话的置信度决策 + 定时问候;
// ideas from insoulforge's Jev confidence gate, rule-only version): whether
// SHE opens her mouth on her own, and which corpus the line comes from.
//
// This is the pure half: a confidence score over the moment (time of day, how
// long since the user was last around, how long since she last spoke up, the
// affinity score), a hard deep-night cap, and a deterministic line picker.
// The caller (Pet) supplies the context and the corpus; nothing here touches a
// clock, a network endpoint or a widget. Zero I/O, Qt6::Core only, like every
// header in src/behaviour/, so tests/tst_proactive.cpp can pin every rule.
//
// The discipline mirrors the idle scheduler: a low-confidence moment is a beat
// spent quiet, not a beat wasted -- bothering the user is the one failure mode
// this layer exists to prevent. The lines themselves are her OWN words (fixed
// Chinese, like the persona -- a role's language is not UI copy), so they live
// with the persona in Pet.cpp, not here and not in tr().

#include <QString>
#include <algorithm>

namespace proactive {

// The moment, as the caller observes it.
struct Context
{
    int hourOfDay = 12;   // 0..23, local clock
    int affinity = 50;    // 0..100, the long-term score
    qint64 secsSinceLastInteraction = 0;  // the user's last message/gesture
    qint64 secsSinceLastProactive = -1;   // her last spoken-up line; -1 = never
    bool pendingFollowUp = false;  // the ledger holds a note she has not asked
                                   // after yet -- an honest reason to want to talk
    // The first-meeting split (2026-12-18 survey, P0): a pet that has never
    // met the user must introduce herself, not say "I missed you". Both
    // default to the post-meeting reading so every existing caller and test
    // keeps its behaviour.
    bool everInteracted = true;    // the user has said or touched something, ever
    bool introduced = false;       // ...and she has already said hello once
};

// Hard caps and floors, all part of the behaviour contract and pinned by tests.
constexpr int kConfidenceThreshold = 65;      // at or above: she may speak
constexpr int kNightHoursBegin = 0;           // [0, 6): deep night, hard-capped
constexpr int kNightHoursEnd = 6;
constexpr int kNightMaxConfidence = 20;       // the night cap keeps it below the threshold
constexpr qint64 kQuietAfterInteractionSecs = 10 * 60;  // just talked: the moment is the user's
constexpr qint64 kFullLongingSecs = 2 * 60 * 60;        // apart this long = full longing
constexpr qint64 kCooldownStartSecs = 30 * 60;          // spoke this recently: cooldown floor
constexpr qint64 kFullCooldownSecs = 4 * 60 * 60;       // apart this long = cooldown done

inline int clampScore(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// 0..100. Four additive factors, each capped separately so no single signal
// can carry a line on its own:
//   cooldown (0..25) -- she spoke this recently, repeating herself is nagging;
//   daypart  (0..30) -- evening and morning are her chatty hours, deep night is not;
//   longing  (0..35) -- how long since the user was last around (the biggest
//                       weight: missing them is the honest reason to speak);
//                       a pending follow-up adds +15 inside the same cap --
//                       having promised to care about a thing and not asked
//                       after it yet is the same honest reason;
//   bond     (0..10) -- a long relationship earns a little more courage.
// Two hard gates sit on top, because a 25-minute evaluation period must never
// turn into a back-to-back monologue:
//   * inside kCooldownStartSecs of her last line the score is ZERO, whatever
//     else the moment looks like;
//   * deep night caps the WHOLE score at kNightMaxConfidence -- no combination
//     of factors wakes her up at 3am.
inline int confidence(const Context &c)
{
    if (c.secsSinceLastProactive >= 0 && c.secsSinceLastProactive <= kCooldownStartSecs) {
        return 0;  // hard gate: inside the cooldown she never speaks up
    }
    int cooldown;
    if (c.secsSinceLastProactive < 0) {
        cooldown = 25;  // never spoke up: nothing to cool down
    } else {
        const qint64 span = kFullCooldownSecs - kCooldownStartSecs;
        cooldown = clampScore(int((c.secsSinceLastProactive - kCooldownStartSecs) * 25 / span), 0, 25);
    }

    int daypart;
    if (c.hourOfDay >= kNightHoursBegin && c.hourOfDay < kNightHoursEnd) {
        daypart = 4;
    } else if (c.hourOfDay < 11) {
        daypart = 28;
    } else if (c.hourOfDay < 17) {
        daypart = 24;
    } else if (c.hourOfDay < 23) {
        daypart = 30;
    } else {
        daypart = 12;
    }

    int longing = 0;
    if (c.secsSinceLastInteraction > kQuietAfterInteractionSecs) {
        const qint64 span = kFullLongingSecs - kQuietAfterInteractionSecs;
        longing = clampScore(int((c.secsSinceLastInteraction - kQuietAfterInteractionSecs) * 35 / span),
                             0, 35);
    }
    // A pending follow-up is an honest reason to want to speak: +15 inside the
    // same cap. Deep night still caps the WHOLE score afterwards.
    if (c.pendingFollowUp) {
        longing = clampScore(longing + 15, 0, 35);
    }

    const int bond = clampScore(c.affinity, 0, 100) / 10;

    int score = cooldown + daypart + longing + bond;
    if (c.hourOfDay >= kNightHoursBegin && c.hourOfDay < kNightHoursEnd) {
        score = std::min(score, kNightMaxConfidence);
    }
    return clampScore(score, 0, 100);
}

enum class Category { Morning, Afternoon, Evening, Night, Miss, Reunion, FirstMeet };

// Which corpus to draw from. Being apart for a long time outranks the time of
// day -- "好久不见" beats "晚上好": the reunion is the truer thing to say --
// except when there is nobody to reunite with: a user she has never met gets
// the introduction (Coopanion's first-run guide, in one line), and once she
// has said hello without an answer she misses them rather than welcoming them
// back. The confidence gate is unchanged by the split -- the longing factor
// still counts a never-interacted user as long missed, so the hello is spoken.
inline Category categoryFor(const Context &c)
{
    if (!c.everInteracted) {
        return c.introduced ? Category::Miss : Category::FirstMeet;
    }
    if (c.secsSinceLastInteraction >= 24 * 60 * 60) {
        return Category::Reunion;
    }
    if (c.secsSinceLastInteraction >= 2 * 60 * 60) {
        return Category::Miss;
    }
    if (c.hourOfDay >= 6 && c.hourOfDay < 11) {
        return Category::Morning;
    }
    if (c.hourOfDay >= 11 && c.hourOfDay < 17) {
        return Category::Afternoon;
    }
    if (c.hourOfDay >= 17 && c.hourOfDay < 23) {
        return Category::Evening;
    }
    return Category::Night;
}

// The welcome-back greeting (2026-12-18 survey, P1-9; airi's "back at the
// keyboard" trigger, on a touch instead of a keystroke): the FIRST touch after
// a long absence is answered at once. Unlike the proactive timer this rides on
// the user's own action, so it carries no interruption risk and needs no
// confidence gate -- but it keeps three restraints: she greets only somebody
// she has met (a first meeting is the introduction's job, on its own clock),
// only when the absence already reads as Miss or Reunion, and never within the
// quiet window after her own last line -- words the user may just have heard
// are not said twice. Writes the corpus into `out` when it returns true.
inline bool returnGreeting(const Context &c, Category *out)
{
    if (!c.everInteracted) {
        return false;
    }
    const Category category = categoryFor(c);
    if (category != Category::Miss && category != Category::Reunion) {
        return false;
    }
    if (c.secsSinceLastProactive >= 0 && c.secsSinceLastProactive <= kQuietAfterInteractionSecs) {
        return false;
    }
    if (out) {
        *out = category;
    }
    return true;
}

// Deterministic draw: same seed, same line -- the property the unit test pins
// (the runtime seed is the millisecond clock, so she varies in the wild).
// A count of zero or less yields -1: no corpus for this category means she
// says nothing, never invents.
inline int pickIndex(int count, qint64 seed)
{
    if (count <= 0) {
        return -1;
    }
    if (seed < 0) {
        seed = -seed;
    }
    return int(seed % qint64(count));
}

} // namespace proactive
