#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QRandomGenerator>
#include <QDate>
#include <QDebug>
#include <QDir>
#include <QLockFile>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QPixmap>
#include <QScreen>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QtGlobal>

#include <algorithm>

#include "ActionLibrary.h"
#include "AppConfig.h"
#include "behaviour/ActionSemantics.h"
#include "behaviour/ActionTool.h"
#include "behaviour/Affinity.h"
#include "behaviour/IdleSchedule.h"
#include "Behavior.h"
#include "FluStyleSheetUtils.h"
#include "Pet.h"
#include "SpriteSheet.h"

namespace {

// The shipped resting action. The design doc's idle table recommends idle-breathing as the
// default base because it is quieter than a movement sheet; the walking gaits are not the
// base any more, so a trip always arrives as an override and hands the stage back after it.
// --action overrides this, and restoreState() deliberately does not persist the base, so the
// constant also decides the base for users who already ran the app.
const char kDefaultAction[] = "idle-breathing";

// Search order: explicit option, AIG_RES_DIR, res/ next to the executable
// (deployed layout), then the in-repo path baked in at configure time.
QString resolveResourceDir(const QString& overrideDir)
{
    auto hasPets = [](const QString& dir) {
        return !dir.isEmpty() && QFileInfo::exists(QDir(dir).filePath(QStringLiteral("pets")));
    };

    if (hasPets(overrideDir)) {
        return QDir(overrideDir).absolutePath();
    }
    // Qt 6 returns a QString from this overload, so pass a plain char* literal.
    const QString fromEnv = qEnvironmentVariable("AIG_RES_DIR");
    if (hasPets(fromEnv)) {
        return QDir(fromEnv).absolutePath();
    }
    const QString besideExe = QCoreApplication::applicationDirPath() + QStringLiteral("/res");
    if (hasPets(besideExe)) {
        return besideExe;
    }
#ifdef AIG_RESOURCE_DIR
    return QString::fromUtf8(AIG_RESOURCE_DIR);
#else
    return QStringLiteral("res");
#endif
}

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

// FluentUI keeps the icon font and every .qss file in resources compiled into
// its STATIC libraries, so the linker may drop their initializers. Registering
// them here is what makes ":/res/Segoe_Fluent_Icons.ttf" (which FluIconUtils
// reads without any null check) and the menu stylesheet resolvable.
//
// This function must stay at global scope: Q_INIT_RESOURCE declares
// "extern int qInitResources_<name>()" in the enclosing namespace, so inside an
// anonymous namespace it would declare a different, never-defined symbol and the
// link would fail with LNK2019.
void prepareFluentUiResources()
{
    Q_INIT_RESOURCE(UtilsFonts);
    Q_INIT_RESOURCE(ControlsQss);
    Q_INIT_RESOURCE(ControlsRes);

    // Which prefix the .qss files live under depends on how FluentUI packs them,
    // and Qt 6 resource paths are case sensitive:
    //   Qt >= 6.2  -> qt_add_resources(PREFIX "/" BASE "..") keeps the on-disk
    //                 directory name, so the aliases are "stylesheet/<theme>/...".
    //   Qt <  6.2  -> ControlsQss.qrc is compiled by AUTORCC and its aliases are
    //                 "StyleSheet/<theme>/...".
    // Hardcoding either one breaks the other, so probe for a file the app really
    // needs and use whichever prefix exists. When USE_QRC is off neither exists
    // and the upstream filesystem default is left untouched.
    const QStringList candidates{QStringLiteral(":/stylesheet/"), QStringLiteral(":/StyleSheet/")};
    const QString marker = QStringLiteral("light/FluPMenu.qss");
    for (const QString& dir : candidates) {
        if (QFile::exists(dir + marker)) {
            FluStyleSheetUtils::getUtils()->setStyleSheetDir(dir);
            return;
        }
    }
    qWarning().noquote() << QStringLiteral("未找到 FluentUI 样式表资源前缀，菜单将没有样式。");
}

// --schedule-trace: the idle scheduler run offline for N beats, so §10.6's "no four
// self-initiated acts in a row" is a command-line check rather than something to watch the
// desktop for. No window is created. The pool is built from the manifest with the same
// three groups Pet::scheduleIdleBeat() uses, every seventh beat is busy so the parking slot
// is exercised, and the random stream is seeded, so a run is reproducible. This checks the
// scheduler and the pool -- NOT the window stack, which stays on the real-window channel.
int runScheduleTrace(ActionLibrary& library, const QString& baseAction, int beats, int affinityArg,
                     quint32 seed, const QString& outPath)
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
        if (idle_schedule::isWarmSheet(file)) {
            pool.warm.append(file);
        } else if (idle_schedule::isAloofSheet(file)) {
            pool.aloof.append(file);
        } else if (file.startsWith(QLatin1String("idle-")) && file != baseFile) {
            pool.neutral.append(file);
        }
    }

    affinity::State relationship;
    relationship.score = affinityArg >= 0 ? affinity::clampScore(affinityArg)
                                          : appConfig::affinity(affinity::kInitial);
    emitReport(QStringLiteral("调度回放：%1 拍，种子 %2，好感度 %3；池 待机 %4 / 亲和 %5 / 傲娇 %6")
                   .arg(beats)
                   .arg(seed)
                   .arg(relationship.score)
                   .arg(pool.neutral.size())
                   .arg(pool.warm.size())
                   .arg(pool.aloof.size()),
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
        const std::vector<idle_schedule::Candidate> candidates =
            idle_schedule::buildCandidates(pool, affinity::orchestratorScore(relationship));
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


int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("ai-girls"));
    // AIG_APP_VERSION comes from CMake's PROJECT_VERSION and feeds the same
    // value into the PE version resource (res/versioninfo.rc.in), so the
    // file properties dialog and --version can never disagree.
