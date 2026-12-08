# ai娘 — Agent 指南

只写"不看就会踩"的东西。全局通用规范见用户级 AGENTS.md，此处不重复。

## 项目定位（最高约束，先读这条）

- **本项目仅仅是 ai 娘桌宠。操作能力始终有限 —— 永久，任何阶段都不放宽。** 这不是"当前先不做、以后可以加"，而是定位本身。桌宠唯一允许的"操作"是**操作它自己**：移动自己的窗口、播自己的动作、表达自己的情绪、记住与用户的互动、在自己的气泡里说话。
- **永久禁止**：操作电脑（控制鼠标键盘/点击别的窗口/替用户输入）、读写用户文件、执行命令（bash/shell/脚本）、改用户持久设置（`displayScale_`/`topmost_`/`baseFile_`/语言/主题/点击穿透开关 —— 这是**硬拒绝表，与任何开关无关**）、联网取内容（抓网页/搜索/外部内容服务）、任务管理与插件扩展（Todo/任务图/工作流编排/MCP/扩展市场/Lua 工具）、多实例与多角色协作（单实例锁是刻意设计）、付费商业形态（素材禁止商用）。
- **能力清单来源**：`Pal-AI-Lab/Coopanion`（同类桌宠 → 手感与交互：触摸分级/点击穿透/节日感知/气泡/夜间模式/reduce-motion）与 `DreamDonghao/insoulforge`（聊天机器人 → 情感与记忆：好感度/逐步遗忘/置信度兜底/收敛/幂等）。**`mowangshuying/lite-harness` 是自家编码 Agent 框架，同栈同作者，但只借它的工程纪律**（ctest 纯函数单测骨架 + 断言下界门禁、`config.json` 单源 + `app/` 命名空间、渐进披露、`system` 字节恒定 + 尾部注入、fail-closed、持久账本、空转不发声、文档权威分级）—— **绝不借它的 agent 架构**（工具循环/子代理/Agent 团队/worktree/MCP/workflow/PathGuard/Todo/五段压缩/GoalManager）。
- **设计文档**：`docs/ai娘设计.md`（13 章）。**§13「定位与能力边界」是全文最高约束**，优先级高于其它所有章节；§12.10 有权威等级表。三个参考项目的分工见 §13.3，**定位漂移警戒信号见 §13.4**。
- **漂移警戒**（出现任一即越界，必须退回 §13）：文档里出现「工具循环」「规划—调工具—观察」「tool schema」；出现 bash/文件读写/命令执行/沙箱围栏；出现「让宠物帮你做 X」；能力清单是从 lite-harness 组件表映射出来的；出现 Todo/任务图/工作流/子代理/团队协作；把"操作能力有限"写成"当前阶段有限、远期可扩展"。
- **每条新能力的唯一判据**：它让宠物**更像活的陪伴**，还是让它**更有用**？前者可做，后者不做。查天气/读网页/改文件/跑命令/管任务属于编码助手或生活助手，**不属于 ai 娘桌宠**。宁可少会几件事，也不变成另一个产品。
- 远期若做对话（头顶「对话」按钮现为 `Pet.cpp` 里的 `QToolTip` 占位）：能力上限是**能聊天、能记住你、能表达情绪，只表达不操作**；模型连接必须**用户自备、可关、断网即静默**，不做计费/用量统计页，且**绝不因此获得任何操作电脑的能力**。

## 仓库现状

> **先读「项目定位」章（本文件第一章）与 `docs/ai娘设计.md` §13。**
> 本项目**仅仅是 ai 娘桌宠，操作能力永久有限**：不操作电脑、不读写用户文件、不执行命令、
> 不改用户持久设置、不联网取内容、不做任务管理。能力清单来源是 Coopanion（手感）与 insoulforge（情感记忆）；
> 自家 `lite-harness` **只借工程纪律，不借 agent 架构**。判据：让宠物**更像活的陪伴**可做，**更有用**不做。

