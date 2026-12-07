#pragma once

#include <QImage>
#include <QRect>
#include <QString>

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

    // Draws the frame centred inside target while preserving the frame aspect
    // ratio. Does nothing when the sheet is not loaded.
    void paintFrame(QPainter* painter, const QRect& target, int frameIndex) const;
    // Renders one frame into a fresh transparent image (used by --dump-frame).
    QImage frameImage(int frameIndex, const QSize& targetSize) const;

private:
    // Scans every decoded pixel once and unions the per-frame opaque boxes into a
    // single frame-local box. Only ever called from load().
    void computeOpaqueBounds();

    PetAction action_;
    QImage sheet_;
    QRect opaqueBounds_;
};
