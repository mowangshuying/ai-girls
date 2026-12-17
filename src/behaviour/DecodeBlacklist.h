#pragma once

#include <QHash>
#include <QString>
#include <QtGlobal>

// Runtime degradation for sheets that cannot be decoded (docs/ai-girls-design.md §10.9).
//
// Why this exists: a cold WebP decode costs 1.3-1.4 s, and a broken sheet pays that
// again on every draw that picks it. The idle pool alone holds 8 sheets and re-draws
// every 45-90 s, so one corrupt file becomes an endless series of pointless decodes
// that never reach the screen. Recording the failure and excluding the file from the
// draw costs one hash lookup per candidate and lets the pet step over the bad asset.
//
// Deliberate limits:
// - Memory only. Nothing here is ever written to config/config.json: a 10 minute
//   transient is not a user preference, and persisting it would keep refusing an
//   action after the user fixed the pack and restarted the pet.
// - Pure logic. No QObject, no Q_OBJECT, no widgets, no file access and no logging,
//   so this header stays includable from a target that links nothing but Qt6::Core.
//   `now` is always a parameter: the caller owns the clock, which is what lets a test
//   walk the whole TTL without sleeping for ten minutes.
// - Lazy expiry, and therefore no cleanup pass. isBlocked() answers from the stored
//   timestamp, so recovery needs no timer and no pruning; the record count is bounded
//   by the asset pack (106 sheets), which is small enough to keep around until the
//   process ends. There is intentionally no prune-style API here -- it would have no
//   caller, and an expired record is already invisible to every question asked of it.

namespace blacklist {

// How long a failed sheet stays out of the draw. Short on purpose: a missing file may
// be a half-finished deployment and a broken one may be re-fetched while the pet runs,
// so the action has to come back on its own instead of needing a restart.
inline constexpr qint64 kDecodeTtlMs = 600000;

// Manifest file slug -> the wall-clock millisecond at which decoding it failed.
class DecodeFailures {
public:
    // Records a failure at nowMs.
    //
    // Repeating it for a file that is still blocked is idempotent: the FIRST timestamp
    // wins and is kept, so the record count and the recovery deadline do not move.
    // Keeping the first rather than resetting makes the window deterministic -- the
    // file comes back exactly kDecodeTtlMs after the failure was first observed, no
    // matter how many paths retry it in between. A resetting timer could be pushed out
    // indefinitely by requests that bypass the draw (the tray menu can ask for any
    // action, including a blocked one), which would quietly break the "recovers on its
    // own after 10 minutes" guarantee. A record whose window has already run out counts
    // as absent, so a file that fails again after recovering starts a fresh window.
    void markFailed(const QString& file, qint64 nowMs)
    {
        if (file.isEmpty()) {
            return;
        }
        const auto found = failedAt_.constFind(file);
        if (found != failedAt_.constEnd() && !expired(found.value(), nowMs)) {
            return;
        }
        failedAt_.insert(file, nowMs);
    }

    // True while the file is inside its window. This comparison IS the expiry rule:
    // the answer never depends on a cleanup pass having run first. An unknown file, or
    // an empty container, is never blocked.
    bool isBlocked(const QString& file, qint64 nowMs) const
    {
        const auto found = failedAt_.constFind(file);
        if (found == failedAt_.constEnd()) {
            return false;
        }
        return !expired(found.value(), nowMs);
    }

    // How many files are blocked at nowMs. Records whose window has run out are not
    // counted even though they are still stored, so this is the number of candidates a
    // draw at that instant would have to skip.
    int size(qint64 nowMs) const
    {
        int live = 0;
        for (auto it = failedAt_.constBegin(); it != failedAt_.constEnd(); ++it) {
            if (!expired(it.value(), nowMs)) {
                ++live;
            }
        }
        return live;
    }

private:
    // A clock that steps backwards (nowMs < failedAt) reads as "not expired yet", so the
    // file stays blocked. Waiting out a skewed clock is the safe direction: the
    // alternative would hand a sheet that just failed straight back to the draw.
    static bool expired(qint64 failedAt, qint64 nowMs)
    {
        return nowMs - failedAt >= kDecodeTtlMs;
    }

    QHash<QString, qint64> failedAt_;
};

} // namespace blacklist