- 应用层：根 `CMakeLists.txt` + `src/`（`main.cpp`、`ActionLibrary`、`SpriteSheet`、`Pet`、`HeadMenu`、`AiGirls`、`Behavior`、`SettingsPage`），链接 `Qt6::Widgets` 与 `FluentUI::Controls`、`FluentUI::Utils`（托盘菜单用 FluentUI 的 `FluPMenu`；主窗口 `AiGirls` 继承 `FluFrameLessWidget`（framelesshelper，无边框带 StandardTitleBar，标题栏嵌 `FluThemeButton`，设置页另有一个主题下拉与它双向同步（`FluTheme` 枚举顺序 Light=0/Dark=1/AtomOneDark=2 就是下拉行号；两条入口都只认 `FluThemeUtils::themeChanged` 这一个真值来源，下拉同步 index 时用 `QSignalBlocker` 防回环；主题与语言现在是**同一份** `config/config.json`（详见「配置存储」章）：主题落在 `config/theme`（FluConfigUtils 自己的键），语言落在 `pet/language`（appConfig 的键），没有注册表参与）；内容区是 `FluVNavigationView` 导航 + `FluStackedLayout` 页面（首页 / 动作仍是占位页，设置是真实页 `SettingsPage`：主题切换 + 语言切换 + 关于），不再是空壳）；头顶三圆钮 `HeadMenu` 是原生 `Qt::Popup` + `QPushButton` 圆盘，精灵窗本身仍是原生无边框 `QWidget`）。播放是**两层**的（不再是"只循环用户选的那个动作"）：`baseFile_` 无限循环、是菜单 CheckMark 标记的对象和窗口标题的来源；`overrideFile_` 是临时借用舞台的一次性行为（拖拽反应 / 随机待机），播完一整轮由 `onTick()` 交还 base。优先级：用户显式选择 > 拖拽 > 时节/待机。另有**系统托盘**（`Pet::ensureTray()`，构造末尾调用）：图标就是角色本身（`trayIconFor()` 取 `frameImage(0, 256x256)` 后按 alpha 包围盒裁掉 16:9 帧的透明边、居中进 128 方画布，规则同 `scripts/make_icon.ps1`；直接整帧塞方画布会让角色在 shell 的 16px 托盘里缩成一小条。不引入新素材），托盘菜单与 `--menu-shot` / `--menu-tree` 自检**共用同一个 `FluPMenu` 实例**（另建一份会让 play/pause、topmost 的标记状态两处漂移），单击托盘走 `bringPetToView()` 把宠物拉回工作区并置顶。`Esc` 语义未改动，仍是退出应用——但实现改成了 `Pet::closeEvent` 里显式 `qApp->quit()`：`main.cpp` 现在 `app.setQuitOnLastWindowClosed(false)`，因为 `AiGirls` 主窗口是全应用唯一的非 Tool 窗口，而 Qt 的 last-window 检查忽略 `Qt::Tool`/`Qt::Popup`，不禁用就会「关主窗口连带杀掉桌宠」；禁用后退出只剩显式路径（`Esc`、退出圆钮、托盘菜单退出）。`QSystemTrayIcon::isSystemTrayAvailable()` 为 false 时（含 offscreen 自检）只打日志、不建托盘。`Behavior.cpp` 只有一张公历 `kWindows` 表，农历节日按近似区间硬编码，可手改。`i18n/` 已放入 en-US 翻译目录（`.ts`/`.qm`，`qt_add_resources` 嵌进 `:/i18n/`，设置页的语言切换靠它生效）；`stylesheet/` 已放入主窗口的三套主题 QSS。仍然没有测试、没有 lint、没有 CI，别去找测试命令。
- 仓库名是 `ai-girls`（原 `ai-girls-garden`，2026-12-08 用 `gh repo rename` 改的，GitHub 会保留旧地址跳转）。CMake 目标与产物随之改名：`--target ai-girls`、`build\bin\Debug\ai-girls.exe`、`i18n/ai-girls_en_US.{ts,qm}`。同日主窗口类 `AiGirlsGarden` 改为 `AiGirls`，同步改名的有 `src/AiGirls.{cpp,h}`、`stylesheet/{light,dark,atomOneDark}/AiGirls.qss`（含 `:/stylesheet/AiGirls.qss` 资源路径与 `setQssByFileName` 实参）、`.ts` 里的 `<name>` 上下文。**改名陷阱**：三份 qss 的第 1 行是**类选择器** `AiGirls {`，而窗口从未 `setObjectName`（只有 `placeholderPage`/`settingsPage`/`titleBar` 这些子控件有），所以类名与选择器不同步就会让主窗口背景**静默失效**——不报错、只是没样式，别指望运行期日志。`.ts` 的上下文名同样来自 `Q_OBJECT` 类名，改类名后要连 `<name>` 与 `<location filename>` 一起改再跑 `lupdate`/`lrelease`，否则 20 条译文会被当成新词条丢失。同日第二批改名把剩下的旧标识也清了：`AGG_*` 宏前缀 → `AIG_*`（含环境变量 `AIG_RES_DIR`，`CMakeLists.txt`、`src/main.cpp`、`src/SettingsPage.cpp`、`res/versioninfo.rc.in` 四处同步）、`setApplicationName` / `setOrganizationName` → `ai-girls`、单实例锁 → `ai-girls.lock`。**`project(AiGirlsGarden)` 是本文档的旧误记**，`CMakeLists.txt:3` 实际一直是 `project(AiGirls VERSION 0.1.0 LANGUAGES CXX)`。改 `setApplicationName` / `setOrganizationName` 不再影响持久化 —— 配置已搬进 `config/config.json`（见「配置存储」章），这两个串只剩 Qt / Windows 的应用身份用途；老注册表键（`Software\ai-girls-garden`）**刻意不迁移**，用户偏好从默认值重新开始。
- **本地目录名后来也改了**：`ai-girls-garden` → `ai-girls`，而这件事发生在 `build/` 配置之后。后果是 CMake 缓存与生成的 `.vcxproj` 里全是旧绝对路径（旧 `build/ai-girls.vcxproj` 实测 139 处 `ai-girls-garden`），增量构建静默失效，编译进 exe 的 `AIG_RESOURCE_DIR`（改名前是 `AGG_RESOURCE_DIR`）也指向不存在的旧目录 —— 裸跑产物会先打 `无法读取动作清单：D:/WsyWorkSpaces/github/ai-girls-garden/res/pets/qwen/manifest.json` 再以退出码 1 结束，**这不是素材坏了**。唯一修法：删掉 `build/` 重新 configure（本机实测 85 s）+ 全量编译；只想临时跑旧 exe 就设 `$env:AIG_RES_DIR` 指向仓库 `res`。
- **显示品牌是 `ai娘`**（小写、无空格，2026-12-08 从「AI 娘花园」改名）。落点：主窗口标题栏（`AiGirls.cpp` 两处 `setWindowTitle(tr("ai娘"))` —— 构造里一次、`retranslateUi()` 里一次，缺一不可，否则切语言后标题回退）、托盘 tooltip（`Pet.cpp` 两处 `QStringLiteral("ai娘 · %1")`）、设置页关于卡片（`SettingsPage.cpp` 的 `tr("ai娘 桌面宠物")`，en-US 译文 `ai娘 Desktop Pet` —— 品牌词不翻）、`--help` 描述与单实例告警（`main.cpp` 的 `QStringLiteral`，不受语言切换影响）、文件属性（`res/versioninfo.rc.in` 的 `FileDescription` / `ProductName`）、README 与 RELEASE-NOTES 标题、设计文档文件名 `docs/ai娘设计.md`（改名同步了 `AGENTS.md` 3 处引用、`src/` 5 处注释、文档内自引用 1 处）。**桌宠精灵窗的标题刻意不是品牌**：那里是 `setWindowTitle(sheet_.action().id)`，显示的是当前动作名。**改品牌词条的正确流程**：`src/` 改 `tr()` 实参 → 跑 `lupdate`（它只按源码里的 `tr()` 认词条，`<source>` 变了旧译文会被当成新词条丢掉，所以 `.ts` 的 source 与 translation 要一起改）→ 补英文译文 → `lrelease`，`.qm` 字节必变（2026-12-08 实测：标题改 `ai娘` 后 `lupdate` 报 `Found 20 source text(s) (0 new and 20 already existing)`，`lrelease` 报 `20 finished / 0 unfinished`，`.qm` 2016 → 2003 字节）。显示品牌 `ai娘`（给人看的）与技术标识 `ai-girls`（仓库名 / CMake 目标 / `i18n/ai-girls_en_US.{ts,qm}` 文件名 / exe 名）是**刻意分开**的两套命名，不要互相「对齐」，也不要再往品牌里加「花园」。
- 唯一分支 `main`，已推送到 `origin`（github.com/mowangshuying/ai-girls）并建立跟踪。历史曾为清除 Git LFS 重写过，备份与 bundle 已删除 —— 现在改写历史必须 `push --force`，禁止再做，也不要 `commit --amend` 已推送的提交。
- 提交日志用中文：`type` / `scope` 保持英文（feat/docs/fix/refactor/chore/perf/test），`subject` 与正文写中文。这里刻意覆盖用户级 AGENTS.md 里「subject 也用英文」的要求，别改回去。一次提交只做一件事。
- `README.md` 只写已经落地的事实：不放待办清单，也不放「将来打算怎么做」的规划性内容（构建方式、选型意图之类的 agent 指南写在本文件里）。
- 代码注释与标识符仍用英文；只有提交日志和运行期日志文案（`qDebug` / `qInfo` 等）用中文。

