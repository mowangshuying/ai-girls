#include "SpriteSheet.h"

#include <QDebug>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace {

// A pixel belongs to the character once its alpha reaches this. WebP sheets carry
// faint fringes from lossy compression, and a single alpha=1/255 speck in an
// otherwise empty margin would stretch the opaque box back out to the full frame --
// exactly the padding the box exists to ignore.
constexpr uchar kOpaqueAlphaThreshold = 8;

// A frame pair counts as "stepping" when its change clears this fraction of the
// sheet's own peak change. Measured per-frame deltas: move-crab-walk runs 150-220
// through the middle and drops to 9.8/9.84 over its last ~8 frames; move-float-step
// opens at 12.44 and only reaches 122.87 after frame 8. A quarter of the peak sits
// well between the two bands, so the cut is per-sheet and survives a re-export.
constexpr qreal kMotionActiveRatio = 0.25;

// Never treat a sheet as active below this, so a sheet that is genuinely still
// (peak ~= the sampling noise) keeps its whole window instead of inventing one.
constexpr qreal kMotionActiveFloor = 6.0;

// Sampling stride inside the opaque box. The box is ~108x144 decoded pixels and the
// scan runs once per frame pair on the decode worker; stride 2 quarters the cost and
// still resolves limb motion, which is tens of pixels wide.
constexpr int kMotionStride = 2;

// Fraction of each frame's own silhouette height taken as the "feet" band for the stride
// measurement. 0.22 is what the offline probe used: the legs of these sheets live in the
// lower quarter of the character box, and going higher drags the hips (which barely move)
// into the cluster and flattens the swing.
constexpr qreal kFootBandFraction = 0.22;

// A stance counts toward the gate only if it is monotonic in the travel direction within
// this much backward jitter (decoded px) and lasts at least kStanceMinSamples frames.
// 0.6 px is the anti-aliasing noise floor of the foot-band centroid; 3 samples is the
// shortest run that can distinguish a slide from a single-frame twitch. Both match the
// offline probe that established the current pack has no walker.
constexpr qreal kStanceTolerance = 0.6;
constexpr int kStanceMinSamples = 3;

// Minimum net slide for a stance to count as a STEP rather than noise, in decoded px.
// Above the 0.6 px jitter floor and above what a settling tail produces: the sheets'
// non-stepping runs measure 0.55-0.99 px, while a real step measures 4.45-8.12 px.
constexpr qreal kStanceMinStepPx = 2.0;


} // namespace

bool SpriteSheet::load(const PetAction& action, qreal decodeScale, QString* error)
{
    action_ = action;
    sheet_ = QImage();

    if (action_.sheetPath.isEmpty() || !QFileInfo::exists(action_.sheetPath)) {
        if (error) {
            *error = QStringLiteral("精灵图文件不存在：%1").arg(action_.sheetPath);
        }
        return false;
    }

    // Integrity: the manifest pins one sha256 per sheet. A mismatch means the
    // bytes drifted after the fetch (recompression, a hand edit, a partial
    // copy), so say so -- but keep playing: the decode below still tells us
    // whether the file is actually unusable, and a desktop pet should not go
    // blank over a byte the manifest merely disagrees with. --verify-assets
    // is the strict, full-pack pass over the same data.
    if (!action_.sha256.isEmpty()) {
        const QString actual = ActionLibrary::fileSha256(action_.sheetPath);
        if (actual.isEmpty()) {
            qWarning().noquote() << QStringLiteral("无法读取精灵图计算哈希：%1").arg(action_.sheetPath);
        } else if (actual != action_.sha256) {
            qWarning().noquote() << QStringLiteral("精灵图哈希与清单不符（继续播放，文件可能已被改动）：%1").arg(action_.file);
        }
    }

    decodeScale = std::clamp(decodeScale, 0.05, 1.0);

    QImageReader reader(action_.sheetPath);
    reader.setAutoTransform(false);
    // Qt's WebP handler has no native scaled decode, so this still peaks at the
    // full sheet once during load and then settles at the reduced size that
    // playback actually uses. Keeping the reduced copy is what makes 12 fps
    // repainting free.
    if (decodeScale < 1.0) {
        reader.setScaledSize(QSize(std::max(1, int(std::lround(action_.sheetWidth * decodeScale))),
                                   std::max(1, int(std::lround(action_.sheetHeight * decodeScale)))));
    }

    QImage decoded = reader.read();
    if (decoded.isNull()) {
        if (error) {
            *error = QStringLiteral("解码精灵图失败：%1（%2）").arg(action_.sheetPath, reader.errorString());
        }
        return false;
    }

    if (decoded.width() > action_.sheetWidth || decoded.height() > action_.sheetHeight) {
        if (error) {
            *error = QStringLiteral("精灵图尺寸 %1x%2 超过清单声明的 %3x%4：%5")
                          .arg(decoded.width())
                          .arg(decoded.height())
                          .arg(action_.sheetWidth)
                          .arg(action_.sheetHeight)
                          .arg(action_.sheetPath);
        }
        return false;
    }

    // A uniform premultiplied format keeps the QPainter path predictable; when the
    // decoder already produced it this is a shallow copy.
    sheet_ = decoded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    computeOpaqueBounds();
    // After the bounds: the motion scan samples inside that box, so the order is
    // load-bearing and not just tidiness.
    computeMotionWindow();
    // Independent of the motion window and of the union box: computeStance() measures
    // each frame on its own, so it can run at any point after the pixels exist.
    computeStance();
    return true;
}

