#pragma once

// Pure geometry and dwell decisions for the speech bubble that floats over the
// pet's head (docs/ai-girls-design.md §13.2-D: the pet speaks in its own bubble).
//
// Header-only and Qt6::Core only, like every other file in src/behaviour/: the
// placement maths is the part most likely to be wrong (screen edges, a pet
// glued to a corner, a bubble wider than the head) and the part a window test
// cannot pin cheaply. Keeping QRect/QPoint arithmetic here lets tests/tst_bubble.cpp
// assert it without a QApplication, a screen or a model endpoint.
//
// Nothing in here reads configuration, touches a widget or asks where the mouse
// is: the caller (src/PetChatBubble.cpp) hands in the head anchor it measured and
// takes back a position. That keeps §13's "the pet only ever operates on itself"
// boundary visible -- the inputs are all the pet's own geometry.

#include <QPoint>
#include <QRect>
#include <QSize>
#include <QStringList>

#include <cmath>

namespace bubble {

// The tail is drawn as part of the bubble outline, not as a separate widget, so
// its size is geometry rather than styling: the window has to reserve exactly
// this much room under the bottom-most bubble.
constexpr int kTailWidth = 18;
constexpr int kTailHeight = 10;

// Corner radius of the bubble body. The border is stroked along the same path as
// the tail, which is why the two must be one outline instead of two shapes.
constexpr int kShapeRadius = 14;

// Vertical gap between the tail tip and the crown of the head.
constexpr int kHeadGap = 6;

// The tail's centre never comes closer than this to a corner of the bubble: a
// tail at the very edge reads as a rendering artefact when the bubble is clamped
// against a screen edge and the head is far off-centre.
constexpr int kEdgeInset = 14;

// Text width bounds. The bubble hugs its text, but a one-character reply still
// needs enough room to read as a bubble, and a long reply must not cover the
// desktop.
constexpr int kMinTextWidth = 120;
constexpr int kMaxTextWidth = 360;

// The composer is a fixed-width row (input + three tool buttons), so it needs a wider
// floor than a text bubble and a ceiling that survives a small screen. Both are 4/5 of
// the first shipped numbers (user verdict 2026-12-09: the bubble read too long). The
// mapping is two fifths of the work area rather than a half, which is what keeps it
// live between the two clamps: the floor takes over below a 540 px work area and the
// ceiling above 760 px, so on a small window the composer narrows with the screen
// instead of being cut by a constant. The floor still leaves the line itself
// ~96 px after the three 26 px buttons, their spacing and the shape padding.
constexpr int kMinComposerWidth = 216;
constexpr int kMaxComposerWidth = 304;

// How long a finished reply stays on screen. Not a constant: reading time scales
// with the amount of text, and a fixed number either cuts a long answer short or
// leaves a one-liner hanging over the desktop.
//
// The slope is deliberately one-pass reading, not "read it twice": the bubble is not
// the only place the text lives -- the 会话 page keeps every turn -- so what the head
// owes you is the time to finish reading once. The first cut of this rule used
// 1.5 s per line with a ceiling inherited from the old flat 12 s, which put a
// four-line answer at 8 s; the user rejected that as too long on 2026-12-09, and the
// ceiling is now its own number rather than a leftover.
constexpr qint64 kDismissBaseMs = 2000;    // arriving, then starting to read
constexpr qint64 kDismissPerLineMs = 700;  // one rendered line
constexpr qint64 kDismissMaxMs = 6000;     // six lines and beyond

// The hold for a reply of `displayLines` rendered lines. Zero and negative are
// clamped to one line: an empty bubble still gets the base, and a nonsense count
// must not turn into "vanish instantly" -- nor, via a negative sum, into "never".
inline qint64 dismissHoldMs(int displayLines)
{
    const int lines = displayLines > 0 ? displayLines : 1;
    const qint64 wanted = kDismissBaseMs + kDismissPerLineMs * qint64(lines);
    return wanted < kDismissMaxMs ? wanted : kDismissMaxMs;
}

// Where the bubble window goes, and where its tail points. Both are in global
// screen coordinates except tailX, which is in the bubble's own coordinate
// system so the painting code can use it without knowing where the window is.
struct Placement {
    QPoint topLeft;
    int tailX = 0;
};

// Centre the bubble over the head, keep it inside `available`, and keep the tail
// pointed at the head.
//
// Horizontal: the bubble is centred on headX and then clamped, so a pet at the
// right edge of the screen does not push the bubble off it. Vertical: the bubble
// sits `gap` above headTopY; when there is no room above (a pet dragged to the
// top of the work area) it is clamped to the top edge instead of flipping below
// the head -- a bubble under the pet would cover whatever it is standing on, and
// the tail would point at nothing.
//
// tailX is the head's x in window coordinates after the clamp, bounded so the
// triangle always sits inside the body. When the bubble is narrower than twice
// the inset plus the tail, the centre is used instead: an impossible bound is a
// layout bug elsewhere, and the honest answer is "point straight down".
inline Placement place(qreal headX, qreal headTopY, const QSize& size, const QRect& available, int gap = kHeadGap)
{
    Placement out;

    const int maxX = qMax(available.left(), available.right() - size.width() + 1);
    const int x = qBound(available.left(), int(std::lround(headX - size.width() / 2.0)), maxX);
    const int maxY = qMax(available.top(), available.bottom() - size.height() + 1);
    const int y = qBound(available.top(), int(std::lround(headTopY - gap - size.height())), maxY);
    out.topLeft = QPoint(x, y);

    const int halfTail = kTailWidth / 2;
    const int lo = kEdgeInset + halfTail;
    const int hi = size.width() - kEdgeInset - halfTail;
    const int wanted = int(std::lround(headX)) - x;
    out.tailX = (lo <= hi) ? qBound(lo, wanted, hi) : size.width() / 2;
    return out;
}

// Widest text the bubble may take, given the work area it has to live in.
inline int maxTextWidth(int availableWidth)
{
    return qBound(kMinTextWidth, availableWidth / 3, kMaxTextWidth);
}

inline int composerWidth(int availableWidth)
{
    return qBound(kMinComposerWidth, availableWidth * 2 / 5, kMaxComposerWidth);
}

// The deadline a reply is measured against. `elapsedMs` comes from a monotonic
// clock (QElapsedTimer), deliberately not from the wall clock: a system clock
// correction must not teleport a reply past its dwell time or freeze it shut --
// the same two-domain rule the click-through grace window and the gesture
// classifier already follow (docs/ai-girls-design.md §10.2 / §4.1).
//
// No default hold on purpose: the caller has to say how long this bubble deserves,
// which in practice means it has to have looked at the rendered text.
inline qint64 dismissDeadline(qint64 elapsedMs, qint64 holdMs)
{
    return elapsedMs + holdMs;
}

// Half-open interval, like the click-through predicate: at exactly the deadline the
// bubble is gone. A negative deadline means nothing is due yet (composing, or a
// stream that has not settled), and that must never read as "already expired".
//
// There is deliberately NO hover exemption here. The reference pet keeps an open
// bubble while the pointer is on it (§13.2-B, Coopanion), and this rule used to copy
// that -- which meant a finished answer could sit over the desktop indefinitely just
// because the cursor happened to rest on it. "Don't disappear while I'm using it" is
// a real requirement, but it belongs to the composer, and the composer already has
// no deadline at all. For a reply, the length-derived hold IS the reading time.
inline bool shouldDismiss(qint64 nowElapsedMs, qint64 deadlineMs)
{
    if (deadlineMs < 0) {
        return false;
    }
    return nowElapsedMs >= deadlineMs;
}

// The voice holds the bubble (2026-12-18 survey, P0; dsh-pet's rule: a bubble
// that closes before she finishes reading its words is "the text is gone and
// the voice is still talking"). While her voice reads the reply the deadline
// is -1 -- the same "nothing is due" reading a live stream has -- and when the
// voice ends the bubble gets this short extra hold, measured on the same
// elapsed clock, so the words stay a moment after the sound stops.
constexpr qint64 kPostSpeechHoldMs = 1500;

inline qint64 postSpeechDeadline(qint64 elapsedMs)
{
    return dismissDeadline(elapsedMs, kPostSpeechHoldMs);
}

// Split a settled reply into the segments the bubble shows one after another
// (2026-12-15, multi-part replies): paragraphs are separated by BLANK lines -- a
// single newline is a soft wrap inside one paragraph and stays together. Each
// segment is trimmed and empty ones are dropped, so the result is either empty
// (nothing but whitespace went in) or holds at least one readable segment. The
// caller shows segments one by one, each held for its own dismissHoldMs; the
// 会话 page keeps showing the whole reply as one message. One paragraph in,
// one segment out -- the caller cannot distinguish "single segment" from "no
// split happened", which is the point.
inline QStringList splitReplySegments(const QString &text)
{
    QStringList segments;
    QString current;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) {
            if (!current.trimmed().isEmpty()) {
                segments.append(current.trimmed());
            }
            current.clear();
        } else {
            if (!current.isEmpty()) {
                current += QLatin1Char('\n');
            }
            current += line;
        }
    }
    if (!current.trimmed().isEmpty()) {
        segments.append(current.trimmed());
    }
    return segments;
}

} // namespace bubble