#ifdef AIG_APP_VERSION
    app.setApplicationVersion(QStringLiteral(AIG_APP_VERSION));
#else
    app.setApplicationVersion(QStringLiteral("0.1.0"));
#endif
    // Aligned with the repository id on 2026-12-08. These two strings used to be
    // the QSettings key path, which is why they were left untouched by the earlier
    // renames; persistence now lives in config/config.json beside the executable
    // (see AppConfig.h), so nothing stored depends on them and the registry keys
    // written by older builds are simply never read again.
    app.setOrganizationName(QStringLiteral("ai-girls"));
    // The designed mark for every window that does not override it. Note the
    // tray icon deliberately stays the character itself (recovery affordance),
    // this only drives title bars and taskbar buttons.
    app.setWindowIcon(QIcon(QStringLiteral(":/app/app-icon.png")));
    // Closing the AiGirls window must never quit the app, and the pet
    // itself is a Qt::Tool window that the last-window check does not count.
    // Quitting is therefore explicit: Esc (Pet::closeEvent), the tray menu and
    // the head menu's 退出 button all call qApp->quit().
    app.setQuitOnLastWindowClosed(false);

    // Must run before the first FluentUI control exists: it binds the config store
    // (config/config.json beside the executable) and the stylesheet resource prefix.
    appConfig::init();
    prepareFluentUiResources();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("ai娘 —— 桌面宠物"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption packOption(QStringLiteral("pack"), QStringLiteral("动作包 id（默认 qwen）。"),
                                        QStringLiteral("pack"), QStringLiteral("qwen"));
    const QCommandLineOption actionOption(QStringLiteral("action"),
                                          QStringLiteral("动作 slug、文件名或中文动作 id（默认 %1）。").arg(kDefaultAction),
                                          QStringLiteral("action"), QString::fromLatin1(kDefaultAction));
    const QCommandLineOption scaleOption(QStringLiteral("scale"), QStringLiteral("显示缩放，相对 640x360 单帧（默认 0.32）。"),
                                         QStringLiteral("scale"), QStringLiteral("0.32"));
    const QCommandLineOption decodeOption(QStringLiteral("decode-scale"),
                                          QStringLiteral("解码缩放，用于控制内存占用（默认 0.5）。"),
                                          QStringLiteral("decode"), QStringLiteral("0.5"));
    const QCommandLineOption resOption(QStringLiteral("res-dir"), QStringLiteral("覆盖资源根目录（默认自动查找 res/）。"),
                                       QStringLiteral("dir"));
    const QCommandLineOption listOption(QStringLiteral("list-actions"), QStringLiteral("列出该动作包里可用的动作后退出。"));
    const QCommandLineOption dumpOption(QStringLiteral("dump-frame"), QStringLiteral("只导出第 N 帧为图片后退出（用于校验裁帧）。"),
                                        QStringLiteral("n"), QStringLiteral("-1"));
    const QCommandLineOption outOption(QStringLiteral("out"), QStringLiteral("导出文件路径（默认 frame-<n>.png）。"),
                                       QStringLiteral("path"));
    const QCommandLineOption menuShotOption(QStringLiteral("menu-shot"),
                                            QStringLiteral("只把右键菜单渲染成图片后退出（用于校验 FluentUI 样式）。"),
                                            QStringLiteral("png"));
    const QCommandLineOption menuTreeOption(QStringLiteral("menu-tree"),
                                            QStringLiteral("只打印右键菜单的分页结构后退出（校验小屏拆分，offscreen 可用）。"));
    const QCommandLineOption menuRowsOption(QStringLiteral("menu-max-rows"),
                                            QStringLiteral("覆盖菜单每屏行数预算（0=按屏幕高度自动）。"),
                                            QStringLiteral("n"), QStringLiteral("0"));
    const QCommandLineOption verifyOption(QStringLiteral("verify-assets"),
                                          QStringLiteral("逐个校验动作包精灵图的存在与 sha256 后退出（只读，全量哈希约数秒）。"));
    const QCommandLineOption gaitOption(QStringLiteral("gait-metrics"),
                                        QStringLiteral("逐个解码移动类动作表，打印实测身体跨度/净漂移并与语义位移表对照后退出（人工核对，不是门禁）。"));

    const QCommandLineOption traceOption(QStringLiteral("schedule-trace"),
                                           QStringLiteral("离线跑 n 拍自主行为调度（加权抽签 / 置信度 / 连续拍数上限 / 忙碌挂起）后退出。"
                                                       "每第 7 拍记为忙碌；出现连续 4 拍自主表演则以退出码 7 结束。不创建窗口。"),
                                           QStringLiteral("n"));
    const QCommandLineOption affinityOption(QStringLiteral("affinity"),
                                           QStringLiteral("--schedule-trace 用的长期好感度 0-100（默认 -1 = 读 config.json，缺省 50）。"),
                                           QStringLiteral("n"), QStringLiteral("-1"));
    const QCommandLineOption seedOption(QStringLiteral("seed"),
                                        QStringLiteral("--schedule-trace 用的随机种子（默认 20261210，结果可复现）。"),
                                        QStringLiteral("n"), QStringLiteral("20261210"));

    const QCommandLineOption trayIconOption(QStringLiteral("tray-icon"),
                                           QStringLiteral("只导出系统托盘图标为图片后退出（校验角色占比，不依赖 shell 托盘显示）。"),
                                           QStringLiteral("png"));
    const QCommandLineOption headMenuOption(QStringLiteral("head-menu"),
                                            QStringLiteral("只把头顶快捷按钮渲染成图片后退出（校验三圆钮与字形）。"),
                                            QStringLiteral("png"));
    const QCommandLineOption chatBubbleOption(QStringLiteral("chat-bubble"),
                                             QStringLiteral("只把头顶对话气泡渲染成图片后退出（校验气泡外形与指针；文字用内置样例，不发请求）。"),
                                             QStringLiteral("png"));
    const QCommandLineOption walkToolOption(QStringLiteral("walk-tool"),
                                            QStringLiteral("走动自检：真实窗口里按 walk 工具的调用语义走一段后退出，值为调用参数原文"
                                                          "（语法 方向,像素[,步态]，方向 左/右/上/下，如 右,150 或 左,300,跑 或 上,120）"
                                                          "——与模型回复同一解析器、同一分发槽。--out 报告起点/终点/位移，"
                                                          "实走与余差见日志「行走结束」。"),
                                            QStringLiteral("spec"));

    parser.addOptions({packOption, actionOption, scaleOption, decodeOption, resOption, listOption, dumpOption, outOption,
                       menuShotOption, menuTreeOption, menuRowsOption, verifyOption, gaitOption, trayIconOption,
                       headMenuOption, chatBubbleOption, walkToolOption,
                        traceOption, affinityOption, seedOption});
    parser.process(app);

    const QString resourceDir = resolveResourceDir(parser.value(resOption));
    const QString pack = parser.value(packOption);

    ActionLibrary library;
    QString error;
    if (!library.load(resourceDir, pack, &error)) {
        qWarning().noquote() << error;
        return 1;
    }

    // Startup existence check: a half-deployed pack (webp files lost between
    // checkout and res/) must be loud here, not only when somebody clicks the
    // dead action and the decode fails 1.6 s later.
    if (!library.missingFiles().isEmpty()) {
        qWarning().noquote() << QStringLiteral("动作包 %1 缺失 %2 个精灵图文件：%3")
                                    .arg(pack)
                                    .arg(library.missingFiles().size())
                                    .arg(library.missingFiles().join(QStringLiteral(", ")));
    }

    // Verification mode: full read-only pass -- every file present, every byte
    // matching the manifest sha256. Hashing 209 MB takes a few seconds, so this
    // is opt-in rather than startup work; exit code 6 on any problem.
    if (parser.isSet(verifyOption)) {
        int missing = 0;
        int mismatch = 0;
        for (const PetAction& action : library.actions()) {
            if (!QFileInfo::exists(action.sheetPath)) {
                ++missing;
                emitReport(QStringLiteral("缺失\t%1\t%2").arg(action.file, action.sheetPath), parser.value(outOption));
                continue;
            }
            if (action.sha256.isEmpty()) {
                emitReport(QStringLiteral("未声明哈希\t%1").arg(action.file), parser.value(outOption));
                continue;
            }
            const QString actual = ActionLibrary::fileSha256(action.sheetPath);
            if (actual != action.sha256) {
                ++mismatch;
                emitReport(QStringLiteral("哈希不符\t%1\t期望 %2\t实际 %3").arg(action.file, action.sha256, actual),
                           parser.value(outOption));
            }
        }
        // Manifest <-> semantics coverage. docs/ai娘设计.md §12.3 forbids file I/O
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
                           parser.value(outOption));
            }
        }
        for (const PetAction& action : library.actions()) {
            if (semantics::findByFile(action.file) == nullptr) {
                ++manifestOnly;
                emitReport(QStringLiteral("清单有但语义表没有\t%1").arg(action.file), parser.value(outOption));
            }
        }
        emitReport(QStringLiteral("校验完成：%1 个动作，缺失 %2，哈希不符 %3，语义表独有 %4，清单未覆盖 %5")
                       .arg(library.actions().size())
                       .arg(missing)
                       .arg(mismatch)
                       .arg(tableOnly)
                       .arg(manifestOnly),
                   parser.value(outOption));
        return (missing || mismatch || tableOnly || manifestOnly) ? 6 : 0;
    }

    // Gait cross-check. The walk no longer derives anything from the pixels: who may
    // translate, which way they face and how fast they go are the semantic table's rows in
    // Pet.cpp, and the window moves by table speed x real elapsed time. What this channel
    // prints is therefore the artwork side of that decision -- the measured body span and
    // the net drift of one cycle, against the annotation the table gives -- so a human can
    // confirm the labels before blaming the code. The shipped sheets all turn out to be
    // centred loops with near-zero net drift, which is exactly why the old pixel-derived
    // walk read as "walking on the spot". The in-place idle bit rides along as the
    // negative control: without it a near-tied table is not evidence.
    if (parser.isSet(gaitOption)) {
        const qreal displayScale = parser.value(scaleOption).toDouble();
        emitReport(QStringLiteral("素材位移核对 + 语义表对照（跨度/净漂移单位：单帧原生像素，alpha≥8，逐 2 像素采样；显示缩放 %1）")
                       .arg(displayScale, 0, 'f', 2),
                   parser.value(outOption));
        for (const PetAction& action : library.actions()) {
            if (!action.file.startsWith(QStringLiteral("move-"))
                && !action.file.startsWith(QStringLiteral("idle-breathing"))) {
                continue;
            }
            SpriteSheet sheet;
            QString sheetError;
            if (!sheet.load(action, parser.value(decodeOption).toDouble(), &sheetError)) {
                emitReport(QStringLiteral("%1\t解码失败 %2").arg(action.file, sheetError),
                           parser.value(outOption));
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
                       parser.value(outOption));
        }
        // The table itself, so an annotation for a file that is not decoded here (a work-*
        // sheet) is still visible and diffable.
        int rows = 0;
        const WalkProfile* table = Pet::walkProfileTable(&rows);
        emitReport(QStringLiteral("语义表共 %1 行（人工核对，唯一真值来源；刻意不写进 manifest.json，那个文件每次抓取都会被整体重写）")
                       .arg(rows),
                   parser.value(outOption));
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
                       parser.value(outOption));
        }
        return 0;
    }

    if (parser.isSet(traceOption)) {
        return runScheduleTrace(library, parser.value(actionOption), parser.value(traceOption).toInt(),
                                parser.value(affinityOption).toInt(),
                                quint32(parser.value(seedOption).toULongLong()), parser.value(outOption));
    }

    if (parser.isSet(listOption)) {
        for (const PetAction& action : library.actions()) {
            emitReport(QStringLiteral("%1\t%2\t%3\t%4帧 %5x%6 %7fps")
                           .arg(action.file, action.id, action.category)
                           .arg(action.frames)
                           .arg(action.columns)
                           .arg(action.rows)
                           .arg(action.fps),
                       parser.value(outOption));
        }
        return 0;
    }

    // Without an explicit --action the pet opens on whatever the season table owns
    // today, so the 时节 entries are reachable without the user hunting for them.
    // An explicit choice always wins: the user asked for a specific action.
    QString requestedAction = parser.value(actionOption);
    // --dump-frame is a deterministic self-check (AGENTS.md: verify the 8x15 crop
    // math), so it must keep resolving the documented default action instead of
    // whatever the season table happens to own today.
    if (!parser.isSet(actionOption) && !parser.isSet(dumpOption)) {
        const SeasonalPick seasonal = seasonalPickForDate(QDate::currentDate());
        if (seasonal.isValid() && library.find(seasonal.slug)) {
            qInfo().noquote() << QStringLiteral("时节动作：%1（%2）").arg(seasonal.slug, seasonal.festival);
            requestedAction = seasonal.slug;
        }
    }

    const PetAction* action = library.find(requestedAction);
    if (!action) {
        qWarning().noquote() << QStringLiteral("动作包 %1 中找不到动作：%2").arg(pack, requestedAction);
        return 2;
    }

    SpriteSheet sheet;
    if (!sheet.load(*action, parser.value(decodeOption).toDouble(), &error)) {
        qWarning().noquote() << error;
        return 3;
    }

    const int dumpFrame = parser.value(dumpOption).toInt();
    if (dumpFrame >= 0) {
        const int index = std::clamp(dumpFrame, 0, sheet.frameCount() - 1);
        // The image and the report must not share a path: emitReport() opens Append,
        // and a line of text written after a PNG's IEND chunk is precisely what the
        // pixel tools --dump-frame exists to feed cannot tolerate. When --out named
        // the image (the documented form, and what scripts/make_icon.ps1 passes), the
        // report goes beside it instead of inside it.
        const QString imagePath = parser.value(outOption);
        QString outPath = imagePath;
        if (outPath.isEmpty()) {
            outPath = QStringLiteral("frame-%1.png").arg(index);
        }
        // Rendering at the decoded frame size makes the crop math verifiable:
        // the exported image is exactly the source rect of that frame.
        const QImage image = sheet.frameImage(index, sheet.frameSize());
        if (image.isNull() || !image.save(outPath)) {
            qWarning().noquote() << QStringLiteral("导出帧图片失败：%1").arg(outPath);
            return 4;
        }
        const QString reportPath = imagePath == outPath
            ? outPath + QStringLiteral(".txt") : imagePath;
        emitReport(QStringLiteral("已导出 %1：%2 %3x%4，源矩形 %5")
                       .arg(QString::number(index), outPath)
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

    // Verification mode: export the tray icon exactly as QSystemTrayIcon receives
    // it, so the character's share of the canvas is measurable without the shell —
    // Win11 hides tray icons in an overflow flyout (see AGENTS.md).
    if (parser.isSet(trayIconOption)) {
        const QIcon icon = Pet::trayIconFor(sheet);
        const QPixmap pixmap = icon.pixmap(QSize(128, 128));
        QString outPath = parser.value(trayIconOption);
        if (outPath.isEmpty()) {
            outPath = QStringLiteral("tray-icon.png");
        }
        if (pixmap.isNull() || !pixmap.save(outPath)) {
            qWarning().noquote() << QStringLiteral("导出托盘图标失败：%1").arg(outPath);
            return 4;
        }
        emitReport(QStringLiteral("已导出托盘图标：%1（%2x%3）").arg(outPath).arg(pixmap.width()).arg(pixmap.height()),
                   parser.value(outOption));
        return 0;
    }

    // A second instance would stack its sprite exactly on the first and both
    // would write the same settings, so refuse. --menu-shot stays exempt: it is a
    // self-check that must remain runnable while the pet is on screen. The lock
    // name follows the repository id: what the guard needs is that every build
    // asks for the same name, not that the name survives a rename.
    QLockFile instanceLock(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("ai-girls.lock")));
    if (!parser.isSet(menuShotOption) && !parser.isSet(menuTreeOption) && !parser.isSet(headMenuOption) &&
        !instanceLock.tryLock(0)) {
        qWarning().noquote() << QStringLiteral("已有一个 ai娘在运行，本次启动取消。");
        return 4;
    }

    // An explicit --scale always wins; otherwise the size the user last settled on
    // is restored. The read happens here because the scale is a constructor
    // argument, before any window exists to ask.
    qreal displayScale = parser.value(scaleOption).toDouble();
    if (!parser.isSet(scaleOption)) {
        displayScale = appConfig::displayScale(displayScale);
    }

    Pet window(sheet, &library, displayScale, parser.value(decodeOption).toDouble(),
                     parser.value(menuRowsOption).toInt());
    window.restoreState();
    window.show();

    // Verification mode: render the FluentUI context menu to a PNG so its QSS,
    // glyphs and check state can be checked without a screen capture.
    if (parser.isSet(menuShotOption)) {
        const QString shotPath = parser.value(menuShotOption);
        if (!window.captureMenuTo(shotPath)) {
            return 5;
        }
        emitReport(QStringLiteral("已导出右键菜单：%1").arg(shotPath), parser.value(outOption));
        return 0;
    }

    // Verification mode: print the menu's pagination outline. Text only, so it
    // works under offscreen (unlike --menu-shot), and --menu-max-rows can force
    // the split paths on a display that would never need them.
    if (parser.isSet(menuTreeOption)) {
        emitReport(window.menuTreeText(), parser.value(outOption));
        return 0;
    }

    // Verification mode: render the head shortcut buttons to a PNG so their
    // geometry and glyphs are checkable without a screen capture.
    if (parser.isSet(headMenuOption)) {
        const QString shotPath = parser.value(headMenuOption);
        if (!window.captureHeadMenuTo(shotPath)) {
            return 5;
        }
        emitReport(QStringLiteral("已导出头顶按钮：%1").arg(shotPath), parser.value(outOption));
        return 0;
    }

    // Verification mode: render the speech bubble's two states to PNGs so the body,
    // the tail and the hugging width are checkable without a model endpoint. Text is
    // canned, so nothing here touches the network (§13).
    if (parser.isSet(chatBubbleOption)) {
        const QString shotPath = parser.value(chatBubbleOption);
        if (!window.captureChatBubbleTo(shotPath)) {
            return 5;
        }
        emitReport(QStringLiteral("已导出对话气泡：%1").arg(shotPath), parser.value(outOption));
        return 0;
    }

    // Walk self-check: the walk tool's own grammar (walkSpec -- the exact parser the
    // model's reply goes through) feeds the exact entry the model path dispatches to,
    // on a real window, and the run reports where the window started and stopped.
    // Displacement accuracy is measured on the window origin -- the sprite sits at a
    // fixed offset inside it, so origin delta equals sprite delta. Unlike the other
    // self-checks this one needs the screen and the work area (clamping is part of
    // what is being verified), so offscreen tells nothing here.
    if (parser.isSet(walkToolOption)) {
        const QString specText = parser.value(walkToolOption);
        action_tool::WalkSpec spec;
        if (!action_tool::walkSpec(specText, &spec)) {
            emitReport(QStringLiteral("walk-tool 参数无法解析：%1（语法 方向,像素[,步态]，如 右,150 或 左,300,跑）")
                           .arg(specText),
                       parser.value(outOption));
            return 2;
        }
        const int startX = window.x();
        const int startY = window.y();
        window.walkToolRequested(spec.dx, spec.dy, spec.distancePx, spec.run);
        if (!window.isWalkBusy()) {
            // The slot logs the specific reason (占用 / 没有空间 / 没有可用的悬浮步态); the
            // report only carries the verdict, so one channel stays factual.
            emitReport(QStringLiteral("walk-tool 未成行：%1（原因见日志）").arg(specText),
                       parser.value(outOption));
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
                   parser.value(outOption));
        return wait.hasExpired(60000) ? 5 : 0;
    }

    return app.exec();
}
