#pragma once

#include <QtGlobal>

#include <QString>

#include <vector>

#include "IdleSchedule.h"
#include "Proactive.h"

// ---------------------------------------------------------------------------
// RestSchedule.h -- her own daily rhythm (2026-12-18). Two halves:
//
//   1. A MANUAL sleep/wake switch (「哄睡/叫醒」, tray menu): she lies down
//      (idle-dozing loops on stage), and while asleep she is COMPLETELY quiet
//      -- no self-initiated idle beat, no proactive speech. A tap wakes her
//      (idle-startled-awake plays one round). The idea is the 精华 of the two
//      sleeping desktop pets in the 2026-12-18 survey (dsh-pet's 睡觉: sleep
//      means TOTAL silence plus dream-talk-free quiet, a click wakes her;
//      Mate-Engine's Sleep), minus everything the survey rejected (no
//      schedule-driven auto-nap: a pet that vanishes on a timer reads as a
//      bug, not as a pet -- so sleep only ever starts by an explicit user
//      hand, and the deep night stays a LEAN, never a forced nap).
//
//   2. The deep-night lean for the idle draw -- the runtime 时段编排 that the
//      stage-7 notes left unbuilt. Late at night the idle beat stretches
//      (fewer beats: she is not here to perform) and the pool tilts towards
//      the sleepy sheets (小憩/哈欠/呼吸/伸懒腰) away from the lively ones
//      (哼歌/东张西望/发呆碎碎念). Quiet hours reuse the proactive speech
//      cap's window constants -- ONE definition of deep night, no drift.
//
// CONSTRAINTS -- same list as IdleSchedule.h: header-only, no QObject, no
// QWidget, no QTimer, no I/O, no logging. Qt6::Core only, so
// tests/tst_rest.cpp can pin every rule. Percentages are integers, not
// doubles, so every outcome is exactly reproducible in a test.
// ---------------------------------------------------------------------------

