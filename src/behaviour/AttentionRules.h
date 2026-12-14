#pragma once

#include <QtGlobal>

// ---------------------------------------------------------------------------
// AttentionRules.h -- the section 4.2 upper-tier cooldown.
//
// The attention ledger (Pet's attentionDebt_) maps tap streaks to three reaction
// tiers via affinity::temperFor(): friendly waves, impatient taps, annoyed sulks.
// The ledger itself decays on a slow clock, so without a cooldown a pet whose
// debt reached the top tier plays the SAME sulk sheet on every single tap until
// the decay crawls down -- an annoyed streak that reads as broken, not as mood.
//
// The cooldown is theatrical only: taps inside the window still count in the
// ledger (and still cost the section 10.7 long-term score), the sheet is the
// only thing suppressed. Pet picks the plain wave for a cooled-out tap.
//
// CONSTRAINTS -- same list as behaviour/OverridePolicy.h: header-only, no
// QObject, no I/O, no logging. Monotonic milliseconds, caller's clock.
// ---------------------------------------------------------------------------

namespace attention {

// Section 4.2 "20 s 冷却" (2026-12-14): after an impatient/annoyed sheet has
// played, further taps inside the window do not re-trigger the tier reaction.
inline constexpr qint64 kTierReactionCooldownMs = 20000;

// lastTierReactionMs < 0 means no tier reaction has played yet (never cooling).
// nowMs < lastTierReactionMs means the clock was re-armed in between (Pet rebuilds
// its gesture clock at startup): treated as released, not stuck cooling forever.
inline bool tierCooldownActive(qint64 nowMs, qint64 lastTierReactionMs)
{
    if (lastTierReactionMs < 0 || nowMs < lastTierReactionMs) {
        return false;
    }
    return nowMs - lastTierReactionMs < kTierReactionCooldownMs;
}

} // namespace attention