void SpriteSheet::computeOpaqueBounds()
{
    opaqueBounds_ = QRect();
    if (sheet_.isNull() || action_.columns <= 0 || action_.frames <= 0) {
        return;
    }

    // Walk the frames, not the sheet: each frame is measured against its own cell
    // origin so the boxes of all frames land in one shared coordinate space and can
    // be unioned. Scanning the sheet linearly instead would mix cell coordinates.
    // ~7 M alpha byte reads for a 0.5 decode, which is why this lives in load().
    int minX = sheet_.width(), minY = sheet_.height(), maxX = -1, maxY = -1;
    for (int index = 0; index < action_.frames; ++index) {
        const QRect cell = frameRect(index);
        if (cell.isEmpty()) {
            continue;
        }
        for (int y = cell.top(); y <= cell.bottom(); ++y) {
            // Format_ARGB32_Premultiplied is B,G,R,A in memory on little-endian.
            const uchar* line = sheet_.constScanLine(y);
            for (int x = cell.left(); x <= cell.right(); ++x) {
                if (line[x * 4 + 3] >= kOpaqueAlphaThreshold) {
                    const int localX = x - cell.left();
                    const int localY = y - cell.top();
                    minX = qMin(minX, localX);
                    maxX = qMax(maxX, localX);
                    minY = qMin(minY, localY);
                    maxY = qMax(maxY, localY);
                }
            }
        }
    }

    if (maxX < minX || maxY < minY) {
        return;  // a fully transparent sheet: callers fall back to the frame rect
    }
    opaqueBounds_ = QRect(minX, minY, maxX - minX + 1, maxY - minY + 1);
}

qreal SpriteSheet::frameDelta(int from, int to) const
{
    const QRect a = frameRect(from);
    const QRect b = frameRect(to);
    if (a.isEmpty() || b.isEmpty() || opaqueBounds_.isEmpty()) {
        return 0.0;
    }

    // opaqueBounds_ is frame-local, so the same offset maps into both cells. The
    // last cell of a sheet can be clipped by intersected(sheet_.rect()), hence the
    // per-axis guards rather than trusting the box to fit.
    qreal total = 0.0;
    int samples = 0;
    for (int y = 0; y < opaqueBounds_.height(); y += kMotionStride) {
        const int row = opaqueBounds_.top() + y;
        if (row >= a.height() || row >= b.height()) {
            continue;
        }
        const uchar* lineA = sheet_.constScanLine(a.top() + row);
        const uchar* lineB = sheet_.constScanLine(b.top() + row);
        for (int x = 0; x < opaqueBounds_.width(); x += kMotionStride) {
            const int col = opaqueBounds_.left() + x;
            if (col >= a.width() || col >= b.width()) {
                continue;
            }
            // Format_ARGB32_Premultiplied is B,G,R,A in memory on little-endian.
            const int offA = (a.left() + col) * 4;
            const int offB = (b.left() + col) * 4;
            // A pixel transparent in both frames carries no silhouette change.
            if (lineA[offA + 3] < kOpaqueAlphaThreshold && lineB[offB + 3] < kOpaqueAlphaThreshold) {
                continue;
            }
            total += qAbs(lineA[offA] - lineB[offB]) + qAbs(lineA[offA + 1] - lineB[offB + 1])
                   + qAbs(lineA[offA + 2] - lineB[offB + 2]);
            ++samples;
        }
    }
    return samples > 0 ? total / samples : 0.0;
}