namespace rest_schedule {

// ---- the clock face -------------------------------------------------------------
//
// Deep night is the proactive cap's window ([0, 6)): a pet who must not speak
// at 3am is also a pet who should not perform at 3am. 23:00-24:00 is the
// wind-down hour: quieter than daytime, louder than deep night.

inline constexpr int kSleepyHoursBegin = 23;  // [23, 24) plus quiet hours below

// Deep night, straight from the proactive speech cap -- single source.
inline bool isQuietHours(int hour)
{
    return hour >= proactive::kNightHoursBegin && hour < proactive::kNightHoursEnd;
}

// The whole wind-down: deep night plus the hour before it.
inline bool isSleepyHours(int hour)
{
    return hour >= kSleepyHoursBegin || isQuietHours(hour);
}

// ---- the manual sleep switch -----------------------------------------------------

enum class SleepState {
    Awake,
    Asleep,
};

// Both transitions are idempotent: the menu can be tapped twice, the wake-tap
// can land after the menu already woke her, and neither may toggle anything.
inline SleepState fallAsleep(SleepState /*state*/)
{
    return SleepState::Asleep;
}

inline SleepState wakeUp(SleepState /*state*/)
{
    return SleepState::Awake;
}

// A sleeping pet does not act on her own and does not open her mouth. What
// she does NOT block: the user's own chat (they started it), drags and
// throws (physics stays honest -- you can carry a sleeping pet across the
// desk), and the wake-up tap itself, which is the switch, not a gesture.
inline bool blocksIdleBeat(SleepState state)
{
    return state == SleepState::Asleep;
}

inline bool blocksProactive(SleepState state)
{
    return state == SleepState::Asleep;
}

// The sleeping sheets. The pack has no dedicated bed-time loop, so the sleep
// pose is the standing nap (idle-dozing, 原地小憩沉眠) and the wake-up round
// is the startled wake (idle-startled-awake, 打瞌睡被惊醒) -- both already in
// the manifest's 待机 category, no new art.
inline constexpr const char* kSleepSheet = "idle-dozing.webp";
inline constexpr const char* kWakeSheet = "idle-startled-awake.webp";

// ---- the deep-night lean ---------------------------------------------------------

// The idle countdown stretches at night: fewer beats, not louder ones.
// Integer percents on purpose -- a float here would make the delay depend on
// rounding mode.
inline constexpr int kAwakeIdleBeatPercent = 100;
inline constexpr int kSleepyIdleBeatPercent = 150;   // 23:00-24:00
inline constexpr int kQuietIdleBeatPercent = 200;    // [0, 6)

inline int idleBeatPercent(int hour)
{
    if (isQuietHours(hour)) {
        return kQuietIdleBeatPercent;
    }
    if (isSleepyHours(hour)) {
        return kSleepyIdleBeatPercent;
    }
    return kAwakeIdleBeatPercent;
}

inline int scaleIdleDelayMs(int delayMs, int hour)
{
    return int(qint64(delayMs) * idleBeatPercent(hour) / 100);
}

// The sleepy side of the 待机 pool and the lively side. idle-startled-awake
// is neither: it exists to be INTERRUPTED (its own name says so), it never
// leans either way on its own.
inline bool isSleepySheet(const QString& file)
{
    return file == QLatin1String("idle-dozing.webp")
        || file == QLatin1String("idle-yawning.webp")
        || file == QLatin1String("idle-breathing.webp")
        || file == QLatin1String("idle-stretching.webp");
}

inline bool isLivelySheet(const QString& file)
{
    return file == QLatin1String("idle-humming.webp")
        || file == QLatin1String("idle-looking-around.webp")
        || file == QLatin1String("idle-blank-mutter.webp");
}

// Pool tilt percents: sleepy sheets rise, lively sheets fall. The deep night
// leans harder than the wind-down hour. 25 % = divided by four.
inline constexpr int kQuietSleepyTiltPercent = 400;
inline constexpr int kQuietLivelyTiltPercent = 25;
inline constexpr int kSleepySleepyTiltPercent = 200;
inline constexpr int kSleepyLivelyTiltPercent = 50;

// Tilt a built candidate table by the hour. Outside the wind-down this is the
// identity, so the caller can apply it unconditionally. Candidates with a
// non-positive weight stay exactly as they are -- a disabled sheet must not
// be revived by a multiplier -- and every divided weight keeps the floor of
// 1, the same "fade but never vanish" rule as idle_schedule::shareWeight.
// Rest itself is not a row in the table (idle_schedule owns its 300), so the
// rest share falls at night exactly as much as the act share rises: a sleepy
// pet is more often mid-doze, not more often motionless.
inline std::vector<idle_schedule::Candidate> tiltByNight(
    const std::vector<idle_schedule::Candidate>& candidates,
    const idle_schedule::Pool& pool, int hour)
{
    if (!isSleepyHours(hour)) {
        return candidates;
    }
    const int sleepyPct = isQuietHours(hour) ? kQuietSleepyTiltPercent : kSleepySleepyTiltPercent;
    const int livelyPct = isQuietHours(hour) ? kQuietLivelyTiltPercent : kSleepyLivelyTiltPercent;
    std::vector<idle_schedule::Candidate> out;
    out.reserve(candidates.size());
    for (const idle_schedule::Candidate& candidate : candidates) {
        if (candidate.weight <= 0) {
            out.push_back(candidate);
            continue;
        }
        const QString file = idle_schedule::fileNameFor(candidate.id, pool);
        int weight = candidate.weight;
        if (isSleepySheet(file)) {
            weight = candidate.weight * sleepyPct / 100;
        } else if (isLivelySheet(file)) {
            weight = candidate.weight * livelyPct / 100;
            if (weight < 1) {
                weight = 1;
            }
        }
        out.push_back(idle_schedule::Candidate{candidate.id, weight});
    }
    return out;
}

} // namespace rest_schedule