## 应用层目录约定

- `i18n/`：本项目的 Qt Linguist 词条（`.ts` / `.qm`）。zh-CN 是源语言（`tr()` 直接返回字面量，不需要目录），en-US 是唯一目录。新增可见字符串后跑 `lupdate -no-obsolete -source-language zh_CN -target-language en_US src/AiGirls.cpp src/SettingsPage.cpp -ts i18n/ai-girls_en_US.ts` 提取、填翻译，再 `lrelease i18n/ai-girls_en_US.ts -qm i18n/ai-girls_en_US.qm` 产出；`.qm` 由根 `CMakeLists.txt` 嵌进 `:/i18n/`。语言生效机制：`AiGirls::applyLanguage()` 按 `appConfig::language()`（`config/config.json` 的 `pet/language`）install/remove `QTranslator`，随后显式调 `retranslateUi()`——Qt 的 `LanguageChange` 广播只有 uic 生成的代码会自己重译，手写 UI 必须手动重跑 `tr()`。注意参照物 `gallery/FluSettingPage` 的语言下拉只写 `FluConfigUtils::setLanguage`，子模块没有任何 QTranslator 安装点，它的 UI 其实从不变化；本仓刻意偏离，把切换做成真的。范围限定：桌宠菜单字符串是 `QStringLiteral`（非 `tr()`）、动作名是 manifest 中文数据，不受语言切换影响。FluentUI 自带的 zh-CN / en-US 翻译在子模块内部，不要复制进来。
- `stylesheet/`：本项目自己的 QSS，命名对齐 `3rdparty/FluentUI/stylesheet/`（按控件类名 `Flu*.qss`）。Light / Dark / Atom One Dark 三套必须同时补齐，只改一套就是缺陷。主窗口的 `AiGirls.qss` 由根 `CMakeLists.txt` 的 `qt_add_resources` 嵌进 `:/stylesheet/`——和 FluentUI 探测结果同前缀，若探测落到另一大小写形态（Qt < 6.2 才可能）小写 qrc 会拼不上，本机 6.9 命中 lowercase。`AiGirls::onThemeChanged()` 用 `FluStyleSheetUtils::setQssByFileName("AiGirls.qss", this, theme)` 应用；注意这个重载拼路径用的是 `FluThemeUtils::getThemeName()`（当前全局主题），第三个参数 theme 实际被忽略。页面样式也走这三份 qss：`makePlaceholderPage()` 给页面设 `objectName("placeholderPage")` + `WA_StyledBackground`（plain QWidget 不设这个属性会**静默忽略** qss 背景），规则是比窗底浅一档的卡片底 + 1px 边框 + 仅左上角 8px 圆角（只写 `border-top-left-radius: 8px`，且 `border` 必须拆成 `border-width`/`border-style`/`border-color` 三个属性——实测 `border` 简写或 `border-radius` 会把逐角圆角静默重置为 0；WinUI 观感：其余三角随内容区贴边），配色对齐 gallery 的 `FluHomePage.qss`（light 249 / dark 39 / aod 40,44,52）；不要改成 FluWidget——它自绘 palette 背景，深色下会和窗口底色漂移。验证方式：循环标题栏的 FluThemeButton，对标题栏与页面区取像素，三套主题都应是「页面比窗底亮一档」。
- `res/`：一个目录装两类东西 —— `res/pets/<pack>/` 是**运行期**素材（WebP 精灵图 + `manifest.json`，规则见「美术资源」章），根下的 `app.ico`、`app-icon.png`、`versioninfo.rc.in` 是**构建期** Windows 资源（原先单独放在 `winres/`，2026-12-08 并入 `res/` 并删掉那个目录：`qt_add_resources(... "appIcon")` 的 `BASE`、`AIG_APP_ICO`、`configure_file(res/versioninfo.rc.in ...)` 三处都指向这里）。再加构建期资源就放 `res/` 根，不要另开平行目录；`scripts/package.ps1` 只拷 `res\pets`，构建期文件不会混进发布包。图标是**原创矢量风徽标**（紫色渐变圆角方块 + 六蓗白花 + 黄色笑脸 + 星芒绿叶，不派生自受商用限制的角色素材），由 `scripts/design_icon.ps1` 用 GDI+ 确定性绘制生成 `app.ico`（六尺寸 PNG 条目）与 `app-icon.png`（256px），作为普通 blob 提交。`app-icon.png` 经 `qt_add_resources` 嵌为 `:/app/app-icon.png`：`main.cpp` 设 app 级图标之外，`AiGirls` 构造里还得再覆盖一次——`FluFrameLessWidget::initialize()` 会把窗口图标硬设为系统 Computer 图标，晚于 app 级设置，不覆盖标题栏就照样显示电脑。托盘图标仍是角色本身（找回入口，构图规则见 `Pet::trayIconFor()`）；`scripts/make_icon.ps1` 保留为精灵帧裁剪旧管线；版本号单一来源是根 `CMakeLists.txt` 的 `project(... VERSION)`，经 `configure_file` 进 `.rc`、经 `AIG_APP_VERSION` 宏进 `main.cpp`，文件属性与 `--version` 不可能漂移。
- `docs/`：**所有设计相关内容统一存放此处**（用户明确约定）。当前唯一文件 `docs/ai娘设计.md` —— 桌宠交互逻辑与动作编排设计（现状盘点带行号、106 动作五维语义归类、五级手势分级、可截断 override、优先级打断矩阵、状态机、单一调度器与时段/节令编排、落地顺序依赖、逐条验证通道）。后续新增设计文档一律进 `docs/`，不要散落到根目录或 `src/`。三条注意：① 文件名是**中文**（用户指定，与本仓其它英文文件名不同），操作它别用 PowerShell 字符串字面量传参——命令行中文有码页风险，用 `python -c "import os; os.rename(...)"` 并把中文写成 `\uXXXX` 转义（`ai\u5a18\u8bbe\u8ba1.md`），源码全 ASCII 最稳；② `git status` 默认 `core.quotepath=true` 会把中文名显示成八进制转义（`"docs/ai\345\250\230..."`），**那不是文件名坏了**，要核对真实码点用 python `os.listdir` + `ord`；③ 设计文档**允许写规划性内容**，与 `README.md`「只写已落地事实」的约束相反——规划进 `docs/`，落地后才回写 README/本文件，别把待办塞进 README。
- `src/`、`stylesheet/`、`i18n/` 都已放入真实文件（`.gitkeep` 已删除）。`src/` 现在有 `AppConfig.{h,cpp}`（配置读写，见「配置存储」章）。

