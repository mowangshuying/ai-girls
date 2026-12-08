#include "TestHarness.h"

#include <cstdio>

// Self-test of the harness itself. If these checks are wrong, every other suite
// in this binary is worthless, so this is the one file that must exist before
// any assertion count is trusted.
int tst_probe()
{
    const int passBefore = tst::passCount();
    const int failBefore = tst::failCount();
    const int skipBefore = tst::skipCount();

    CHECK_MSG(true, "harness records a passing assertion");
    CHECK_EQ(2 + 2, 4);
    CHECK_NE(2 + 2, 5);
    CHECK_LT(3, 4);
    CHECK_GE(3, 3);

    const int probesSoFar = tst::passCount() - passBefore;

    // A false assertion must be reported and must NOT abort the run: one pass
    // over the suites shows every failure, not only the first. The line printed
    // below is the intended output of a real failure, and it is taken out of the
    // counters again so a healthy run still exits 0.
    std::printf("  (the next FAIL line is a deliberate harness probe, not a defect)\n");
    ::tst::check(false, "deliberate probe failure", __FILE__, __LINE__);
    CHECK_MSG(tst::failCount() == failBefore + 1, "a false assertion increments the failure counter");
    // +1: the CHECK_MSG on the previous line passed, so it contributes one pass
    // of its own; what must stay unchanged is the pass count around the false
    // assertion, which is what probesSoFar froze before line 27.
    CHECK_MSG(tst::passCount() == passBefore + probesSoFar + 1, "a false assertion leaves the pass counter alone");

    tst::skipf("probe exercises the skip channel\n");
    CHECK_MSG(tst::skipCount() == skipBefore + 1, "skipf increments the skip counter without passing anything");

    // Undo the deliberate failure so the suite reports zero failures again. The
    // accounting check in main.cpp is what proves this bookkeeping is honest.
    --tst::failCount();

    return tst::failCount() - failBefore;
}
