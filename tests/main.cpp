#include "TestHarness.h"

#include <QtGlobal>

#include <QString>
#include <QStringList>

#include <algorithm>
#include <cstdio>

// Unit suites for the pure decision logic of the desktop pet. See
// docs/ai-girls-design.md §12.3 for why this exists and what it deliberately does not
// cover: assets, rendering and the window stack stay on the --verify-assets /
// --dump-frame command line channels, which are complementary, not redundant.
//
// The registry below is explicit on purpose. Static-initialisation auto
// registration would let a suite that never got linked still count as "run",
// which is the exact failure mode this file exists to catch.

int tst_probe();
int tst_behavior();
int tst_asset();
int tst_semantics();
int tst_blacklist();
int tst_inputplane();
int tst_gestures();
int tst_override();
int tst_chat();
int tst_webrules();
int tst_memory();
int tst_proactive();
int tst_bubble();
int tst_affinity();
int tst_schedule();
int tst_rest();
int tst_speech();
int tst_farewell();

namespace {

struct Suite {
    const char* name;
    int (*run)();
};

// Order is a dependency: probe first, because it is the assertion that the
// counting machinery the other suites rely on actually counts.
const Suite kSuites[] = {
    {"probe", &tst_probe},
    {"behavior", &tst_behavior},
    {"asset", &tst_asset},
    {"semantics", &tst_semantics},
    {"blacklist", &tst_blacklist},
    // Phase 3/4 suites. inputplane covers the click-through grace window and the
    // size ladder (pure time/step maths); gestures and override cover §4.1/§10.1
    // and §4.4. Appended after the phase-1/2 block so the printed order keeps
    // following the phase order of the design document.
    {"inputplane", &tst_inputplane},
    {"gestures", &tst_gestures},
    {"override", &tst_override},
    // The chat payload layer: reply parsing and context-window trimming.
    {"chat", &tst_chat},
    // The fetch tool's pure layers (user ruling 2026-12-17, docs §13.1/§13.2-D,
    // ported from lite-harness): the URL gate, the SSRF host guard, the
    // redirect policy, size gates, content dispatch, HTML->text, the receipt
    // shape (behaviour/WebRules.h + behaviour/WebFetchDecide.h) and the
    // {{fetch:网址}} marker (behaviour/ActionTool.h).
    {"webrules", &tst_webrules},
    // The long-term memory layer: safe truncation, the ledger byte contract,
    // maintenance and the request injection (behaviour/Memory.h).
    {"memory", &tst_memory},
    // The proactive-speech confidence gate: whether she opens her mouth
    // on her own, and which corpus the line comes from (behaviour/Proactive.h).
    {"proactive", &tst_proactive},
    // The speech bubble over the head: where it goes, where its tail points and
    // when it may fade. Pure geometry and dwell maths, no window.
    {"bubble", &tst_bubble},
    // Stage 7, the part borrowed from insoulforge: the long-term relationship
    // score (§10.7) and one beat of the idle scheduler -- weighted draw, confidence
    // floor, run-length cap and the parking slot (§5.2 / §10.6 / §10.8).
    {"affinity", &tst_affinity},
    {"schedule", &tst_schedule},
    // The rest layer (2026-12-18): her own daily rhythm -- the manual
    // sleep/wake switch and the deep-night lean for the idle draw
    // (behaviour/RestSchedule.h).
    {"rest", &tst_rest},
    // The survey's second batch (2026-12-18): her body while she talks -- the
    // speech stage machine (behaviour/SpeechStage.h) and the bubble's
    // post-speech hold -- and the bounded goodbye (behaviour/Farewell.h).
    {"speech", &tst_speech},
    {"farewell", &tst_farewell},
};

// CMake injects the list of suite translation units it actually compiled
// (AIG_TEST_SOURCES, '|'-separated paths). Every one of them must appear in the
// registry above. Without this check a suite can sit in tests/, compile cleanly,
// be linked into the binary and never run — which reads as green. That is the
// exact failure mode docs/ai-girls-design.md §12.3 says this skeleton exists to refuse.
bool everyCompiledSuiteIsRegistered(QStringList* complaints)
{
#ifdef AIG_TEST_SOURCES
    const QString sources = QStringLiteral(AIG_TEST_SOURCES);
    const bool defined = !sources.isEmpty();
#else
    const QString sources;
    const bool defined = false;
#endif
    if (!defined) {
        complaints->append(
            "AIG_TEST_SOURCES is not defined: the driver cannot prove that every compiled suite is "
            "registered. Build it through CMake, do not strip the definition.");
        return false;
    }

    const QStringList files = sources.split('|', Qt::SkipEmptyParts);
    for (const QString& path : files) {
        QString base = path;
        const int slash = std::max(base.lastIndexOf(QLatin1Char('/')), base.lastIndexOf(QLatin1Char('\\')));
        if (slash >= 0) {
            base = base.mid(slash + 1);
        }
        if (!base.startsWith(QLatin1String("tst_")) || !base.endsWith(QLatin1String(".cpp"))) {
            complaints->append(QStringLiteral("not a suite translation unit: %1").arg(path));
            continue;
        }
        const QString name = base.mid(4, base.size() - 4 - 4); // strip "tst_" and ".cpp"

        bool found = false;
        for (const Suite& suite : kSuites) {
            if (name == QLatin1String(suite.name)) {
                found = true;
                break;
            }
        }
        if (!found) {
            complaints->append(QStringLiteral("tst_%1.cpp is compiled but not in the registry").arg(name));
        }
    }
    return complaints->isEmpty();
}

// Monotonic assertion floor: adding a suite raises it, nothing may lower it.
// A green run with a shrinking assertion total means assertions were silently
// dropped (a skipped fixture, an early return, a deleted case), so the bound is
// a hard gate rather than a statistic. Set from a measured ASSERTS= line.
// Measured 2026-12-08: probe 8 + behavior 149 + asset 27 + semantics 1331 +
// blacklist 36 + inputplane 70 + gestures 172 + override 528 = 2321. Raise this
// whenever a suite adds assertions.
// chat adds 177 assertions (counted from the CHECK macros in tst_chat.cpp: no
// assertion sits inside a loop, so the static count is the run-time count).
// The 56 above the original 121 came from the SSE streaming layer (LineSplitter,
// parseFrame, streamErrorBody). Measured 2026-12-09: total ASSERTS=2498.
// bubble adds 754: the placement and tail-bound sweep over a head crossing the
// work area is a loop, so that suite's count is a measured run-time number rather
// than a static one. Measured 2026-12-09: total ASSERTS=3252.
// The same suite gains 115 when the dwell becomes length-adaptive (the hold sweep
// over -2..30 rendered lines and the recomputed-after-hover checks), and one more
// when the hover exemption is dropped from the predicate -- the dwell tests then
// assert the opposite: due means due, with no pointer input at all.
// Measured 2026-12-09: total ASSERTS=3368. The slope then came down (0.7 s per
// line, six-second ceiling) with one extra pinned line count, and the stale
// expectations that the retune exposed were fixed rather than deleted --
// Measured 2026-12-09: total ASSERTS=3369.
// The two stage-7 suites (affinity: the long-term score; schedule: one idle beat) add
// 308 + 4203. Measured 2026-12-10: total ASSERTS=7880 with bubble at 871. The floor is
// set two below that on purpose: bubble's count is a run-time number (869 that day,
// 871 today), and the floor must only catch lost assertions, never a smaller screen.
// The walk tool ({{walk:方向,像素}}, 2026-12-12) adds 44 parsing assertions in
// tst_chat.cpp: resolution, loose matching, the malformed-argument sweep and the
// mixed-order strip. Measured 2026-12-12: total ASSERTS=7977 with bubble at 883;
// floor keeps the same two-below rule. The Chinese-model tolerance pass (向/朝/
// 往 prepositions, full-width digits, px/像素 units) adds 16 more the same day:
// ASSERTS=7993, floor 7991. The model-selectable gait (optional third token
// 走/跑) adds 21 more: ASSERTS=8014, floor 8012. The vertical hover (walkSpec
// carries dx/dy now; 上/下 resolve, diagonals still rejected) adds 17 more the
// same day: ASSERTS=8031, floor 8029. The affinity burst bound (a forward clock jump
// costs kMaxSettleDays, never the whole gap, and the forgiven days stay forgiven)
// pins 7 more: ASSERTS=8038, floor 8036.
// The English display columns (2026-12-14) add 320 more: ASSERTS=8368, floor 8366.
// The review fixes (2026-12-16: refineVerdict RejectEmpty guards the all-notes
// ledger against a lazy wipe; rankNotes/injectionText gain the kInjectionMaxChars
// character budget) add 8 more: ASSERTS=8661, floor 8659.
// The fetch tool (user ruling 2026-12-17, docs/ai-girls-design.md §13.1/§13.2-D)
// adds the webrules suite: 226 assertions over the URL gate, the SSRF host
// guard, the redirect policy, size gates, content dispatch, HTML->text, the
// receipt shape and the {{fetch:网址}} marker. Measured 2026-12-17:
// ASSERTS=8887, floor 8885 (same two-below rule). The rest layer (2026-12-18,
// tst_rest 118) measured 9005, floor 9003. The survey's second batch the same
// day -- the speech stage (new suite `speech`, 82) with the first-meeting split
// in proactive (+6, now 52) and the goodbye (new suite `farewell`, 21: the
// cold-wave timing rides with it) -- measured ASSERTS=9114, floor 9112. The
// welcome-back greeting (same day, P1-9: proactive::returnGreeting, +12,
// proactive now 64) measured ASSERTS=9126, floor 9124.
constexpr int kMinAssertsFloor = 9124;

} // namespace