## 配置存储（config.json）

- **单一存储，不写注册表。** 窗口位置、显示缩放、置顶、界面语言、主题全部落在 **exe 同级的 `config/config.json`**。实现是 `src/AppConfig.{h,cpp}`（命名空间 `appConfig`），它**复用 FluentUI 子模块自带的 JSON 后端**（`utils/FluConfigStore.h` + `FluConfigUtils::configure(..., FluConfigFormat::Json)`），不是自己解析 JSON，也没有第二个存储。新增键一律进这个文件；仓库里现在 **0 处**默认构造的 `QSettings settings;`（那个在 Windows 上就是注册表），别把它加回来。
- **`appConfig::init()` 的调用时机是硬约束**：必须在 `main()` 里、`prepareFluentUiResources()` **之前**。`FluStyleSheetUtils::getUtils()` 一旦被构造就会让 `FluConfigUtils` 单例绑定默认存储，而默认值是**相对 CWD** 的 `../config/config.ini`；错过这个窗口期，配置就会写到当前目录旁边而不是 exe 旁边，且不报错。`FluConfigUtils::configure()` 的目录参数必须是**绝对路径**（内部是 `QDir(dir).filePath(name)`，相对路径按 CWD 解析）。
- **一个文件只能有一个 QSettings 实例**，所以 `appConfig` 不持有自己的实例，而是每次现取 `FluConfigUtils::getUtils()->getSettings()`（`configure()` 之后旧指针全部失效，缓存指针是错的）。自己再开一个指向同一路径的 `QSettings` 会让两边缓存独立，后一次 `sync()` 整篇重写、静默吃掉对方的键。
- **键空间分两段**：子模块占 `config/*`（`theme`/`language`/`navWidth`/`viewCollapsed`/`navStyle`）与 `translation/language`；本项目占 `pet/*`（`displayScale`/`windowPos`/`topmost`/`language`）。语言故意有两条键：`config/language` 是子模块内部控件读的，`pet/language` 是本项目的（决定装哪个 `.qm`），`SettingsPage` 只写后者——要联动子模块控件得显式再写 `config/language`，别以为它们是同一个。
- **值的形状有坑**：JSON 后端写值走 `QJsonValue::fromVariant`，**`QPoint` 没有转换分支，会静默写成 null**，所以 `windowPos` 存 `"x,y"` 文本，读时 `split(',')` + `toInt(&ok)`，解析失败当「没存过」（回落右下角）。`double` / `bool` / `QString` 是安全的。
- **`config/theme` 只认 `Light` / `Dark`**：`FluConfigUtils::setTheme` 会把 Atom One Dark 折叠成 Dark 再写盘，所以这份文件**恢复不了「上次是 Atom One Dark」**。这是子模块行为，别在 `config.json` 里找第三个主题的痕迹。
- **坏配置不致命**：空文件 = 空配置（不报错），非对象 / 语法错 → FormatError 后逐键回落默认。发布包**不需要预置** `config/`，首次写盘 `QDir().mkpath()` 会建；mkpath 失败（只读目录）只 qWarning、配置会丢，所以打包保持「exe 同级可写」。
- **刻意不迁移**：旧注册表 `Software\ai-girls-garden` 既不读也不删。升级后偏好回默认是用户明确要的代价（「直接重来，不读注册表」）。
- 验证：跑一次 exe 后确认 `<exeDir>\config\config.json` 出现且含 `config/theme` 与 `pet/displayScale` 等嵌套成员；`reg query HKCU\Software\ai-girls` 应报「找不到」，`HKCU\Software\ai-girls-garden` 也不该被新建。日志通道：启动会打 `配置文件：<绝对路径>`（读 stderr 要按 cp936）。

## 环境（关键：不在 PATH 上）

