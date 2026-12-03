# AI 娘花园 — Agent 指南

只写"不看就会踩"的东西。全局通用规范见用户级 AGENTS.md，此处不重复。

## 仓库现状

- 应用层：根 `CMakeLists.txt` + `src/`（`main.cpp`、`ActionLibrary`、`SpriteSheet`、`PetWindow`），链接 `Qt6::Widgets` 与 `FluentUI::Controls`、`FluentUI::Utils`（只有右键菜单用 FluentUI 的 `FluRoundMenu`，精灵窗本身仍是原生无边框 `QWidget`）。`i18n/`、`stylesheet/` 仍是空目录（各含一个 `.gitkeep` 占位）。仍然没有测试、没有 lint、没有 CI，别去找测试命令。
- 唯一分支 `main`，已推送到 `origin`（github.com/mowangshuying/ai-girls-garden）并建立跟踪。历史曾为清除 Git LFS 重写过，备份与 bundle 已删除 —— 现在改写历史必须 `push --force`，禁止再做，也不要 `commit --amend` 已推送的提交。
- 提交日志用中文：`type` / `scope` 保持英文（feat/docs/fix/refactor/chore/perf/test），`subject` 与正文写中文。这里刻意覆盖用户级 AGENTS.md 里「subject 也用英文」的要求，别改回去。一次提交只做一件事。
- `README.md` 只写已经落地的事实：不放待办清单，也不放「将来打算怎么做」的规划性内容（构建方式、选型意图之类的 agent 指南写在本文件里）。
- 代码注释与标识符仍用英文；只有提交日志和运行期日志文案（`qDebug` / `qInfo` 等）用中文。

## 应用层目录约定

- `i18n/`：本项目的 Qt Linguist 词条（`.ts` / `.qm`）。新增可见字符串后跑 `lupdate` 提取、`lrelease` 产出 `.qm`；FluentUI 自带的 zh-CN / en-US 翻译在子模块内部，不要复制进来。
- `stylesheet/`：本项目自己的 QSS，命名对齐 `3rdparty/FluentUI/stylesheet/`（按控件类名 `Flu*.qss`）。Light / Dark / Atom One Dark 三套必须同时补齐，只改一套就是缺陷。
- `src/` 已放入真实源码，`.gitkeep` 已删除；`i18n/`、`stylesheet/` 仍只有 `.gitkeep`，放入第一个真实文件后记得删掉它。

## 环境（关键：不在 PATH 上）

- `cmake` / `ninja` / `cl` 在普通 PowerShell 里都找不到。用绝对路径 `C:\Qt\Tools\CMake_64\bin\cmake.exe`（3.30.5）、`C:\Qt\Tools\Ninja\ninja.exe`（1.12.1），或在 VS2022 开发者命令提示符中执行。VS 装在 `C:\Program Files\Microsoft Visual Studio\2022\Community`。
- 配置与编译（已验证可用）：`& $cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.9.0/msvc2022_64`，随后 `& $cmake --build build --config Debug --target aigirls-garden`（`$cmake` 即上面的全路径；接入 FluentUI 后 `--target` 是必须的，见下节）。产物在 `build\bin\Debug\aigirls-garden.exe` —— VS generator 是多配置，即使设了 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 仍会再套一层 `Debug`/`Release`。首次带上 FluentUI 的编译很慢（qscintilla/ADS/189 控件 + `-O0` 的 qrc TU，实测约 10 分钟；`controls.lib` 74 MB，静态链接后的 exe 46 MB），别频繁全量重建。
- **绝对不要同时跑两个 `cmake --build`**，也不要在后台构建还没结束时再发一次：两个 MSBuild 会抢同一个 `.pdb`，报 `error C1041` 并把整轮构建作废（本项目连续两次踩到）。重跑前先确认没有残留进程：`Get-Process cl,MSBuild,VCTabTip -ErrorAction SilentlyContinue`，有就先 `Stop-Process -Force`。
- 运行 exe 前要先把 `C:\Qt\6.9.0\msvc2022_64\bin` 加进 `PATH`（否则缺 DLL 直接起不来，且因为是 WIN32 子系统窗口程序，什么提示都看不到）。发布用 `windeployqt`。
- MSVC 默认按 GBK 读源码，源文件里有中文字面量必须加 `/utf-8`（根 `CMakeLists.txt` 已加），否则中文文案乱码甚至编译失败。
- 本机 Qt 套件：`5.15.2`（仅 msvc2019）、`6.5.1`（msvc2019_64 / mingw_64）、`6.9.0` 与 `6.11.0`（msvc2022_64 / mingw_64 / llvm-mingw_64）。**没有 6.8.1**：README 与 `3rdparty/FluentUI/AGENTS.md` 里的 6.8.1 是过时信息，子模块那个 `6.8.1_msvc2022_64` CMake 预设实际指向 `C:/Qt/6.9.0/msvc2022_64`。
- 目标套件 `C:/Qt/6.9.0/msvc2022_64`：Qt6 Widgets/Svg/Charts/Core5Compat 齐全，`windeployqt` 可用。
- Shell 为 Windows PowerShell 5.1：`&&` 非法，用 `;`。Python 3.14.6（`python` / `py -3`）。

