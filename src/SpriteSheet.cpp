#include "SpriteSheet.h"

#include <QDebug>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {

// A pixel belongs to the character once its alpha reaches this. WebP sheets carry
// faint fringes from lossy compression, and a single alpha=1/255 speck in an
// otherwise empty margin would stretch the opaque box back out to the full frame --
// exactly the padding the box exists to ignore.
constexpr uchar kOpaqueAlphaThreshold = 8;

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
