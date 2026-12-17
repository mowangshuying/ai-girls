#include "Behavior.h"
#include "TestHarness.h"

#include <QDate>

// docs/ai-girls-design.md §12.3: the seasonal table is pure date arithmetic, so every
// boundary in it is assertable. This is the suite most likely to rot as the
// table grows by hand, which is why the structural checks (ordering, overlap,
// total coverage) are separated from the spot checks.
int tst_behavior()
{
    const int failBefore = tst::failCount();
    int count = 0;
    const SeasonalWindow* windows = seasonalWindowTable(&count);
    CHECK_MSG(windows != nullptr, "seasonalWindowTable returns a table");
    CHECK_MSG(count > 0, "the seasonal table is not empty");

    // --- structure: valid rows, ordered, non-overlapping -------------------
    int coveredDays = 0;
    for (int i = 0; i < count; ++i) {
        const SeasonalWindow& w = windows[i];
        const QDate start(2026, w.startMonth, w.startDay);
        const QDate end(2026, w.endMonth, w.endDay);
        CHECK_MSG(start.isValid(), "window start is a real date");
        CHECK_MSG(end.isValid(), "window end is a real date");
        CHECK_MSG(w.slug != nullptr && w.slug[0] != '\0', "window declares a slug");
        CHECK_MSG(w.festival != nullptr && w.festival[0] != '\0', "window declares a festival name");
        if (!start.isValid() || !end.isValid()) {
            continue;
        }
        CHECK_MSG(start <= end, "window does not run backwards");
        if (start > end) {
            continue;
        }
        coveredDays += start.daysTo(end) + 1;

        if (i > 0) {
            const QDate previous(2026, windows[i - 1].endMonth, windows[i - 1].endDay);
            // First match wins, so an overlap would silently shorten the earlier
            // window's owner. Adjacent windows (end + 1 day == next start) are
            // fine; strictly greater would mean a gap or an overlap, both checked
            // below.
            CHECK_MSG(previous.daysTo(start) >= 1, "windows are ordered and never overlap");
        }
    }

    // --- behaviour: a full year scan agrees with the table -----------------
    int scanned = 0;
    for (int day = 1; day <= 365; ++day) {
        const QDate date = QDate(2026, 1, 1).addDays(day - 1);
        const SeasonalPick pick = seasonalPickForDate(date);
        if (pick.isValid()) {
            ++scanned;
        }
    }
    CHECK_MSG(scanned == coveredDays, "every covered day resolves to exactly one window");

    // --- spot checks: the boundaries that are easy to mistype --------------
    struct Case {
        int year, month, day;
        const char* slug; // nullptr means "no window owns this day"
    };
    const Case cases[] = {
        {2026, 1, 1, "season-fireworks"},
        {2026, 1, 9, "season-fireworks"},
        {2026, 1, 10, "season-opening-gift"},
        {2026, 2, 9, "season-write-fu"},
        {2026, 2, 10, "season-red-envelope"},
        {2026, 2, 28, "season-sky-lantern"},
        {2026, 3, 1, nullptr},
        {2026, 8, 9, nullptr},
        {2026, 8, 10, "season-threading-needle"},
        {2026, 8, 20, "season-threading-needle"},
        {2026, 8, 21, "season-river-lantern"},
        {2026, 10, 24, "season-cornel-chrysanthemum"},
        {2026, 10, 25, "season-cute-ghost"},
        {2026, 10, 30, "season-cute-ghost"},
        {2026, 10, 31, "season-halloween-pumpkin"},
        {2026, 11, 1, "season-fallen-leaves"},
        {2026, 11, 30, "season-fallen-leaves"},
        {2026, 12, 1, "season-snowman"},
        {2026, 12, 19, "season-snowman"},
        {2026, 12, 20, "season-christmas-tree"},
        {2026, 12, 23, "season-christmas-tree"},
        {2026, 12, 24, "season-opening-gift"},
        {2026, 12, 26, "season-fireworks"},
        {2026, 12, 31, "season-fireworks"},
        // A leap day is inside a window that ends the day before, so it owns
        // nothing; it is here to keep the dayOfYear maths honest.
        {2028, 2, 29, nullptr},
        {2028, 1, 1, "season-fireworks"},
    };
    for (const Case& c : cases) {
        const SeasonalPick pick = seasonalPickForDate(QDate(c.year, c.month, c.day));
        if (c.slug == nullptr) {
            CHECK_MSG(!pick.isValid(), "unowned days produce an invalid pick");
            continue;
        }
        CHECK_MSG(pick.slug == QLatin1String(c.slug), "boundary day resolves to the expected window");
        CHECK_MSG(pick.festival.isEmpty() == false, "a matched window carries a reason for the log line");
    }

    // --- fail-closed on garbage input -------------------------------------
    CHECK_MSG(!seasonalPickForDate(QDate()).isValid(), "an invalid date yields an invalid pick");
    CHECK_MSG(!seasonalPickForDate(QDate(2026, 13, 1)).isValid(), "an out of range date yields an invalid pick");

    return tst::failCount() - failBefore;
}