## PowerShell 5.1 与中文编码

- 含中文的文件（`README.md`、`res/pets/qwen/ATTRIBUTION.md`）不要用 PowerShell 管道或 `Set-Content` 往返写入，编码会坏。改法：写临时 Python 脚本，配 `git cat-file blob` / `git hash-object -w --stdin` 做逐字节替换。
- 提交信息含中文时，不要用 PowerShell 管道取 `%B`（会变乱码），`cmd /c "git log --format=%%B"` 则返回空（`%B` 被 cmd 当环境变量吞掉）。改法：写入用 `git commit-tree <tree> -F <UTF-8 无 BOM 文件>`，校验用 `cmd /c "git cat-file commit $c > dump.txt"` 导出后按字节比对（cmd 的重定向是字节安全的）。
- 终端打印 UTF-8 中文是乱码 ≠ 文件坏了，先用 Read 工具确证再动"修编码"的念头。
- 调用构建产物用绝对路径：`& build\bin\Debug\app.exe` 这种相对路径在 PowerShell 里不会执行（也没有任何报错），要么写全路径，要么 `Start-Process -FilePath <全路径> -Wait -PassThru` 拿 `ExitCode`。

## Git LFS 不得回归

- WebP 是普通 Git 对象，`.gitattributes` 内容只有注释加一行 `*.webp binary`。禁止添加 lfs filter、禁止 `git lfs install`、文档/提交信息里不要再出现 LFS。
- 不变量自检用只读命令，别用 `git lfs *` 验证（它会顺带留下 LFS 痕迹，见下条）：
  `git check-attr filter -- res/pets/qwen/idle-breathing.webp` 应为 `filter: unspecified`；
  `git cat-file -s HEAD:res/pets/qwen/idle-breathing.webp` 应约 `2029436`（真实 blob），若是 130 左右说明又退回 LFS 指针。
- `.git\lfs` 目录与 `lfs.repositoryformatversion=0` 会自己长回来：原因是最初 `git lfs install` 装进 `.git\hooks` 的 post-checkout / post-commit / post-merge / pre-push 会在每次提交、检出时调用 `git lfs`。这四个 hook 已被删除（hooks 不参与克隆，只影响本机；`git lfs install` 可随时装回）。若发现它们复活，先删 hook 再清 `.git\lfs` 和那条配置，别只清理表面。
- 106 个文件 / 209.2 MiB 直接进 Git（`gc` 后单包约 205 MB）。别为了"仓库瘦身"再动这些 blob 或重做历史。

## 美术资源

- 唯一事实来源是 `res/pets/qwen/manifest.json`（schema 1）：每动作含 `id`(中文) / `file`(英文 slug) / `category` / `frames=120` / `columns=8` / `rows=15` / `fps=12` / `frameWidth=640` / `frameHeight=360` / `sheetWidth=5120` / `sheetHeight=5400` / `sha256`。帧序：先左到右，再上到下。
- 文件名由 `name-map.json`（中文动作 id → slug）决定；该文件缺失时脚本会退回中文文件名。新增动作先补 `name-map.json`。
- 抽查完整性：`(Get-FileHash res/pets/qwen/idle-breathing.webp).Hash` 应等于 manifest 记录的 `854fd304…91a7`。不要重压缩/转码 WebP，字节与 sha256 必须稳定。
- 性能硬约束：单张精灵图解码后 ≈ 5120×5400 RGBA ≈ 105 MB。播放必须按需裁帧 + 懒加载 + LRU + 解码后立即缩放到显示尺寸。
- 坑：Qt 6.9 的 WebP 插件（`qwebphandler.cpp`）**不支持** `QImageReader::ScaledSize`，缩放是 `qimagereader.cpp` 通用兜底在整张解码完成之后做的 `QImage::scaled()`。所以 `setScaledSize()` 得到的尺寸可靠，但省不掉瞬时峰值（仍会短暂占用约 105 MB）；`src/SpriteSheet.cpp` 用 `decode-scale`（默认 0.5）把常驻内存压到约 26 MB。
- 绘制单帧只允许一次 `QPainter::drawImage(targetRect, sheet, sourceRect)`，不要 `copy()` 出每帧副本、更不要重编码 WebP。

