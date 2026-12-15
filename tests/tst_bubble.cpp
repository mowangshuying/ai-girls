// tst_bubble -- where the speech bubble goes, and how long it stays.
//
// This file is deliberately ASCII-only, like tst_inputplane.cpp: the assertions
// are developer-facing, and staying ASCII keeps them independent of the /utf-8
// flag.
//
// Zero file IO and no widgets, which is the whole point of the split. The two
// promises that actually hurt when they break are geometry promises -- "the tail
// still points at the crown when the pet is jammed into a screen corner" and "the
// bubble never hangs off the work area" -- and both are answerable from injected
// QRects. What is NOT covered here is what only a window can show: whether the
// painted outline matches the layout rect, whether the IME behaves, whether the
// dwell feels right. Those stay on --chat-bubble and on real-window verification.
//
// Pinned down below:
// - centring on the head, the two-sided horizontal clamp, and the vertical rule
//   (above the crown by the gap, clamped to the top edge rather than flipped
//   under the pet, which would cover whatever it stands on);
// - the tail bound: it follows the head when there is room and is clamped inside
//   the body when the bubble was pushed off-centre, so a triangle never lands on
//   a rounded corner or outside the window;
// - the narrow-bubble fallback (an impossible bound points straight down instead
//   of asserting on a qBound whose min exceeds its max);
// - multi-monitor origins and a work area smaller than the bubble, where a naive
//   qBound(min, v, max) with min > max would abort;
// - the width bounds, monotone in the screen width and clamped at both ends;
// - the dwell: half-open at the deadline, never before anything is due, monotonic
//   clock arithmetic that cannot overflow, and NO hover exemption -- the pointer is
//   not an input to the predicate at all (that is a deliberate reversal of the
//   reference pet's rule, recorded here so it does not creep back).

#include "TestHarness.h"

#include <cstdint>

#include <QtGlobal>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QVector>

#include "behaviour/BubbleLayout.h"
#include "behaviour/HeadAnchors.h"

