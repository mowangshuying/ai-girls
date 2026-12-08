// tests/tst_asset.cpp -- pure-function suite for PetAction::hasConsistentGeometry.
//
// Covers the "manifest geometry" row of the design doc section 12.3 table:
// whether a manifest entry's declared grid can describe its sheet. Everything
// here is built from synthetic structs -- the suite never opens manifest.json or
// any webp file, because section 12.3 forbids I/O in the unit tests; the real
// pack's coverage lives in --verify-assets in src/main.cpp instead.
//
// The positive control is the exact geometry every shipped entry declares
// (120 frames, 8x15 grid, 640x360 frames, 5120x5400 sheet), so if that ever
// reads as inconsistent, the predicate drifted, not the assets.
#include "ActionLibrary.h"
#include "TestHarness.h"

int tst_asset()
{
    const int before = tst::failCount();

    // The shipped geometry: 8 * 15 = 120 cells holding exactly 120 frames,
    // 8 * 640 = 5120 and 15 * 360 = 5400 filling the sheet exactly.
    auto make = []() {
        PetAction a;
        a.frames = 120;
        a.columns = 8;
        a.rows = 15;
        a.fps = 12;
        a.frameWidth = 640;
        a.frameHeight = 360;
        a.sheetWidth = 5120;
        a.sheetHeight = 5400;
        return a;
    };

    // --- positive controls ---------------------------------------------------
    CHECK_MSG(make().hasConsistentGeometry(), "shipped manifest geometry is accepted");

    PetAction slack = make();
    slack.frames = 100; // grid may hold more cells than frames (last row unused)
    CHECK_MSG(slack.hasConsistentGeometry(), "a grid larger than the frame count is accepted");

    // A coherent half-scale variant: 2x2 grid of 320x180 frames on a 640x360
    // sheet. The earlier draft of this case changed only the sheet size and left
    // the 8x15 grid on it, which the implementation correctly rejects.
    PetAction smallerSheet;
    smallerSheet.frames = 4;
    smallerSheet.columns = 2;
    smallerSheet.rows = 2;
    smallerSheet.fps = 12;
    smallerSheet.frameWidth = 320;
    smallerSheet.frameHeight = 180;
    smallerSheet.sheetWidth = 640;
    smallerSheet.sheetHeight = 360;
    CHECK_MSG(smallerSheet.hasConsistentGeometry(), "geometry scales with a smaller sheet");

    // --- a default-constructed entry is never consistent --------------------
    PetAction fresh;
    CHECK_MSG(!fresh.hasConsistentGeometry(), "an all-default entry is rejected (no zero division downstream)");

    // --- every declared int must be positive ---------------------------------
    PetAction zeroFrames = make();
    zeroFrames.frames = 0;
    CHECK_MSG(!zeroFrames.hasConsistentGeometry(), "frames = 0 is rejected");
    PetAction negFrames = make();
    negFrames.frames = -1;
    CHECK_MSG(!negFrames.hasConsistentGeometry(), "frames < 0 is rejected");

    PetAction zeroColumns = make();
    zeroColumns.columns = 0;
    CHECK_MSG(!zeroColumns.hasConsistentGeometry(), "columns = 0 is rejected");
    PetAction negColumns = make();
    negColumns.columns = -8;
    CHECK_MSG(!negColumns.hasConsistentGeometry(), "columns < 0 is rejected");

    PetAction zeroRows = make();
    zeroRows.rows = 0;
    CHECK_MSG(!zeroRows.hasConsistentGeometry(), "rows = 0 is rejected");
    PetAction negRows = make();
    negRows.rows = -15;
    CHECK_MSG(!negRows.hasConsistentGeometry(), "rows < 0 is rejected");

    PetAction zeroFps = make();
    zeroFps.fps = 0;
    CHECK_MSG(!zeroFps.hasConsistentGeometry(), "fps = 0 is rejected");
    PetAction negFps = make();
    negFps.fps = -12;
    CHECK_MSG(!negFps.hasConsistentGeometry(), "fps < 0 is rejected");

    PetAction zeroFrameWidth = make();
    zeroFrameWidth.frameWidth = 0;
    CHECK_MSG(!zeroFrameWidth.hasConsistentGeometry(), "frameWidth = 0 is rejected");
    PetAction negFrameWidth = make();
    negFrameWidth.frameWidth = -640;
    CHECK_MSG(!negFrameWidth.hasConsistentGeometry(), "frameWidth < 0 is rejected");

    PetAction zeroFrameHeight = make();
    zeroFrameHeight.frameHeight = 0;
    CHECK_MSG(!zeroFrameHeight.hasConsistentGeometry(), "frameHeight = 0 is rejected");
    PetAction negFrameHeight = make();
    negFrameHeight.frameHeight = -360;
    CHECK_MSG(!negFrameHeight.hasConsistentGeometry(), "frameHeight < 0 is rejected");

    PetAction zeroSheetWidth = make();
    zeroSheetWidth.sheetWidth = 0;
    CHECK_MSG(!zeroSheetWidth.hasConsistentGeometry(), "sheetWidth = 0 is rejected");
    PetAction negSheetWidth = make();
    negSheetWidth.sheetWidth = -5120;
    CHECK_MSG(!negSheetWidth.hasConsistentGeometry(), "sheetWidth < 0 is rejected");

    PetAction zeroSheetHeight = make();
    zeroSheetHeight.sheetHeight = 0;
    CHECK_MSG(!zeroSheetHeight.hasConsistentGeometry(), "sheetHeight = 0 is rejected");
    PetAction negSheetHeight = make();
    negSheetHeight.sheetHeight = -5400;
    CHECK_MSG(!negSheetHeight.hasConsistentGeometry(), "sheetHeight < 0 is rejected");

    // --- the grid must be able to hold every frame ---------------------------
    PetAction oneTooMany = make();
    oneTooMany.frames = 121; // 8 * 15 = 120 cells
    CHECK_MSG(!oneTooMany.hasConsistentGeometry(), "frames = cells + 1 is rejected");

    PetAction wildlyTooMany = make();
    wildlyTooMany.frames = 100000;
    CHECK_MSG(!wildlyTooMany.hasConsistentGeometry(), "frames far beyond the grid is rejected");

    // --- the grid must not exceed the real sheet -----------------------------
    PetAction wideOverflow = make();
    wideOverflow.frameWidth = 641; // 8 * 641 = 5128 > 5120
    CHECK_MSG(!wideOverflow.hasConsistentGeometry(), "column strip wider than the sheet is rejected");

    PetAction tallOverflow = make();
    tallOverflow.frameHeight = 361; // 15 * 361 = 5415 > 5400
    CHECK_MSG(!tallOverflow.hasConsistentGeometry(), "row strip taller than the sheet is rejected");

    PetAction narrowSheet = make();
    narrowSheet.sheetWidth = 5119; // one pixel short of 8 * 640
    CHECK_MSG(!narrowSheet.hasConsistentGeometry(), "a sheet one pixel narrower than the grid is rejected");

    PetAction shortSheet = make();
    shortSheet.sheetHeight = 5399;
    CHECK_MSG(!shortSheet.hasConsistentGeometry(), "a sheet one pixel shorter than the grid is rejected");

    // --- boundary acceptance: equal is allowed, the predicate uses > ---------
    PetAction exactFit = make();
    exactFit.frames = 120; // columns * rows == frames, not <
    CHECK_MSG(exactFit.hasConsistentGeometry(), "columns * rows == frames is the accepted boundary");

    return tst::failCount() - before;
}