- `cmake` / `ninja` / `cl` 在普通 PowerShell 里都找不到。用绝对路径 `C:\Qt\Tools\CMake_64\bin\cmake.exe`（3.30.5）、`C:\Qt\Tools\Ninja\ninja.exe`（1.12.1），或在 VS2022 开发者命令提示符中执行。VS 装在 `C:\Program Files\Microsoft Visual Studio\2022\Community`。
- 配置与编译（已验证可用）：`& $cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.9.0/msvc2022_64`，随后 `& $cmake --build build --config Debug --target ai-girls`（`$cmake` 即上面的全路径；接入 FluentUI 后 `--target` 是必须的，见下节）。产物在 `build\bin\Debug\ai-girls.exe` —— VS generator 是多配置，即使设了 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 仍会再套一层 `Debug`/`Release`。首次带上 FluentUI 的编译很慢（qscintilla/ADS/189 控件 + `-O0` 的 qrc TU，实测约 10 分钟；`controls.lib` 74 MB，静态链接后的 exe 46 MB），别频繁全量重建。
- **绝对不要同时跑两个 `cmake --build`**，也不要在后台构建还没结束时再发一次：两个 MSBuild 会抢同一个 `.pdb`，报 `error C1041` 并把整轮构建作废（本项目连续两次踩到）。重跑前先确认没有残留进程：`Get-Process cl,MSBuild,VCTabTip -ErrorAction SilentlyContinue`，有就先 `Stop-Process -Force`。
- 运行 exe 前要先把 `C:\Qt\6.9.0\msvc2022_64\bin` 加进 `PATH`（否则缺 DLL 直接起不来，且因为是 WIN32 子系统窗口程序，什么提示都看不到）。**发布走 `scripts/package.ps1`，不要再手敲 windeployqt**：默认做 Release 构建，`-SkipBuild` 可跳过。
- `windeployqt --compiler-runtime` 有个静默失败坑：它只认 `VCINSTALLDIR`，而该变量只在 Developer Command Prompt 里存在。普通 PowerShell 里它打印 `Cannot find Visual Studio installation directory` 却**仍返回 0**，三个 MSVC 运行库一个都不拷，产物在开发机照常运行（System32 里有）却在没装 redist 的机器上无声起不来。脚本因此显式 `vswhere` 定位 VS、导出 `VCINSTALLDIR`，再直接从 `VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT` 兜底拷贝。
- 判断包是否自包含**不能只看"能启动"**：把 PATH 砍到只剩 System32 也没用，因为 VC 运行库本来就在 System32。可信做法是读进进程后检查 `Modules` 里 `vcruntime140.dll` / `msvcp140.dll` / `Qt6Core.dll` 的 `FileName` 是否落在包目录内（脚本的 smoke 步骤已这么做）。
- `RELEASE-NOTES.txt` 是手写的发布说明，**必须留在仓库根目录**：它原先只存在于 gitignore 的 `out/` 里，而打包脚本会整目录删除重建，等于每次打包都销毁唯一副本。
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
- 运行期校验已接入，三层兜住："文件在不在"和"字节对不对"是两类问题，而且**清单的 `file` 字段本身也要被校验**（8b5bc60 改名时「凭空生花」的 `file` 漏改，磁盘与清单 sha256 一致但文件名对不上，该动作一直解码失败，`--verify-assets` 首跑才抓到）。① `ActionLibrary::load()` 解析 `sha256` 并逐条做存在性检查，缺失进 `missingFiles()`，`main()` 启动时 qWarning 点名（106 次 stat，不读文件）；② `SpriteSheet::load()` 解码前重算哈希，**不符只告警、不阻断播放**（负载完好时字节差异不影响画面）；③ `--verify-assets` 是全量严格模式，任何异常退出码 6。
- 性能硬约束：单张精灵图解码后 ≈ 5120×5400 RGBA ≈ 105 MB。播放必须按需裁帧 + 懒加载 + LRU + 解码后立即缩放到显示尺寸。
- **解码延迟是秒级，不是毫秒级，而且它绝不能发生在 GUI 线程上。** 实测冷解码：`drag-by-cursor` 1386 / 1399 / 1420 ms、`idle-humming` 1348 ms（新日志 `后台解码 <file>：<N> ms` 直接打这个数，不用再靠外部探针猜）；命中缓存只要 21.4 / 22.7 ms。曾经只有缓存、解码仍是同步的，首次拖拽把整个窗口冻住 1.6 s。现在 `Pet::startBackgroundDecode()` 用成员 `QThreadPool decodePool_`（`setMaxThreadCount(1)`，两张并发解码会翻倍那个 ~105 MB 瞬时峰值）在 worker 线程解码，结果用 `QMetaObject::invokeMethod(this, ..., Qt::QueuedConnection)` 回投；`~Pet()` 里 `waitForDone()`，因为 worker 捕获了 `this`。安全前提：`SpriteSheet` 只持有 `QImage`、`SpriteSheet::load()` 不触碰任何 GUI 对象，`QImage`/`QImageReader` 是可重入的 —— 换成 `QPixmap` 就全错了。
- 缓存与预取：`sheetCache_` 容量 3，`cacheSheet()` 只钉 `baseFile_` 与 `dragFile_`（屏上那张不钉 —— 它已被 `sheet_` 按值持有，再钉等于为一个副本占着 26 MB 不让走，会让缓存永久超出容量）；构造末尾 `prefetch(dragFile_)`，所以拖拽表在窗口就位时已在解码，第一次抓取不必等。待机表不预取（8 张 × 26 MB 太贵），miss 只是让那次待机晚 1.6 s 出现，界面照常动。判据不是"日志里有没有 `临时动作`"——**在解码完成前就松手，`endOverride()` 会按设计丢弃这次拖拽反馈**，那是正确行为不是 bug。
- 别用"`--dump-frame` 与 `--list-actions` 耗时相同"来推断解码便宜：那条路径两边都付了完整解码，差异全被 ~1 s 的进程启动吃掉，量不出任何东西。也别用 `Process.Responding` 判断 GUI 是否被冻：实测它对 `Qt::Tool` 窗口给出 0 次冻结、而同一次运行日志里明明发生了冷解码，是假阴性。可信的判据是合成真实拖拽后看**窗口能否跟着 `SetCursorPos` 移动**（`GetWindowRect` 采样）——GUI 线程被占死时窗口根本不动。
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
  - 子模块根 CMakeLists 的 `add_subdirectory("examples")` **没有开关**，裸跑整仓构建会把 demo 一起编。构建一定要带 `--target ai-girls`。
  - controls/utils 目标**不提供** `target_include_directories(... PUBLIC ...)`，消费方得自己把 `3rdparty/FluentUI/controls` 和 `3rdparty/FluentUI/utils` 加进 include 路径。
  - 它以 PUBLIC 传递 `Qt6::Svg` / `Qt6::Charts` / `Qt6::Core5Compat`，所以我们必须在**顶层同版本**先 `find_package(Qt6 ... COMPONENTS Widgets Svg Charts Core5Compat)`，否则生成阶段报目标不存在（`FluentUI::Core` 之类的别名并不存在，别自己编）。
