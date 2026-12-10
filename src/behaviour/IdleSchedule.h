#pragma once

#include <QtGlobal>

#include <QString>
#include <QStringList>

#include <algorithm>
#include <vector>

#include "Affinity.h"

// ---------------------------------------------------------------------------
// IdleSchedule.h -- one beat of the pet's own decision making: docs/ai?????????.md ??5.2
// (weighted draw), ??10.6 (convergence and parking) and ??10.8 (confidence floor).
//
// What it replaces: the idle timer used to pick a sheet uniformly out of whatever was not
// on stage, every single time, and threw the beat away whenever the pet was busy. Three
// problems with that, each with the discipline borrowed from the reference project
// (insoulforge, read-only under 3rdparty/ -- ideas only, its licence forbids copying code):
//
//   1. Doing nothing was never an option (??5.2: "??????????????????"). Rest is now a candidate
//      with its own weight, and it is the heaviest single one.
//   2. Nothing stopped a performance chain (??10.6: "?????????????????? <= 3 ???"). Three
//      self-initiated acts in a row are followed by a forced rest, the same way the
//      reference project caps its rounds and only allows the closing move on the last one.
//   3. A busy beat was dropped (??10.6: "?????????????????????????????????"). The beat is now parked
//      in ONE slot -- the newest parks over the older one, exactly like the reference
//      project collapses everything that arrives while it is busy into a single pending
//      flag -- and it expires if it waits too long, so a stale intention never plays
//      out of the blue. Before a parked beat is served it is checked against the current
//      pool: "re-judge the context once the round is over".
//
// Confidence (??10.8): the share of the heaviest candidate in the whole draw. A draw whose
// mass is smeared over a huge pool is noise, so below kMinConfidence the pet keeps still.
// There is deliberately no second, "expensive" tier to fall back to: the fallback IS rest.
//
// CONSTRAINTS -- same list as OverridePolicy.h: no QObject, no Q_OBJECT, no QWidget, no
// QTimer, no I/O, no logging. Header-only, Qt6::Core-only. The random number is a
// parameter in [0, 1), so every outcome below is reachable from a test without a seed.
// ---------------------------------------------------------------------------

namespace idle_schedule {

struct Candidate {
    int id = 0;       // the caller's own slot; -1 is reserved for rest
    int weight = 0;   // > 0 to take part; anything else is skipped
};

// ---- the value table ------------------------------------------------------------

inline constexpr int kRestId = -1;

// Weights are in tenths of a point so that a group share never truncates to zero.
// ??5.2's base weights: rest 30, idle bits 20. The two mood groups have no row in ??5.2;
// they take the neighbouring tiers (play 10 for the warm sheets, mutter 6 for the aloof
// ones) so that mood is a lean on top of the idle draw, not a second draw.
inline constexpr int kRestWeight = 300;
inline constexpr int kNeutralGroupWeight = 200;
inline constexpr int kWarmGroupWeight = 100;
inline constexpr int kAloofGroupWeight = 60;

// ??10.8: below this share of the total mass the draw is "unsure" and keeps still.
inline constexpr double kMinConfidence = 0.25;

// ??10.6: self-initiated acts in a row, then a forced rest.
inline constexpr int kMaxSelfInitiated = 3;

// ??10.6: a parked beat that has waited longer than this many beats is discarded.
inline constexpr int kPendingTtlBeats = 2;

// ---- what a beat produces --------------------------------------------------------

struct Decision {
    enum class Kind {
        Rest,
        Act,
    };