## 抓取脚本

- `python scripts/fetch_pet_anims.py [pack]`（默认 `qwen`），只用标准库，无需 pip。
- 可重复执行：已存在且头部为 `RIFF....WEBP` 的文件跳过并记 `cached`；上游 JSON 缓存在 `.cache/pet-anims.json`（已 gitignore）；6 线程、3 次重试。
- 每次运行都会重写 `res/pets/<pack>/manifest.json` 和 `ATTRIBUTION.md`，提交前必须看 diff。
- 中断会残留 `*.webp.part`（`.gitignore` 没覆盖），提交前删。

## FluentUI 子模块（按只读处理）

- 锁在 `3rdparty/FluentUI` @ `58902dd1`（`1.0.9-26-g58902dd1`），跟踪 master。只在被明确要求时 `git submodule update --remote`，gitlink 变更单独成一次提交。
- 库目标是 **STATIC**：`FluentUI::Controls`、`FluentUI::Utils`。集成用 `add_subdirectory`，并 `set(BUILD_GALLERY OFF)`、`set(BUILD_PYTHON_BINDINGS OFF)`。
- `USE_QRC` 保持 TRUE：生成的 `qrc_*.cpp` 上百 MB 且由 `flu_qrc_lowopt` 以 `-O0` 编译，全量首编很慢 —— 别为一个小改动反复重跑整仓 configure/build。
- 它真正 `find_package` 的只有 Widgets/Svg/Charts/Core5Compat，其 README 列的模块清单偏多，别照抄进我们的 CMake。
- 库内部约定（`Flu*` 命名、`FluWidget`/`FluFrameLessWidget`/`FluWindowKitWidget` 基类、`FluThemeUtils::setTheme()`、`FluStyleSheetUtils::setQssByFileName()`、`setProperty()` + `style()->polish()`、clang-format Google/4 空格/列宽 249）以 `3rdparty/FluentUI/AGENTS.md` 为准，本文件只管本仓库。
- 样式一律 QSS 驱动、禁止硬编码颜色，三套主题（Light / Dark / Atom One Dark）必须同步覆盖。
- 无边框透明悬浮窗直接复用子模块自带的 framelesshelper、qwindowkit，不要再引第三个窗口库。
- **已接入**：根 `CMakeLists.txt` 里 `add_subdirectory(3rdparty/FluentUI EXCLUDE_FROM_ALL)` + `BUILD_GALLERY` / `BUILD_PYTHON_BINDINGS` 置 `OFF`，应用同时链接两个静态目标 `FluentUI::Controls` 与 `FluentUI::Utils`（`Controls` 虽然 PUBLIC 传递了 `Utils`，但我们的 TU 直接调用 `FluStyleSheetUtils` / `FluIconUtils` / `FluThemeUtils`，所以显式写出来，不靠传递依赖）。三个必须知道的坑：
  - 子模块根 CMakeLists 的 `add_subdirectory("examples")` **没有开关**，裸跑整仓构建会把 demo 一起编。构建一定要带 `--target aigirls-garden`。
  - controls/utils 目标**不提供** `target_include_directories(... PUBLIC ...)`，消费方得自己把 `3rdparty/FluentUI/controls` 和 `3rdparty/FluentUI/utils` 加进 include 路径。
  - 它以 PUBLIC 传递 `Qt6::Svg` / `Qt6::Charts` / `Qt6::Core5Compat`，所以我们必须在**顶层同版本**先 `find_package(Qt6 ... COMPONENTS Widgets Svg Charts Core5Compat)`，否则生成阶段报目标不存在（`FluentUI::Core` 之类的别名并不存在，别自己编）。