- 静态库里的 Qt 资源不会自动注册，所以 `src/main.cpp` 在任何 FluentUI 控件构造之前必须 `Q_INIT_RESOURCE(UtilsFonts/ControlsQss/ControlsRes)`；漏了的话控件拿不到 QSS（表现为没样式而不是报错），用字形的 `FluAction` 还会因为字体 id 无效越界。
- **QSS 在资源里是小写 `:/stylesheet/`，不要照 `ControlsQss.qrc` 写成大写 `:/StyleSheet/`。** Qt 6 资源路径区分大小写（`qresource.cpp` 里 `caseSensitive()` 返回 true），而 `3rdparty/FluentUI/controls/CMakeLists.txt` 按 Qt 版本分两条路：`QT_VERSION >= 6.2` 走 `qt_add_resources(... PREFIX "/" BASE ".." FILES ${QSS_FILES})`，别名取磁盘真实目录名，即**小写** `stylesheet/`；只有 `else()`（Qt < 6.2）才 `target_sources(... "ControlsQss.qrc")` 交给 AUTORCC，那时别名才是仓库里那个 `.qrc` 写的大写 `StyleSheet/`。本机 6.9.0 命中前者，`ControlsQss.qrc` 整个文件不参与构建（`build/3rdparty/FluentUI/controls/.qt/rcc/ControlsQss.qrc` 才是实际喂给 rcc 的生成物，`qt_add_resources` 由 `CMakeLists.txt:436` 的 `QSS_FILES` 现写）。按 `.qrc` 写死 `setStyleSheetDir(":/StyleSheet/")` 的后果：每次构造菜单刷 `FluStyleSheetUtils::getQssByFileName ... open qss file failed`，而且**只有当前那个菜单类会报**（用 `FluRoundMenu` 时是 `FluRoundMenu` / `FluRoundMenuView` / `FluScrollBar` 三条，换成 `FluPMenu` 后就只剩 `FluPMenu` 一条）—— 因为应用只用右键菜单，别的控件 QSS 压根没人请求；别把"只报几条"当成"只有几个文件缺失"。`src/main.cpp` 现在按 `:/stylesheet/` → `:/StyleSheet/` 顺序探测真实存在的目录再设置（marker 用当前菜单类的 qss，换类要一起改），Qt 版本高低都不影响取到样式。
- `Q_INIT_RESOURCE(x)` 只能写在**全局作用域**的函数里：它展开成对外层命名空间的 `extern int qInitResources_x();` 声明，函数若放在匿名命名空间里，声明就指向那个内部命名空间下一个不存在的符号，链接期直接 `LNK2019`（本项目踩过）。
- 主窗口导航用 **`FluVNavigationView` + `FluStackedLayout`**，gallery 同款装配（`m_contentLayout->addWidget(nav)` + `addLayout(pages, 1)`，`keyChanged(key)` 直连 `setCurrentWidget(key)`），唯一差异是 gallery 顶部自带的搜索框已用 `hideSearchItem()` 隐藏（本应用没有搜索语义；`showSearchItem()` 只在 `setOnlyCollapseView()` 里被调用，本项目不调它，隐藏不会自己弹回）。两个坑：底部 `FluVNavigationSettingsItem` 除了 `itemClicked` 还会 `emit navView->keyChanged(getKey())`（`FluVNavigationSettingsItem.cpp:121`），所以必须 `setKey()`，否则发空 key；构造 `FluVNavigationView` 时上游会打两条 `QPropertyAnimation: ... non-existing property "value"` 警告（`FluValueObject` 的属性名问题），是无害噪音，别当 bug 查。改宽度用 `setViewWidth(226)`（本项目值，gallery 默认 300），且必须放在所有条目插入之后：它靠 `getAllItems()` 把新宽度推给调用时已存在的条目，晚插的不会被回头更新；而 `addItemToBottomLayout` 本身不设宽（设置项构造时固定 180）。折叠/展开动画端点读 `m_viewWidth`（`onMenuItemClicked`），改宽后展开不会回弹 300。
- **标题栏拖拽不靠 framelesshelper 的 HTCAPTION，靠应用层 `startSystemMove()` 兜底。** 实测 `SendMessageTimeout(WM_NCHITTEST)` 在 `AiGirls` 标题栏全段返回 `HTCLIENT(1)`——`isInTitleBarDraggableArea` 的 HTCAPTION 链路在这个窗口上不可达，鼠标按住标题栏不会移动窗口。修法是 `AiGirls::eventFilter` 装在 `m_titleBar` 上、左键按下显式 `windowHandle()->startSystemMove()`（Qt 官方无边框示例同款）；子控件（主题钮/最小化/最大化/关闭）自己消费 press，不会误触发拖拽，新增标题栏可点控件仍要 `setHitTestVisible`。验证用合成拖拽：`SetCursorPos`+`mouse_event` 按下→分步移动→抬起，比对 `GetWindowRect` 位移；**第一次合成拖拽可能因窗口未激活而位移 0，第二次才动**，别据一次 0 判失败。
- 菜单（现在只从托盘图标右键与自检打开；头顶圆钮的「设置」改为开 `AiGirls` 主窗口）用的是 **`FluPMenu`**（`controls/FluPMenu.h`）。它是纯 `QMenu` + `FluPMenuStyle`（`QProxyStyle`）自绘：`PE_PanelMenu` 画 8px 圆角面板 + 边框，`CE_MenuItem` 自己画行背景（4px 圆角）、图标、文字、子菜单的 `ChevronRight`。**没有投影、没有展开动画**（这两样是 `FluRoundMenu` 才有的：`drawShadowEffect` + `FluMenuAniMgr` 250ms），构造里靠 `WA_TranslucentBackground` 让圆角外沿透出桌面。
- `FluPMenu` 的硬约束（全部来自 `controls/FluPMenu.cpp` / `FluPMenuStyle.cpp`）：
  - `exec()` 就是 `QMenu::exec()`：**阻塞**、返回选中的 `QAction*`，而且**自带 `adjustPosition()` 屏幕钳位**。所以本项目原先为 `FluRoundMenu` 手写的 `clampToScreen()` / `availableScreenRect()` 已经删掉了，别再往回加。
  - **没有 `setMaxVisibleItems()`，也没有 `getView()`**（那是 `FluRoundMenu`/`FluRoundMenuView` 的东西）。图标尺寸问 `menu->getMenuItemIconWH()`，QSS 三套主题都设成 20。
  - 更要命的风险：`FluPMenuStyle::drawControl` 显式**不画** `CE_MenuScroller`（连同 `CE_MenuEmptyArea` / `CE_MenuHMargin` / `CE_MenuVMargin` / `CE_MenuTearoff`，注释说明是故意的，转给基样式会把圆角右边盖掉）。也就是说菜单一旦超出屏幕，**滚动箭头是不可见的**。因此 `Pet::ensureMenu()` 建菜单时按主屏可用高度算行预算（`menuRowBudget()`：行距 = `ppMenuItemHeight + ppMenuItemSpacing` = 32px，扣 2 行余量，下限 4），放不下的类目拆成平衡的兄弟分页（「玩耍 · 1/2 (12)」）；预算只在建菜单时算一次，换显示器不会重建。`--menu-max-rows N` 可覆盖预算供自检强制拆分。
  - `FluPMenuStyle::pixelMetric` 对**所有**度量返回 0（上游行为，`FluPMenu.cpp` 顶部注释专门讲了它把标准主题图标重采样成非方形剪影），所以宽度全靠 `sizeFromContents` 兜，别指望标准度量。
  - 子菜单行要用 **`FluAction` + `QAction::setMenu(child)`**，不要用 `QMenu::addMenu()`：后者挂的是子菜单自己的 `menuAction()`，一个普通 `QAction`，图标不跟 `FluThemeUtils::themeChanged` 刷新，换主题后子菜单行的字形会停在旧颜色。`QMenu` 对「带 menu 的 action」本来就会当子菜单展开，效果一样。
