# AI 娘花园

Q版Ai娘花园，在桌面上组建自己的ai娘花园。

## 技术栈

| 层次 | 选型 | 说明 |
| --- | --- | --- |
| 语言 | C++17 | 与 FluentUI 保持一致 |
| UI 框架 | Qt 6 Widgets | 非 QML，全部控件基于 QWidget |
| UI 组件库 | [FluentUI](https://github.com/mowangshuying/FluentUI)（submodule） | 187+ Fluent 控件、3 套主题、2300+ 图标、无边框窗口能力 |
| 构建 | CMake ≥ 3.20 + Visual Studio 2022 (MSVC x64) | 亦支持 Ninja |
| 本机 Qt | `C:/Qt/6.9.0/msvc2022_64` | 另装有 5.15.2 / 6.5.1 / 6.11.0 |
| 资源 | WebP 精灵图，**随仓库直接分发** | 普通 Git 对象，不使用 Git LFS |
| 工具链 | Python 3（仅标准库） | 动作包抓取脚本 |
| 配置 | QSettings | 窗口位置、偏好、动作包选择 |
| 国际化 | Qt Linguist（.ts / .qm） | FluentUI 自带 zh-CN / en-US |

## 第三方依赖：FluentUI

以 submodule 形式固定在 `3rdparty/FluentUI`，当前指向 `58902dd1`（`1.0.9-26-g58902dd1`）。

通过 `add_subdirectory` 源码集成，链接别名：

- `FluentUI::Controls` —— 控件库（**STATIC**）
- `FluentUI::Utils` —— 主题、样式表、图标等工具（**STATIC**）

它顺带提供（本项目可直接复用，无需另找库）：

| 能力 | 来源 | 用途 |
| --- | --- | --- |
| 无边框窗口 / 自定义标题栏 | framelesshelper (MIT)、qwindowkit (Apache-2.0) | 桌面宠物透明悬浮窗 |
| 主题热切换 | `FluThemeUtils::setTheme()` + `themeChanged` 信号 | 亮/暗/Atom One Dark |
| QSS 加载 | `FluStyleSheetUtils::setQssByFileName()` | 样式全部由 QSS 驱动，禁止硬编码颜色 |
| 图标字体 | Segoe Fluent Icons | 2300+ 图标，无位图资源 |

建议关闭用不到的构建目标以缩短编译时间：

```cmake
set(BUILD_GALLERY OFF)          # FluentUI 的 Gallery demo
set(BUILD_PYTHON_BINDINGS OFF)   # PySide6 / Shiboken 绑定
add_subdirectory(3rdparty/FluentUI)
```

> FluentUI 自身另有 `3rdparty`：framelesshelper、qwindowkit、qscintilla、qrcode、cmark、Qt-Advanced-Docking-System，全部以源码方式参与构建。

## 目录结构

```
.
├── 3rdparty/FluentUI/     # submodule：Qt Fluent 组件库
├── src/                   # 应用源代码（暂空，仅 .gitkeep 占位）
├── i18n/                  # 国际化翻译 .ts / .qm（暂空，仅 .gitkeep 占位）
├── stylesheet/            # 应用 QSS 样式表（暂空，仅 .gitkeep 占位）
├── res/pets/qwen/         # 通义千问娘动作包（106 个 WebP 精灵图）
│   ├── manifest.json      # 动作清单：帧数 / 行列 / fps / 尺寸 / sha256
│   ├── name-map.json      # 中文动作 id → 英文文件名 slug
│   └── ATTRIBUTION.md     # 素材署名
├── scripts/
│   └── fetch_pet_anims.py # 动作包抓取脚本（Python 3 标准库）
└── .gitattributes         # *.webp binary
```

## 美术资源

`res/pets/qwen/` 当前共 **106 个 WebP，209.2 MiB**，以普通 Git 对象存储，克隆后即可直接使用，**无需 `git lfs install`**。

精灵图规格（见 `manifest.json`）：

| 字段 | 值 |
| --- | --- |
| 每动作帧数 | 120 |
| 网格 | 8 列 × 15 行 |
| 帧率 | 12 fps |
| 单帧尺寸 | 640 × 360 |
| 整图尺寸 | 5120 × 5400 |
| 帧序 | 从左到右、从上到下 |
| 分类 | 吃喝 / 待机 / 情绪 / 玩耍 / 才艺 / 时节 / 余额 / 工作 / 生活 / 移动 |

> **性能提示**：单张精灵图解码后约为 5120 × 5400 RGBA ≈ 105 MB。切勿一次性载入全部动作，应按需加载 + LRU 缓存，并在解码后立即缩放到实际显示尺寸。

## 构建（待应用层落地）

仓库目前只包含依赖、资源与三个空占位目录（`src/` / `i18n/` / `stylesheet/`），尚未创建根 `CMakeLists.txt`。规划中的构建方式：

普通 PowerShell 里 `cmake` / `ninja` 不在 PATH，需使用 Qt 自带的全路径，或在 VS2022 开发者命令提示符中执行：

```powershell
$cmake = 'C:\Qt\Tools\CMake_64\bin\cmake.exe'   # 3.30.5
& $cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.9.0/msvc2022_64
& $cmake --build build --config Debug
```

## 授权与合规

- **FluentUI：LGPL v2.1**。其 `controls` 以 PUBLIC 方式链接了 **qscintilla（GPL v3）** 与 **Qt-Advanced-Docking-System（LGPL v2.1）**；由于本仓库计划**静态链接**，需先确认 GPL/AGPL 传染是否可接受，必要时裁剪或替换相关模块。
- **动作包素材：禁止商用，且必须保留署名**（上游 `dsh-pet`、`hunmer/aboutme-pets`，详见 `res/pets/qwen/ATTRIBUTION.md`）。项目不得以收费或商业分发形态发布。

## 待办

- [ ] 根 `CMakeLists.txt` 与 `src/` 骨架
- [ ] 桌面宠物窗口（透明 / 无边框 / 不占任务栏 / 置顶或置底）
- [ ] 精灵图播放器（`QTimer` + `paintEvent` 帧矩形裁剪）
- [ ] 动作清单加载与懒加载缓存
- [ ] 主题切换与设置面板
- [ ] 应用样式表（`stylesheet/`，QSS 驱动，Light / Dark / Atom One Dark 同步）
- [ ] 国际化（`i18n/` 的 `.ts` / `.qm`，`lupdate` / `lrelease` 接进构建）
