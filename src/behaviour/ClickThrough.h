#pragma once

#include <QtGlobal>

// Click-through with a pet-owned grace window (design doc 10.2).
//
// What it is: once enabled, the pet stays visible and keeps animating, but its window stops
// receiving input, so clicks land on whatever is underneath. The Qt window flag
// Qt::WindowTransparentForInput does all of that -- no Win32 hook and no polling of global
// input state, which 13.1 refuses outright (that is why the original "hold Right Ctrl to
// interact for a moment" idea was dropped: a transparent window cannot even see the key).
//
// The grace window is the replacement. After the user turns click-through on, the pet keeps
// accepting clicks for kClickThroughGraceMs so the common "turn it on, then touch her"
// sequence still works; only after that does the window really stop receiving input. To be
// clickable again afterwards, the user flips the tray toggle off.
//
// Deliberate limits, same discipline as behaviour/DecodeBlacklist.h:
// - Pure logic. No QObject, no Q_OBJECT, no widget, no timer, no file access and no logging,
//  so it stays includable from a target that links nothing but Qt6::Core. `nowMs` is always
//  a parameter: the caller owns the clock, which is what lets a unit test walk the whole
//  15 seconds without sleeping. The QTimer in Pet only ever calls back into
//  applyClickThrough(), which asks this class the question below.
// - The deadline is memory only. The *preference* (on/off) is persisted by appConfig as
//  pet/clickThrough; the grace window is not, because a saved deadline would already be long
//  expired after a restart and would silently change what the user sees on launch.

namespace clickthrough {

// How long the pet keeps accepting clicks after the user turns click-through on. The design
// fixes this at 15 s; a stray edit to it would otherwise pass every behavioural assertion.
inline constexpr qint64 kClickThroughGraceMs = 15000;

// Sentinel for "click-through was never enabled", which is also the state after disable().
// Negative on purpose: a real wall-clock reading is positive, so no timestamp can alias it.
inline constexpr qint64 kNotEnabled = -1;

// The whole rule as a pure predicate: given when the user enabled click-through, does the
// window reject input at nowMs?
//
// The window is half-open: one millisecond before the deadline the pet is still clickable,
// at the deadline it is transparent. Pet arms its QTimer with the same constant, so the two
// cannot drift apart.
//
// Clock fail-safe: a wall clock that steps backwards (NTP correction, timezone change, the
// user editing it) reads as "still inside the window", i.e. NOT transparent. That is the safe
// direction to err -- the alternative would take the pet's clickability away at a moment
// nobody asked for, and a pet that cannot be clicked has no recovery path except restarting.
inline bool isTransparentFor(qint64 enableAtMs, qint64 nowMs)
{
  if (enableAtMs < 0) {
    return false;
  }
  if (nowMs < enableAtMs) {
    return false;
  }
  return nowMs - enableAtMs >= kClickThroughGraceMs;
}

// Milliseconds still to wait before the window turns transparent; 0 when it already is
// transparent or when click-through is off. A rolled-back clock answers the full window, which
// is the same fail-safe direction isTransparentFor() takes: assume the user can still click.
inline qint64 graceRemainingFor(qint64 enableAtMs, qint64 nowMs)
{
  if (enableAtMs < 0) {
    return 0;
  }
  if (nowMs <= enableAtMs) {
    return kClickThroughGraceMs;
  }
  const qint64 elapsed = nowMs - enableAtMs;
  return elapsed >= kClickThroughGraceMs ? qint64(0) : kClickThroughGraceMs - elapsed;
}

// The pet's own record of the toggle: whether the user asked for click-through, and when.
class ClickThrough {
public:
  // Records an explicit enable at nowMs. Enabling again refreshes the deadline: the grace
  // window exists to cover "the user just turned this on and wants to touch the pet", so a
  // second enable is a second such request, not a continuation of the first.
  void enable(qint64 nowMs)
  {
    enabledAtMs_ = nowMs;
  }

  // Turns it off and forgets the deadline, so the window is immediately clickable again and
  // a later enable cannot inherit a stale timestamp.
  void disable()
  {
    enabledAtMs_ = kNotEnabled;
  }

  // Whether the user has click-through on, grace window running or not. This is the value
  // that gets persisted; the transient part is what isTransparentAt() answers.
  bool isRequested() const
  {
    return enabledAtMs_ != kNotEnabled;
  }

  qint64 enabledAtMs() const
  {
    return enabledAtMs_;
  }

  // Does the window reject input at nowMs? False while the grace window is still open, false
  // forever once disabled, false when never enabled.
  bool isTransparentAt(qint64 nowMs) const
  {
    return isTransparentFor(enabledAtMs_, nowMs);
  }

  // How much grace is left, for the timer re-arm and for logging.
  qint64 graceRemainingAt(qint64 nowMs) const
  {
    return graceRemainingFor(enabledAtMs_, nowMs);
  }

private:
  qint64 enabledAtMs_ = kNotEnabled;
};

} // namespace clickthrough
