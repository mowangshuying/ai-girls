// tests/tst_semantics.cpp -- pure-function suite for src/behaviour/ActionSemantics.h
//
// Covers the "语义标签表查询" row of the §12.3 pure-function table: the table
// holds exactly 106 rows (one per manifest entry), nothing repeats, every row is
// internally consistent, and the per-dimension counts still equal the
// classification table of docs/ai-girls-design.md §3.3.
//
// Deliberate limits, both of them rules and neither of them an oversight:
//   * No I/O. The suite never opens manifest.json, so "does the table still
//     cover the manifest" is NOT asserted here; §12.3 forbids file access in the
//     unit tests and that coverage check belongs to --verify-assets in
//     src/main.cpp instead.
//   * No QObject / Q_OBJECT. The harness is a plain function returning the
//     number of failures, so the test target needs Qt6::Core only. It does need
//     /utf-8 like every other target that compiles Chinese literals (the
//     ai-girls and ai-girls-tests targets both set it per target, or MSVC
//     reads this file in the GBK code page).
//
// Assertion budget: 47 CHECK_MSG() call sites, 1651 executed checks. Breakdown,
// so the lower-bound gate can be set from a number rather than a guess -- this
// suite contributes 1651 of the kMinAssertsFloor total in tests/main.cpp, so
// anything below 1651 here means a loop stopped iterating:
//      1  row count
//    954  per-row shape          (9 checks x 106 rows: original 6 + nameEn /
//                                categoryEn non-empty + categoryEnOf agreement)
//      3  uniqueness of file/name/English name
//      1  categoryEnOf returns nullptr for an unknown category
//     16  per-dimension counts
//    108  stride windows         (104 non-Translate x 1 + 2 Translate x 2)
//    212  Stateful/balance        (2 checks x 106 rows)
//     13  balanceLevel values     (6 expectations x 2 + 1 distinctness)
//    106  entersRandomPool        (1 check x 106 rows)
//    218  findByFile              (2 checks x 106 rows + 5 unresolvable + 1 id)
//     17  kWalkProfiles guard     (5 rows x 3 + 2 stride windows)
//      2  Pivot is the spin alone
//   ----
//   1651

#include "behaviour/ActionSemantics.h"

#include "TestHarness.h"

#include <QByteArray>
#include <QSet>
#include <QString>

#include <iterator>

