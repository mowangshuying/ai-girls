#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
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
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QtGlobal>

#include <algorithm>

#include "ActionLibrary.h"
#include "Behavior.h"
#include "FluStyleSheetUtils.h"
#include "Pet.h"
#include "SpriteSheet.h"

namespace {

// The first pet: crab walk, driven entirely by its manifest entry.
const char kDefaultAction[] = "move-crab-walk";

// Search order: explicit option, AGG_RES_DIR, res/ next to the executable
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
    const QString fromEnv = qEnvironmentVariable("AGG_RES_DIR");
    if (hasPets(fromEnv)) {
        return QDir(fromEnv).absolutePath();
    }
    const QString besideExe = QCoreApplication::applicationDirPath() + QStringLiteral("/res");
    if (hasPets(besideExe)) {
        return besideExe;
    }
#ifdef AGG_RESOURCE_DIR
    return QString::fromUtf8(AGG_RESOURCE_DIR);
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
    app.setApplicationName(QStringLiteral("AI Girls Garden"));
    // AGG_APP_VERSION comes from CMake's PROJECT_VERSION and feeds the same
    // value into the PE version resource (winres/versioninfo.rc.in), so the
    // file properties dialog and --version can never disagree.
#ifdef AGG_APP_VERSION
    app.setApplicationVersion(QStringLiteral(AGG_APP_VERSION));
#else
    app.setApplicationVersion(QStringLiteral("0.1.0"));
#endif
    app.setOrganizationName(QStringLiteral("ai-girls-garden"));
    // The designed mark for every window that does not override it. Note the
    // tray icon deliberately stays the character itself (recovery affordance),
    // this only drives title bars and taskbar buttons.
    app.setWindowIcon(QIcon(QStringLiteral(":/app/app-icon.png")));
    // Closing the AiGirlsGarden window must never quit the app, and the pet
    // itself is a Qt::Tool window that the last-window check does not count.
    // Quitting is therefore explicit: Esc (Pet::closeEvent), the tray menu and
    // the head menu's 退出 button all call qApp->quit().
    app.setQuitOnLastWindowClosed(false);

    // Must run before the first FluentUI control exists.
    prepareFluentUiResources();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("AI 娘花园 —— 桌面宠物"));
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
                                        QStringLiteral("逐个解码动作表并打印步态实测（步幅预算/剪影宽度变化/活动区间）后退出。"));

    const QCommandLineOption trayIconOption(QStringLiteral("tray-icon"),
                                           QStringLiteral("只导出系统托盘图标为图片后退出（校验角色占比，不依赖 shell 托盘显示）。"),
                                           QStringLiteral("png"));
    const QCommandLineOption headMenuOption(QStringLiteral("head-menu"),
                                            QStringLiteral("只把头顶快捷按钮渲染成图片后退出（校验三圆钮与字形）。"),
                                            QStringLiteral("png"));

    parser.addOptions({packOption, actionOption, scaleOption, decodeOption, resOption, listOption, dumpOption, outOption,
                       menuShotOption, menuTreeOption, menuRowsOption, verifyOption, gaitOption, trayIconOption,
                       headMenuOption});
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
        emitReport(QStringLiteral("校验完成：%1 个动作，缺失 %2，哈希不符 %3")
                       .arg(library.actions().size())
                       .arg(missing)
                       .arg(mismatch),
                   parser.value(outOption));
        return (missing || mismatch) ? 6 : 0;
    }

    // Gait metrics. The walk gate has to be calibrated against the code path that will
    // actually run, not against an offline probe: sampling density changes the stride
    // budget outright (the same sheet measured 67.3 px at a 2-frame step and 38.8 px at a
    // 6-frame step), so a threshold copied from an offline table would be wrong. The
    // in-place idle bit rides along as the negative control -- without it there is nothing
    // to compare a candidate against, and a near-tied table is not evidence.
    if (parser.isSet(gaitOption)) {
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
            const QPair<int, int> window = sheet.motionWindow();
            emitReport(QStringLiteral("%1\t支撑期后移比 %2\t活动 %3-%4 / %5 帧")
                           .arg(action.file)
                           .arg(sheet.stanceTravelRatio(), 0, 'f', 4)
                           .arg(window.first)
                           .arg(window.second)
                           .arg(sheet.frameCount()),
                       parser.value(outOption));
            // The line above only answers the GATE. It sums the stances that are monotonic
            // in the travel direction, so an oscillating foot contributes almost nothing.
            // onTick() does not use that number: it follows stanceShift() verbatim, forward
            // frames included. So the gate score is not the distance the window travels.
            // rawSum is that distance -- the net displacement of one cycle in decoded
            // pixels -- and the per-stance runs show whether the foot slides or rocks.
            const QVector<qreal>& shift = sheet.stanceShift();
            qreal rawSum = 0.0;
            int nonZero = 0;
            QStringList runText;
            int runStart = -1;
            qreal runSum = 0.0;
            for (int i = 0; i < shift.size(); ++i) {
                rawSum += shift[i];
                if (shift[i] != 0.0) {
                    ++nonZero;
                    if (runStart < 0) {
                        runStart = i;
                        runSum = 0.0;
                    }
                    runSum += shift[i];
                } else if (runStart >= 0) {
                    runText << QStringLiteral("%1-%2:%3")
                                   .arg(runStart)
                                   .arg(i - 1)
                                   .arg(runSum, 0, 'f', 2);
                    runStart = -1;
                }
            }
            if (runStart >= 0) {
                runText << QStringLiteral("%1-%2:%3")
                               .arg(runStart)
                               .arg(shift.size() - 1)
                               .arg(runSum, 0, 'f', 2);
            }
            emitReport(QStringLiteral("%1\t逐帧净位移 %2 解码px\t重复迈步 %3 段\t非零帧 %4\t支撑段 %5")
                           .arg(action.file)
                           .arg(rawSum, 0, 'f', 2)
                           .arg(sheet.stanceStepCount())
                           .arg(nonZero)
                           .arg(runText.isEmpty() ? QStringLiteral("(none)") : runText.join(QLatin1Char(' '))),
                       parser.value(outOption));
        }
        return 0;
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
        QString outPath = parser.value(outOption);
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
        emitReport(QStringLiteral("已导出 %1：%2 %3x%4，源矩形 %5")
                       .arg(QString::number(index), outPath)
                       .arg(image.width())
                       .arg(image.height())
                       .arg(QStringLiteral("%1,%2 %3x%4")
                                .arg(sheet.frameRect(index).x())
                                .arg(sheet.frameRect(index).y())
                                .arg(sheet.frameRect(index).width())
                                .arg(sheet.frameRect(index).height())),
                   parser.value(outOption));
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
    // self-check that must remain runnable while the pet is on screen.
    QLockFile instanceLock(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("ai-girls-garden.lock")));
    if (!parser.isSet(menuShotOption) && !parser.isSet(menuTreeOption) && !parser.isSet(headMenuOption) &&
        !instanceLock.tryLock(0)) {
        qWarning().noquote() << QStringLiteral("已有一个 AI 娘花园在运行，本次启动取消。");
        return 4;
    }

    // An explicit --scale always wins; otherwise the size the user last settled on
    // is restored. The read happens here because the scale is a constructor
    // argument, before any window exists to ask.
    qreal displayScale = parser.value(scaleOption).toDouble();
    if (!parser.isSet(scaleOption)) {
        QSettings settings;
        displayScale = settings.value(QLatin1String(petsettings::kDisplayScale), displayScale).toReal();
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

    return app.exec();
}
