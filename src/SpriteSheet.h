#pragma once

#include <QImage>
#include <QPair>
#include <QPointF>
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
    bool load(const PetAction& action, qreal decodeScale = 0.5, QString* error = nullptr,
              bool withMotionScan = false);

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

    // Where her head actually is in one frame, in frame-local decoded coordinates
    // (origin = top-left of frameRect(0)): x is the mean x of the opaque pixels in the
    // top quarter of the union box (hair and ears), y is the first opaque row of that
    // band -- the crown the speech bubble's tail has to point at.
    //
    // Per frame, deliberately not one number per sheet: the union box spans every pose,
    // so a sheet whose character steps sideways has its box centre far from where she is
    // standing in the frame on screen. A single sheet-wide centroid aims the tail past
    // her (measured on season-snowman: the box centre and the current head differ by
    // tens of window pixels).
    //
    // A frame the band scan could not measure is filled from its nearest measured
    // neighbour by computeHeadAnchors() (behaviour/HeadAnchors.h), so the per-frame
    // list callers see has no holes. The union box centre/top below remains the
    // last resort for a sheet where every frame failed or the anchors were never
    // computed, so callers never have to handle "unknown".
    // Same worker-thread rule as opaqueBounds(): it is a pixel scan done once in load().
    QPointF headAnchor(int frameIndex) const
    {
        if (frameIndex >= 0 && frameIndex < headAnchors_.size() && headAnchors_.at(frameIndex).x() >= 0) {
            return headAnchors_.at(frameIndex);
        }
        if (!opaqueBounds_.isEmpty()) {
            return QPointF(opaqueBounds_.center().x(), opaqueBounds_.y());
        }
        return QPointF();
    }

    // First and last frame index that actually move, inclusive. A gait sheet is not
    // one continuous stride: it opens on a pinned pose and closes on a settle, so the
    // envelope is a useful thing to look at when judging a sheet by hand.
    // DIAGNOSTIC ONLY: nothing at runtime reads this. The walk does not derive any
    // distance from pixel motion -- see the semantic table in Pet.cpp. Falls back to
    // the whole sheet when the envelope is meaningless (a still sheet, a single frame,
    // nothing loaded).
    // Measured mean RGB change per frame: move-crab-walk sits at 150-220 through the
    // middle of the round but drops to 6-10 for its last ~8 frames, and
    // move-float-step only reaches ~120 after frame 8 -- the same order as the
    // 6-10 floor, which is why the threshold below is relative to each sheet's peak.
    QPair<int, int> motionWindow() const { return motionWindow_; }

    // Draws the frame centred inside target while preserving the frame aspect
    // ratio. Does nothing when the sheet is not loaded.
    void paintFrame(QPainter* painter, const QRect& target, int frameIndex) const;
    // Renders one frame into a fresh transparent image (used by --dump-frame).
    QImage frameImage(int frameIndex, const QSize& targetSize) const;

private:
    // Scans every decoded pixel once and unions the per-frame opaque boxes into a
    // single frame-local box. Only ever called from load().
    void computeOpaqueBounds();

    // Second pass over the box: one head anchor per frame. Only ever called from
    // load(), right after computeOpaqueBounds(), because it reads inside that box.
    // Cheap next to the first pass: a quarter-height band across the box width.
    void computeHeadAnchors();

    // Walks the frames pairwise and records where the character actually changes.
    // Only ever called from load(), after computeOpaqueBounds(), because it samples
    // inside that box. Feeds motionWindow(), which serves the --gait-metrics report.
    void computeMotionWindow();

    // Mean absolute RGB change between two frames inside the opaque box, or 0 when
    // either rect is unusable. Sampled on a stride: this runs once per frame pair on
    // the decode worker, and the padding outside the box never changes anyway.
    qreal frameDelta(int from, int to) const;

    PetAction action_;
    QImage sheet_;
    QRect opaqueBounds_;
    QVector<QPointF> headAnchors_;
    QPair<int, int> motionWindow_;
};