int main()
{
    bool mismatch = false;

    QStringList complaints;
    if (!everyCompiledSuiteIsRegistered(&complaints)) {
        for (const QString& complaint : complaints) {
            std::printf("REGISTRY MISMATCH: %s\n", complaint.toUtf8().constData());
        }
        mismatch = true;
    }

    for (const Suite& suite : kSuites) {
        const int passBefore = tst::passCount();
        const int failBefore = tst::failCount();
        const int reported = suite.run();
        const int actual = (tst::passCount() - passBefore) + (tst::failCount() - failBefore);

        if (reported < 0 || reported != tst::failCount() - failBefore) {
            std::printf("[%s] ACCOUNTING MISMATCH: suite reported %d failures, harness saw %d (assertions run: %d)\n",
                        suite.name, reported, tst::failCount() - failBefore, actual);
            mismatch = true;
            continue;
        }
        std::printf("[%s] %s (%d assertions)\n", suite.name, reported == 0 ? "ok" : "FAILED", actual);
    }

    const int pass = tst::passCount();
    const int fail = tst::failCount();
    const int skip = tst::skipCount();
    const int asserts = pass + fail;

    // The environment may only raise the bound, never relax it.
    bool okEnv = false;
    const int envMin = qEnvironmentVariableIntValue("AIG_TEST_MIN_PASS", &okEnv);
    const int minAsserts = (okEnv && envMin > kMinAssertsFloor) ? envMin : kMinAssertsFloor;

    std::printf("PASS=%d FAIL=%d SKIP=%d\n", pass, fail, skip);
    std::printf("ASSERTS=%d MIN=%d\n", asserts, minAsserts);

    if (mismatch) {
        return 3;
    }
    if (fail > 0) {
        return 1;
    }
    if (asserts < minAsserts) {
        std::printf("COVERAGE REGRESSION: %d assertions ran, at least %d required\n", asserts, minAsserts);
        return 2;
    }
    return 0;
}