void SpriteSheet::computeMotionWindow()
{
    motionWindow_ = qMakePair(0, qMax(0, action_.frames - 1));
    if (sheet_.isNull() || action_.frames < 2 || opaqueBounds_.isEmpty()) {
        return;
    }

    // deltas[i] is the change from frame i-1 to frame i, so it answers "does the
    // character move when it lands on frame i?". Frame 0 has no predecessor.
    QVector<qreal> deltas;
    deltas.reserve(action_.frames);
    deltas.append(0.0);
    qreal peak = 0.0;
    for (int i = 1; i < action_.frames; ++i) {
        const qreal delta = frameDelta(i - 1, i);
        deltas.append(delta);
        peak = qMax(peak, delta);
    }

    const qreal threshold = qMax(kMotionActiveFloor, peak * kMotionActiveRatio);
    int first = -1;
    int last = -1;
    for (int i = 1; i < deltas.size(); ++i) {
        if (deltas.at(i) >= threshold) {
            if (first < 0) {
                first = i;
            }
            last = i;
        }
    }
    // Nothing cleared the bar: a still sheet. Keep the whole window rather than
    // inventing an empty one, which would freeze the walk's translation entirely.
    if (first < 0 || last < first) {
        return;
    }
    motionWindow_ = qMakePair(first, last);
}

void SpriteSheet::computeStance()
{
    stanceTravelRatio_ = 0.0;
    stanceStepCount_ = 0;
    stanceShift_.clear();
    if (sheet_.isNull() || action_.frames < 2) {
        return;
    }
    const QRect base = frameRect(0);
    if (base.width() <= 0) {
        return;
    }
    stanceShift_.resize(action_.frames);
    stanceShift_.fill(0.0);

    // Track the PLANTED foot frame by frame: of the two foot clusters, the one whose
    // centroid sits LOWER (larger y) is on the ground, the other is swinging.
    //
    // SIGN. The source sheets face left, so the character travels toward -x. Its planted
    // foot stays on the ground while the body advances, which in a body-pinned in-place
    // drawing means that foot slides toward +x. "Backward relative to travel" is therefore
    // a POSITIVE canvas delta here. Accumulating negative deltas (an earlier revision did)
    // measures the wrong direction and reports ~0 for a genuine walker.
    //
    // GATE STATISTIC. Summing every positive per-frame delta is NOT usable: an oscillating
    // foot accrues its jitter as if it were travel. move-crab-walk's left foot tracks
    // 142.7 144.0 144.3 143.8 143.4 142.8 141.2 139.7 140.7 141.5 -- net -1.28 px, yet its
    // positive deltas alone sum to about +3.4. So the gate sums the NET displacement of each
    // stance (a maximal run of the same planted foot) and only counts stances that are
    // monotonic in the travel direction within kStanceTolerance. That rejects oscillation
    // and keeps a real slide.
    //
    // stanceShift_ keeps the raw per-frame delta regardless, because that is what the window
    // follows: d(window) = -d(foot) keeps the planted foot still on screen.
    qreal prevX = 0.0;
    int prevSide = -1;
    bool havePrev = false;
    qreal runStartX = 0.0;
    qreal runLastX = 0.0;
    int runLen = 0;
    bool runMonotonic = true;
    qreal travel = 0.0;

    for (int index = 0; index < action_.frames; ++index) {
        const QRect cell = frameRect(index);
        if (cell.isEmpty()) {
            continue;
        }
        int minX = cell.width();
        int maxX = -1;
        int minY = cell.height();
        int maxY = -1;
        for (int y = 0; y < cell.height(); y += kMotionStride) {
            // Format_ARGB32_Premultiplied is B,G,R,A in memory on little-endian.
            const uchar* line = sheet_.constScanLine(cell.top() + y);
            for (int x = 0; x < cell.width(); ++x) {
                if (line[(cell.left() + x) * 4 + 3] >= kOpaqueAlphaThreshold) {
                    minX = qMin(minX, x);
                    maxX = qMax(maxX, x);
                    minY = qMin(minY, y);
                    maxY = qMax(maxY, y);
                }
            }
        }
        if (maxX < minX || maxY < minY) {
            continue;
        }
        const int bandTop = maxY - qMax(2, int((maxY - minY) * kFootBandFraction));
        qreal sum = 0.0;
        qreal weight = 0.0;
        for (int y = bandTop; y <= maxY; ++y) {
            const uchar* line = sheet_.constScanLine(cell.top() + y);
            for (int x = minX; x <= maxX; ++x) {
                const uchar alpha = line[(cell.left() + x) * 4 + 3];
                if (alpha < kOpaqueAlphaThreshold) {
                    continue;
                }
                sum += qreal(x) * alpha;
                weight += alpha;
            }
        }
        if (weight <= 0.0) {
            continue;
        }
        const qreal centre = sum / weight;
        qreal leftX = 0.0;
        qreal leftY = 0.0;
        qreal leftW = 0.0;
        qreal rightX = 0.0;
        qreal rightY = 0.0;
        qreal rightW = 0.0;
        for (int y = bandTop; y <= maxY; ++y) {
            const uchar* line = sheet_.constScanLine(cell.top() + y);
            for (int x = minX; x <= maxX; ++x) {
                const uchar alpha = line[(cell.left() + x) * 4 + 3];
                if (alpha < kOpaqueAlphaThreshold) {
                    continue;
                }
                if (qreal(x) < centre) {
                    leftX += qreal(x) * alpha;
                    leftY += qreal(y) * alpha;
                    leftW += alpha;
                } else {
                    rightX += qreal(x) * alpha;
                    rightY += qreal(y) * alpha;
                    rightW += alpha;
                }
            }
        }
        if (leftW <= 0.0 || rightW <= 0.0) {
            continue;
        }
        const qreal lx = leftX / leftW;
        const qreal ly = leftY / leftW;
        const qreal rx = rightX / rightW;
        const qreal ry = rightY / rightW;
        const int side = (ly >= ry) ? 0 : 1;
        const qreal px = (side == 0) ? lx : rx;

        if (havePrev && side == prevSide) {
            const qreal delta = px - prevX;
            stanceShift_[index] = delta;
            if (runLen == 0) {
                runStartX = prevX;
                runMonotonic = true;
            }
            runLastX = px;
            ++runLen;
            if (delta < -kStanceTolerance) {
                runMonotonic = false;
            }
        } else {
            // Stance switched: flush the run that just ended. The ~32 px jump between the
            // two feet is a change of which foot is planted, not travel, so this frame's
            // stanceShift_ stays 0.
            if (runLen >= kStanceMinSamples && runMonotonic) {
                const qreal net = runLastX - runStartX;
                if (net > 0.0) {
                    travel += net;
                }
                if (net >= kStanceMinStepPx) {
                    ++stanceStepCount_;
                }
            }
            runLen = 0;
            runMonotonic = true;
            runStartX = px;
            runLastX = px;
        }
        prevX = px;
        prevSide = side;
        havePrev = true;
    }
    if (runLen >= kStanceMinSamples && runMonotonic) {
        const qreal net = runLastX - runStartX;
        if (net > 0.0) {
            travel += net;
        }
        if (net >= kStanceMinStepPx) {
            ++stanceStepCount_;
        }
    }
    stanceTravelRatio_ = travel / qreal(base.width());
}