- 勾选态**同样没有渲染**：`FluPMenuStyle::drawControl` 的 `CE_MenuItem` 分支只看 hover/selected/disabled 与 `menuItemType`，既不读 `checkState` 也不读 `QAction::isChecked`，全程没画 indicator。所以状态一律用字形表达（`Pause`/`Play`、`PinnedFill`/`Pin`，当前动作与当前尺寸用 `CheckMark`）；改 `FluAction` 的文本或字形会经 `QAction::changed` 实时刷新那一行。图标列是否保留由 `FluPMenuStyle::sizeFromContents` 里的 `hasChildIcon() || menuHasCheckableItems` 决定，所以本项目给所有动作/尺寸项预先塞了透明占位图标，避免选中项切换时文字左右跳动。**子菜单行（类目行）也必须塞**：`m_hasIcon` 是 mutable 标志、只置位从不复位，而每个子菜单的 `FluPMenuStyle` 以父菜单的 style 为 base——子菜单首次布局时 `sizeFromContents` 会沿代理链以「子菜单」为 widget 调到父菜单的 style 上，把父菜单的 `m_hasIcon` 翻成 true；父菜单自己的行若没有图标，下一次重绘就整列右跳一个图标列宽（实测 5→27px，即用户报的「切换动作第一次悬浮后文字往后移」）。规则：**凡是会含子菜单的菜单，其行必须与叶子项一样预塞透明占位图标**，让自己首次布局就把图标列钉住。
- **字形墨迹高度并不统一，"退出应用"行曾因此被反馈图标偏大。** `FluPMenuStyle` 把所有行图标统一按 `ppMenuItemIconWH:20` 请求 20×20，`FluIconUtils` 一律以 0.7×槽宽绘制字形，但 ChromeClose 的 X 填满 em 框（实测墨迹 14px 高），而 Pause/MapLayers/Zoom/Pin 自带留白（12px）——槽位相同不等于视觉相同。修复在 `src/Pet.cpp` 的 `balancedGlyphIcon()`：把字形按 12/14 缩小后居中进槽位；`quitAction_` 因此改用 `FluAction(QIcon,…)` 构造，`m_awesomeType` 保持 None，`onThemeChanged()` 不会把手工图标覆盖回未平衡的渲染（应用也没有运行期 setTheme 调用）。验证：`--menu-shot` 导出后量 x<27 图标列的墨迹包围盒，各行应同为 12px 高。
- 上游 QSS 覆盖不到的地方，改本仓库而不是改子模块。`FluPMenu.qss` 三套主题都是纯 `qproperty-*`（面板/边框/行背景色、`ppMenuItemSpacing:2`、`ppMenuItemIconWH:20`、`ppMenuItemHeight:30`），没有传统选择器规则，想调外观就是调这些属性；子菜单的展开箭头不是 QSS 画的，是 `FluPMenuStyle` 直接 `drawPixmap(FluIconUtils::getFluentIconPixmap(ChevronRight, ...))`，所以不依赖 gallery 才有的 `ControlResImages/ChevronRight-Black.png`。

## 合规红线

- FluentUI 是 LGPL-2.1，其 `controls` 以 PUBLIC 方式链接 qscintilla（GPL-3）与 Qt-Advanced-Docking-System（LGPL-2.1）。**2026-12-03 已明确决定接受**：应用静态链接 `FluentUI::Controls`，因此产物携带 GPL-3 / LGPL-2.1 的传染结果，只能以非商业形态分发，发布时必须随附许可证说明与可获得源码的途径。这条已经拍板，不必反复重提；但在加入**更多**依赖前仍要先确认许可证，不要默认接受。
- 动作包素材禁止商用且必须保留署名（见 `res/pets/qwen/ATTRIBUTION.md`），项目不能以付费/商业形态分发。

## 当前验证手段

- 无测试、无 lint、无 CI。提交前至少：`git status -s` 干净 + 上面的 LFS 不变量；做过任何历史操作再补 `git fsck --full`。
- 涉及资源或子模块的结论，以"临时目录全新克隆 + sha256 比对"为准，不要只信脚本自身的输出。
- 应用层自检（不用截图就能验）：`$env:QT_QPA_PLATFORM = 'offscreen'` 后跑 `--list-actions`（应为 106 行）和 `--dump-frame N --out <png>`（导出单帧，用来核对 8×15 裁帧是否对齐）。exe 是 WIN32 子系统，终端里看不到 `qInfo()` / 错误文案，所以命令行模式必须给 `--out`。
- 观测运行期 `qInfo()` 的两个坑（本项目验证自主行为时各踩一次）：
  - **`Start-Process -RedirectStandardError` 拿不到 GUI 子系统的日志**，文件会是 0 字节，看起来像"功能没跑"。必须同时设 `$env:QT_FORCE_STDERR_LOGGING = '1'`（`QT_LOGGING_TO_CONSOLE` 已废弃，只会多打一条警告）才有内容；写出的中文按 GBK 码页落盘，读的时候要先试 UTF-8、失败再退回 cp936，否则终端乱码会误导你判断功能状态。
  - **Qt 的 PNG 编码器不保证字节稳定**：完全相同的 `--dump-frame` 命令连跑三次得到三个不同文件哈希（大小只差几字节）。所以比对导出图**不能用 `Get-FileHash`**，要 `LockBits` 取 `Format32bppArgb` 原始像素再哈希——实测四次原始像素哈希完全一致。
