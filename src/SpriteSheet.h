#pragma once

#include <QImage>
#include <QPair>
#include <QRect>
#include <QString>
#include <QVector>

#include "ActionLibrary.h"

class QPainter;

// One decoded sprite sheet plus the frame index -> source rect math.
//
// The sheets are 5120x5400, i.e. about 105 MB as RGBA. Loading therefore decodes
// once at a reduced resolution (default 0.5, about 26 MB) and playback draws
// sub-rects of that cached image directly: no per-frame copies, no re-encoding of
// the WebP bytes.
class SpriteSheet {
public:
    // decodeScale is clamped to (0, 1]; 1.0 keeps the sheet at native size.
    bool load(const PetAction& action, qreal decodeScale = 0.5, QString* error = nullptr);

    bool isLoaded() const { return !sheet_.isNull(); }
    const PetAction& action() const { return action_; }
    int frameCount() const { return action_.frames; }

    // Size of a single frame in decoded pixels.
    QSize frameSize() const;
    // Source rect of one frame, in decoded pixel coordinates.
    QRect frameRect(int frameIndex) const;

    // Union of the non-transparent pixels of every frame, expressed in frame-local
    // decoded coordinates (origin = top-left of frameRect(0)); null when nothing is
    // loaded. The sheets are 16:9 with the character centred inside a wide band of
    // transparent padding -- measured 108x144 out of a 320x180 frame, i.e. ~105 px
    // clear on each side -- so the window rect is not what the user sees. Anything
    // that has to answer "did the pet reach the edge" must use this, not the frame.
    // Computed in load(), which runs on the decode worker: the scan touches every
    // decoded pixel once (~7 M) and must never happen on the GUI thread.
    QRect opaqueBounds() const { return opaqueBounds_; }

    // First and last frame index that actually move, inclusive. A gait sheet is not
    // one continuous stride: it opens on a pinned pose and closes on a settle, so
    // spreading a walk over every frame slides the pet while its feet are planted.
    // Callers that have to lock a translation to the stepping use this window
    // instead of [0, frameCount). Falls back to the whole sheet when the envelope
    // is meaningless (a still sheet, a single frame, nothing loaded).
    // Measured mean RGB change per frame: move-crab-walk sits at 150-220 through the
    // middle of the round but drops to 6-10 for its last ~8 frames, and
    // move-float-step only reaches ~120 after frame 8 -- the same order as the
    // 6-10 floor, which is why the threshold below is relative to each sheet's peak.
    QPair<int, int> motionWindow() const { return motionWindow_; }

    // How far the PLANTED foot slides backward inside the canvas, summed over the stances
    // where it does, as a fraction of the frame width. This is the only measure that
    // actually answers "does this sheet walk".
    //
    // A walk cycle is drawn as: the body advances while the planted foot stays put on the
    // ground, which inside a fixed canvas means the planted foot slides BACKWARD by about
    // one stride per stance. An in-place performance has no such slide.
    //
    // Every cheaper measure was tried and failed:
    //   - frame difference / motion window: says limbs move, not that the character travels;
    //   - body centroid NET travel: ~0 for every looping sheet, because the last frame is
    //     the first pose again, so it cannot distinguish anything;
    //   - merged foot centroid: cancels an alternating gait (left forward as right back);
    //   - per-foot positive swing sum ("stride budget"): measures how far the legs SWING.
    //     A crab side-step opens and closes its legs sideways with large amplitude and zero
    //     travel, and scored 0.119 against the in-place control's 0.024 -- which wrongly
    //     read as "real stride". Swing is not travel.
    // Measured on the shipped code path (--gait-metrics, denominator = 320 decoded px):
    // move-crab-walk 0.0436, move-run-turn-left 0.0479, move-spin-360 0.0113,
    // move-float-step 0.0000, idle-breathing 0.0000.
    // An earlier note here claimed crab-walk summed to "-1.82 px per cycle". That came from
    // an offline probe whose sign convention was inverted relative to this function, and it
    // is wrong: the dense per-frame trace shows crab-walk carries +20.79 decoded px of
    // planted-foot slide per cycle. Do not re-derive these numbers offline.
    qreal stanceTravelRatio() const { return stanceTravelRatio_; }

    // How many DISTINCT backward-slide stances the sheet contains, i.e. how many steps it
    // actually takes per cycle. This is the part the ratio alone cannot express: a single
    // long drift scores just as high as repeated stepping.
    //
    // Measured, this is what separates a walk from a turn. move-crab-walk slides in three
    // separate stances (36-42:8.12, 47-51:4.45, 66-75:4.85) -- a gait. move-run-turn-left
    // scores a HIGHER ratio (0.0479) but its entire score is one 49-frame drift
    // (71-119:15.34) -- that is the arc of the turn, not a step, and translating for it
    // would slide the pet sideways while its feet are planted.
    int stanceStepCount() const { return stanceStepCount_; }

    // Per-frame displacement of the planted foot inside the canvas, in DECODED pixels,
    // indexed by frame. Negative = the foot slid backward (the body is advancing), positive
    // = forward. Zero on a frame where the planted foot switches, because the two feet are
    // ~32 px apart and that jump is not travel.
    //
    // This is what the window must follow, frame by frame: screen foot x = window x + foot x
    // in canvas, so keeping the planted foot still on screen requires
    //     d(window) = -d(foot in canvas).
    // Averaging a total distance over the active frames instead (the previous approach)
    // moves the window at a constant speed the feet never match, which is exactly the
    // sliding the user reported. Empty when nothing is loaded.
    const QVector<qreal>& stanceShift() const { return stanceShift_; }

    // Draws the frame centred inside target while preserving the frame aspect
    // ratio. Does nothing when the sheet is not loaded.
    void paintFrame(QPainter* painter, const QRect& target, int frameIndex) const;
    // Renders one frame into a fresh transparent image (used by --dump-frame).
    QImage frameImage(int frameIndex, const QSize& targetSize) const;

private:
    // Scans every decoded pixel once and unions the per-frame opaque boxes into a
    // single frame-local box. Only ever called from load().
    void computeOpaqueBounds();

    // Walks the frames pairwise and records where the character actually changes.
    // Only ever called from load(), after computeOpaqueBounds(), because it samples
    // inside that box.
    void computeMotionWindow();

    // Per-frame planted-foot tracking, turned into stanceTravelRatio() and stanceShift().
    // Only ever called from load(), on the decode worker.
    void computeStance();
    // Mean absolute RGB change between two frames inside the opaque box, or 0 when
    // either rect is unusable. Sampled on a stride: this runs once per frame pair on
    // the decode worker, and the padding outside the box never changes anyway.
    qreal frameDelta(int from, int to) const;

    PetAction action_;
    QImage sheet_;
    QRect opaqueBounds_;
    QPair<int, int> motionWindow_;
    qreal stanceTravelRatio_ = 0.0;
    int stanceStepCount_ = 0;
    QVector<qreal> stanceShift_;
};
