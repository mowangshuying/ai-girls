# AI 娘花园 — Agent 指南

只写"不看就会踩"的东西。全局通用规范见用户级 AGENTS.md，此处不重复。

## 仓库现状

- 应用层已有可构建的最小骨架：根 `CMakeLists.txt` + `src/`（`main.cpp`、`ActionLibrary`、`SpriteSheet`、`PetWindow`），只链接 `Qt6::Widgets`，**当前没有链接 FluentUI**。`i18n/`、`stylesheet/` 仍是空目录（各含一个 `.gitkeep` 占位）。仍然没有测试、没有 lint、没有 CI，别去找测试命令。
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
- 配置与编译（已验证可用）：`& $cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.9.0/msvc2022_64`，随后 `& $cmake --build build --config Debug`（`$cmake` 即上面的全路径）。产物在 `build\bin\Debug\aigirls-garden.exe` —— VS generator 是多配置，即使设了 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 仍会再套一层 `Debug`/`Release`。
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
- **当前根 `CMakeLists.txt` 没有 `add_subdirectory(3rdparty/FluentUI)`**：首版桌宠只需要一个透明精灵窗，`src/` 里也没有任何 `Flu*` 依赖。接入控件、主题或 QSS 体系时再引，并且先解决下面的许可证问题。

## 合规红线

- FluentUI 是 LGPL-2.1，其 `controls` 以 PUBLIC 方式链接 qscintilla（GPL-3）与 Qt-Advanced-Docking-System（LGPL-2.1）。静态链接的传染问题要在动构建系统前明确提出确认，不要默认接受。
- 动作包素材禁止商用且必须保留署名（见 `res/pets/qwen/ATTRIBUTION.md`），项目不能以付费/商业形态分发。

## 当前验证手段

- 无测试、无 lint、无 CI。提交前至少：`git status -s` 干净 + 上面的 LFS 不变量；做过任何历史操作再补 `git fsck --full`。
- 涉及资源或子模块的结论，以"临时目录全新克隆 + sha256 比对"为准，不要只信脚本自身的输出。
- 应用层自检（不用截图就能验）：`$env:QT_QPA_PLATFORM = 'offscreen'` 后跑 `--list-actions`（应为 106 行）和 `--dump-frame N --out <png>`（导出单帧，用来核对 8×15 裁帧是否对齐）。exe 是 WIN32 子系统，终端里看不到 `qInfo()` / 错误文案，所以命令行模式必须给 `--out`。
- 编译成功的判据是 `build\bin\Debug\aigirls-garden.exe` 存在且 `--dump-frame` 退出码为 0；只看 cmake 输出不够。
