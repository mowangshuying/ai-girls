# ai-girls

Q版ai-girls，在桌面上养一只会动、会记住你的桌面宠物。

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
| 配置 | config.json | 可执行文件同级 `config/config.json`，不写注册表：窗口位置、显示缩放、置顶状态、界面语言、主题、长期好感度（当前动作刻意不持久化，否则时节表会被永久压制） |
| 聊天记录 | chat-history.json | 可执行文件同级 `config/chat-history.json`：跨会话记住对话（最新 500 条，最旧的先忘），删掉文件即重新开始 |
| 国际化 | Qt Linguist（.ts / .qm） | FluentUI 自带 zh-CN / en-US |

## 第三方依赖：FluentUI

以 submodule 形式固定在 `3rdparty/FluentUI`，当前指向 `58902dd1`（`1.0.9-26-g58902dd1`）。

> 应用层已引入 FluentUI：托盘菜单使用 `FluPMenu` / `FluAction`，主窗口 `AiGirls` 继承 `FluFrameLessWidget`（framelesshelper 无边框），因此同时链接 `FluentUI::Controls` 与 `FluentUI::Utils`（代码直接使用 `FluStyleSheetUtils`、`FluIconUtils` 等工具类）；精灵窗与头顶三圆钮本身仍是原生 `QWidget`，主题切换能力按需接入。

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
add_subdirectory(3rdparty/FluentUI EXCLUDE_FROM_ALL)
```

> 它的 `examples` 目录没有构建开关，`EXCLUDE_FROM_ALL` 只是不让它进默认目标；编译本项目时请显式指定目标：`cmake --build build --config Debug --target ai-girls`。

> FluentUI 自身另有 `3rdparty`：framelesshelper、qwindowkit、qscintilla、qrcode、cmark、Qt-Advanced-Docking-System，全部以源码方式参与构建。

## 第三方参考源码：insoulforge

以 submodule 形式固定在 `3rdparty/insoulforge`，当前指向 `09f96c68`（`v1.8.0-3-g09f96c6`）。它是本项目「情感与记忆」设计（好感度、逐步遗忘、置信度兜底）的参考项目，**只作源码对照，不参与构建、不被链接、不随产物分发**（上游是 AGPL-3.0-only 的独立聊天机器人应用）。克隆后用 `git submodule update --init 3rdparty/insoulforge` 取回；不取回也不影响构建与运行。

## 目录结构

```
.
├── 3rdparty/FluentUI/     # submodule：Qt Fluent 组件库
├── 3rdparty/insoulforge/  # submodule：只读参考源码（情感与记忆的设计来源），不进构建
├── src/                   # 应用源代码（桌宠窗口 / 精灵图播放 / 动作清单解析）
├── CMakeLists.txt         # 应用层构建（Qt6 Widgets + FluentUI::Controls / FluentUI::Utils）
├── i18n/                  # 国际化翻译 .ts / .qm（en-US 目录；zh-CN 是源语言，无目录）
├── stylesheet/            # 应用 QSS 样式表（light / dark / atomOneDark 三套，构建时嵌入 :/stylesheet/）
├── res/                   # 资源目录：运行期素材 + 构建期 Windows 资源
│   ├── app.ico            # exe 图标（qianwen 娘角色帧，由 scripts/make_icon.ps1 从精灵帧生成）
│   ├── app-icon.png       # 窗口/任务栏图标源图（构建时嵌入 :/app/app-icon.png）
│   ├── versioninfo.rc.in  # PE 版本元信息模板（版本号单一来源是 CMake）
│   └── pets/qwen/         # 通义千问娘动作包（106 个 WebP 精灵图）
│       ├── manifest.json  # 动作清单：帧数 / 行列 / fps / 尺寸 / sha256
│       ├── name-map.json  # 中文动作 id → 英文文件名 slug
│       └── ATTRIBUTION.md # 素材署名
├── scripts/
│   ├── design_icon.ps1    # 备选：原创矢量徽标生成器（紫渐变圆角方块 + 六蓗白花 + 笑脸），当前未作为程序图标
│   ├── fetch_pet_anims.py # 动作包抓取脚本（Python 3 标准库）
│   ├── make_icon.ps1      # 程序图标生成器：从 qianwen 精灵帧裁剪生成 app.ico（角色包围盒 → 多尺寸 PNG → ICO）
│   └── package.ps1        # Windows 发布打包（windeployqt + MSVC 运行库 + 自包含校验）
├── RELEASE-NOTES.txt      # 随产物分发的发布与许可说明（必须留在仓库根目录）
└── .gitattributes         # *.webp binary
```

## 运行

```powershell
$cmake = 'C:\Qt\Tools\CMake_64\bin\cmake.exe'
& $cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.9.0/msvc2022_64
& $cmake --build build --config Debug --target ai-girls