    Kind kind = Kind::Rest;
    int id = kRestId;          // the candidate chosen, when kind == Act
    double confidence = 0.0;   // heaviest share of the draw this beat looked at
    int runLength = 0;         // self-initiated acts in a row after this beat
    bool forcedByCap = false;        // rest because the run-length cap said so
    bool forcedByConfidence = false; // rest because the draw was too flat to mean anything
    bool servedPending = false;      // the act was a parked beat, served late
    bool droppedPending = false;     // a parked beat expired or no longer fitted the pool
};

struct State {
    int runLength = 0;    // self-initiated acts in a row
    bool pending = false; // the ONE parking slot
    int pendingId = kRestId;
    int pendingAge = 0;   // beats the parked intent has waited without being served
};


// ---- the draw ------------------------------------------------------------------

// Sum of the weights that actually take part. Non-positive weights are invisible here
// and in pick(), so a caller may keep a disabled candidate in the list.
inline int totalWeight(const std::vector<Candidate>& candidates)
{
    int total = 0;
    for (const Candidate& candidate : candidates) {
        if (candidate.weight > 0) {
            total += candidate.weight;
        }
    }
    return total;
}

// The heaviest share of the whole draw, rest included. With an empty pool the heaviest
// share is rest's own: the outcome is certain, and that certainty is the fallback.
inline double confidenceOf(const std::vector<Candidate>& candidates)
{
    int heaviest = kRestWeight;
    for (const Candidate& candidate : candidates) {
        heaviest = std::max(heaviest, candidate.weight);
    }
    return double(heaviest) / double(totalWeight(candidates) + kRestWeight);
}

// True when `id` names a candidate with a positive weight. This is the whole of the
// "re-judge the context" step for a parked beat: a sheet that was blacklisted, became the
// base action or left the pool while the beat was waiting is no longer a legal move.
inline bool isLegal(const std::vector<Candidate>& candidates, int id)
{
    if (id < 0) {
        return false;
    }
    for (const Candidate& candidate : candidates) {
        if (candidate.id == id) {
            return candidate.weight > 0;
        }
    }
    return false;
}

// The weighted draw itself. `u` is uniform in [0, 1); out-of-range values are pulled back
// in rather than trusted. Rest owns the first kRestWeight units of the roll, so its share
// of the outcomes is exactly its share of the mass.
inline int pick(const std::vector<Candidate>& candidates, double u)
{
    const double unit = std::clamp(u, 0.0, 0.999999999);
    const int total = totalWeight(candidates) + kRestWeight;
    int roll = int(unit * double(total));
    if (roll < kRestWeight) {
        return kRestId;
    }
    roll -= kRestWeight;
    for (const Candidate& candidate : candidates) {
        if (candidate.weight <= 0) {
            continue;
        }
        if (roll < candidate.weight) {
            return candidate.id;
        }
        roll -= candidate.weight;
    }
    return kRestId; // rounding left the roll past the last candidate
}


// ---- one beat -------------------------------------------------------------------
//
// Order of the checks, and why in this order:
//   busy     -> decide what the beat would have done, then park it (or let the parked
//               one age); the run length is untouched because nothing was performed.
//   parked   -> a free stage serves the parked beat first, after the expiry and legality
//               checks; when the cap refuses it the refusal IS the beat (a rest).
//   cap      -> the fourth self-initiated act in a row is refused and the counter starts
//               over; this comes before the draw so that no random number can extend a run.
//   flatness -> too flat a draw keeps still; the counter starts over because stillness
//               broke the chain just as much as a drawn rest would.
//   draw     -> rest or an act.
inline Decision step(State& state, const std::vector<Candidate>& candidates, double u, bool busy)
{
    Decision decision;
    decision.confidence = confidenceOf(candidates);

    if (busy) {
        const int wouldDo = pick(candidates, u);
        if (wouldDo != kRestId) {
            // Newest parks over the oldest: one slot, one intention.
            state.pending = true;
            state.pendingId = wouldDo;
            state.pendingAge = 0;
        } else if (state.pending) {
            ++state.pendingAge;
            if (state.pendingAge > kPendingTtlBeats) {
                state.pending = false;
                state.pendingId = kRestId;
                state.pendingAge = 0;
                decision.droppedPending = true;
            }
        }
        decision.runLength = state.runLength;
        return decision;
    }

    if (state.pending) {
        state.pending = false;
        const int parkedId = state.pendingId;
        state.pendingId = kRestId;
        state.pendingAge = 0;
        if (parkedId == kRestId || !isLegal(candidates, parkedId)) {
            decision.droppedPending = true;
        } else if (state.runLength >= kMaxSelfInitiated) {
            decision.forcedByCap = true;
            state.runLength = 0;
            decision.droppedPending = true;
            // The cap's rest is the beat. Falling through to a fresh draw here would
            // let the random number spend the forced rest on another act, which is
            // exactly the performance chain the cap exists to cut.
            return decision;
        } else {
            ++state.runLength;
            decision.kind = Decision::Kind::Act;
            decision.id = parkedId;
            decision.servedPending = true;
            decision.runLength = state.runLength;
            return decision;
        }
    }

    if (state.runLength >= kMaxSelfInitiated) {
        decision.forcedByCap = true;
        state.runLength = 0;
        return decision;
    }

    if (decision.confidence < kMinConfidence) {
        decision.forcedByConfidence = true;
        state.runLength = 0;
        return decision;
    }

    const int chosen = pick(candidates, u);
    if (chosen == kRestId) {
        state.runLength = 0;
        return decision;
    }
    ++state.runLength;
    decision.kind = Decision::Kind::Act;
    decision.id = chosen;
    decision.runLength = state.runLength;
    return decision;
}


// ---- the pool the pet draws from -------------------------------------------------
//
// Three groups of manifest slugs. The neutral group is whatever the pack files under
// "idle-"; the two mood groups are named here once so that Pet and --schedule-trace build
// the same list and a rename in the pack breaks both at once.

// ??10.7: the sheets a high score leans towards.
inline constexpr const char* kWarmSheets[] = {
    "play-petting-cat.webp",
    "emotion-cheerful-wave.webp",
    "emotion-curtsy.webp",
};
inline constexpr int kWarmSheetCount = 3;

// ??10.7: the sheets a low score leans towards.
inline constexpr const char* kAloofSheets[] = {
    "emotion-tsundere-angry.webp",
    "emotion-impatient-tap.webp",
};
inline constexpr int kAloofSheetCount = 2;

inline bool matchesAny(const QString& file, const char* const* sheets, int count)
{
    for (int i = 0; i < count; ++i) {
        if (file == QLatin1String(sheets[i])) {
            return true;
        }
    }
    return false;
}

inline bool isWarmSheet(const QString& file)
{
    return matchesAny(file, kWarmSheets, kWarmSheetCount);
}

inline bool isAloofSheet(const QString& file)
{
    return matchesAny(file, kAloofSheets, kAloofSheetCount);
}

struct Pool {
    QStringList neutral;
    QStringList warm;
    QStringList aloof;
};

// A group's weight is split evenly among its sheets and then tilted by the score.
// Every taking part sheet keeps at least one unit, so a small disfavoured group can fade
// but never vanish: a low-score pet is still occasionally glad to see you.
inline int shareWeight(int groupWeight, int count, affinity::Group group, int score)
{
    if (count <= 0) {
        return 0;
    }
    const int percent = affinity::weightPercent(group, score);
    return std::max(1, groupWeight * percent / (affinity::kFlatPercent * count));
}

// Builds the candidate list. Ids are positions in the concatenation neutral + warm + aloof,
// which fileNameFor() turns back into a file name. An empty group simply contributes
// nothing. `score` must already be the one the orchestrator is allowed to read (see
// affinity::orchestratorScore()).
inline std::vector<Candidate> buildCandidates(const Pool& pool, int score)
{
    std::vector<Candidate> out;
    const int sizes[3] = {int(pool.neutral.size()), int(pool.warm.size()), int(pool.aloof.size())};
    const int groupWeights[3] = {kNeutralGroupWeight, kWarmGroupWeight, kAloofGroupWeight};
    const affinity::Group groups[3] = {affinity::Group::Neutral, affinity::Group::Warm,
                                       affinity::Group::Aloof};
    for (int group = 0; group < 3; ++group) {
        const int weight = shareWeight(groupWeights[group], sizes[group], groups[group], score);
        for (int i = 0; i < sizes[group]; ++i) {
            out.push_back(Candidate{int(out.size()), weight});
        }
    }
    return out;
}

// The file a candidate id names; a null string for anything that is not in the pool.
inline QString fileNameFor(int id, const Pool& pool)
{
    if (id < 0) {
        return QString();
    }
    if (id < pool.neutral.size()) {
        return pool.neutral.at(id);
    }
    const int afterNeutral = id - pool.neutral.size();
    if (afterNeutral < pool.warm.size()) {
        return pool.warm.at(afterNeutral);
    }
    const int afterWarm = afterNeutral - pool.warm.size();
    if (afterWarm < pool.aloof.size()) {
        return pool.aloof.at(afterWarm);
    }
    return QString();
}

} // namespace idle_schedule
