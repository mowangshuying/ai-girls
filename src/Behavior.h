#pragma once

#include <QString>

class QDate;

// The pet's default animation for a given day, picked from the 时节 category of
// the manifest.
struct SeasonalPick {
    QString slug;     // manifest action slug, without the .webp suffix
    QString festival; // human readable reason, only used for the startup log line

    bool isValid() const { return !slug.isEmpty(); }
};

// One inclusive Gregorian window owning one seasonal action. Exposed for the
// unit suite (docs/ai-girls-design.md §12.3): "windows must not overlap" is a property of
// the table that cannot be observed through seasonalPickForDate(), because the
// first match silently wins.
struct SeasonalWindow {
    int startMonth;
    int startDay;
    int endMonth;
    int endDay;
    const char* slug;     // manifest action slug, without the .webp suffix
    const char* festival; // human readable reason, only used for the startup log line
};

// The whole table, top to bottom; `countOut` receives the row count. Owned by
// the module, must not be freed.
const SeasonalWindow* seasonalWindowTable(int* countOut);

// Returns the seasonal action that owns `date`, or an invalid pick when no
// window matches (the caller then keeps the compiled-in default).
//
// The windows are fixed Gregorian approximations on purpose. Most of these
// festivals follow the lunar calendar and move by several weeks from year to
// year, and pulling in a lunar calendar for a cosmetic startup default is not
// worth the dependency: the table below is meant to be tuned by hand.
SeasonalPick seasonalPickForDate(const QDate& date);