- 自主行为（拖拽反应 / 随机待机）没有现成的命令行入口，验证方法是合成一次真实拖拽：`GetWindowRect` 取宠物窗口中心，`SetCursorPos` + `mouse_event` 左键按下、分步移动、松开，然后读上面那条日志通道，应出现 `临时动作：…（drag-by-cursor.webp）` 与 `回到基础动作：…`。跑之前**必须先杀掉所有其它实例**（含 `out/dist` 里的打包产物），否则合成点击会被最顶层的另一个实例吃掉、日志写进别的句柄，表现为"三次都没反应"。待机同理：等 45–90 s 看是否轮到 `idle-*.webp`。
- `--menu-shot <png>`（把 FluentUI 右键菜单渲染成图片）**不能用 offscreen**：offscreen 平台没有中文字体回退，菜单项全部渲染成方框；字形图标倒是正常（`FluIconUtils` 自己加载了 Segoe Fluent Icons）。用默认平台跑，菜单会闪一下再退出。实测 Light 主题（`FluPMenu`）：圆角面板、分隔线、行左侧字形、子菜单右侧 `ChevronRight` 都能出来；勾选态本来就没有 indicator，所以画面里是字形而不是对勾。`FluPMenu` 没有外投影（`WA_TranslucentBackground` + 自绘圆角），所以 `grab()` 拍到的就是完整外观，不像 `FluRoundMenu` 那样有落在另一层的阴影拍不进截图。参考尺寸：5 项 + 2 分隔线的根菜单约 142x168。
- `--menu-tree`（打印右键菜单的分页结构文本，配 `--menu-max-rows N` 覆盖预算）**可以 offscreen**（纯文本，不依赖字体回退）。实测 `--menu-max-rows 10`：吃喝 21→3×7、玩耍 24→3×8、时节 14→2×7，总数守恒；不传时按主屏可用高度算预算（offscreen 800 高→23 行，只有玩耍拆成 2×12）。这是小屏分页唯一可复现的证据通道——开发机 1040px 工作区预算 30 行，自然状态下不会触发拆分，别用"没拆"证明"逻辑没生效"。
- `--head-menu <png>`（导出头顶三圆钮）**可以 offscreen**：圆钮没有中文文本，字形由 `FluIconUtils` 自加载字体绘制，不受 offscreen 字体回退影响。画布应为 160x44 = 3×44px 圆盘 + 2×14px 间距，按列扫描恰好得到 x=0/58/116 三段 44px 不透明带（默认平台与 offscreen 结果一致）。弹出行为没有 CLI 通道，用合成右键 + 截屏条带扫描验证：三圆盘水平居中于头顶、点宠物即收起、设置打开 `AiGirls` 窗口（对该窗口 WM_CLOSE 后进程必须存活、窗口隐藏、可再次打开）、点宠物取得焦点后 Esc 结束进程、退出按钮结束进程。`Qt::Popup` 的收起点击会被消费，不会顺带触发拖拽——别把它当成"拖动没反应"的 bug。
- `--verify-assets`（全量存在 + sha256 校验，106 张约 5 s，offscreen 可跑）：任何缺失/不符退出码 6，正常包应打 `校验完成：106 个动作，缺失 0，哈希不符 0`。负向证据在临时目录构造（裁剪 manifest + 翻字节 / 删文件），**绝不碰仓库素材**。要证明"解码路径哈希不符只告警、不阻断"，篡改方式必须是**尾部追加一字节**（改哈希但 RIFF 负载完好）——翻中间字节会连解码一起坏，exit=3 证明不了告警语义。告警行要用 cp936 读 stderr（UTF-8 解码会变乱码、正则匹配不到，误判成"没告警"）。
- **图标/版本资源的验证要解析 PE 的 `.rsrc`，不能只看 `ExtractAssociatedIcon`。** 未嵌图标的 exe 也会返回系统默认图标，"取到了图标"不是证据。可信判据是资源目录树计数：`RT_ICON` 等于生成尺寸数（6）、`RT_GROUP_ICON`/`RT_VERSION` 各 1，group 明细列出 256/64/48/32/24/16 @32bpp。两个坑：P/Invoke `EnumResourceNames` 的 MAKEINTRESOURCE 型 `lpName` 本身就是小整数 ID，不能再 `ReadIntPtr` 解引用（回调静默失败，把"有资源"读成 0）；纯 Python 走目录树时 COFF 头 `SizeOfOptionalHeader` 在 `pe+20`（不是 +16）；目录头要按 `<IIHHHH>` 解（条目计数在 `+12`/`+14`，写成 `<IHHHHH>` 会把 named/ids 读成 0，于是"资源不存在"是假阴性）；**第三级条目的 `OffsetToData` 在本产物里是 `.rsrc` 段内偏移（几百字节量级，不是 RVA）**，按段基址取到 `IMAGE_RESOURCE_DATA_ENTRY` 之后，其中的 `OffsetToData` 才是 RVA，再换算文件偏移（两种都试一次即可兼容）；`GRPICONDIRENTRY` 是 **14 字节**（`nID` 为 WORD，按 16 字节解会在最后一条越界报错）。`Get-Item .VersionInfo` 能证明版本块存在且中文未坏（说明 `#pragma code_page(65001)` 生效），但证明不了图标。实测 `build\bin\Debug\ai-girls.exe`：RT_ICON 6 条（21666/5237/3700/2214/1452/876 字节，与 group 的 `dwBytesInRes` 一一对应）、RT_GROUP_ICON 1 条（id=101，六档 256/64/48/32/24/16 @32bpp）、RT_VERSION 1 条（792 字节）、RT_MANIFEST 1 条。
- 编译成功的判据是 `build\bin\Debug\ai-girls.exe` 存在且 `--dump-frame` 退出码为 0；只看 cmake 输出不够。注意 `--out` 的**后缀决定 `QImage::save` 的格式**，导出图片时写成 `.txt` 会保存失败返回 4（`--list-actions` / `--gait-metrics` / `--verify-assets` 是文本通道，后缀随意）——别把 4 当成渲染缺陷。
- **验证托盘图标只能靠 Win32 窗口类，不能靠 UIA 或像素。** 实测三种判据：① `EnumWindows` 过滤本进程，出现 `Qt690dTrayIconMessageWindowClass | QTrayIconMessageWindow` 即注册成功（这是 Qt 自己建的消息窗口，不受 shell 显示策略影响）；② UIA 枚举 `Shell_TrayWnd` 能看到开始/搜索/时钟/操作中心，但通知区域里的第三方图标在 Win11 是虚拟化的，未展开溢出浮窗时 `FindAll` 返回 0 个按钮，搜 tooltip 也搜不到；③ 对常驻托盘区做像素 diff 得到 0 字节变化（噪声基线也是 0），因为 Win11 默认把新图标收进溢出浮窗，**"像素没变"不等于"图标没注册"**，别据此判定托盘失败。
- **托盘图标的构图用 `--tray-icon <png>` 导出后量，别截屏 shell。** 它把 `trayIconFor()` 的结果原样存成 128x128 PNG（在单实例锁之前返回，宠物在屏时也能跑），再用 alpha 包围盒脚本量角色占比：实测新构图 90x120（高 93.8%），旧的"整帧塞方画布"只有 ~45%。shell 里托盘被 Win11 收进溢出浮窗、UIA 也拿不到按钮，截屏路径不可复现。
