#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QRandomGenerator>
#include <QDebug>
#include <QDir>
#include <QLockFile>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QPixmap>
#include <QScreen>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QtGlobal>

#include <algorithm>

#include "ActionLibrary.h"
#include "CliProbes.h"
#include "AppConfig.h"
#include "behaviour/ActionSemantics.h"
#include "behaviour/ActionTool.h"
#include "behaviour/Affinity.h"
#include "behaviour/IdleSchedule.h"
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
    parser.setApplicationDescription(QStringLiteral("ai-girls —— 桌面宠物"));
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
    const QCommandLineOption hourOption(QStringLiteral("hour"),
                                        QStringLiteral("--schedule-trace 用的钟点 0-23（默认 -1 = 当前钟点；深夜钟点用于复现安静倾斜）。"),
                                        QStringLiteral("n"), QStringLiteral("-1"));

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
    const QCommandLineOption windowMinSizeOption(QStringLiteral("window-minsize"),
                                                 QStringLiteral("打印主窗口与各页面的最小尺寸约束后退出（诊断窗口高度被锁问题；纯文本通道，不写任何偏好设置）。"));
    const QCommandLineOption sleepOption(QStringLiteral("sleep"),
                                         QStringLiteral("启动即哄睡（真实窗口自检：睡着=完全安静，点她一下叫醒；日志打「哄睡/醒来」）。"));
    const QCommandLineOption farewellOption(QStringLiteral("farewell"),
                                            QStringLiteral("启动 1.5 s 后走告别退出（真实窗口自检：挥手循环上台、渐隐、约 2.8 s 内退出；日志打「告别」）。"));

    parser.addOptions({packOption, actionOption, scaleOption, decodeOption, resOption, listOption, dumpOption, outOption,
                       menuShotOption, menuTreeOption, menuRowsOption, verifyOption, gaitOption, trayIconOption,
                       headMenuOption, chatBubbleOption, walkToolOption, windowMinSizeOption,
                        traceOption, affinityOption, seedOption, hourOption, sleepOption, farewellOption});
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

    if (parser.isSet(verifyOption)) {
        return cli::runVerifyAssets(library, parser.value(outOption));
    }

    if (parser.isSet(gaitOption)) {
        return cli::runGaitMetrics(library, parser.value(scaleOption).toDouble(),
                                   parser.value(decodeOption).toDouble(), parser.value(outOption));
    }

    if (parser.isSet(traceOption)) {
        return cli::runScheduleTrace(library, parser.value(actionOption), parser.value(traceOption).toInt(),
                                     parser.value(affinityOption).toInt(),
                                     quint32(parser.value(seedOption).toULongLong()),
                                     parser.value(hourOption).toInt(), parser.value(outOption));
    }

    if (parser.isSet(listOption)) {
        return cli::runListActions(library, parser.value(outOption));
    }

    // The pet opens on the shipped resting action (kDefaultAction = idle-breathing).
    // 2026-12-12 user decision: standby shows standby-kind sheets only, so the season
    // table no longer claims the base -- season-* actions stay reachable through the
    // actions page, the tray menu and the display tool, but never own the resting
    // spot. An explicit --action still wins.
    QString requestedAction = parser.value(actionOption);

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
        return cli::runDumpFrame(sheet, dumpFrame, parser.value(outOption));
    }

    if (parser.isSet(trayIconOption)) {
        return cli::runTrayIcon(sheet, parser.value(trayIconOption), parser.value(outOption));
    }

    // A second instance would stack its sprite exactly on the first and both
    // would write the same settings, so refuse. --menu-shot stays exempt: it is a
    // self-check that must remain runnable while the pet is on screen. The lock
    // name follows the repository id: what the guard needs is that every build
    // asks for the same name, not that the name survives a rename.
    QLockFile instanceLock(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("ai-girls.lock")));
    if (!parser.isSet(menuShotOption) && !parser.isSet(menuTreeOption) && !parser.isSet(headMenuOption) &&
        !parser.isSet(windowMinSizeOption) && !instanceLock.tryLock(0)) {
        qWarning().noquote() << QStringLiteral("已有一个 ai-girls 在运行，本次启动取消。");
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

    // --sleep (2026-12-18): the real-window self-check entry for the rest
    // layer -- she starts asleep (total quiet, logs 哄睡) and a synthetic tap
    // wakes her. The capture probes below return on their own; this only
    // matters for a live exec() run.
    if (parser.isSet(sleepOption)) {
        window.setAsleep(true);
    }

    // --farewell (2026-12-18): the real-window self-check entry for the goodbye
    // -- every quit path lands in Pet::requestQuit(), so one call exercises
    // the wave, the fade and the bounded quit; the process must be gone about
    // 2.8 s after launch (1.5 s + kQuitMs), never hanging on the animation.
    if (parser.isSet(farewellOption)) {
        QTimer::singleShot(1500, &window, [&window] { window.requestQuit(); });
    }

    if (parser.isSet(menuShotOption)) {
        return cli::runMenuShot(window, parser.value(menuShotOption), parser.value(outOption));
    }

    if (parser.isSet(menuTreeOption)) {
        return cli::runMenuTree(window, parser.value(outOption));
    }

    if (parser.isSet(headMenuOption)) {
        return cli::runHeadMenu(window, parser.value(headMenuOption), parser.value(outOption));
    }

    if (parser.isSet(chatBubbleOption)) {
        return cli::runChatBubble(window, parser.value(chatBubbleOption), parser.value(outOption));
    }

    if (parser.isSet(windowMinSizeOption)) {
        return cli::runWindowMinSize(window, parser.value(outOption));
    }

    if (parser.isSet(walkToolOption)) {
        return cli::runWalkTool(window, parser.value(walkToolOption), parser.value(outOption));
    }

    return app.exec();
}
