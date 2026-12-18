// Theme slice of the command-line layer: the self-check probes (see
// CliProbes.h). The bodies moved verbatim out of main.cpp -- only the
// parser.isSet() guard and one indent level were removed, so every printed
// string and every exit code is unchanged.

#include "CliProbes.h"

#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QPixmap>
#include <QRandomGenerator>
#include <QStringList>
#include <QTextStream>
#include <QTime>

#include <algorithm>
#include <vector>

#include "ActionLibrary.h"
#include "AiGirls.h"
#include "AppConfig.h"
#include "Pet.h"
#include "SpriteSheet.h"
#include "behaviour/ActionSemantics.h"
#include "behaviour/ActionTool.h"
#include "behaviour/Affinity.h"
#include "behaviour/IdleSchedule.h"
#include "behaviour/RestSchedule.h"

#include <FluVNavigationView.h>
#include <QGuiApplication>
#include <QLayout>
#include <QScreen>

namespace {

// This is a GUI subsystem executable, so a terminal sees nothing from qInfo().
// Diagnostics for the command line modes therefore go to --out when it is given.
void emitReport(const QString& text, const QString& outPath)
{
    if (outPath.isEmpty()) {
        qInfo().noquote() << text;
        return;
    }
    QFile file(outPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        qWarning().noquote() << text;
        return;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream << text << Qt::endl;
}

// Body-centroid trace for the --gait-metrics cross-check. Alpha-weighted mean x of every
// frame, expressed in the sheet's native frame pixels, so the numbers can be compared
// against the hand check of the artwork that the semantic table in Pet.cpp records. It is
// a report only: no runtime path reads it, because displacement comes from that table
// times elapsed time, never from what the frames do.
struct CentroidTrace {
    qreal span = 0.0;  // max minus min centroid x within one cycle
    qreal net = 0.0;   // last centroid x minus the first one
    int samples = 0;   // frames that produced a body
};

CentroidTrace measureCentroidTrace(const SpriteSheet& sheet, const PetAction& action)
{
    constexpr int kAlphaFloor = 8;      // same silhouette floor SpriteSheet uses
    constexpr int kStride = 2;          // sampling density: 640x360 is already coarse
    CentroidTrace trace;
    const QSize cell(action.frameWidth, action.frameHeight);
    qreal first = 0.0;
    qreal last = 0.0;
    qreal lowest = 0.0;
    qreal highest = 0.0;
    for (int index = 0; index < sheet.frameCount(); ++index) {
        const QImage frame = sheet.frameImage(index, cell);
        double weighted = 0.0;
        double mass = 0.0;
        for (int y = 0; y < frame.height(); y += kStride) {
            const QRgb* pixel = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
            for (int x = 0; x < frame.width(); x += kStride, pixel += kStride) {
                const int alpha = qAlpha(*pixel);
                if (alpha < kAlphaFloor) {
                    continue;
                }
                weighted += double(x) * double(alpha);
                mass += double(alpha);
            }
        }
        if (mass <= 0.0) {
            continue;
        }
        const qreal centre = qreal(weighted / mass);
        if (trace.samples == 0) {
            first = centre;
            lowest = centre;
            highest = centre;
        }
        last = centre;
        ++trace.samples;
        lowest = qMin(lowest, centre);
        highest = qMax(highest, centre);
    }
    trace.span = highest - lowest;
    trace.net = last - first;
    return trace;
}

} // namespace

namespace cli {

// --schedule-trace: the idle scheduler run offline for N beats, so §10.6's "no four
// self-initiated acts in a row" is a command-line check rather than something to watch the
// desktop for. No window is created. The pool is built from the manifest with the same
// pool Pet::scheduleIdleBeat() uses, every seventh beat is busy so the parking slot
// is exercised, and the random stream is seeded, so a run is reproducible. This checks the
// scheduler and the pool -- NOT the window stack, which stays on the real-window channel.
int runScheduleTrace(ActionLibrary& library, const QString& baseAction, int beats, int affinityArg,
                     quint32 seed, int hourArg, const QString& outPath)
{
    if (beats < 1) {
        emitReport(QStringLiteral("--schedule-trace 需要至少 1 拍。"), outPath);
        return 2;
    }
    QString baseFile = baseAction.trimmed();
    if (!baseFile.isEmpty() && !baseFile.endsWith(QStringLiteral(".webp"))) {
        baseFile += QStringLiteral(".webp");
    }
    idle_schedule::Pool pool;
    for (const PetAction& action : library.actions()) {
        const QString& file = action.file;
        // Same pool as Pet::scheduleIdleBeat(): standby plays standby-kind sheets only
        // (2026-12-12 user decision) -- the mood groups stay empty here too.
        if (file.startsWith(QLatin1String("idle-")) && file != baseFile) {
            pool.neutral.append(file);
        }
    }

    affinity::State relationship;
    relationship.score = affinityArg >= 0 ? affinity::clampScore(affinityArg)
                                          : appConfig::affinity(affinity::kInitial);
    // The same hour rule Pet::scheduleIdleBeat() reads: the wall clock, or an
    // explicit --hour override so a midnight lean is reproducible at noon.
    const int hour = hourArg >= 0 ? hourArg : QTime::currentTime().hour();
    const QString hourTag = rest_schedule::isQuietHours(hour)
        ? QStringLiteral("深夜安静")
        : (rest_schedule::isSleepyHours(hour) ? QStringLiteral("困倦") : QStringLiteral("白昼"));
    emitReport(QStringLiteral("调度回放：%1 拍，种子 %2，好感度 %3；池 待机 %4 / 亲和 %5 / 傲娇 %6；钟点 %7（%8）")
                   .arg(beats)
                   .arg(seed)
                   .arg(relationship.score)
                   .arg(pool.neutral.size())
                   .arg(pool.warm.size())
                   .arg(pool.aloof.size())
                   .arg(hour)
                   .arg(hourTag),
               outPath);

    QRandomGenerator rng(seed);
    idle_schedule::State state;
    int acts = 0;
    int rests = 0;
    int served = 0;
    int dropped = 0;
    int capped = 0;
    int unsure = 0;
    int longest = 0;
    for (int beat = 1; beat <= beats; ++beat) {
        const bool busy = (beat % 7 == 0);
        // Same lean Pet::scheduleIdleBeat() applies (2026-12-18): outside the
        // wind-down this is the identity, so daytime traces read as before.
        const std::vector<idle_schedule::Candidate> candidates = rest_schedule::tiltByNight(
            idle_schedule::buildCandidates(pool, affinity::orchestratorScore(relationship)), pool,
            hour);
        const idle_schedule::Decision decision =
            idle_schedule::step(state, candidates, rng.generateDouble(), busy);
        QString what = QStringLiteral("（继续待机）");
        if (decision.kind == idle_schedule::Decision::Kind::Act) {
            what = idle_schedule::fileNameFor(decision.id, pool);
            ++acts;
            longest = qMax(longest, decision.runLength);
            served += decision.servedPending ? 1 : 0;
        } else {
            ++rests;
        }
        dropped += decision.droppedPending ? 1 : 0;
        capped += decision.forcedByCap ? 1 : 0;
        unsure += decision.forcedByConfidence ? 1 : 0;

        QStringList notes;
        if (decision.servedPending) {
            notes << QStringLiteral("忙碌时挂起的意图补播");
        }
        if (decision.droppedPending) {
            notes << QStringLiteral("挂起的意图作废");
        }
        if (decision.forcedByCap) {
            notes << QStringLiteral("连续 %1 拍后强制不动").arg(idle_schedule::kMaxSelfInitiated);
        }
        if (decision.forcedByConfidence) {
            notes << QStringLiteral("权重太分散，置信度不足");
        }
        emitReport(QStringLiteral("拍 %1：%2%3  置信度 %4  连续 %5%6")
                       .arg(beat, 4)
                       .arg(busy ? QStringLiteral("[忙] ") : QString())
                       .arg(what)
                       .arg(decision.confidence, 0, 'f', 2)
                       .arg(decision.runLength)
                       .arg(notes.isEmpty() ? QString() : QStringLiteral("  （%1）").arg(notes.join(QStringLiteral("，")))),
                   outPath);
    }

    emitReport(QStringLiteral("合计 %1 拍：自主 %2，不动 %3，最长连拍 %4，挂起补播 %5，挂起作废 %6，上限收敛 %7，置信度不足 %8")
                   .arg(beats)
                   .arg(acts)
                   .arg(rests)
                   .arg(longest)
                   .arg(served)
                   .arg(dropped)
                   .arg(capped)
                   .arg(unsure),
               outPath);
    if (longest > idle_schedule::kMaxSelfInitiated) {
        emitReport(QStringLiteral("收敛失败：出现了连续 %1 拍自主表演").arg(longest), outPath);
        return 7;
    }
    emitReport(QStringLiteral("收敛成立：没有连续 %1 拍自主表演").arg(idle_schedule::kMaxSelfInitiated + 1),
               outPath);
    return 0;
}

int runVerifyAssets(ActionLibrary& library, const QString& outPath)
{
// Verification mode: full read-only pass -- every file present, every byte
// matching the manifest sha256. Hashing 209 MB takes a few seconds, so this
// is opt-in rather than startup work; exit code 6 on any problem.
    int missing = 0;
    int mismatch = 0;
    for (const PetAction& action : library.actions()) {
        if (!QFileInfo::exists(action.sheetPath)) {
            ++missing;
            emitReport(QStringLiteral("缺失\t%1\t%2").arg(action.file, action.sheetPath), outPath);
            continue;
        }
        if (action.sha256.isEmpty()) {
            emitReport(QStringLiteral("未声明哈希\t%1").arg(action.file), outPath);
            continue;
        }
        const QString actual = ActionLibrary::fileSha256(action.sheetPath);
        if (actual != action.sha256) {
            ++mismatch;
            emitReport(QStringLiteral("哈希不符\t%1\t期望 %2\t实际 %3").arg(action.file, action.sha256, actual),
                       outPath);
        }
    }
    // Manifest <-> semantics coverage. docs/ai-girls-design.md §12.3 forbids file I/O
    // inside the unit tests, so the guarantee that the semantic table still
    // describes every shipped action lives here, on the offline I/O channel.
    // Drift is a defect in both directions: a table row without a manifest
    // entry gets picked by the scheduler and fails its lookup at runtime, an
    // entry without a row silently loses its semantics (8b5bc60 lesson).
    int tableOnly = 0;
    int manifestOnly = 0;
    for (const semantics::Action& row : semantics::kActions) {
        if (library.find(QString::fromLatin1(row.file)) == nullptr) {
            ++tableOnly;
            emitReport(QStringLiteral("语义表有但清单没有\t%1").arg(QString::fromLatin1(row.file)),
                       outPath);
        }
    }
    for (const PetAction& action : library.actions()) {
        if (semantics::findByFile(action.file) == nullptr) {
            ++manifestOnly;
            emitReport(QStringLiteral("清单有但语义表没有\t%1").arg(action.file), outPath);
        }
    }
    emitReport(QStringLiteral("校验完成：%1 个动作，缺失 %2，哈希不符 %3，语义表独有 %4，清单未覆盖 %5")
                   .arg(library.actions().size())
                   .arg(missing)
                   .arg(mismatch)
                   .arg(tableOnly)
                   .arg(manifestOnly),
               outPath);
    return (missing || mismatch || tableOnly || manifestOnly) ? 6 : 0;
}

int runGaitMetrics(ActionLibrary& library, qreal displayScale, qreal decodeScale, const QString& outPath)
{
// Gait cross-check. The walk no longer derives anything from the pixels: who may
// translate, which way they face and how fast they go are the semantic table's rows in
// Pet.cpp, and the window moves by table speed x real elapsed time. What this channel
// prints is therefore the artwork side of that decision -- the measured body span and
// the net drift of one cycle, against the annotation the table gives -- so a human can
// confirm the labels before blaming the code. The shipped sheets all turn out to be
// centred loops with near-zero net drift, which is exactly why the old pixel-derived
// walk read as "walking on the spot". The in-place idle bit rides along as the
// negative control: without it a near-tied table is not evidence.
        emitReport(QStringLiteral("素材位移核对 + 语义表对照（跨度/净漂移单位：单帧原生像素，alpha≥8，逐 2 像素采样；显示缩放 %1）")
                   .arg(displayScale, 0, 'f', 2),
               outPath);
    for (const PetAction& action : library.actions()) {
        if (!action.file.startsWith(QStringLiteral("move-"))
            && !action.file.startsWith(QStringLiteral("idle-breathing"))) {
            continue;
        }
        SpriteSheet sheet;
        QString sheetError;
        if (!sheet.load(action, decodeScale, &sheetError, true)) {  // gait-metrics reads motionWindow()
            emitReport(QStringLiteral("%1\t解码失败 %2").arg(action.file, sheetError),
                       outPath);
            continue;
        }
        const CentroidTrace trace = measureCentroidTrace(sheet, action);
        const QPair<int, int> window = sheet.motionWindow();
        const WalkProfile* profile = Pet::walkProfileFor(action.file);
        const bool canWalk = profile && profile->motion == WalkMotion::Translate;
        const QString shownWidth =
            QStringLiteral("%1 px").arg(qRound(action.frameWidth * displayScale));
        emitReport(QStringLiteral("%1\t%2\t身体跨度 %3 px\t净漂移 %4 px\t取样 %5/%6 帧\t活动 %7-%8 / %9 帧\t语义 %10/%11\t档速 %12\t显示宽 %13\t走池 %14\t迈步段 %15")
                       .arg(action.file, action.id)
                       .arg(trace.span, 0, 'f', 1)
                       .arg(trace.net, 0, 'f', 1)
                       .arg(trace.samples)
                       .arg(sheet.frameCount())
                       .arg(window.first)
                       .arg(window.second)
                       .arg(sheet.frameCount())
                       .arg(profile ? QString::fromLatin1(Pet::walkMotionName(profile->motion))
                                    : QStringLiteral("未标注→InPlace"))
                       .arg(profile ? QString::fromLatin1(Pet::walkFacingName(profile->facing))
                                    : QStringLiteral("-"))
                       .arg(canWalk
                                ? QStringLiteral("%1 身位/s ≈ %2 px/s")
                                      .arg(profile->widthsPerSecond, 0, 'f', 1)
                                      .arg(profile->widthsPerSecond * action.frameWidth * displayScale,
                                           0, 'f', 0)
                                : QStringLiteral("不平移"))
                       .arg(shownWidth)
                       .arg(canWalk ? QStringLiteral("是") : QStringLiteral("否"))
                       // The frames the row claims are actual steps, printed next
                       // to the pixel activity range above, which is a whole-frame
                       // measure and counts a fan wave as motion. A row that never
                       // moves the window has no stride phase to report.
                       .arg(canWalk ? QStringLiteral("%1-%2")
                                          .arg(profile->stepFirstFrame)
                                          .arg(profile->stepLastFrame)
                                    : QStringLiteral("-")),
                   outPath);
    }
    // The table itself, so an annotation for a file that is not decoded here (a work-*
    // sheet) is still visible and diffable.
    int rows = 0;
    const WalkProfile* table = Pet::walkProfileTable(&rows);
    emitReport(QStringLiteral("语义表共 %1 行（人工核对，唯一真值来源；刻意不写进 manifest.json，那个文件每次抓取都会被整体重写）")
                   .arg(rows),
               outPath);
    for (int i = 0; i < rows; ++i) {
        const WalkProfile& row = table[i];
        emitReport(QStringLiteral(
                     "  %1\t%2\t%3\t朝向 %4\t%5 身位/s\t行程 %6-%7 屏宽\t迈步段 %8\t%9\t%10")
                       .arg(QString::fromLatin1(row.file), QString::fromUtf8(row.name))
                       .arg(QString::fromLatin1(Pet::walkMotionName(row.motion)))
                       .arg(QString::fromLatin1(Pet::walkFacingName(row.facing)))
                       .arg(row.widthsPerSecond, 0, 'f', 1)
                       .arg(row.tripMinFraction, 0, 'f', 2)
                       .arg(row.tripMaxFraction, 0, 'f', 2)
                       // The stride window is the row's own human verdict, and a row
                       // that never moves the window carries 0-0, so it prints a dash
                       // rather than a phase the pet would then skate through.
                       .arg(row.motion != WalkMotion::Translate
                                ? QStringLiteral("-")
                                : QStringLiteral("%1-%2")
                                      .arg(row.stepFirstFrame)
                                      .arg(row.stepLastFrame))
                       // The budget group is the row's speed tier, and a row that does
                       // not loop has to spend it inside one animation round.
                       .arg(row.motion != WalkMotion::Translate
                                ? QStringLiteral("-")
                                : (row.loops ? QStringLiteral("循环")
                                             : QStringLiteral("单轮")))
                       .arg(row.motion == WalkMotion::Translate
                                ? QStringLiteral("进 walk 池")
                                : QStringLiteral("不进池")),
                   outPath);
    }
    return 0;
}

int runListActions(ActionLibrary& library, const QString& outPath)
{
    for (const PetAction& action : library.actions()) {
        emitReport(QStringLiteral("%1\t%2\t%3\t%4帧 %5x%6 %7fps")
                       .arg(action.file, action.id, action.category)
                       .arg(action.frames)
                       .arg(action.columns)
                       .arg(action.rows)
                       .arg(action.fps),
                   outPath);
    }
    return 0;
}

int runDumpFrame(SpriteSheet& sheet, int dumpFrame, const QString& outPath)
{
    const int index = std::clamp(dumpFrame, 0, sheet.frameCount() - 1);
    // The image and the report must not share a path: emitReport() opens Append,
    // and a line of text written after a PNG's IEND chunk is precisely what the
    // pixel tools --dump-frame exists to feed cannot tolerate. When --out named
    // the image (the documented form, and what scripts/make_icon.ps1 passes), the
    // report goes beside it instead of inside it.
    const QString imagePath = outPath;
    QString imageOut = imagePath;
    if (imageOut.isEmpty()) {
        imageOut = QStringLiteral("frame-%1.png").arg(index);
    }
    // Rendering at the decoded frame size makes the crop math verifiable:
    // the exported image is exactly the source rect of that frame.
    const QImage image = sheet.frameImage(index, sheet.frameSize());
    if (image.isNull() || !image.save(imageOut)) {
        qWarning().noquote() << QStringLiteral("导出帧图片失败：%1").arg(imageOut);
        return 4;
    }
    const QString reportPath = imagePath == imageOut
        ? imageOut + QStringLiteral(".txt") : imagePath;
    emitReport(QStringLiteral("已导出 %1：%2 %3x%4，源矩形 %5")
                   .arg(QString::number(index), imageOut)
                   .arg(image.width())
                   .arg(image.height())
                   .arg(QStringLiteral("%1,%2 %3x%4")
                            .arg(sheet.frameRect(index).x())
                            .arg(sheet.frameRect(index).y())
                            .arg(sheet.frameRect(index).width())
                            .arg(sheet.frameRect(index).height())),
               reportPath);
    return 0;
}

int runTrayIcon(const SpriteSheet& sheet, const QString& pngPath, const QString& outPath)
{
// Verification mode: export the tray icon exactly as QSystemTrayIcon receives
// it, so the character's share of the canvas is measurable without the shell —
// Win11 hides tray icons in an overflow flyout (see AGENTS.md).
    const QIcon icon = Pet::trayIconFor(sheet);
    const QPixmap pixmap = icon.pixmap(QSize(128, 128));
    QString iconOut = pngPath;
    if (iconOut.isEmpty()) {
        iconOut = QStringLiteral("tray-icon.png");
    }
    if (pixmap.isNull() || !pixmap.save(iconOut)) {
        qWarning().noquote() << QStringLiteral("导出托盘图标失败：%1").arg(iconOut);
        return 4;
    }
    emitReport(QStringLiteral("已导出托盘图标：%1（%2x%3）").arg(iconOut).arg(pixmap.width()).arg(pixmap.height()),
               outPath);
    return 0;
}

int runMenuShot(Pet& window, const QString& pngPath, const QString& outPath)
{
// Verification mode: render the FluentUI context menu to a PNG so its QSS,
// glyphs and check state can be checked without a screen capture.
    const QString shotPath = pngPath;
    if (!window.captureMenuTo(shotPath)) {
        return 5;
    }
    emitReport(QStringLiteral("已导出右键菜单：%1").arg(shotPath), outPath);
    return 0;
}

int runMenuTree(Pet& window, const QString& outPath)
{
// Verification mode: print the menu's pagination outline. Text only, so it
// works under offscreen (unlike --menu-shot), and --menu-max-rows can force
// the split paths on a display that would never need them.
    emitReport(window.menuTreeText(), outPath);
    return 0;
}

int runWindowMinSize(Pet& window, const QString& outPath)
{
// Diagnostic (2026-12-14): the main window's height was reported as locked.
// A top-level Qt window inherits its minimum size from its layout when no
// explicit minimum is set (QLayout::SetDefaultConstraint), and the stacked
// layout only counts the CURRENT page -- so whichever page's layout minimum
// exceeds the screen pins the whole window while that page is on stage.
// This probe builds the window exactly as the pet would, walks the layout
// chain and prints every page's size bounds: numbers instead of guesses.
// The window is never shown (WA_DontShowOnScreen) and no preference is
// written -- the same text-only contract as --menu-tree. CAUTION: this
// process may hang at exit while FramelessHelper tears down the probe
// window; the report is complete in --out well before that, so probe
// scripts should wait for the file and then kill the process.
    AiGirls probe(&window);
    probe.setAttribute(Qt::WA_DontShowOnScreen, true);
    probe.show();
    if (QLayout* lay = probe.layout()) {
        lay->activate();
    }

    QString report;
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect geo = screen->geometry();
        const QRect avail = screen->availableGeometry();
        report += QStringLiteral("screen geometry: %1x%2 | available: %3x%4 | dpr: %5\n")
                      .arg(geo.width()).arg(geo.height())
                      .arg(avail.width()).arg(avail.height())
                      .arg(screen->devicePixelRatio());
    }
    report += QStringLiteral("window  minimumSizeHint: %1x%2 | minimumSize: %3x%4 | maximumSize: %5x%6 | sizeHint: %7x%8\n")
                  .arg(probe.minimumSizeHint().width()).arg(probe.minimumSizeHint().height())
                  .arg(probe.minimumSize().width()).arg(probe.minimumSize().height())
                  .arg(probe.maximumSize().width()).arg(probe.maximumSize().height())
                  .arg(probe.sizeHint().width()).arg(probe.sizeHint().height());
    if (auto* nav = probe.findChild<FluVNavigationView*>()) {
        nav->ensurePolished();
        report += QStringLiteral("navView minimumSizeHint: %1x%2\n")
                      .arg(nav->minimumSizeHint().width()).arg(nav->minimumSizeHint().height());
    }
    const QStringList pages{
        QStringLiteral("rolePage"), QStringLiteral("actionsPage"),
        QStringLiteral("chatPage"), QStringLiteral("settingsPage"),
    };
    for (const QString& name : pages) {
        QWidget* page = probe.findChild<QWidget*>(name);
        if (!page) {
            report += QStringLiteral("page %1: NOT FOUND\n").arg(name);
            continue;
        }
        page->ensurePolished();
        report += QStringLiteral("page %1: minimumSizeHint %2x%3 | minimumSize %4x%5 | maximumSize %6x%7 | sizeHint %8x%9\n")
                      .arg(name)
                      .arg(page->minimumSizeHint().width()).arg(page->minimumSizeHint().height())
                      .arg(page->minimumSize().width()).arg(page->minimumSize().height())
                      .arg(page->maximumSize().width()).arg(page->maximumSize().height())
                      .arg(page->sizeHint().width()).arg(page->sizeHint().height());
    }
    emitReport(report.trimmed(), outPath);
    return 0;
}

int runHeadMenu(Pet& window, const QString& pngPath, const QString& outPath)
{
// Verification mode: render the head shortcut buttons to a PNG so their
// geometry and glyphs are checkable without a screen capture.
    const QString shotPath = pngPath;
    if (!window.captureHeadMenuTo(shotPath)) {
        return 5;
    }
    emitReport(QStringLiteral("已导出头顶按钮：%1").arg(shotPath), outPath);
    return 0;
}

int runChatBubble(Pet& window, const QString& pngPath, const QString& outPath)
{
// Verification mode: render the speech bubble's two states to PNGs so the body,
// the tail and the hugging width are checkable without a model endpoint. Text is
// canned, so nothing here touches the network (§13).
    const QString shotPath = pngPath;
    if (!window.captureChatBubbleTo(shotPath)) {
        return 5;
    }
    emitReport(QStringLiteral("已导出对话气泡：%1").arg(shotPath), outPath);
    return 0;
}

int runWalkTool(Pet& window, const QString& specText, const QString& outPath)
{
// Walk self-check: the walk tool's own grammar (walkSpec -- the exact parser the
// model's reply goes through) feeds the exact entry the model path dispatches to,
// on a real window, and the run reports where the window started and stopped.
// Displacement accuracy is measured on the window origin -- the sprite sits at a
// fixed offset inside it, so origin delta equals sprite delta. Unlike the other
// self-checks this one needs the screen and the work area (clamping is part of
// what is being verified), so offscreen tells nothing here.
        action_tool::WalkSpec spec;
    if (!action_tool::walkSpec(specText, &spec)) {
        emitReport(QStringLiteral("walk-tool 参数无法解析：%1（语法 方向,像素[,步态]，如 右,150 或 左,300,跑）")
                       .arg(specText),
                   outPath);
        return 2;
    }
    const int startX = window.x();
    const int startY = window.y();
    window.walkToolRequested(spec.dx, spec.dy, spec.distancePx, spec.run);
    if (!window.isWalkBusy()) {
        // The slot logs the specific reason (占用 / 没有空间 / 没有可用的悬浮步态); the
        // report only carries the verdict, so one channel stays factual.
        emitReport(QStringLiteral("walk-tool 未成行：%1（原因见日志）").arg(specText),
                   outPath);
        return 4;
    }
    // Pend -> decode (~1.4 s cold) -> arm -> integrate -> stop. 60 s is far above
    // the longest honest trip (the pending window itself gives up at 6 s), and a
    // budget this large means the process wedged somewhere else entirely.
    QElapsedTimer wait;
    wait.start();
    while (window.isWalkBusy() && !wait.hasExpired(60000)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    const QString dirWord = spec.dy < 0 ? QStringLiteral("上")
                            : spec.dy > 0 ? QStringLiteral("下")
                            : spec.dx < 0 ? QStringLiteral("左")
                                          : QStringLiteral("右");
    const int endX = window.x();
    const int endY = window.y();
    emitReport(QStringLiteral("walk-tool 请求 %1（方向 %2，%3 px，%4）；起点 (%5,%6)，终点 (%7,%8)，位移 (%9,%10) px，用时 %11 ms")
                   .arg(specText, dirWord)
                   .arg(spec.distancePx)
                   .arg(spec.run && spec.dy == 0 ? QStringLiteral("跑") : QStringLiteral("走"))
                   .arg(startX).arg(startY).arg(endX).arg(endY)
                   .arg(endX - startX).arg(endY - startY)
                   .arg(wait.elapsed()),
               outPath);
    return wait.hasExpired(60000) ? 5 : 0;
}

} // namespace cli
