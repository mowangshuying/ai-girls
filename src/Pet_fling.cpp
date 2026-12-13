// Theme slice of the Pet class implementation: throw physics. Holds the drag
// sample window (noteDragSample), the fling integration and its edge bounces
// (beginFling / stopFling / onFlingTick / noteFlingBounce) together with the
// kFling* constants -- their only users. One object, one header (Pet.h);
// every line moved verbatim out of Pet.cpp, behaviour unchanged.

#include "Pet.h"

#include <QTimer>

#include <cmath>

// Fling physics. Releasing the drag is only a throw when the cursor was still
// moving: below kFlingMinSpeedPxPerS the pet simply stays where it was let go,
// which is what a slow, deliberate drag should feel like.
constexpr int kFlingSampleWindowMs = 120;   // how far back the speed is measured
constexpr int kFlingTickMs = 16;            // ~60 Hz integration step
constexpr qreal kFlingMinSpeedPxPerS = 250.0;
constexpr qreal kFlingStopSpeedPxPerS = 20.0;
constexpr qreal kFlingMaxSpeedPxPerS = 4000.0;  // clamp a violent flick
// Exponential friction: the speed is multiplied by this fraction every second,
// so the travelled distance converges and the settle time barely depends on how
// hard the flick was.
constexpr qreal kFlingRetainPerSecond = 0.25;
constexpr qreal kFlingRestitution = 0.55;   // speed kept after bouncing off an edge

void Pet::noteFlingBounce()
{
    if (flingBounceNoted_) {
        return;
    }
    flingBounceNoted_ = true;
    noteAffinity(affinity::Event::FlingIntoEdge);
}

void Pet::noteDragSample(const QPoint& globalPos)
{
    if (!dragClock_.isValid()) {
        return;
    }
    const qint64 now = dragClock_.elapsed();
    dragSamples_.append(qMakePair(now, globalPos));
    // Keep only the trailing window; older samples would drag the average down
    // and make a fast flick read as slow.
    while (!dragSamples_.isEmpty() && now - dragSamples_.first().first > kFlingSampleWindowMs) {
        dragSamples_.removeFirst();
    }
}

void Pet::beginFling()
{
    if (dragSamples_.size() < 2) {
        return;
    }
    const qint64 span = dragSamples_.last().first - dragSamples_.first().first;
    if (span <= 0) {
        return;
    }
    const QPoint delta = dragSamples_.last().second - dragSamples_.first().second;
    QPointF velocity(qreal(delta.x()) * 1000.0 / qreal(span), qreal(delta.y()) * 1000.0 / qreal(span));
    const qreal speed = std::hypot(velocity.x(), velocity.y());
    if (speed < kFlingMinSpeedPxPerS) {
        return;
    }
    if (speed > kFlingMaxSpeedPxPerS) {
        velocity *= kFlingMaxSpeedPxPerS / speed;
    }
    flingVelocity_ = velocity;
    flinging_ = true;
    flingBounceNoted_ = false;
    // Same reason as armWalk(): the pet is the thing moving across the cursor now, and a
    // bounce off a screen edge would look like a reversal to the Pat detector. stopFling()
    // hands hover back once it is parked again.
    setHoverTrackingEnabled(false);
    flingClock_.start();
    flingLastMs_ = 0;
    flingTimer_->start(kFlingTickMs);
}

void Pet::stopFling(bool settle)
{
    if (!flinging_) {
        return;
    }
    flinging_ = false;
    flingTimer_->stop();
    flingVelocity_ = QPointF();
    dragSamples_.clear();
    // Parked again, so the head is open for business. When this call comes from a fresh press
    // the handler turns hover straight back off again before it returns, so ordering is safe.
    setHoverTrackingEnabled(true);
    if (settle) {
        // The throw is over: give the animation back and persist the resting spot.
        endOverride();
        noteUserAttention();
        saveState();
    }
}

void Pet::onFlingTick()
{
    if (!flinging_) {
        flingTimer_->stop();
        return;
    }
    const qint64 now = flingClock_.elapsed();
    const qreal dt = flingLastMs_ == 0 ? qreal(kFlingTickMs) / 1000.0
                                       : qreal(now - flingLastMs_) / 1000.0;
    flingLastMs_ = now;
    if (dt <= 0.0) {
        return;
    }

    // Exponential decay over the real elapsed time, so a stalled timer tick
    // cannot make the pet drift further than the wall clock allows.
    flingVelocity_ *= std::pow(kFlingRetainPerSecond, dt);

    QPoint next = pos() + QPoint(int(std::lround(flingVelocity_.x() * dt)),
                                 int(std::lround(flingVelocity_.y() * dt)));

    // Bounce off the work area of the screen the sprite is on, measured against
    // the character's visible box rather than the window rect: a 16:9 frame is
    // mostly transparent padding (~90 px on each side at the default size), so
    // clamping the window made the pet reverse well before it looked like it had
    // reached the edge. qMax guards the case where the sprite is larger than the
    // screen itself, the same way bringPetToView() does.
    const QRect bounds = visibleBounds();
    if (bounds.isValid()) {
        // Only reflect when the pet is actually heading into that edge. A slow drag
        // can leave the window outside these bounds (dragging has never clamped),
        // and reversing a velocity that already points back inside would fling the
        // pet straight off screen again instead of letting it walk back.
        if (next.x() < bounds.left()) {
            next.setX(bounds.left());
            if (flingVelocity_.x() < 0.0) {
                flingVelocity_.setX(-flingVelocity_.x() * kFlingRestitution);
                noteFlingBounce();
            }
        } else if (next.x() > bounds.right()) {
            next.setX(bounds.right());
            if (flingVelocity_.x() > 0.0) {
                flingVelocity_.setX(-flingVelocity_.x() * kFlingRestitution);
                noteFlingBounce();
            }
        }
        if (next.y() < bounds.top()) {
            next.setY(bounds.top());
            if (flingVelocity_.y() < 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
                noteFlingBounce();
            }
        } else if (next.y() > bounds.bottom()) {
            next.setY(bounds.bottom());
            if (flingVelocity_.y() > 0.0) {
                flingVelocity_.setY(-flingVelocity_.y() * kFlingRestitution);
                noteFlingBounce();
            }
        }
    }

    move(next);

    if (std::hypot(flingVelocity_.x(), flingVelocity_.y()) < kFlingStopSpeedPxPerS) {
        stopFling(true);
    }
}
