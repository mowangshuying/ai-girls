#include "Behavior.h"

#include <QDate>

namespace {

// One inclusive Gregorian window owning one seasonal action. Windows must not
// overlap: the first match wins, so the table is read top to bottom. The row
// type lives in Behavior.h so the unit suite can inspect the table itself.
const SeasonalWindow kWindows[] = {
    {1, 1, 1, 9, "season-fireworks", "元旦"},
    {1, 10, 1, 15, "season-opening-gift", "新年拆礼物"},
    {1, 16, 1, 24, "season-lion-dance", "春节前舞狮"},
    {1, 25, 2, 9, "season-write-fu", "春节前写福字"},
    {2, 10, 2, 17, "season-red-envelope", "春节收红包"},
    {2, 18, 2, 28, "season-sky-lantern", "元宵放孔明灯"},
    {8, 10, 8, 20, "season-threading-needle", "七夕穿针乞巧"},
    {8, 21, 8, 31, "season-river-lantern", "中元放河灯"},
    {10, 11, 10, 24, "season-cornel-chrysanthemum", "重阳插茱萸赏菊"},
    {10, 25, 10, 30, "season-cute-ghost", "万圣夜小幽灵"},
    {10, 31, 10, 31, "season-halloween-pumpkin", "万圣节讨糖南瓜灯"},
    {11, 1, 11, 30, "season-fallen-leaves", "深秋被落叶淹没"},
    {12, 1, 12, 19, "season-snowman", "隆冬堆雪人"},
    {12, 20, 12, 23, "season-christmas-tree", "装点圣诞树"},
    {12, 24, 12, 25, "season-opening-gift", "圣诞节拆礼物"},
    {12, 26, 12, 31, "season-fireworks", "跨年放烟花"},
};

int dayOfYear(const QDate& date)
{
    return date.dayOfYear();
}

bool covers(const SeasonalWindow& window, const QDate& date)
{
    const int start = QDate(date.year(), window.startMonth, window.startDay).dayOfYear();
    const int end = QDate(date.year(), window.endMonth, window.endDay).dayOfYear();
    const int today = dayOfYear(date);
    // Every window here stays inside one calendar year, so no wrap handling.
    return today >= start && today <= end;
}

} // namespace

const SeasonalWindow* seasonalWindowTable(int* countOut)
{
    if (countOut != nullptr) {
        *countOut = int(sizeof(kWindows) / sizeof(kWindows[0]));
    }
    return kWindows;
}

SeasonalPick seasonalPickForDate(const QDate& date)
{
    if (!date.isValid()) {
        return {};
    }
    for (const SeasonalWindow& window : kWindows) {
        if (covers(window, date)) {
            return {QString::fromUtf8(window.slug), QString::fromUtf8(window.festival)};
        }
    }
    return {};
}