QSize SpriteSheet::frameSize() const
{
    const QRect rect = frameRect(0);
    return rect.isValid() ? rect.size() : QSize();
}

QRect SpriteSheet::frameRect(int frameIndex) const
{
    if (sheet_.isNull() || action_.columns <= 0 || frameIndex < 0 || frameIndex >= action_.frames) {
        return QRect();
    }

    // Frames run left to right, then top to bottom.
    const int column = frameIndex % action_.columns;
    const int row = frameIndex / action_.columns;
    if (row >= action_.rows) {
        return QRect();
    }

    const qreal scaleX = qreal(sheet_.width()) / qreal(action_.sheetWidth);
    const qreal scaleY = qreal(sheet_.height()) / qreal(action_.sheetHeight);

    QRect rect(int(std::lround(column * action_.frameWidth * scaleX)),
               int(std::lround(row * action_.frameHeight * scaleY)),
               int(std::lround(action_.frameWidth * scaleX)),
               int(std::lround(action_.frameHeight * scaleY)));
    return rect.intersected(sheet_.rect());
}

void SpriteSheet::paintFrame(QPainter* painter, const QRect& target, int frameIndex) const
{
    if (!painter || sheet_.isNull()) {
        return;
    }
    const QRect source = frameRect(frameIndex);
    if (source.isEmpty()) {
        return;
    }

    // Fit the frame into the target rect without distorting it, then centre it.
    QSize fitted = source.size();
    fitted.scale(target.size(), Qt::KeepAspectRatio);
    QRect dest(target.x() + (target.width() - fitted.width()) / 2,
               target.y() + (target.height() - fitted.height()) / 2, fitted.width(), fitted.height());

    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawImage(dest, sheet_, source);
}

QImage SpriteSheet::frameImage(int frameIndex, const QSize& targetSize) const
{
    QImage image(targetSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paintFrame(&painter, image.rect(), frameIndex);
    return image;
}