namespace {

using bubble::composerWidth;
using bubble::dismissDeadline;
using bubble::dismissHoldMs;
using bubble::kDismissBaseMs;
using bubble::kDismissMaxMs;
using bubble::kDismissPerLineMs;
using bubble::kEdgeInset;
using bubble::kHeadGap;
using bubble::kMaxComposerWidth;
using bubble::kMaxTextWidth;
using bubble::kMinComposerWidth;
using bubble::kMinTextWidth;
using bubble::kTailHeight;
using bubble::kTailWidth;
using bubble::maxTextWidth;
using bubble::place;
using bubble::Placement;
using bubble::shouldDismiss;

const QSize kBubble(300, 120);
const QRect kScreen(0, 0, 1920, 1040); // right = 1919, bottom = 1039

// The tail bound the constants imply for a given bubble width.
int tailLo() { return kEdgeInset + kTailWidth / 2; }
int tailHi(int width) { return width - kEdgeInset - kTailWidth / 2; }

// ------------------------------------------------------------------- centring

void testCentresOnTheHead()
{
    const Placement p = place(960.0, 800.0, kBubble, kScreen);

    CHECK_MSG(p.topLeft.x() == 960 - kBubble.width() / 2, "centred horizontally on the crown");
    CHECK_MSG(p.topLeft.y() == 800 - kHeadGap - kBubble.height(), "sits the gap above the crown");
    CHECK_MSG(p.tailX == kBubble.width() / 2, "an unclamped bubble points its tail at the centre");
    CHECK_MSG(p.tailX >= tailLo() && p.tailX <= tailHi(kBubble.width()), "the centred tail is inside the bound");

    // The gap is the only thing between the tail tip and the head, so the window
    // has to be tall enough for the triangle it paints.
    CHECK_MSG(kTailHeight > 0, "the tail has height, so the window needs a band for it");
    CHECK_MSG(kHeadGap >= 0, "the head gap is not negative, so the bubble cannot overlap the crown");
}

void testExplicitGapOverridesTheDefault()
{
    const Placement zero = place(960.0, 800.0, kBubble, kScreen, 0);
    const Placement tight = place(960.0, 800.0, kBubble, kScreen, 2);
    const Placement wide = place(960.0, 800.0, kBubble, kScreen, 40);

    CHECK_MSG(zero.topLeft.y() == 800 - kBubble.height(), "gap 0 puts the window edge on the crown");
    CHECK_MSG(tight.topLeft.y() == zero.topLeft.y() - 2, "a larger gap moves it up by exactly that much");
    CHECK_MSG(wide.topLeft.y() == zero.topLeft.y() - 40, "the gap is honoured at the far end too");
    CHECK_MSG(wide.topLeft.y() < tight.topLeft.y(), "the gap order is monotone");
    CHECK_MSG(wide.tailX == tight.tailX, "the gap does not move the tail horizontally");
}

void testFollowsAnOffCentreHead()
{
    // The pet is at 40% of the screen: the bubble moves with it, the tail stays
    // centred only when the head is centred.
    const Placement left = place(700.0, 800.0, kBubble, kScreen);
    const Placement right = place(1300.0, 800.0, kBubble, kScreen);

    CHECK_MSG(left.topLeft.x() == 700 - 150, "the window follows the head left");
    CHECK_MSG(right.topLeft.x() == 1300 - 150, "the window follows the head right");
    CHECK_MSG(right.topLeft.x() > left.topLeft.x(), "the window order follows the head order");
    CHECK_MSG(left.tailX == 700 - left.topLeft.x(), "the tail x is the head in window coordinates");
    CHECK_MSG(right.tailX == 1300 - right.topLeft.x(), "and the same on the right");
    CHECK_MSG(right.tailX == left.tailX, "unclamped, both are the centre");
}

// ------------------------------------------------------------------- clamping

void testHorizontalClampAtBothEdges()
{
    // Far right: the bubble cannot hang off the screen, so it stops at the edge
    // while the head stays outside its centre.
    const Placement right = place(1900.0, 800.0, kBubble, kScreen);
    CHECK_MSG(right.topLeft.x() == 1919 - kBubble.width() + 1, "clamped so the right edge is on screen");
    CHECK_MSG(right.tailX == tailHi(kBubble.width()), "the tail is clamped inside, not left off-window");
    CHECK_MSG(right.tailX < kBubble.width(), "the clamped tail is still inside the body");

    const Placement left = place(20.0, 800.0, kBubble, kScreen);
    CHECK_MSG(left.topLeft.x() == 0, "clamped to the left edge");
    CHECK_MSG(left.tailX == tailLo(), "the tail is clamped inside on the left too");
    CHECK_MSG(left.tailX > 0, "a clamped tail never sits on the window edge itself");

    // Exactly at the bound: no clamp, tail centred.
    const Placement exact = place(150.0, 800.0, kBubble, kScreen);
    CHECK_MSG(exact.topLeft.x() == 0, "a head one half-width from the edge centres the bubble on 0");
    CHECK_MSG(exact.tailX == 150, "and the tail points straight down at it");
}

void testVerticalClampNeverFlipsBelow()
{
    // A pet dragged to the top of the work area: the bubble is clamped to the top
    // edge instead of jumping under the pet, which would cover what it stands on
    // and point the tail at nothing.
    const Placement top = place(960.0, 50.0, kBubble, kScreen);
    CHECK_MSG(top.topLeft.y() == 0, "no room above: clamped to the top edge");
    CHECK_MSG(top.topLeft.y() < 50, "and never below the crown");
    CHECK_MSG(top.tailX == kBubble.width() / 2, "the vertical clamp does not disturb the tail");

    const Placement bottom = place(960.0, 1039.0, kBubble, kScreen);
    CHECK_MSG(bottom.topLeft.y() == 1039 - kHeadGap - kBubble.height(), "a pet at the floor still gets the bubble above it");
    CHECK_MSG(bottom.topLeft.y() + kBubble.height() <= 1040, "the whole window stays on screen");
}

void testTailBoundAcrossTheWholeSweep()
{
    // Sweeping the head across and beyond the screen is the only way to show the
    // bound is a real invariant and not a coincidence of the centred case.
    int centred = 0;
    int clampedLeft = 0;
    int clampedRight = 0;
    for (qreal headX = -600.0; headX <= 2600.0; headX += 25.0) {
        const Placement p = place(headX, 800.0, kBubble, kScreen);
        CHECK(p.topLeft.x() >= 0);
        CHECK(p.topLeft.x() + kBubble.width() <= 1920);
        CHECK(p.tailX >= tailLo());
        CHECK(p.tailX <= tailHi(kBubble.width()));
        // The tail must still be under the head whenever the bubble could move.
        if (p.topLeft.x() > 0 && p.topLeft.x() + kBubble.width() < 1920) {
            CHECK(p.tailX == int(qRound(headX)) - p.topLeft.x());
            ++centred;
        } else if (p.topLeft.x() == 0) {
            ++clampedLeft;
        } else {
            ++clampedRight;
        }
    }
    CHECK_MSG(centred > 0, "the sweep contains unclamped positions");
    CHECK_MSG(clampedLeft > 0, "the sweep contains left-clamped positions");
    CHECK_MSG(clampedRight > 0, "the sweep contains right-clamped positions");
}

// ---------------------------------------------------------------- degenerate

void testNarrowBubblePointsStraightDown()
{
    // lo > hi here: a bubble narrower than twice the inset plus the tail cannot
    // satisfy the bound. Falling back to the centre is the honest answer; the
    // alternative is a qBound whose min exceeds its max.
    const QSize narrow(40, 60);
    const Placement p = place(960.0, 800.0, narrow, kScreen);
    CHECK_MSG(tailLo() > tailHi(narrow.width()), "the constants really do make this width impossible");
    CHECK_MSG(p.tailX == narrow.width() / 2, "an impossible bound falls back to the centre");
    CHECK_MSG(p.tailX >= 0 && p.tailX <= narrow.width(), "the fallback is inside the body");

    // Exactly the width where the bound collapses to a single point: lo == hi.
    const QSize edge(2 * tailLo(), 60);
    const Placement q = place(960.0, 800.0, edge, kScreen);
    CHECK_MSG(tailLo() == tailHi(edge.width()), "this width leaves exactly one legal tail position");
    CHECK_MSG(q.tailX == tailLo(), "a zero-width bound resolves to that position");
}

void testZeroSizedBubbleIsNotUndefined()
{
    const QSize none(0, 0);
    const Placement p = place(960.0, 800.0, none, kScreen);
    CHECK_MSG(p.topLeft.x() == 960, "a zero-width bubble is placed by its head");
    CHECK_MSG(p.topLeft.y() == 800 - kHeadGap, "a zero-height bubble sits on the gap");
    CHECK_MSG(p.tailX == 0, "and its tail is the centre of nothing, which is 0");
}

void testWorkAreaSmallerThanTheBubble()
{
    // maxX would be 99 - 300 + 1 = -200, i.e. below minX. The clamp takes the max
    // of the two, so the result is the left edge rather than an assert on qBound.
    const QRect tiny(0, 0, 100, 100);
    const Placement p = place(960.0, 800.0, kBubble, tiny);
    CHECK_MSG(p.topLeft.x() == 0, "a work area narrower than the bubble still yields a position");
    CHECK_MSG(p.topLeft.y() == 0, "and a shorter one too");
    CHECK_MSG(p.tailX >= tailLo() && p.tailX <= tailHi(kBubble.width()), "the tail bound holds anyway");
}

void testSecondMonitorOrigin()
{
    // A work area that does not start at 0,0: every bound has to move with it.
    const QRect right(1920, 0, 1920, 1040);
    const Placement centred = place(2500.0, 800.0, kBubble, right);
    CHECK_MSG(centred.topLeft.x() == 2500 - 150, "centred inside the second monitor");
    CHECK_MSG(centred.topLeft.x() >= right.left(), "never left of the monitor");

    const Placement clamped = place(3830.0, 800.0, kBubble, right);
    CHECK_MSG(clamped.topLeft.x() == right.right() - kBubble.width() + 1, "clamped to that monitor's right edge");
    CHECK_MSG(clamped.tailX == tailHi(kBubble.width()), "the tail clamps with the window, not with 0");

    const QRect below(0, 1040, 1920, 1040);
    const Placement low = place(960.0, 1600.0, kBubble, below);
    CHECK_MSG(low.topLeft.y() == 1600 - kHeadGap - kBubble.height(), "vertical maths follows the monitor's y");
    CHECK_MSG(low.topLeft.y() >= below.top(), "and never above it");
}

// --------------------------------------------------------------------- widths

void testTextWidthBounds()
{
    CHECK_MSG(maxTextWidth(1000) == 333, "a 1000 px work area gives a third of it");
    CHECK_MSG(maxTextWidth(1080) == 360, "exactly the ceiling at 1080");
    CHECK_MSG(maxTextWidth(2000) == kMaxTextWidth, "a wide screen is capped, not covered");
    CHECK_MSG(maxTextWidth(360) == 120, "a narrow work area keeps the floor");
    CHECK_MSG(maxTextWidth(0) == kMinTextWidth, "zero width still gets a readable bubble");
    CHECK_MSG(maxTextWidth(-500) == kMinTextWidth, "and so does a negative one");
    CHECK_MSG(maxTextWidth(600) <= maxTextWidth(900), "the bound is monotone in the screen width");

    int prev = 0;
    for (int w = 0; w <= 4000; w += 200) {
        const int v = maxTextWidth(w);
        CHECK(v >= kMinTextWidth && v <= kMaxTextWidth);
        CHECK(v >= prev);
        prev = v;
    }
}

void testComposerWidthBounds()
{
    CHECK_MSG(composerWidth(1000) == kMaxComposerWidth, "a desktop width hits the ceiling");
    CHECK_MSG(composerWidth(600) == 240, "a medium width is two fifths of the work area");
    CHECK_MSG(composerWidth(400) == kMinComposerWidth, "a small width keeps the floor");
    CHECK_MSG(composerWidth(0) == kMinComposerWidth, "zero width still fits input plus three buttons");
    CHECK_MSG(kMinComposerWidth > kMinTextWidth, "the composer floor is wider than the text floor");
    CHECK_MSG(kMaxComposerWidth <= kMaxTextWidth + kTailWidth * 3, "and not absurdly wider either");

    int prev = 0;
    for (int w = 0; w <= 4000; w += 160) {
        const int v = composerWidth(w);
        CHECK(v >= kMinComposerWidth && v <= kMaxComposerWidth);
        CHECK(v >= prev);
        prev = v;
    }
}

// ---------------------------------------------------------------------- dwell

void testHoldScalesWithTheRenderedLines()
{
    CHECK_MSG(kDismissBaseMs == 2000, "the base hold is two seconds");
    CHECK_MSG(kDismissPerLineMs == 700, "each rendered line adds 0.7 seconds");
    CHECK_MSG(kDismissMaxMs == 6000, "the ceiling is six seconds, its own number, not the old flat hold");
    CHECK_MSG(kDismissBaseMs < kDismissMaxMs, "the base is below the ceiling");
    CHECK_MSG(kDismissPerLineMs < kDismissMaxMs, "and so is one line's share");

    CHECK_MSG(dismissHoldMs(1) == 2700, "one line: base plus one");
    CHECK_MSG(dismissHoldMs(2) == 3400, "two lines");
    CHECK_MSG(dismissHoldMs(3) == 4100, "three lines");
    CHECK_MSG(dismissHoldMs(4) == 4800, "the four-line answer the user complained about is now under five seconds");
    CHECK_MSG(dismissHoldMs(5) == 5500, "five lines is still under the ceiling");
    CHECK_MSG(dismissHoldMs(6) == kDismissMaxMs, "six lines would exceed it, so it is capped");
    CHECK_MSG(dismissHoldMs(200) == kDismissMaxMs, "a wall of text never waits longer than the cap");

    // Zero and negative must not mean "vanish instantly" and must not overflow the
    // sum into a negative deadline that shouldDismiss reads as already expired.
    CHECK_MSG(dismissHoldMs(0) == dismissHoldMs(1), "an empty bubble still gets one line of time");
    CHECK_MSG(dismissHoldMs(-7) == dismissHoldMs(1), "a nonsense count is clamped, not trusted");
    CHECK_MSG(dismissHoldMs(-1000000) > 0, "and the clamped value is positive");

    qint64 prev = 0;
    for (int lines = -2; lines <= 30; ++lines) {
        const qint64 hold = dismissHoldMs(lines);
        CHECK(hold >= kDismissBaseMs + kDismissPerLineMs);
        CHECK(hold <= kDismissMaxMs);
        CHECK(hold >= prev);
        prev = hold;
    }
    CHECK_MSG(prev == kDismissMaxMs, "the sweep ends pinned at the ceiling");
}

void testDeadlineArithmetic()
{
    const qint64 hold = dismissHoldMs(2);
    CHECK_MSG(hold == 3400, "a two-line hold");
    CHECK_MSG(dismissDeadline(0, hold) == hold, "from zero, the deadline is the hold");
    CHECK_MSG(dismissDeadline(1000, hold) == 4400, "the deadline is relative to the reading");
    CHECK_MSG(dismissDeadline(1000, 0) == 1000, "a zero hold is due immediately");
    CHECK_MSG(dismissDeadline(std::int64_t(1) << 62, hold) > 0, "a huge elapsed value does not overflow past zero");
}

void testDwellIsHalfOpen()
{
    const qint64 due = dismissDeadline(1000, dismissHoldMs(1));
    CHECK_MSG(due == 3700, "one line starting at 1000 ms is due at 3700");
    CHECK_MSG(!shouldDismiss(3699, due), "one millisecond before the deadline it stays");
    CHECK_MSG(shouldDismiss(due, due), "at exactly the deadline it is gone");
    CHECK_MSG(shouldDismiss(due + 1, due), "and after it, gone");
    CHECK_MSG(!shouldDismiss(0, due), "elapsed 0 is not past a future deadline");
    // A long answer is not a licence to hang around forever either: the ceiling in
    // dismissHoldMs() is what bounds the wait, not the clock arithmetic here.
    CHECK_MSG(shouldDismiss(due + 600000, due), "ten minutes past the deadline is past it");
}

void testPointerDoesNotExtendTheDwell()
{
    // The predicate takes no hover input. This is the assertion that keeps the old
    // Coopanion exemption from being reintroduced by accident: a reply over the
    // desktop is not a widget the user is operating, and the cursor resting on it is
    // not consent to keep it there.
    const qint64 due = dismissDeadline(1000, dismissHoldMs(3));
    CHECK_MSG(shouldDismiss(due, due), "due is due");
    CHECK_MSG(shouldDismiss(due + 1, due), "and one millisecond later it is gone");
    CHECK_MSG(!shouldDismiss(due - 1, due), "one millisecond before it is not");
    // The hold a second turn gets is computed from its own text, never inherited as
    // a default: recomputing at a later instant must yield exactly the same length.
    const qint64 again = dismissDeadline(due + 60000, dismissHoldMs(3));
    CHECK_MSG(again - (due + 60000) == dismissHoldMs(3), "the hold length is stable");
    CHECK_MSG(!shouldDismiss(due + 60000, again), "a recomputed deadline is not due yet");
}

void testNothingDueIsNeverExpired()
{
    // -1 is the caller's "composing, or a stream that has not settled" sentinel.
    // Reading it as already expired would close a bubble the user is typing into --
    // which is the ONE place the "don't disappear while I'm using it" rule lives:
    // the composer simply has no deadline, rather than an exemption.
    CHECK_MSG(!shouldDismiss(0, -1), "a negative deadline is not due");
    CHECK_MSG(!shouldDismiss(123456, -1), "and stays not due however much time passes");
    CHECK_MSG(!shouldDismiss(std::int64_t(1) << 60, -1), "not even after a huge elapsed value");
}

// --------------------------------------------------- head anchor gap filling

// The per-frame crown scan can leave a frame unmeasured (x < 0): a crouch or a
// bow takes her head out of the top-quarter band. Those frames used to fall
// through to the union box centre, which sits tens of window pixels off her
// head -- the bubble tail flickered off her crown every time such a frame came
// up at 12 fps. The fill rule (behaviour/HeadAnchors.h) borrows the nearest
// measured frame instead, so the tail stays on her through those poses.

void testHeadAnchorFillLeavesMeasuredFramesAlone()
{
    const QVector<QPointF> all = {QPointF(10, 4), QPointF(12, 4), QPointF(11, 5)};
    const QVector<QPointF> filled = head_anchor::fillFromNeighbours(all);
    CHECK_MSG(filled == all, "a fully measured list passes through unchanged");
}

void testHeadAnchorFillTakesTheNearestNeighbour()
{
    const QVector<QPointF> one = {QPointF(10, 4), QPointF(-1, -1), QPointF(16, 6)};
    const QVector<QPointF> filled = head_anchor::fillFromNeighbours(one);
    CHECK_MSG(filled.at(1) == QPointF(10, 4), "an equidistant gap takes the earlier frame");
    CHECK_MSG(filled.at(1).y() == 4, "the crown y is borrowed with the x, not reinvented");
    CHECK_MSG(filled.at(0) == QPointF(10, 4) && filled.at(2) == QPointF(16, 6),
              "measured frames survive the fill");

    const QVector<QPointF> run = {QPointF(10, 4), QPointF(-1, -1), QPointF(-1, -1), QPointF(20, 7)};
    const QVector<QPointF> two = head_anchor::fillFromNeighbours(run);
    CHECK_MSG(two.at(1) == QPointF(10, 4), "a gap leaning left borrows from the left");
    CHECK_MSG(two.at(2) == QPointF(20, 7), "a gap leaning right borrows from the right");
}

void testHeadAnchorFillHandlesEdgeRuns()
{
    const QVector<QPointF> edges = {QPointF(-1, -1), QPointF(-1, -1), QPointF(14, 5), QPointF(-1, -1)};
    const QVector<QPointF> filled = head_anchor::fillFromNeighbours(edges);
    CHECK_MSG(filled.at(0) == QPointF(14, 5), "a leading run takes the first measured frame");
    CHECK_MSG(filled.at(1) == QPointF(14, 5), "the whole leading run shares one donor");
    CHECK_MSG(filled.at(3) == QPointF(14, 5), "a trailing run takes the last measured frame");

    const QVector<QPointF> dark = {QPointF(-1, -1), QPointF(-1, -1)};
    const QVector<QPointF> unchanged = head_anchor::fillFromNeighbours(dark);
    CHECK_MSG(unchanged == dark, "a sheet with no measured frame keeps its sentinels");
    CHECK_MSG(unchanged.at(0).x() < 0, "the sentinel stays negative for headAnchor()'s fallback");

    CHECK_MSG(head_anchor::fillFromNeighbours(QVector<QPointF>()).isEmpty(), "an empty list stays empty");
}

// ---- splitReplySegments: the multi-part carousel's paragraph splitter -------

// One paragraph in, one segment out -- indistinguishable from "no split".
void testSplitKeepsASingleParagraphWhole()
{
    const QStringList one = bubble::splitReplySegments(QStringLiteral("just one line"));
    CHECK(one.size() == 1);
    CHECK(one.at(0) == QStringLiteral("just one line"));
    // Soft wraps (single newlines) stay inside their paragraph.
    const QStringList soft = bubble::splitReplySegments(QStringLiteral("first line\nsecond line"));
    CHECK(soft.size() == 1);
    CHECK(soft.at(0) == QStringLiteral("first line\nsecond line"));
}

void testSplitSplitsOnBlankLines()
{
    const QStringList two = bubble::splitReplySegments(QStringLiteral("para one\n\npara two"));
    CHECK(two.size() == 2);
    CHECK(two.at(0) == QStringLiteral("para one"));
    CHECK(two.at(1) == QStringLiteral("para two"));
    // A run of blank lines collapses: no empty segments in between.
    const QStringList three = bubble::splitReplySegments(
        QStringLiteral("a\n\n\n\nb\n\nc"));
    CHECK(three.size() == 3);
    CHECK(three.at(0) == QStringLiteral("a"));
    CHECK(three.at(2) == QStringLiteral("c"));
}

void testSplitTrimsAndDropsWhitespaceOnlyParagraphs()
{
    const QStringList trimmed = bubble::splitReplySegments(
        QStringLiteral("  head \n\n\t  body line\n\n   "));
    CHECK(trimmed.size() == 2);
    CHECK(trimmed.at(0) == QStringLiteral("head"));
    CHECK(trimmed.at(1) == QStringLiteral("body line"));
    // Nothing but whitespace: an empty result -- the caller falls back to the
    // whole text, exactly the pre-carousel behaviour.
    CHECK(bubble::splitReplySegments(QStringLiteral("   \n\n  ")).isEmpty());
    // Markdown structure inside a paragraph survives: a list keeps its lines.
    const QStringList listy = bubble::splitReplySegments(QStringLiteral("- a\n- b\n\ntail"));
    CHECK(listy.size() == 2);
    CHECK(listy.at(0) == QStringLiteral("- a\n- b"));
}

} // namespace

int tst_bubble()
{
    const int before = tst::failCount();

    testCentresOnTheHead();
    testExplicitGapOverridesTheDefault();
    testFollowsAnOffCentreHead();
    testHorizontalClampAtBothEdges();
    testVerticalClampNeverFlipsBelow();
    testTailBoundAcrossTheWholeSweep();
    testNarrowBubblePointsStraightDown();
    testZeroSizedBubbleIsNotUndefined();
    testWorkAreaSmallerThanTheBubble();
    testSecondMonitorOrigin();

    testTextWidthBounds();
    testComposerWidthBounds();

    testHoldScalesWithTheRenderedLines();
    testDeadlineArithmetic();
    testDwellIsHalfOpen();
    testPointerDoesNotExtendTheDwell();
    testNothingDueIsNeverExpired();

    testHeadAnchorFillLeavesMeasuredFramesAlone();
    testHeadAnchorFillTakesTheNearestNeighbour();
    testHeadAnchorFillHandlesEdgeRuns();

    testSplitKeepsASingleParagraphWhole();
    testSplitSplitsOnBlankLines();
    testSplitTrimsAndDropsWhitespaceOnlyParagraphs();

    return tst::failCount() - before;
}