- 静态库里的 Qt 资源不会自动注册，所以 `src/main.cpp` 在任何 FluentUI 控件构造之前必须 `Q_INIT_RESOURCE(UtilsFonts/ControlsQss/ControlsRes)`；漏了的话控件拿不到 QSS（表现为没样式而不是报错），用字形的 `FluAction` 还会因为字体 id 无效越界。
- **QSS 在资源里是小写 `:/stylesheet/`，不要照 `ControlsQss.qrc` 写成大写 `:/StyleSheet/`。** Qt 6 资源路径区分大小写（`qresource.cpp` 里 `caseSensitive()` 返回 true），而 `3rdparty/FluentUI/controls/CMakeLists.txt` 按 Qt 版本分两条路：`QT_VERSION >= 6.2` 走 `qt_add_resources(... PREFIX "/" BASE ".." FILES ${QSS_FILES})`，别名取磁盘真实目录名，即**小写** `stylesheet/`；只有 `else()`（Qt < 6.2）才 `target_sources(... "ControlsQss.qrc")` 交给 AUTORCC，那时别名才是仓库里那个 `.qrc` 写的大写 `StyleSheet/`。本机 6.9.0 命中前者，`ControlsQss.qrc` 整个文件不参与构建（`build/3rdparty/FluentUI/controls/.qt/rcc/ControlsQss.qrc` 才是实际喂给 rcc 的生成物，`qt_add_resources` 由 `CMakeLists.txt:436` 的 `QSS_FILES` 现写）。按 `.qrc` 写死 `setStyleSheetDir(":/StyleSheet/")` 的后果：菜单每次构造刷三条 `FluStyleSheetUtils::getQssByFileName ... open qss file failed`，且**只有** `FluRoundMenu` / `FluRoundMenuView` / `FluScrollBar` 这三条 —— 因为应用只用右键菜单，别的控件 QSS 压根没人请求。`src/main.cpp` 现在按 `:/stylesheet/` → `:/StyleSheet/` 顺序探测真实存在的目录再设置，Qt 版本高低都不影响取到样式。
- `Q_INIT_RESOURCE(x)` 只能写在**全局作用域**的函数里：它展开成对外层命名空间的 `extern int qInitResources_x();` 声明，函数若放在匿名命名空间里，声明就指向那个内部命名空间下一个不存在的符号，链接期直接 `LNK2019`（本项目踩过）。
- 右键菜单用的是 **`FluRoundMenu`**（`controls/FluRoundMenu.h`），不是 `FluMenu`。两者的差别是被实测逼出来的：`FluMenu` 只是 `QMenu` 加一份 `FluMenu.qss`（浅灰面板、8px 圆角、30px 行高），**没有投影也没有展开动画**，屏幕上看仍像原生 Windows 菜单。`FluRoundMenu` 内容是一棵 `FluRoundMenuView`（`QListWidget`），构造里自带 `FluStyleSheetUtils::drawShadowEffect(view, 30, QPoint(0,8), QColor(0,0,0,30))`，并留出 `(12, 8, 12, 20)` 的布局边距放阴影，展开动画走 `FluMenuAniMgr`（250ms OutCubic + `setMask` 揭示）。
- `FluRoundMenu` 的四条硬约束（用之前必须知道，全部来自 `controls/FluRoundMenu.cpp`）：
  - `void exec(QPoint pos, bool isAni = true, FluMenuAniType = FluMenuAniType::dropDown)` **不阻塞、返回 void**，且它**不会**调 `adjustPosition()`（那个钳位函数没人调），所以弹屏越界要自己钳 —— 见 `src/PetWindow.cpp` 的 `clampToScreen()` + `availableScreenRect()`。`isAni` 形参是死代码，从没被读。
  - `addAction()` 与 `onThemeChanged()` 里都是**无检查的 C 风格强转** `(FluAction*)action` 再调 `getAwesomeType()`，所以喂给它的必须是真 `FluAction`；`addSeparator()` 安全（只造一个 `QListWidgetItem`，不产生 QAction）。另外 `QMenu::addSection()` 在 `FluMenu` 上会崩，同一个原因。
  - 子菜单只能 `addMenu(FluRoundMenu*)`，行标签与字形取自**子菜单自己的构造参数** `(title, iconType)`，不要再包一层 `FluAction::setMenu()`。带 itemWidget 的行（子菜单行）在 `onItemClicked` 里除非 action 带 `selectable` 动态属性为 true，否则不会触发。
  - `FluRoundMenuView::m_maxVisibleItem` 默认 **-1（不封顶）**，`adjustSize()` 只在 >0 时截断 —— 106 个动作不设上限就是约 3000px 高。`src/PetWindow.cpp` 里给根菜单和每个分类子菜单都调了 `setMaxVisibleItems(15)`。滚动条被硬关成 AlwaysOff，靠 `FluScrollDelegate` 滚轮。
