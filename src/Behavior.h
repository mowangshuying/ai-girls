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

// Returns the seasonal action that owns `date`, or an invalid pick when no
// window matches (the caller then keeps the compiled-in default).
//
// The windows are fixed Gregorian approximations on purpose. Most of these
// festivals follow the lunar calendar and move by several weeks from year to
// year, and pulling in a lunar calendar for a cosmetic startup default is not
// worth the dependency: the table below is meant to be tuned by hand.
SeasonalPick seasonalPickForDate(const QDate& date);