$env:PATH = "C:\Qt\6.9.0\msvc2022_64\bin;$env:PATH"   # 否则 Qt DLL 找不到
build\bin\Debug\ai-girls.exe
```

默认在屏幕右下角显示通义千问娘的动作：左键拖动（角色有专门的拖拽反应动作）、右键呼出三枚圆钮围在她四周——对话在她左、设置在她右（都在她脚边、紧贴身子），退出独自居中在她脚下，三点连成尖朝下的三角形（点任何别处即收起，包括三角中间那块空地）：设置打开 `AiGirls` 主窗口（左侧 FluentUI 导航栏 + 角色页（五档大小选择 + 点击穿透/始终置顶开关）+ 动作页 + 会话页 + 设置页（应用主题 浅色/深色/Atom One Dark 切换、界面语言 简体中文/English 切换、关于与版本信息，切换即时生效并持久化；主题与标题栏那个循环按钮是同一个开关的两张脸，任一处改动另一处同步）；完整菜单——暂停动画 / 切换动作 / 大小 / 始终置顶 / 退出应用，动作按清单里的分类分子菜单，超出当前屏幕可用高度的分类会自动拆成「分类 · 1/2」式分页子菜单——仍可从托盘图标右键打开），对话会弹出头顶的输入气泡：打一行字回车，头顶只出现她回答的那只带指针气泡（你那句话不再回显，两边都能在「会话」页看到），说完按她说了多少行自动收起（约 2 秒底 + 每行 0.7 秒，最长 6 秒；鼠标停在上面也不会续期——要一直看就去「会话」页），输入泡（与她的回复泡同色）里一行排着输入框与展开、发送、关闭三个同款扁平钮（发送在回复进行中就是停止钮，只换字形）（展开把长对话交给主窗口「会话」页，两处共用同一段记忆），退出直接结束应用、`Esc` 关闭、`空格` 暂停或继续；放置 45–90 秒无操作会随机播放一段待机动作，播完自动交还基础动作。不指定 `--action` 时开场动作由 `src/Behavior.cpp` 的时节表决定（例如隆冬为「隆冬堆雪人」），显式指定 `--action` 一律优先。

窗口位置、显示缩放、置顶状态、界面语言，以及 FluentUI 的主题偏好，全部持久化在可执行文件同级的 `config/config.json`（一个文件，不写注册表；文件不存在时按默认值启动），下次启动自动恢复（保存位置已不在任何屏幕内时回落到右下角）；聊天记录单独存在 `config/chat-history.json`（最新 500 条，跨会话记忆，删掉该文件即从头认识你）；她还会把你说的重要的事写进长期记忆（`config/memory.json`，档案与记录两类、合计最多 140 条，重启后她依然记得）；她也会在合适的时候主动跟你搭句话（清晨问早、久别想念，深夜绝不出声；不想被打扰时暂停动画即可）；右键菜单的「哄睡」让她睡下——睡着时完全安静（不自己表演、不主动搭话，只循环播放「原地小憩沉眠」），点她一下/双击/长按或再点菜单「叫醒」都会醒来，还会播一段「打瞌睡被惊醒」；深夜（23 点后渐困、0–6 点最安静）自主表演更稀，也更偏向小憩、哈欠、伸懒腰这类安静动作；她较长的回复会在头顶气泡里分成几段展示，方便读完；聊了一阵后，她还会自动把值得记的事整理进长期记忆（需要已配置模型；未配置就不会发生任何请求）；她会定期请模型把长期记忆纠错、去重、精简（越整理越少才被接受，失败则原样保留）；你提到过的约定与未完成的事，她会在合适的时机主动问一句进展（深夜不会）；当前动作刻意不持久化，她还有长期好感度（`pet/affinity`，0–100，初始 50）：轻点、摸头、长按、轻放会加分，被甩到屏幕边、连点太多次会扣分，一整天没理她会忘掉一点；好感高时更常自己逗猫、挥手，低时更常傲娇、不耐烦。把 `config.json` 里的 `pet/affinityEnabled` 设为 `false` 即关闭（分数保留，重开不补算关闭期间的变化）。她自己决定做什么时是加权抽签：连续自己表演不超过 3 拍，忙不过来时把想做的留到下一拍，拿不准就干脆不动。系统托盘区有程序图标：单击把宠物找回视野，右键打开与角色同一份菜单。重复启动的第二个实例会被拒绝并退出（`--menu-shot` / `--menu-tree` 等自检模式不受此限）。

命令行参数：

| 参数 | 说明 |
| --- | --- |
| `--pack <id>` | 动作包，默认 `qwen` |
| `--action <slug 或中文名>` | 动作；未指定时由 `src/Behavior.cpp` 的时节表决定开场动作（无匹配时节才回落到 `move-crab-walk` 螃蟹走路），显式指定一律优先 |
| `--scale <0..1>` | 显示尺寸比例，默认 `0.32` |
| `--decode-scale <0..1>` | 解码缩放，默认 `0.5`（越小越省内存） |
| `--res-dir <path>` | 覆盖资源根目录（默认取可执行文件旁的 `res`） |
| `--list-actions` | 列出清单里全部动作后退出 |
| `--dump-frame <N> --out <png>` | 导出单帧 PNG，用于核对裁帧对齐 |
| `--menu-shot <png>` | 把右键菜单渲染成 PNG 后退出，用于核对菜单样式与图标 |
| `--head-menu <png>` | 把头顶三圆钮（对话 / 设置 / 退出）渲染成 PNG 后退出，用于核对圆盘几何与字形 |
| `--menu-tree` | 打印右键菜单的分页结构后退出（纯文本，offscreen 可跑，用于核对小屏拆分） |
| `--menu-max-rows <n>` | 覆盖菜单每屏行数预算（默认按主屏可用高度自动，配合 `--menu-tree` 自检） |
| `--chat-bubble <png>` | 把头顶对话气泡的两种状态（回复态 + `-composer` 后缀的输入态）渲染成 PNG 后退出，用于核对气泡外形与指针；文字为内置样例，不发任何请求 |
| `--verify-assets` | 逐个校验动作包精灵图的存在与 sha256 后退出（只读，106 张约 5 s，异常退出码 6） |
| `--schedule-trace <n>` | 离线跑 n 拍自主行为调度后退出：逐拍打印动作或「继续待机」、置信度与连续拍数，校验「不会连续 4 拍自己表演」（违反则退出码 7）；可配 `--affinity <0-100>`、`--seed <n>` 与 `--hour <0-23>`（钟点，默认当前钟点；深夜钟点可复现安静倾斜），同种子输出可复现，不创建窗口 |
| `--sleep` | 启动即哄睡（真实窗口自检：睡着=完全安静，点她一下叫醒；日志打「哄睡/醒来」） |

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
| 分类 | 吃喝 / 待机 / 移动 / 玩耍 / 工作状态 / 碎碎念 / 时节 / 余额 / 拖拽 / 情绪 / 才艺 / 起居（共 12 类） |

清单的 `sha256` 已接入运行期校验：解码时不符只告警、不阻断播放；`--verify-assets` 做全量严格校验（存在 + 哈希，任何异常退出码 6）。

> **性能提示**：单张精灵图解码后约为 5120 × 5400 RGBA ≈ 105 MB，冷解码实测约 1.4 s。应用侧已按"后台线程解码 + 3 张常驻缓存（钉住基础动作与拖拽反应）+ 默认 0.5 解码缩放（常驻约 26 MB/张）"实现；切勿改回 GUI 线程同步解码，或一次性载入全部动作。

## 授权与合规

- **insoulforge：AGPL v3**。仅作只读参考子模块（不进构建、不链接、不随产物分发），产物不承担其许可义务；不得把它的代码复制进本仓库。
- **FluentUI：LGPL v2.1**。其 `FluentUI::Controls` / `FluentUI::Utils` 均为 **STATIC** 目标，且 `controls` 以 PUBLIC 方式链接 **qscintilla（GPL v3）** 与 **Qt-Advanced-Docking-System（LGPL v2.1）**。本项目**已确定静态链接** `FluentUI::Controls`，因此这两个依赖的许可证会随产物一起传播：只能以非商业形态分发，发布时需随附各自的许可证文本与获取源码的途径。
- **动作包素材：禁止商用，且必须保留署名**（上游 `dsh-pet`、`hunmer/aboutme-pets`，详见 `res/pets/qwen/ATTRIBUTION.md`）。项目不得以收费或商业分发形态发布。