namespace {

using namespace semantics;

// ---------------------------------------------------------------------------
// Expected numbers, all of them read off the design document, none of them
// derived from the table itself (that would make the suite tautological).
// 数自 §3.3，L146-292 -- the classification table, cross-checked against its
// own arithmetic at L292 (21+8+4+24+9+2+14+6+1+9+4+4 = 106).
// ---------------------------------------------------------------------------

// §3.3 L292 and the length of manifest.actions.
constexpr int kExpectedRows = 106;

// Playback, counted from the L/O column of §3.3: 待机 3 rows are L
// (idle-breathing, idle-humming, idle-dozing), 移动 3 (crab-walk,
// run-turn-left, float-step), 工作状态 3 (coding, busy-clicking, pacing),
// 拖拽 1 (drag-by-cursor). Everything else is O.
constexpr int kExpectedLoop = 10;
constexpr int kExpectedOnce = 96;

// Motion: §3.3 tags exactly two rows TR (move-crab-walk, move-run-turn-left)
// and one PV (move-spin-360); §3.2 states the default rule that an untagged
// sheet never carries the window, so the remaining 103 are InPlace.
constexpr int kExpectedInPlace = 103;
constexpr int kExpectedTranslate = 2;
constexpr int kExpectedPivot = 1;

// Facing: §3.3 L149 defers every facing to §3.4, and §3.4 only ever verified
// the two walking sheets (3/4 left, eyeballed 2026-12-07 on frames 0/45/85).
// The other 104 rows are Unverified on purpose -- this constant is a debt
// counter and may only go down as §3.4 proceeds.
constexpr int kExpectedFacingUnverified = 104;
constexpr int kExpectedFacingLeft = 2;
constexpr int kExpectedFacingRight = 0;
constexpr int kExpectedFacingFront = 0;

// Trigger bits, counted from the A/R/S/ST column of §3.3. A row may carry
// several bits, so these do not sum to 106.
constexpr int kExpectedAmbient = 63;
constexpr int kExpectedReactive = 20;
constexpr int kExpectedScheduled = 37;
constexpr int kExpectedStateful = 6; // 余额, §3.3 L250-261
constexpr int kExpectedNoTrigger = 0; // §3.3 gives every row at least one

// Sprite geometry of this pack: manifest frames=120 at fps=12 (§3.2 notes the
// stride windows are calibrated to frames=120).
constexpr int kFrameCount = 120;

// 余额 category, spelled the way the manifest spells it.
const char kBalanceCategory[] = "\xe4\xbd\x99\xe9\xa2\x9d"; // 余额

// The five rows that src/Pet.cpp kWalkProfiles also lists (Pet.cpp:124-135).
// Until phase 6 absorbs that table, Pet.cpp holds the authoritative runtime
// copy; these literals are transcribed from it so the suite fails if the two
// copies drift apart.
struct WalkExpectation {
    const char* file;
    Motion motion;
    Facing facing;
    int stepFirstFrame; // -1 = not a Translate row
    int stepLastFrame;
};

const WalkExpectation kWalkExpectations[] = {
    {"move-crab-walk.webp", Motion::Translate, Facing::Left, 14, 102},
    {"move-run-turn-left.webp", Motion::Translate, Facing::Left, 6, 111},
    {"move-float-step.webp", Motion::InPlace, Facing::Unverified, -1, -1},
    {"move-spin-360.webp", Motion::Pivot, Facing::Unverified, -1, -1},
    {"work-pacing.webp", Motion::InPlace, Facing::Unverified, -1, -1},
};

// balanceLevel per §3.3 L254-259 / §5.6: a numeric mapping of the balance
// value, not a difficulty or a performance rating.
struct BalanceExpectation {
    const char* file;
    int level;
};

const BalanceExpectation kBalanceExpectations[] = {
    {"balance-empty-pockets.webp", 0},
    {"balance-bag-empty.webp", 1},
    {"balance-counting-coins.webp", 2},
    {"balance-bag-normal.webp", 3},
    {"balance-bag-jingling.webp", 4},
    {"balance-bag-full.webp", 5},
};

// Strings that must never resolve: a slug without the suffix (findByFile is
// strict on purpose, unlike ActionLibrary::find), an empty string, a
// case-mangled name and a padded name.
const char* const kUnresolvable[] = {
    "move-crab-walk",
    "",
    "MOVE-CRAB-WALK.WEBP",
    "move-crab-walk.webp ",
    "no-such-action.webp",
};

QByteArray msg(const char* what, const char* detail) {
    return QByteArray(what) + ": " + detail;
}

QByteArray suffixOf(const char* file, int length) {
    return QByteArray(file).right(length);
}

} // namespace

