#pragma once

// Which frame a speech-bubble tail aims at, when some frames refuse to say.
//
// SpriteSheet::computeHeadAnchors() measures her crown per frame by scanning the
// top quarter of the union box. A pose that leaves that band empty -- a crouch, a
// deep bow, a turn -- yields no measurement for that frame, and headAnchor()
// used to answer those frames with the union box centre instead. The box spans
// every pose of the sheet, so its centre sits tens of window pixels away from
// where she actually stands (that gap is why the per-frame rule exists at all):
// for as long as such a frame was on stage, the bubble's tail pointed at the
// desktop next to her head. Playback runs at 12 fps, so the tail visibly
// flickered on and off her crown -- the "sometimes the triangle is not on her"
// report this file fixes.
//
// Her head cannot teleport between adjacent frames, so the nearest frame that
// DID measure is the honest estimate for one that did not. The rule lives here
// as a pure function over the per-frame anchor list -- Qt6::Core only, no
// widgets, no pixel access -- so tests/tst_bubble.cpp can pin it without a
// decoded image, the same split as every other file in src/behaviour/.
//
// Frames keep the sentinel x < 0 for "not measured". A sheet whose frames all
// fail comes back unchanged, which leaves the union-box fallback in
// headAnchor() as the last resort it already was.

#include <QPointF>
#include <QVector>

namespace head_anchor {

// Replaces every unmeasured frame (x < 0) with the anchor of the nearest
// measured frame. Ties between the left and right neighbour take the earlier
// frame: inside a pose's run, the previous frame is the one whose crown the
// current one continues. An unmeasured run at the very start takes the first
// measured frame after it; one at the very end takes the last measured frame
// before it. A list with no measured frame at all is returned unchanged.
inline QVector<QPointF> fillFromNeighbours(const QVector<QPointF>& anchors)
{
    QVector<QPointF> out = anchors;
    const int count = out.size();
    int lastKnown = -1;
    int index = 0;
    while (index < count) {
        if (out.at(index).x() >= 0.0) {
            lastKnown = index;
            ++index;
            continue;
        }
        // [index, gapEnd) is a run of consecutive unmeasured frames; they all
        // take the same nearest measured neighbour, decided once for the run.
        int gapEnd = index;
        while (gapEnd < count && out.at(gapEnd).x() < 0.0) {
            ++gapEnd;
        }
        const int nextKnown = (gapEnd < count) ? gapEnd : -1;
        for (int frame = index; frame < gapEnd; ++frame) {
            if (lastKnown < 0 && nextKnown < 0) {
                break; // nothing measured anywhere: keep the sentinel
            }
            if (lastKnown < 0) {
                out[frame] = out.at(nextKnown);
            } else if (nextKnown < 0) {
                out[frame] = out.at(lastKnown);
            } else {
                out[frame] = ((frame - lastKnown) <= (nextKnown - frame))
                    ? out.at(lastKnown) : out.at(nextKnown);
            }
        }
        index = gapEnd;
    }
    return out;
}

} // namespace head_anchor
