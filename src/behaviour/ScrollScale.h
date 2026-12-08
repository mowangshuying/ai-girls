#pragma once

#include <QVector>
#include <QtGlobal>

// Wheel-stepping over the size ladder (design doc 10.3).
//
// Scope, and the reason it is this narrow: the ladder itself -- Pet's sizeValues_ -- stays in
// Pet, because that same table is what builds the size submenu. Copying the five numbers in
// here would create a second source of truth that can drift away from the menu. So this header
// owns no table at all; every function takes the caller's table (or just its length) and does
// index arithmetic on it. (The design allowed the opposite split -- the header holding the
// table and offering findByScale()/nearestIndex() -- and that option was rejected for exactly
// this drift reason.)
//
// Pure logic, like behaviour/DecodeBlacklist.h: Qt6::Core only, no widget, no timer, no file
// access, no logging, so a unit test can enumerate the whole ladder without a window.

namespace scrollscale {

// The rung closest to `scale`, so a wheel step continues from wherever the restored scale
// actually sits rather than jumping to an end. Returns -1 for an empty table, which the caller
// must read as "there is no ladder, change nothing".
//
// Ties resolve to the rung found first, i.e. to the smaller index for an ascending table: the
// wheel may then only grow from there, which is the less surprising half of an ambiguous case.
// Distances are compared as the real numbers the ladder holds, so an exact hit on 0.32 finds
// the 0.32 rung instead of its neighbour.
inline int nearestRung(const QVector<qreal>& values, qreal scale)
{
  int best = -1;
  qreal bestDistance = 0.0;
  for (int i = 0; i < values.size(); ++i) {
    const qreal distance = qAbs(values.at(i) - scale);
    if (best < 0 || distance < bestDistance) {
      best = i;
      bestDistance = distance;
    }
  }
  return best;
}

// One wheel step along the ladder: `count` rungs, current one at `index`, and the direction
// taken from the sign of the wheel rotation. Any positive delta steps up (zoom in), any
// negative steps down (zoom out), zero is a no-op -- a horizontal-only wheel must not resize
// the pet. A notch is always worth exactly one rung, so a fast scroll and a trackpad burst
// both move the same distance per event and the user can still name the rung they are on.
//
// The result is clamped at both ends and never wraps: the design is explicit that cycling
// would make the user lose track of where they are. A stale `index` -- -1 from a lookup that
// found nothing, or one beyond the end after the table changed -- is repaired by clamping it
// into range before stepping, so the answer is always a valid rung or -1.
inline int stepRung(int index, int direction, int count)
{
  if (count <= 0) {
    return -1;
  }
  const int from = qBound(0, index, count - 1);
  const int step = (direction > 0) ? 1 : ((direction < 0) ? -1 : 0);
  return qBound(0, from + step, count - 1);
}

} // namespace scrollscale