int tst_semantics() {
    const int before = TestHarness::failCount();

    // ---- 1. the table has exactly one row per manifest entry ----
    CHECK_MSG(static_cast<int>(std::size(kActions)) == kExpectedRows,
              "row count equals the 106 manifest entries");

    // ---- 2. per-row shape: no empty strings, .webp suffix, sane fields ----
    QSet<QString> files;
    QSet<QString> names;
    QSet<QString> namesEn;
    for (const Action& action : kActions) {
        const char* file = action.file;
        CHECK_MSG(file != nullptr && *file != '\0', msg("file is not empty", file).constData());
        CHECK_MSG(action.name != nullptr && *action.name != '\0',
                  msg("name is not empty", file).constData());
        CHECK_MSG(action.category != nullptr && *action.category != '\0',
                  msg("category is not empty", file).constData());
        CHECK_MSG(suffixOf(file, 5) == QByteArray(".webp"),
                  msg("file keeps its .webp suffix", file).constData());
        CHECK_MSG(action.trigger != TriggerNone,
                  msg("row carries at least one trigger bit", file).constData());
        CHECK_MSG(action.balanceLevel == kNoBalanceLevel || action.balanceLevel <= 5,
                  msg("balanceLevel is 0..5 or kNoBalanceLevel", file).constData());

        // English display columns (2026-12-14): filled, and the row's categoryEn
        // is exactly what the lookup returns for the row's Chinese category.
        CHECK_MSG(action.nameEn != nullptr && *action.nameEn != '\0',
                  msg("nameEn is not empty", file).constData());
        CHECK_MSG(action.categoryEn != nullptr && *action.categoryEn != '\0',
                  msg("categoryEn is not empty", file).constData());
        CHECK_MSG(categoryEnOf(action.category) == action.categoryEn,
                  msg("categoryEnOf agrees with the row", file).constData());

        files.insert(QString::fromUtf8(file));
        names.insert(QString::fromUtf8(action.name));
        namesEn.insert(QString::fromUtf8(action.nameEn));
    }

    // ---- 3. nothing repeats ----
    CHECK_MSG(files.size() == kExpectedRows, "file names are unique across the table");
    CHECK_MSG(names.size() == kExpectedRows, "action names are unique across the table");
    CHECK_MSG(namesEn.size() == kExpectedRows, "English names are unique across the table");
    // Unknown categories fall back to the Chinese verbatim in the callers; the
    // lookup must return null for anything that is not one of the twelve.
    CHECK_MSG(categoryEnOf("no-such-category") == nullptr,
              "categoryEnOf returns nullptr for an unknown category");

    // ---- 4. dimension counts against §3.3 ----
    CHECK_MSG(countWith(Playback::Loop) == kExpectedLoop, "Loop count matches §3.3");
    CHECK_MSG(countWith(Playback::Once) == kExpectedOnce, "Once count matches §3.3");
    CHECK_MSG(countWith(Playback::Loop) + countWith(Playback::Once) == kExpectedRows,
              "Playback partitions the table");
    CHECK_MSG(countWith(Motion::InPlace) == kExpectedInPlace, "InPlace count matches §3.3");
    CHECK_MSG(countWith(Motion::Translate) == kExpectedTranslate, "Translate count matches §3.3");
    CHECK_MSG(countWith(Motion::Pivot) == kExpectedPivot, "Pivot count matches §3.3");
    CHECK_MSG(countWith(Motion::InPlace) + countWith(Motion::Translate) + countWith(Motion::Pivot)
                  == kExpectedRows,
              "Motion partitions the table");
    CHECK_MSG(countWith(Facing::Unverified) == kExpectedFacingUnverified,
              "Unverified facing count equals the remaining §3.4 debt");
    CHECK_MSG(countWith(Facing::Left) == kExpectedFacingLeft, "Left facing count matches §3.4");
    CHECK_MSG(countWith(Facing::Right) == kExpectedFacingRight, "no row claims Right yet (§3.4)");
    CHECK_MSG(countWith(Facing::Front) == kExpectedFacingFront, "no row claims Front yet (§3.4)");
    CHECK_MSG(countWith(TriggerAmbient) == kExpectedAmbient, "Ambient count matches §3.3");
    CHECK_MSG(countWith(TriggerReactive) == kExpectedReactive, "Reactive count matches §3.3");
    CHECK_MSG(countWith(TriggerScheduled) == kExpectedScheduled, "Scheduled count matches §3.3");
    CHECK_MSG(countWith(TriggerStateful) == kExpectedStateful, "Stateful count matches §3.3");
    CHECK_MSG(countWith(TriggerNone) == kExpectedNoTrigger, "no row is left without a trigger");

    // ---- 5. stride windows exist for Translate rows only (§3.2 phase gating) ----
    for (const Action& action : kActions) {
        if (action.motion == Motion::Translate) {
            CHECK_MSG(action.stepFirstFrame <= action.stepLastFrame,
                      msg("stride window is ordered", action.file).constData());
            CHECK_MSG(action.stepLastFrame < kFrameCount,
                      msg("stride window stays inside frames=120", action.file).constData());
        } else {
            CHECK_MSG(action.stepFirstFrame == 0 && action.stepLastFrame == 0,
                      msg("non-Translate row leaves the stride window at 0,0", action.file)
                          .constData());
        }
    }

    // ---- 6. Stateful is exactly the 余额 category (§3.3 L250, §5.6) ----
    for (const Action& action : kActions) {
        const bool stateful = (action.trigger & TriggerStateful) != 0;
        const bool balanceRow = qstrcmp(action.category, kBalanceCategory) == 0;
        CHECK_MSG(stateful == balanceRow,
                  msg("TriggerStateful and the balance category coincide", action.file).constData());
        CHECK_MSG((action.balanceLevel != kNoBalanceLevel) == balanceRow,
                  msg("balanceLevel is set exactly on balance rows", action.file).constData());
    }

    // ---- 7. balanceLevel values per §3.3 L254-259 ----
    QSet<int> levels;
    for (const BalanceExpectation& expected : kBalanceExpectations) {
        const Action* action = findByFile(QString::fromUtf8(expected.file));
        CHECK_MSG(action != nullptr, msg("balance row is in the table", expected.file).constData());
        if (action == nullptr) {
            continue;
        }
        CHECK_MSG(action->balanceLevel == expected.level,
                  msg("balanceLevel matches §3.3", expected.file).constData());
        levels.insert(action->balanceLevel);
    }
    CHECK_MSG(levels.size() == 6, "the six balance rows use six distinct levels");

    // ---- 8. entersRandomPool(): Stateful is never drawn at random (§5.6) ----
    for (const Action& action : kActions) {
        const bool stateful = (action.trigger & TriggerStateful) != 0;
        CHECK_MSG(entersRandomPool(action) == !stateful,
                  msg("entersRandomPool excludes Stateful rows only", action.file).constData());
    }

    // ---- 9. findByFile(): strict on the manifest value, nothing else ----
    for (const Action& action : kActions) {
        CHECK_MSG(findByFile(QString::fromUtf8(action.file)) == &action,
                  msg("findByFile resolves the manifest value", action.file).constData());

        const QByteArray bare = QByteArray(action.file).left(qstrlen(action.file) - 5);
        CHECK_MSG(findByFile(QString::fromUtf8(bare)) == nullptr,
                  msg("findByFile rejects the bare slug", bare.constData()).constData());
    }
    for (const char* unknown : kUnresolvable) {
        CHECK_MSG(findByFile(QString::fromUtf8(unknown)) == nullptr,
                  msg("findByFile returns nullptr for an unresolvable key", unknown).constData());
    }
    CHECK_MSG(findByFile(QString::fromUtf8("\xe8\x9e\x83\xe8\x9f\xb9\xe8\xb5\xb0\xe8\xb7\xaf"))
                  == nullptr,
              "findByFile does not accept the Chinese action id (that is ActionLibrary::find)");

    // ---- 10. the two authoritative copies still agree (Pet.cpp:124-135) ----
    for (const WalkExpectation& expected : kWalkExpectations) {
        const Action* action = findByFile(QString::fromUtf8(expected.file));
        CHECK_MSG(action != nullptr, msg("kWalkProfiles row is in the table", expected.file).constData());
        if (action == nullptr) {
            continue;
        }
        CHECK_MSG(action->motion == expected.motion,
                  msg("motion agrees with src/Pet.cpp kWalkProfiles", expected.file).constData());
        CHECK_MSG(action->facing == expected.facing,
                  msg("facing agrees with src/Pet.cpp kWalkProfiles", expected.file).constData());
        if (expected.stepFirstFrame >= 0) {
            CHECK_MSG(action->stepFirstFrame == expected.stepFirstFrame
                          && action->stepLastFrame == expected.stepLastFrame,
                      msg("stride window agrees with src/Pet.cpp kWalkProfiles", expected.file)
                          .constData());
        }
    }

    // ---- 11. §3.2: Pivot is the 360 spin alone and never carries the window ----
    for (const Action& action : kActions) {
        if (action.motion == Motion::Pivot) {
            CHECK_MSG(qstrcmp(action.file, "move-spin-360.webp") == 0,
                      "the only Pivot row is move-spin-360.webp");
            CHECK_MSG(action.playback == Playback::Once, "§3.3 plays the spin once");
        }
    }

    return TestHarness::failCount() - before;
}