- 勾选态**根本没有渲染**：`FluRoundMenu.cpp` / `FluMenuItemDelegate.cpp` / `FluShortcutMenuItemDelegate.cpp` 里没有任何 checked/indicator 绘制，也没有 QActionGroup 逻辑；`stylesheet/*/FluMenu.qss` 同样没有 `QMenu::indicator` 规则。所以状态一律用字形表达（`Pause`/`Play`、`PinnedFill`/`Pin`，当前动作与当前尺寸用 `CheckMark`）；改 `FluAction` 的文本或 awesome 字形会经 `QAction::changed` → `onActionChanged` 实时刷新那一行。注意 `makeItemIcon()` 只在「有任一 item 带图标」时才保留图标列，所以本项目给所有动作/尺寸项预先塞了透明占位图标，避免选中项切换时文字左右跳动。
- 上游 QSS 覆盖不到的地方，改本仓库而不是改子模块：`FluRoundMenu.qss` 三套主题都只是把外壳设成透明的 4 行文件，真正的样式全在 `FluRoundMenuView.qss`；`FluMenu.qss` 的 `QMenu::right-arrow` 引用的 `ControlResImages/ChevronRight-Black.png` 只打进 `gallery` 的资源（`ControlsRes.qrc` 里没有），不建 gallery 时箭头靠 Qt 默认绘制兜底。

## 合规红线

- FluentUI 是 LGPL-2.1，其 `controls` 以 PUBLIC 方式链接 qscintilla（GPL-3）与 Qt-Advanced-Docking-System（LGPL-2.1）。**2026-12-03 已明确决定接受**：应用静态链接 `FluentUI::Controls`，因此产物携带 GPL-3 / LGPL-2.1 的传染结果，只能以非商业形态分发，发布时必须随附许可证说明与可获得源码的途径。这条已经拍板，不必反复重提；但在加入**更多**依赖前仍要先确认许可证，不要默认接受。
- 动作包素材禁止商用且必须保留署名（见 `res/pets/qwen/ATTRIBUTION.md`），项目不能以付费/商业形态分发。

## 当前验证手段

- 无测试、无 lint、无 CI。提交前至少：`git status -s` 干净 + 上面的 LFS 不变量；做过任何历史操作再补 `git fsck --full`。
- 涉及资源或子模块的结论，以"临时目录全新克隆 + sha256 比对"为准，不要只信脚本自身的输出。
- 应用层自检（不用截图就能验）：`$env:QT_QPA_PLATFORM = 'offscreen'` 后跑 `--list-actions`（应为 106 行）和 `--dump-frame N --out <png>`（导出单帧，用来核对 8×15 裁帧是否对齐）。exe 是 WIN32 子系统，终端里看不到 `qInfo()` / 错误文案，所以命令行模式必须给 `--out`。
- `--menu-shot <png>`（把 FluentUI 右键菜单渲染成图片）**不能用 offscreen**：offscreen 平台没有中文字体回退，菜单项全部渲染成方框；字形图标倒是正常（`FluIconUtils` 自己加载了 Segoe Fluent Icons）。用默认平台跑，菜单会闪一下再退出。实测 Light 主题（`FluRoundMenu`）：圆角面板、分隔线、行左侧字形都能出来；勾选态本来就没有 indicator，所以画面里是字形而不是对勾。注意 `grab()` 只拍到控件自身，`FluRoundMenu` 的外投影在布局边距里、属于另一个层的绘制，截图里看不出来。
- 编译成功的判据是 `build\bin\Debug\aigirls-garden.exe` 存在且 `--dump-frame` 退出码为 0；只看 cmake 输出不够。
