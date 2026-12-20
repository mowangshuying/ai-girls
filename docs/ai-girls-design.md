# ai娘 · 桌宠交互逻辑与动作编排设计

> 交付性质：**纯设计，不含实现**。本文档不修改仓库任何文件。
> 另一个会话正在改动 `src/Pet.cpp` / `src/Pet.h`（行走功能在途），本文档全程只读仓库，
> 落地顺序依赖见 §6.2，避免两边互相覆盖。
>
> **结构注记（2026-12-13）**：`src/Pet.cpp` 已按主题拆分——语音链路在 `Pet_voice.cpp`、
> 托盘/菜单/表面在 `Pet_menu.cpp`、甩掷物理在 `Pet_fling.cpp`，命令行自检探针在 `CliProbes.cpp`
> （同一个 Pet 类、同一份 `Pet.h`）。文中 `Pet.cpp:行号` 均为盘点时刻的旧坐标（同 §3 表注先例），
> 函数语义归属不变，实现位置以代码为准。

---

## 0. 一句话设计主张

> ## ⚠ 定位（最高约束，先读这条）
>
> **本项目是 ai 娘桌宠与有限助手。操作能力始终有限 —— 永久，任何阶段都不放宽。**
>
> 桌宠唯一允许的"操作"是**操作它自己**：移动自己的窗口、播自己的动作、表达自己的情绪、
> 记住与用户的互动、在自己的气泡里说话。
> **不操作电脑、不读写用户文件、不执行命令、不改用户持久设置、不联网搜索、不做任务管理。**
>
> **联网例外（2026-12-17 用户裁定，定位扩展为「桌宠 + 助手」）**：她可以在对话里用
> **fetch 工具抓取网页**（`{{fetch:网址}}`，仅 http/https，fetch-only 不做搜索，
> 工程与安全条款见 §13.2-D）——这是唯一放开的联网能力；除此之外"不联网取内容"照旧成立。
>
> 能力清单来源是 **Coopanion**（手感与交互）与 **insoulforge**（情感与记忆），
> **不是** lite-harness 的 agent 组件表 —— 后者只借**工程纪律**（fetch 工具的实现是
> 2026-12-17 用户裁定下的例外，见 §13.2-D）。
>
> **完整硬边界、能力清单、三项目分工、定位漂移警戒信号见 §13。该章优先级高于本文所有其它章节。**
>
> 每条新能力的唯一判据：**它让宠物更像活的陪伴，还是让它更有用？前者可做，后者不做。**
> （2026-12-17 例外：fetch 抓取由用户裁定放开，判据细则见 §13.4。）

现有桌宠的播放架构（base 循环 + override 借用舞台）是对的，**问题不在播放层，在"谁来决定播什么"这一层缺失**：
106 个动作里 81 个只能靠用户手动从菜单选，自主行为只覆盖 11 个；交互只有"拖拽"一种语义，
没有"轻点/逗弄/捧起"的分级。本设计补两样东西——**动作语义层**（让机器知道每个动作该怎么用）
和**编排器**（让宠物自己决定下一步做什么），并把交互从"按下即拖拽"拆成五级手势。

> **修订说明（一）**：参考 `Pal-AI-Lab/Coopanion`（同类桌宠）与 `DreamDonghao/insoulforge`（C++23 Agent 架构）后，
> 本设计增补了第三层——**边界层**（点击穿透 / 权限分级 / 全局忙感知 / reduce-motion），
> 即"宠物何时该安静、何时该让路"。取舍分析见 **§9**，12 项增补见 **§10**，修订后的落地顺序见 **§11**。
> 手势由五级扩为**六级**（新增 Pat 摸头）。
>
> **修订说明（二）**：参考本项目所有者的自家仓库 `mowangshuying/lite-harness`
> （**同栈同作者**：Qt 6.9.0 msvc2022_64 + FluentUI 子模块 + 三主题 QSS + 中文源/en-US 译文）后，
> 增补第四层——**工程纪律层**（纯函数单测 / 配置单源 / 渐进披露 / fail-closed / 持久账本 / 空转不发声 / 文档权威分级），
> 见 **§12**。其中**七项零网络零模型、近期即可落地**，且填补了本项目「无测试、无 lint、无 CI」的最大缺口
> （**该缺口已填**：单测骨架 2026-12-08 落地并接进 ctest，见 §12.3；仍然无 lint、无 CI）。
> **注意：lite-harness 是编码 Agent 框架，只借它的工程纪律，不借它的 agent 架构**（§12.2 已列明不借清单）。
>
> **修订说明（三）· 定位纠正**：用户明确裁定「操作能力始终有限，能力参考 insoulforge 与 Coopanion，
> 本项目定位仅仅为 ai 娘桌宠」。据此新增 **§13**（能力硬边界 / 能力清单 / 三项目分工 / 漂移警戒），
> 并修订 §12.2（lite-harness 降为工程纪律参考）、§12.11（操作能力**永久**有限，非分阶段可放宽）、§8（定位置顶）。
> **§13 是全文最高约束。**
>
> §1–§8 为基于本仓现状的原始分析，保留不改；凡被增补修订之处，§10 内均标 ★ 并注明修订了哪一节。
> **章节冲突时的权威等级见 §12.10**：**§13 定位与能力边界** > 实测事实（§1/§3.5）> §10 修订 > 原始设计 > 参考取舍。

---

## 1. 现状盘点（只读核实，带行号）

### 1.1 播放架构（两层，设计保留）

| 机制 | 位置 | 事实 |
|---|---|---|
| `baseFile_` | `Pet.cpp:784` `setSheet()` | 无限循环；是菜单 CheckMark 标记对象、窗口标题、托盘图标/tooltip 的唯一来源 |
| `overrideFile_` | `Pet.cpp:683` `beginOverride()` | 临时借用舞台；`overrideLoops_` 决定"播一轮交还"还是"循环到显式停止" |
| 交还判据 | `Pet.cpp:855` `onTick()` | `next == 0 && !overrideFile_.isEmpty() && !overrideLoops_` → `endOverride()` |
| 意图仲裁 | `Pet.cpp:586` `requestSheet()` | `Wanted{None,Base,HandBack,OverrideOnce,OverrideLoop}`，最新意图胜出 |
| 优先级 | 注释 `Pet.h:118` | 用户显式选择 > 拖拽 > 时节/待机 |
| 冷解码 | `Pet.cpp:610` | ~1.4 s，后台单线程 `decodePool_`；缓存容量 3，只钉 `baseFile_` + `dragFile_` |
| 行走武装点 | `Pet.cpp` `applySheet()` | `walkPendingFile_` 匹配才 arm；**位移 = 语义速度档 × 真实时间**（`QElapsedTimer`，终点是距离不是轮数），且**只在迈步窗口内积分**（见 §3.2 相位门控），脚底锁定 |

### 1.2 交互入口（现状全量）

| 输入 | 现状行为 | 位置 |
|---|---|---|
| 左键按下 | **立即** `dragging_=true` + `playOverride(dragFile_, true)` 循环 | `Pet.cpp:929` |
| 左键移动 | 无条件 `move()`，**不夹边界** | `Pet.cpp:957` |
| 左键松手 | `beginFling()` 测速；≥250 px/s 甩出，否则交还 + `saveState()` | `Pet.cpp:968` |
| 右键 | `HeadMenu::popUp()` 三圆钮（对话=QToolTip 占位 / 设置开主窗 / 退出） | `Pet.cpp:1380` |
| Esc | `close()` → `closeEvent` → `qApp->quit()` | `Pet.cpp:1391` |
| Space | `setPlaying(!playing_)` | `Pet.cpp:1391` |
| 托盘单击/双击 | `bringPetToView()` | `Pet.cpp:425` |
| 托盘右键 | 同一个 `FluPMenu`（暂停 / 切换动作 106 / 大小 / 置顶 / 退出） | `Pet.cpp:406` |
| **双击宠物** | **无**（没有 `mouseDoubleClickEvent`） | — |
| **悬停** | **无**（没有 `enterEvent`/`leaveEvent`/`WA_Hover`） | — |
| **长按** | **无**（按下即拖拽） | — |
| **滚轮** | **无** | — |

> **本表是 2026-12-07 的只读快照，按文档纪律保留不改**（§0：「§1–§8 为基于本仓现状的原始分析，保留不改」）。
> 但其中多行**已被后续落地推翻**，现状以 AGENTS.md「仓库现状」章为准：右键「对话」钮已从 `QToolTip`
> 占位变成真气泡 `PetChatBubble`（2026-12-09）；`Esc` 在气泡开着时**先收气泡**再退出；滚轮已绑定档位调大小
> （§10.3，2026-12-08）；轻点/双击/长按已由六级手势分类器接管（§4.1 / §10.1，2026-12-08）。
> 表里的"无"是**当时的缺陷清单**，不是待办路线图 —— 待办看 §11.1。

### 1.3 素材事实（已核实）

- 106 个动作，12 个 category：吃喝 21 / 待机 8 / 移动 4 / 玩耍 24 / 工作状态 9 / 碎碎念 2 / 时节 14 / 余额 6 / 拖拽 1 / 情绪 9 / 才艺 4 / 起居 4。
- **全部 120 帧 @ 12 fps = 10.0 s 一轮**，几何全部 640×360 / 8×15（python 逐条核对，`Counter` 唯一值）。
- 自主行为实际只用到 **11 个**：待机 8（`idlePool_`）+ 拖拽 1（`dragFile_`）+ 移动 2（`walkPool_`）。
- **81 个完全闲置**，只能手动选：吃喝 21 / 玩耍 24 / 工作状态 9 / 碎碎念 2 / 余额 6 / 情绪 9 / 才艺 4 / 起居 4（79 个整类）+ 移动类落选的 `move-spin-360`、`move-run-turn-left`。
- 时节 14 个只在**启动时**决定 base（`seasonalPickForDate` 唯一调用点 `main.cpp:258`），运行中跨日/跨节不换。
- 自主行为选素材靠**文件名前缀白名单**（`Pet.cpp:458` `collectBehaviourActions()`），不读 `category` 字段；`category` 只用于菜单分组。

---

## 2. 十个核心问题（设计要解决的）

| # | 问题 | 证据 | 后果 |
|---|---|---|---|
| 1 | **10 s 硬时长 vs 轻交互** | 106 动作全 10.0 s；`onTick()` 只在整轮结束交还 | 轻点一下也要占用舞台 10 s，反馈过重，交互被淹没 |
| 2 | **按下即拖拽，没有"点击"语义** | `mousePressEvent` 立即 `dragging_=true` | 想"摸一下"得到的是"被拎起来"；冷解码 1.4 s 内松手还会丢弃反馈，表现为"没反应" |
| 3 | **81/106 动作闲置** | `collectBehaviourActions()` 只收 `drag-`/`idle-`/两个 move | 素材包 76% 的内容用户不手动翻菜单就永远看不到 |
| 4 | **busy 判定三份拷贝**（已解决 2026-12-10） | 原三份手抄：idle beat、`startWalk()`、`scheduleIdleBeat()`（表中旧行号 `:244`/`:499` 已随代码漂移失效） | 已归一为 `Pet::isBehaviourBusy()` 单一真值；特有条件留在调用点（startWalk 加暂停闸/空池，idle beat 加 pending-gait 窗口），行为不变 |
| 5 | **walk 频率是 idle 的 3–4 倍**（已消解 2026-12-12） | walk 15–20 s vs idle 45–90 s | 自主行走已整体移除（用户裁定：待机无需自己独立行走），问题不复存在；走动只剩模型 walk 工具触发 |
| 6 | **注意力只重置 idle，不重置 walk**（已解决 2026-12-10） | 原仅 idle 被重置，`walkTimer_` 无人碰 | 已由 `Pet::noteUserAttention()` 在 13 个交互点成对重置两个倒计时；调度自循环（暂停分支/构造初始武装/beat 末尾）仍只推 idle——节奏不是注意力 |
| 7 | **时节只启动生效**（已消解 2026-12-12） | `main.cpp:258` 唯一调用点 | 时节表已退出启动认领（用户裁定：待机只用待机类动作，`season-*` 不再占据 base）——时节动作改由动作页/display 触发，运行期编排仍属 §5.3 规划 |
| 8 | **无冷却/防重复** | idle 池 8 个纯均匀随机 | 可能连续两次同一个动作，像卡带 |
| 9 | **无情绪连续性** | 所有反馈都是"播一个表"，无累积状态 | 一直点它只会无限重复挥手，没有性格后果 |
| 10 | **朝向注释自相矛盾** | `applySheet():727` 说"表朝左、向右镜像"；`paintEvent():920` 说"表朝右、向左镜像"；代码 `mirrored_ = (walkDir_ > 0)` 支持前者 | **已定论并统一**（2026-12-07 导出图核对，见 §3.4）：`crab-walk`/`run-turn-left` 都是 3/4 `Left`，向右移动时镜像 |

附带两处**名实错位**（语义层要纠正）：
- `move-float-step` 中文名"**原地**漂浮踏步"，却被放进 `walkPool_` 当平移用 → 需目视核对；若真是原地踏步，会出现"原地踏步却在滑行"。
- `mutter-screen` / `mutter-wiping-desk` 属"碎碎念"类，但因前缀是 `mutter-` 不是 `idle-` 而完全闲置；反之 `idle-blank-mutter`（碎碎念-发呆碎碎念）属"待机"类却被自主使用。**前缀白名单脆弱性的直接证据**。

---

## 3. 动作合理化：五维语义标签

### 3.1 为什么不能直接用 `category`

`category` 是**给人看的菜单分组**，不是**给机器看的调度依据**。反例：
- "待机"类里 `idle-breathing` 可循环当 base，`idle-startled-awake` 只能被交互触发 —— 同类不同用法。
- "移动"类里 `crab-walk` 要平移，`spin-360` 只能原地 —— 同类不同位移。
- "吃喝"类里 `eat-breakfast` 该在早上出现，`eat-snacks-heartily` 随时可以 —— 同类不同触发源。

所以引入**与 category 正交的语义标签**，落在一张可手改的表里（对齐 `Behavior.cpp` 的 `kWindows` 风格：纯数据、注释说明、不引入新依赖）。

### 3.2 五个维度

| 维度 | 取值 | 含义 | 判定方式 |
|---|---|---|---|
| **Playback** | `Loop` / `Once` | 能否无限循环当 base | **人工核对首尾帧能否无缝衔接**，不能靠 category 猜 |
| **Motion** | `InPlace` / `Translate` / `Pivot` | 原地 / **被授权携带窗口位移**（不是"素材自带位移"，见下条实测） / 原地转身旋转 | **人工核对**，结论落在代码侧语义表（`Pet.cpp`，按 `file` slug 为键，**不写进 `manifest.json`**——那文件由抓取脚本整体重写）；`Translate` 才允许移动窗口，且**必须再标出迈步窗口**（见「相位门控」条） |
| **Facing** | `Left` / `Right` / `Front` | 表里角色朝哪 | **需目视核对**（见 §3.4），`Front` 强制不镜像 |
| **Trigger** | `Ambient` / `Reactive` / `Scheduled` / `Stateful` | 谁能触发它（可多标签） | 语义判断，见 §3.3 全量表 |
| **Length** | 由 `frames/fps` 算 | 一轮时长 | **不手填**，当前全为 10.0 s |

关键规则：
- `Loop` 是"可当 base"的**资格**，不是"必须当 base"。`Once` 动作永远只能借舞台。
- `Translate` 必须配 `Facing`，否则会出现太空步（现有 walk 已用镜像解决，设计把它提升为全局状态）。
- `Pivot` 播完可能翻转朝向，是 `spin-360` 的独立语义 —— **不塞进 walk 池**，它不产生位移。（`run-turn-left` 原记 PV，已因「名字含奔跑 + 实测是左冲折返环」改判为 TR 短冲刺档，见 §3.3）
- **实测前提（2026-12-07 用像素复核确立，`--gait-metrics` 可复现）**：本包**所有**表的逐帧身体重心整轮净位移都是 0（±1 px 噪声），包括 `crab-walk`。即**没有任何素材会自己前进**，`Translate` 只是「授权它携带窗口平移」的语义标签，位移量必须由**语义速度 × 真实时间**给出，绝不能从像素帧差反推 —— 早期实现照脚掌滑移给位移（≈1.3 px/s），观感就是"原地挪不动"。
- **相位门控（不允许站着滑行）**：`Translate` 只授权「**在迈步的那几帧**」携带窗口平移，不是整轮都可以动。素材普遍带有站定的起势与收势段，在那段平移窗口 = 脚不动人滑行，观感比原地挪不动更糟，**明确禁止**。因此语义表的 `Translate` 行必须同时标注**迈步起止帧**，窗口外只播动画。判定手段：**逐帧身体 alpha 重心差分**（站立帧 < ~0.4 px/帧，迈步帧 1.4~3.0 px/帧）+ 导出帧目视核对脚部；**不能**拿整帧 RGB 能量的活动区间（`--gait-metrics` 里的活动区间）当门控依据 —— `crab-walk` 它给 `2-105`，会把「折扇起势」误算成活动段。另注：帧窗口是按当前素材包的 `frames=120` 标定的，换素材包必须重新核对。
- **行程长度与速度档配套**：单次位移 = 可用屏宽 × 分档比例，散步 `0.15~0.33`、短冲刺 `0.07~0.12`（2026-12-07 由 `0.25~0.55` / `0.12~0.20` 统一缩到 0.6 倍 —— 原值每两分钟就把整个桌面横穿一趟，太赶）。预算 ÷ 速度 = 纯位移时长（1920 屏 + 默认 0.32 档：散步 2.3~5.2 s、短冲刺 0.35~0.6 s），两者必须一起调：**位移时长要落在迈步窗之内**，否则会出现"预算还没走完、动画已经收势站定"的挂起等待。
- `Stateful` 动作**永不进随机池**（见 §5.6 余额处置）。
- `Length` 全 10 s 是硬约束，直接推导出 §4.4 的"可截断 override"。

### 3.3 106 动作全量归类表

> 记号：`L`=Loop `O`=Once；`IP`=InPlace `TR`=Translate `PV`=Pivot；
> `A`=Ambient `R`=Reactive `S`=Scheduled `ST`=Stateful。Facing 统一待核对（§3.4）。

#### 吃喝 21（eat-*）— 全部 `O / IP`

| 动作 | Trigger | 编排条件 |
|---|---|---|
| `eat-breakfast` 吃早餐 | S | 06:00–09:00 |
| `eat-lunch` 吃午餐 | S | 11:30–13:00 |
| `eat-dinner` 吃晚餐 | S | 17:30–19:30 |
| `eat-mid-autumn-mooncake` 中秋赏月吃月饼 | S | 中秋窗口 |
| `eat-zongzi` 吃粽子 | S | 端午窗口 |
| `eat-tangyuan` 吃汤圆 | S | 元宵窗口 |
| `eat-qingtuan` 吃青团 | S | 清明窗口 |
| `eat-laba-congee` 吃腊八粥 | S | 腊八窗口 |
| `eat-chongyang-cake` 吃重阳糕 | S | 重阳窗口（与 `season-cornel-chrysanthemum` 同期） |
| `eat-rice-cake` 吃年糕 | S+A | 冬/春节加权 |
| `eat-dumplings` 吃饺子 | S+A | 冬/春节加权（2026-12-08 补：本表标题写 21 行而原表只有 20 行，漏的就是这条。归 S+A 而非纯 S——`Behavior.cpp` 的节令窗口表没有专属"饺子窗口"，纯 S 会永久抽不到） |
| `eat-hairy-crab` 吃大闸蟹 | S+A | 秋加权 |
| `eat-watermelon` 吃西瓜 | S+A | 夏加权 |
| `eat-melting-ice-cream` 吃冰淇淋融化 | S+A | 夏加权 |
| `eat-hotpot` 涮火锅 | S+A | 冬加权 |
| `eat-longevity-noodles` 吃长寿面 | S | 生日（需用户设定，无数据源则不进池） |
| `eat-snacks-heartily` 大口吃零食 | A | 随时 |
| `eat-snatch-snacks-caught` 偷吃零食被抓住 | A+R | 自主偷吃；**正在吃时被点击**则作反应 |
| `eat-tokens` 吃Token | A | 工作时段加权（与 work-* 同情境） |
| `eat-tanghulu` 吃糖葫芦 | A | 冬加权 |
| `eat-plain-rice` 吃白饭 | A | 低权重（语义弱，兜底用） |

#### 待机 8（idle-*）

| 动作 | Playback/Motion | Trigger | 备注 |
|---|---|---|---|
| `idle-breathing` 待机呼吸休闲 | **L**/IP | A | **默认 base**（2026-12-07 落地：`main.cpp` 的 `kDefaultAction` 已从 `move-crab-walk` 改为此项 —— 让宠物**站着时播走路循环**正是"待机原地不动/像坏掉"的观感来源）|
| `idle-humming` 悠闲哼歌 | **L**/IP | A | base 候选 |
| `idle-dozing` 原地小憩沉眠 | **L**/IP | A+S | 夜间加权；`Sleeping` 状态的 base |
| `idle-looking-around` 东张西望 | O/IP | A+R | 悬停≥1.2 s 的"注意到你" |
| `idle-yawning` 哈欠连天 | O/IP | A+S | 夜间/久坐加权 |
| `idle-stretching` 超大伸懒腰 | O/IP | A | 久坐后加权 |
| `idle-startled-awake` 打瞌睡被惊醒 | O/IP | **R** | **只**在睡眠中被点击触发 |
| `idle-blank-mutter` 碎碎念-发呆碎碎念 | O/IP | A | 归"碎碎念"情境而非"待机"情境 |

#### 移动 4（move-*）

| 动作 | Playback/Motion | Trigger | 备注 |
|---|---|---|---|
| `move-crab-walk` 螃蟹走路 | L/**TR** | A | **唯一持续平移**，`walk` 档；实测身体跨度 17.1 但整轮净漂移 −0.8（单位=单帧原生像素）→ 素材自身不前进，位移全由窗口平移给。Facing=**Left**（正面偏左 3/4，向右移动时镜像，见 §3.4）。**迈步窗口 f14-f102**：f0-f13 是折扇起势（双脚并拢）、f103-f119 是收势站定，窗口外不许平移 |
| `move-float-step` 原地漂浮踏步 | L/**IP** | A | 核对完成：身体跨度仅 2.9、净漂移 +0.6 → **确为原地**，按原计划退出 walk 池 |
| `move-spin-360` 小幅度原地360度旋转展示 | O/**PV** | A | 当前闲置；原地炫技，播完朝向可能翻转（跨度 35.9 / 净 0.0）|
| `move-run-turn-left` 原地左转奔跑 | L/**TR**(短冲刺) | A | 原记 PV，**已改判为 TR 的短冲刺档**：名字含「奔跑」，实测跨度 39.0 来自「左冲 + 折返转身环」（净 +0.2），身体朝向 3/4 **朝左** → 用 `run` 档速度 + 约 0.07~0.12 屏预算程（2026-12-07 由 0.12~0.20 缩到 0.6 倍，与散步档同步）、播一轮交还 base（列值 `L` 是"循环资格"而非义务，§3.2 —— 与播一轮不矛盾，原注"按 Once 播一轮"措辞作废），位移由窗口给，折返弧只作振幅。**迈步窗口 f6-f111**：f0-f5 站定起势、f112-f119 站定收势 |

#### 玩耍 24（play-*）— 全部 `O / IP / A`，长表演

| 动作 | 额外 Trigger / 编排备注 |
|---|---|
| `play-petting-cat` 撸猫 | 高权重（亲和） |
| `play-tap-desk` 原地敲击桌面互动 | +R：轻点备选 |
| `play-jump-grab-overhead` 原地跳跃抓碎头顶物品 | +R：双击备选 |
| `play-gravity-squat` 原地重力下蹲压缩 | +R：甩出落地备选 |
| `play-game-rage` 玩游戏气急败坏 | +R：连点疲劳最高档备选 |
| `play-juggling-3-balls` 三球抛接 | A |
| `play-gomoku` 下五子棋 | A（久坐情境加权） |
| `play-fan-dance` 优雅折扇舞 | A |
| `play-summon-flowers` 凭空生花 | A |
| `play-animals-around` 动物环绕 | A |
| `play-rubiks-cube` 原地专心玩魔方 | A |
| `play-toy-car` 原地蹲下玩玩具汽车 | A |
| `play-dove-trick` 变鸽子 | A |
| `play-blow-balloon` 吹气球 | A |
| `play-badge-sparrow` 徽章灵雀现世 | A |
| `play-card-trick` 扑克魔术 | A |
| `play-fan-bubbles` 折扇吹泡泡特效 | A |
| `play-spinning-top` 抽陀螺 | A |
| `play-kite` 放风筝 | A（春/秋加权） |
| `play-water-gun` 玩水枪 | A（夏加权） |
| `play-swing` 荡秋千 | A |
| `play-butterfly-bee-bloom` 蝴蝶蜜蜂环绕头顶开花 | A（春/夏加权） |
| `play-shuttlecock` 踢毽子 | A |
| `play-rocking-horse` 骑木马 | A |

#### 工作状态 9（work-*）

| 动作 | Playback/Motion | Trigger | 备注 |
|---|---|---|---|
| `work-coding` 写代码 | **L**/IP | A+S | 工作时段（09–12 / 14–18）加权 |
| `work-busy-clicking` 忙碌点按 | **L**/IP | A+S | 同上 |
| `work-pacing` 原地踱步张望 | **L**/IP | A | 名含"踱步"但**原地**，IP 不是 TR |
| `work-thinking-bubbles` 思考冒泡 | O/IP | A | |
| `work-deep-think-mutter` 深度思考碎碎念 | O/IP | A | 归"碎碎念"情境 |
| `work-quick-notes` 轻快记录 | O/IP | A | |
| `work-inventory` 清点归档 | O/IP | A | |
| `work-sighing-sweat` 垂头叹气冒汗 | O/IP | A+R | 久坐/深夜加权 |
| `work-celebrating` 雀跃庆祝 | O/IP | **R** | 任务完成事件（需外部信号，无则不进池） |

#### 碎碎念 2（mutter-*）— `O / IP / A`

`mutter-screen` 对屏碎碎念、`mutter-wiping-desk` 擦桌碎碎念。
**当前因前缀白名单完全闲置**，语义层把它们与 `idle-blank-mutter`、`work-deep-think-mutter` 归入同一"碎碎念情境"共享权重。

#### 时节 14（season-*）— 全部 `O / IP / S`

沿用 `Behavior.cpp` 的 `kWindows` 表（16 个窗口覆盖 14 个 slug），**改为运行期每拍读取**（§5.3）。

#### 余额 6（balance-*）— 全部 `O / IP / ST`

| 动作 | level |
|---|---|
| `balance-empty-pockets` 分文不剩 | 0 |
| `balance-bag-empty` 袋空如洗 | 1 |
| `balance-counting-coins` 数金皱眉 | 2 |
| `balance-bag-normal` 钱袋如常 | 3 |
| `balance-bag-jingling` 金袋叮当 | 4 |
| `balance-bag-full` 钱袋满溢 | 5 |

**永不进随机池**，见 §5.6。

#### 拖拽 1 — `drag-by-cursor` 被鼠标拖拽悬空反馈：`L / IP(跟手) / R`，P4 专用。

#### 情绪 9（emotion-*）— 全部 `O / IP / R`

| 动作 | 触发映射 |
|---|---|
| `emotion-cheerful-wave` 元气挥手 | 轻点首选（debt 0–2） |
| `emotion-curtsy` 淑女屈膝礼 | 轻点备选 |
| `emotion-giggly-tickle` 挠痒咯咯笑 | 双击首选 |
| `emotion-shy-surprised` 害羞惊讶 | 双击备选 |
| `emotion-happy-bounce` 开心跃动 | 长按松手 / 轻甩落地 |
| `emotion-startled` 被吓一跳 | 重甩落地 |
| `emotion-tsundere-angry` 傲娇生气 | 连点疲劳最高档 / 甩出撞边 |
| `emotion-impatient-tap` 合扇敲掌·等待不耐烦 | 连点疲劳中档 / 长久无交互 |
| `emotion-what-to-eat` 是啊，吃什么 | 饭点前 Scheduled + 饭点被点 Reactive |

#### 才艺 4（talent-*）— `O / IP / A`，低权重长表演

`talent-anime-dance` 可爱宅舞、`talent-flute` 吹笛子、`talent-violin` 小提琴演奏、`talent-swing-dance` 轻快摇摆舞。

#### 起居 4（life-*）

| 动作 | Playback/Motion | Trigger | 条件 |
|---|---|---|---|
| `life-morning-brush` 晨间刷牙 | O/IP | S | 06:00–09:00 |
| `life-fan-cooling` 摇扇纳凉 | O/IP | A+S | 夏加权 |
| `life-outfit-tryon` 整体换装试色 | O/IP | A | 低权重 |
| `life-mirror` 照镜子 | O/IP | A+R | 双击备选 |

**核账**：21+8+4+24+9+2+14+6+1+9+4+4 = **106** ✓

### 3.4 Facing 必须目视核对（不能猜）

朝向是镜像的唯一依据，猜错就是太空步。核对方法（现有 CLI 通道，offscreen 可跑）：

```
$env:QT_QPA_PLATFORM = 'offscreen'
& <exe> --action move-crab-walk --dump-frame 0 --out <temp>/crab-0.png
& <exe> --action move-float-step --dump-frame 0 --out <temp>/float-0.png
```

目视角色朝向，填 `Facing`。曾有矛盾：`applySheet()` 注释说表朝左，`paintEvent()` 说朝右。
**2026-12-07 以导出图定论**（帧 0/45/85 并排放大核对，三帧都能清楚看到**两只眼睛** → 不是纯侧视；
但帧 45/85 头与身体**略朝画面左偏（3/4）**、长发向右飘、脚呈迈步姿态 → crab-walk 是「正面偏左 3/4」；
`run-50`：身体明显朝左前倾、一脚后踢、头发向右拖 → 同样是 3/4 `Left`），
两处注释已按此统一：`crab-walk` = `Left`（向右移动时镜像）、`run-turn-left` = `Left`（仅向右移动时镜像）。
取舍（用户拍板「按 3/4 左处理：向右走时镜像」）：若按 `Front` 不镜像，横向平移就是本节开头警告的**太空步**；
镜像的代价是行走那几秒里画面左的折扇与右的小包互换，只在移动期间可见，可接受。

`Front` 的动作（吃饭/弹琴/照镜子等正面表演）**强制不镜像** —— 镜像会把右手持筷变成左手，破坏素材语义。
这是现有"只有 walk 用镜像"没暴露、但全局朝向后必须处理的坑。

### 3.5 补充缺陷 #11（只读核实新发现）

`busy` 判定只检查 `menu_`（`FluPMenu`），**完全没检查 `headMenu_`**：

- `Pet.cpp:239`（idle）与 `Pet.cpp:502`（walk）的判据都是 `(menu_ && menu_->isVisible())`。
- 但右键宠物走 `contextMenuEvent():1380` → `ensureHeadMenu()->popUp()`，弹的是 **HeadMenu**；
  `FluPMenu` 只在托盘右键 / 设置路径弹出。
- 后果：**头顶三圆钮弹着的时候，idle 与 walk 照样触发**，宠物在用户正要点按钮时自己走掉或换动作。

`restartIdleCountdown()` 共 **13 处调用**（`Pet.cpp:240,253,255,389,454,800,913,945,980,1042,1273,1388,1393`），
无一处重置 `walkTimer_` —— 即问题 #6 的量化证据。
  （2026-12-10 已解决：交互点现经 `Pet::noteUserAttention()` 成对重置 idle 与 walk，busy 判定同步归一为 `Pet::isBehaviourBusy()`——见问题清单 #4/#6；上行 13 处的行号是当时的旧坐标。）

---

## 4. 交互逻辑设计

### 4.1 手势分级：把"按下即拖拽"拆成五种意图

核心改动：**按下时不播任何表**，先记录意图候选，由位移与时间分流。

| 手势 | 判定条件 | 语义 | 反馈 |
|---|---|---|---|
| **轻点 Tap** | 松手时未进 Drag/Hold | "摸一下 / 打招呼" | 短情绪反应，可截断 |
| **双击 DoubleTap** | 两次 Tap 间隔 < 350 ms | "逗弄" | 强情绪反应，打断升级 |
| **长按 Hold** | 按住 ≥ 500 ms 且位移 < 6 px | "捧起来看" | `drag-by-cursor` 循环；松手给 `happy-bounce` |
| **拖拽 Drag** | 位移 ≥ 6 px（任何时刻） | "搬位置" | 立即 `drag-by-cursor` 循环，跟手 |
| **甩出 Fling** | Drag 松手时速度 ≥ 250 px/s | "扔出去" | 现有物理 + 落地反应 |

判定流程（无空隙）：

```
按下：pressOrigin_ = globalPos; pressClock_.start(); holdTimer_.start(500);
      stopFling(false); stopWalk();          // 沿用现有打断
      【不播表】
移动：若 |globalPos - pressOrigin_| >= 6px → enterDrag()   // 停 holdTimer_，播 drag 循环
holdTimer_ 到期且未 Drag → enterHold()                      // 播 drag 循环，窗口不动
松手：
  ├─ 已 Drag → beginFling()（沿用现有测速）；未达阈值则交还 + saveState()
  ├─ 已 Hold → 不测速，交还 + emotion-happy-bounce
  └─ 未 Drag/Hold → Tap 分支，【显式短路 fling】
Tap 分支：立即播轻反应；起 doubleTapTimer_(350)
          期间第二次 Tap 到达 → 打断当前反应，升级为双击反应
```

设计取舍与理由：

- **6 px 位移阈值**：触摸板微动/手抖不该被判为拖拽。现有代码按下即 `dragging_=true`，任何微动都 `move()`。
- **单击零延迟，双击是"升级"而非"等待"**：若先等 350 ms 确认单击，每次轻点都要延迟才反馈，手感发黏。
  改为立即反馈 + 第二下打断升级，单击手感不变，双击自然。
- **220 ms 不作为 Tap 的拒绝条件**：只用于双击间隔判定。按住 300 ms 没动再松手仍算 Tap，
  避免"220–500 ms 之间既不是 Tap 也不是 Hold"的判定空隙。
- **Hold 松手不测速**：长按语义是"捧起来看"，手本就静止，测速必然低于阈值；显式短路更清晰，
  且给 `happy-bounce` 而非静默交还，让"捧一下"有回应。
- **Tap 显式短路 fling**：现有 `beginFling()` 要求 ≥2 样本且 span>0，轻点天然不满足，
  但慢速微动可能凑出样本；显式短路杜绝"轻点被误判成轻甩"。

### 4.2 反馈映射：把闲置的 9 个情绪动作接上交互

| 交互 | 首选 | 备选（防重复） |
|---|---|---|
| 轻点（debt 0–2） | `emotion-cheerful-wave` 元气挥手 | `emotion-curtsy` 淑女屈膝礼 |
| 轻点（debt 3–5） | `emotion-impatient-tap` 合扇敲掌·等待不耐烦 | — |
| 轻点（debt ≥6） | `emotion-tsundere-angry` 傲娇生气 | `play-game-rage` 玩游戏气急败坏 |
| 双击 | `emotion-giggly-tickle` 挠痒咯咯笑 | `emotion-shy-surprised` 害羞惊讶 / `life-mirror` 照镜子 |
| 长按松手 | `emotion-happy-bounce` 开心跃动 | — |
| 甩出·轻落地 | `emotion-happy-bounce` | `play-gravity-squat` 原地重力下蹲压缩 |
| 甩出·重落地/撞边 | `emotion-startled` 被吓一跳 | `emotion-tsundere-angry` |
| 拖拽中 | `drag-by-cursor`（循环） | — |
| 睡眠中被点 | `idle-startled-awake` 打瞌睡被惊醒 | — |
| 正在吃时被点 | `eat-snatch-snacks-caught` 偷吃零食被抓住 | — |
| 饭点被点 | `emotion-what-to-eat` 是啊，吃什么 | — |
| 悬停进入 | **无动作**，只转向 + 光标变化 | 悬停≥1.2 s 可给 `idle-looking-around` |

**连点疲劳 `attentionDebt_`（性格连续性的核心）**：

- 每次 Tap `+1`；每 8 s 衰减 1（独立衰减计时器）。
- `debt 0–2` → 友好；`3–5` → 不耐烦；`≥6` → 生气，并进入 **20 s 冷却**。
- 冷却期内 Tap **不播表**，只给最小反馈（窗口轻微抖动 2–3 px 后回位），表达"不想理你"。
- 设计意图：一直点它会有**性格后果**，而不是无限重复挥手。这是"桌宠像活的"与"桌宠是播放器"的分界。

### 4.3 悬停与全局朝向

- `enterEvent` / `leaveEvent`（需 `setAttribute(Qt::WA_Hover)`）：
  - 进入：光标 `OpenHandCursor`（已有），**不播表**（悬停播表太吵）。
  - 悬停 ≥ 1.2 s：宠物"注意到你"，`facing_` 转向光标所在侧；可选一次 `idle-looking-around`。
  - 离开：恢复自主朝向。
- **`facing_` 提升为全局状态**，替代现有只服务 walk 的 `mirrored_`：
  - `Translate` 动作按移动方向设 `facing_`；
  - `Pivot` 动作播完按素材语义翻转 `facing_`；
  - `Front` 动作**强制不镜像**（§3.4）；
  - `paintEvent()` 与 `visibleSpriteRect()` 都读 `facing_`，两者必须同步，否则边界夹取跟着未镜像的表走
    （现有代码已做对这一点，重构时保留）。

### 4.4 可截断 override：解决 10 s 硬时长（本设计最关键的一条）

**事实**：106 动作全为 10.0 s 一轮，现有 `onTick()` 只在整轮结束交还。
**后果**：轻点一下也要占用舞台 10 s，长表演期间交互被完全淹没。

设计：每个 override 携带两个属性 + 一个优先级：

| 属性 | 含义 |
|---|---|
| `overrideMinHoldMs_` | **允许被打断的最短占用时长**（不是播放时长！） |
| `overrideInterruptible_` | 是否允许提前交还 |
| `overrideLevel_` | 该 override 的优先级（§4.5） |

取值：

| 来源 | minHold | interruptible |
|---|---|---|
| P1 Ambient 长表演（play/talent） | 3000 ms | true |
| P2 Scheduled（时节/饭点） | 3000 ms | true |
| P3 Reactive 情绪反应 | 1200 ms | true |
| P4 drag 循环 | — | **false**（手还在它身上） |

**关键语义**：`minHold` 是"允许被打断的门槛"，**不是"到点就交还"**。
无干扰时仍播满 10 s 整轮 —— 否则素材永远只被看到前 3 s，76% 的内容照样浪费。

`onTick()` 判据扩展（示意，非实现）：

```
if (!overrideFile_.isEmpty() && !overrideLoops_) {
    const bool fullRound   = (next == 0);
    const bool heldEnough  = overrideClock_.elapsed() >= overrideMinHoldMs_;
    const bool preempted   = pendingLevel_ > overrideLevel_;
    if (fullRound || (heldEnough && preempted && overrideInterruptible_)) {
        endOverride();  return;
    }
}
```

交还时 base 从 frame 0 起，视觉上是**切换**而非跳帧，所以截断不要求帧对齐。

### 4.5 优先级仲裁：五级 + 打断矩阵

现有"用户显式选择 > 拖拽 > 时节/待机"太粗，无法表达"轻点 vs 正在进行的长表演"。

| 级 | 来源 |
|---|---|
| **P5** | 用户菜单显式选动作 / `--action` |
| **P4** | 物理交互：Drag / Hold / Fling |
| **P3** | 交互反应：Tap / DoubleTap 情绪表 |
| **P2** | 编排：Scheduled（时段 / 节令） |
| **P1** | 编排：Ambient（待机 / 玩耍 / 才艺 / 行走） |

打断矩阵（行=当前，列=新请求）：

| 当前 \ 请求 | P1 | P2 | P3 | P4 | P5 |
|---|---|---|---|---|---|
| **P1 Performing/Walking** | 拒绝 | 截断 | 截断 | 立即 | 立即 |
| **P2 Scheduled** | 拒绝 | 拒绝 | 截断 | 立即 | 立即 |
| **P3 Reacting** | 拒绝 | 拒绝 | 升级/截断 | 立即 | 立即 |
| **P4 Held** | 拒绝 | 拒绝 | 拒绝 | 同类新交互 | 立即 |
| **P4 Flying** | 拒绝 | 拒绝 | 拒绝 | 抓取取消 | 立即 |
| **P5 base（Idle）** | 允许 | 允许 | 允许 | 允许 | 换 base |

- **截断**：当前已播满 `minHold` → 立即交还再上新的；否则**挂起请求**，等满 `minHold` 再执行。
- **立即**：无条件打断。
- P4 Held 拒绝 P3：手按住时不可能产生 Tap，逻辑自洽。
- P4 Flying 拒绝 P3：还在飞，情绪反应等落地再播（落地反应本身就是 P3）。

### 4.6 状态机：把散落的 5 个 bool 收成一个

现有 `playing_ / dragging_ / flinging_ / walking_ / overrideFile_` 五个标志 + 三份 busy 拷贝。

```
enum class PetState { Idle, Performing, Reacting, Held, Flying, Walking, Sleeping, Paused };
```

| 状态 | 含义 | 舞台 |
|---|---|---|
| `Idle` | base 循环，可被编排占用 | base |
| `Performing` | P1/P2 override，可截断 | override |
| `Reacting` | P3 情绪反应，可截断 | override |
| `Held` | P4 拖拽/长按 | drag 循环 |
| `Flying` | P4 甩出物理积分 | drag 循环 |
| `Walking` | P1 平移（Performing 子类，单列因有位移） | Translate 表 |
| `Sleeping` | 夜间久坐，base 换 `idle-dozing` | base |
| `Paused` | 用户 Space/菜单暂停，冻结当前帧 | 冻结 |

**统一 busy 判据**（替代三份拷贝，并修补缺陷 #11）：

```
bool Pet::busyFor(int level) const {
    if (!playing_ || state_ == PetState::Paused) return true;
    if (menu_     && menu_->isVisible())     return true;
    if (headMenu_ && headMenu_->isVisible()) return true;   // ← 现有遗漏，缺陷 #11
    if (state_ == PetState::Held || state_ == PetState::Flying) return true;
    if (level <= 2 && (state_ == Performing || state_ == Reacting || state_ == Walking)) return true;
    return false;
}
```

所有迁移走单一 `enterState()`，在其中统一：停旧计时器、重置注意力、决定是否 `saveState()`。

### 4.7 注意力统一

`noteAttention()` 替代 13 处 `restartIdleCountdown()`：

- 重置**单一** `behaviourTimer_`（§5.1 后只有一个，天然修掉问题 #6）；
- 记录 `lastInteractionMs_`（供睡眠/久坐判定）；
- 若 `Sleeping` → 唤醒，播 `idle-startled-awake`；
- **不**重置 `attentionDebt_`（疲劳是累积的，交互越多越烦，这正是设计意图）。

---

## 5. 自主行为编排器

### 5.1 从"两个独立定时器"到"单一调度器"

原现状：`idleTimer_`（45–90 s）与 `walkTimer_`（15–20 s）各自独立、各自 busy 判定、各自随机，
walk 频率是 idle 的 3–4 倍（问题 #5），宠物大部分自主时间在走路。
**2026-12-12 用户裁定：自主行走整体移除**——`walkTimer_` 已删，待机不再自己走动（问题 #5 随之消解，
本节的「单一调度器合并 walk」规划作废）；现在待机自主节奏只有 idle 拍（45–90 s）。

设计：**单一 `behaviourTimer_`**，每 **8–15 s** 醒一次，做一次**加权抽签**决定这一拍干什么
（包括"什么都不干"）。抽签前统一调 `busyFor(level)`。

### 5.2 加权抽签池

| 意图 | 基础权重 | 动作来源 | 个数 |
|---|---|---|---|
| 继续待机（不动） | 30 | — | — |
| 待机小动作 | 20 | `idle-*`（排除 base） | 8 |
| 走一段 | 18 | `crab-walk`（`walk` 档，迈步窗 f14-f102）/ `run-turn-left`（`run` 档短冲刺，迈步窗 f6-f111） | 2 |
| 原地炫技 | 6 | `spin-360`（Pivot，当前闲置）/ `float-step`（核对后确为 InPlace，已退出走池） | 2 |
| 玩耍 | 10 | `play-*` | 24 |
| 才艺 | 4 | `talent-*` | 4 |
| 碎碎念 | 6 | `mutter-*` + `idle-blank-mutter` + `work-deep-think-mutter` | 4 |
| 起居 | 4 | `life-*`（排除晨间刷牙） | 3 |
| 吃喝（非饭点） | 4 | `eat-*` 零食类 | ~8 |
| 工作情境 | 6 | `work-*`（工作时段加权） | 9 |
| 时节（当季） | 8 | 命中窗口的 `season-*` | 0–1 |
| 饭点/晨间 | **强制** | `eat-breakfast/lunch/dinner`、`life-morning-brush` | 1 |

权重随情境动态调整（§5.3）。"继续待机"占 30 是刻意的：**留白也是编排**，
宠物不该每 8 s 就表演一次，那会变成噪音。

> **实现现状（2026-12-12）**：已落地的是「继续待机 30 + 待机小动作 20」这一切片（idle 池 7 张，
> 排除 base），本表的其它意图行仍是规划。同日用户裁定：**待机只使用待机种类的动作**——§10.7 的
> 亲和/傲娇两组已退出待机池（暖组含 `play-petting-cat`，本就不是 idle 类），`IdleSchedule.h` 的三组
> 机制保留、mood 组不再填充。行走已于同日移除自主触发（走动只剩 §13.2-D 的 walk 工具）。

### 5.3 时段与节令编排（运行期生效）

新增 `Behavior` 层**时段表**（与 `kWindows` 同风格：纯数据、可手改、无新依赖）：

| 时段 | 编排 |
|---|---|
| 06:00–09:00 | `life-morning-brush` → `eat-breakfast` 强制链 |
| 11:30–13:00 | `eat-lunch` 强制 |
| 17:30–19:30 | `eat-dinner` 强制 |
| 09:00–12:00 / 14:00–18:00 | `work-*` 权重 ↑，`eat-tokens` ↑ |
| 22:00–06:00 | `idle-dozing`/`idle-yawning` ↑，玩耍/才艺 ↓ |
| 无交互 > 10 min（夜间） | 进 `Sleeping`（§5.7） |

**节令食材表**（与 `season-*` 并列，把 21 个吃喝里的节令项挂上日期）：
中秋→`eat-mid-autumn-mooncake`；端午→`eat-zongzi`；元宵→`eat-tangyuan`；清明→`eat-qingtuan`；
腊八→`eat-laba-congee`；重阳→`eat-chongyang-cake`；秋→`eat-hairy-crab`；
夏→`eat-watermelon`/`eat-melting-ice-cream`/`play-water-gun`；冬→`eat-hotpot`/`eat-rice-cake`/`eat-tanghulu`。

**修问题 #7**：调度器**每拍**读 `seasonalPickForDate(QDate::currentDate())`，跨日自动换。
命中时把对应 `season-*` **提权**，而不是硬切 base —— 硬切会破坏用户显式选择（P5）。

### 5.4 冷却与防重复（修问题 #8）

| 规则 | 参数 |
|---|---|
| 单动作冷却 | 播完记 `lastPlayedMs`，同动作 **5 min** 内不再抽中 |
| 类别上限 | 同 category 连续 ≤ **2** 次，第 3 次强制换类 |
| 排除 base | 抽签排除 `baseFile_`（现有 idle/walk 已做，保留） |
| 近期窗口 | 最近 **5** 个已播动作环形队列，抽签时排除 |

106 个动作的池足够大，5 min 冷却不会导致"无动作可抽"；兜底是"继续待机"。

### 5.5 预取策略（解决 1.4 s 冷解码）

现状：只预取 drag，待机表不预取（8×26 MB 太贵），miss 让那次待机晚 1.6 s 出现。

设计**两级预取**：

| 级 | 内容 |
|---|---|
| 热钉 | `baseFile_` + `dragFile_`（现有，保留） |
| 下一拍 | 调度器**抽签之后、播放之前**先 `prefetch(next)`，解码完成再上舞台 |

因为抽签间隔 8–15 s ≫ 1.4 s 解码，**自主行为永远不冷启动**。
缓存容量 3 → **4**（base + drag + 当前 + 下一个），约 104 MB，仍可接受（单张 26 MB）。

交互反应（`emotion-*`）不可预测、无法预取；但**最近用过的一张情绪表常驻**，连点时命中缓存。

### 5.6 余额 6 个的处置（Stateful，永不随机）

`balance-*` 语义是**数值映射**，不是表演。设计：

- 暴露 `setBalanceLevel(0..5)` 接口（未来接 API / 用户输入）。
- **无数据源时不进自主池**，只在菜单里可选（保持现状）。
- 有数据源时：数值变化 → 播对应表一次 → 回 base。
- 这是唯一一类**不该被编排器随机抽**的动作。不排除就会出现"宠物莫名其妙数钱"。

同理 `work-celebrating`（任务完成）、`eat-longevity-noodles`（生日）也需外部信号，无信号不进池。

### 5.7 睡眠状态

- 触发：夜间（22:00–06:00）且无交互 > 10 min。
- 行为：base 换 `idle-dozing` 循环（`Loop` 资格见 §3.3），调度器降频到 60–120 s，只抽 `idle-yawning`。
- 唤醒：任何交互 → `noteAttention()` → `idle-startled-awake` → 回原 base。
- 设计意图：给"长时间挂着"一个安静的终态，而不是整夜每 8 s 表演一次。

---

## 6. 落地映射与顺序依赖

### 6.1 改动点（给实现会话的接口建议，本文档不实现）

| 设计项 | 落点 | 性质 |
|---|---|---|
| 五维语义标签表 | 新增 `src/ActionTraits.h/.cpp` | 新增，纯数据表 |
| 时段/节令表 | `src/Behavior.cpp` 在 `kWindows` 旁加 `kDayParts`/`kFoodFestivals` | 扩展 |
| 单一调度器 | `Pet` 新增 `behaviourTimer_` + `scheduleNext()`，替换 `idleTimer_`（`walkTimer_` 已随 2026-12-12 自主行走移除而删除） | 重构 |
| 状态机 | `Pet` 新增 `enum class PetState` + `enterState()` + `busyFor()`，收敛 5 个 bool | 重构 |
| 手势分级 | `mousePress/Move/Release` + 新增 `holdTimer_`/`doubleTapTimer_`/`pressOrigin_`/`pressClock_` | 扩展 |
| 可截断 override | `overrideMinHoldMs_`/`overrideInterruptible_`/`overrideLevel_`/`overrideClock_` + `onTick()` 判据 | 扩展 |
| 全局朝向 | `facing_` 替代 `mirrored_`，`paintEvent`/`visibleSpriteRect` 读它 | 重构 |
| 注意力统一 | `noteAttention()` 替代 13 处 `restartIdleCountdown()` | 重构 |
| 连点疲劳 | `attentionDebt_` + 衰减计时 + 20 s 冷却 | 新增 |
| 悬停 | `enterEvent`/`leaveEvent` + `hoverTimer_` + `WA_Hover` | 新增 |
| busy 修补 #11 | `busyFor()` 加 `headMenu_->isVisible()` | 修复 |
| 预取下一拍 | 复用现有 `prefetch()`，调度器调用；缓存容量 3→4 | 复用 |
| 余额接口 | `setBalanceLevel()` | 新增 |
| 睡眠 | `PetState::Sleeping` + 夜间判定 | 新增 |

### 6.2 与另一个会话的顺序依赖（重要）

行走功能曾由另一会话改动并落地（walk 工具、四方向）；2026-12-12 用户裁定**自主行走整体移除**，
`walkTimer_` 已删——`walkPool_` / `walkPendingFile_` / `mirrored_` 仍在，服务于模型 walk 工具。
本设计的"全局朝向 `facing_`"仍会覆盖 `mirrored_`；"单一调度器"只剩 idle 拍可合并。

建议顺序：

1. **先等在途的行走改动落地并提交**（否则两边互相覆盖，且 `--dump-frame` 朝向核对结论会失效）。
2. 再做**语义标签表**（纯新增，零冲突，可立即并行）。
3. 再做**busy 修补 #11 + 注意力统一**（小改动，独立价值，先修缺陷）。
4. 再做**手势分级 + 可截断 override**（交互层，依赖状态机但可先做判定分流）。
5. 最后做**状态机收敛 + 单一调度器**（大重构，必须在行走落地后）。
6. 朝向核对（§3.4）在步骤 1 之后、步骤 5 之前完成，统一两处矛盾注释。

### 6.3 分阶段价值

| 阶段 | 独立可见价值 |
|---|---|
| 语义表 + busy 修补 | 头顶按钮弹着时宠物不再自己走掉（缺陷 #11 立即消失） |
| 手势分级 | "轻点"终于有回应，不再是被拎起来 |
| 可截断 override | 长表演期间交互不再被淹没 10 s |
| 单一调度器 + 时段 | 81 个闲置动作进入自主行为，饭点/节令/夜间各有表现 |
| 疲劳 + 睡眠 | 宠物有性格连续性与安静终态 |

---

## 7. 验证通道（设计自带验证路径；单测已落地，见 §12.3，两者互补）

沿用仓库现有自检风格（`--list-actions` / `--menu-tree` / `--dump-frame` / `--verify-assets`），
新增通道均为**纯文本或导出图**，offscreen 可跑，不依赖截屏。

| 设计项 | 验证通道 | 判据 |
|---|---|---|
| 语义表覆盖 106 | 新增 `--traits` 打印每动作五维标签 | 行数 = 106；`Loop`/`Translate`/`Stateful` 计数与 §3.3 一致 |
| 时段/节令表 | 新增 `--at <ISO 时间>` 覆盖当前日期/时间 | 打印命中的时段与节令动作；边界时刻（06:00/11:30/22:00）各验一次 |
| 调度器抽签 | 新增 `--schedule-trace <n>` 连抽 n 拍 | 打印意图+动作+权重；验 5 min 冷却、类别 ≤2、排除 base、近期窗口 |
| 手势分级 | 合成真实点击（`SetCursorPos` + `mouse_event`） | 日志出现 `轻点`/`双击`/`长按`/`拖拽` 分级字样 |
| 可截断 | 长表演播放中合成点击 | 日志在 ~3 s 后出现 `回到基础动作`，而非 10 s |
| 全局朝向 | `--dump-frame` 导出 + 行走日志方向字样 | 目视朝向与 `Facing` 表一致；两处注释统一 |
| 预取 | 读 `QT_FORCE_STDERR_LOGGING=1` 日志 | `后台解码` 出现在 `临时动作` **之前**，自主行为无 1.4 s 空窗 |
| busy #11 | 合成右键弹头顶钮，等一拍 | 日志**不**出现自主动作，直到按钮收起 |
| 疲劳 | 合成连续 7 次轻点 | 第 7 次日志为 `傲娇生气` 且随后 20 s 内只抖动不播表 |
| 睡眠 | `--at 23:30` + 无交互 >10 min | base 换 `idle-dozing`；点击后出现 `打瞌睡被惊醒` |

日志观测两个坑（仓库已记录，设计沿用）：
- GUI 子系统 exe 必须设 `$env:QT_FORCE_STDERR_LOGGING='1'`，否则 `Start-Process -RedirectStandardError` 得到 0 字节。
- 写出的中文按 GBK 落盘，读取先试 UTF-8 再退回 cp936。
- 合成点击前**必须杀掉所有其它实例**（含 `out/dist` 打包产物），否则点击被最顶层实例吃掉。

---

## 8. 设计边界（明确不做的）

> **最高约束：本项目是 ai 娘桌宠与有限助手，操作能力始终有限（永久，任何阶段都不放宽）。**
> 完整硬边界与能力清单见 **§13**，该章优先级高于本文所有其它章节。
> 桌宠唯一允许的"操作"是**操作它自己**（移动自己的窗口、播自己的动作、表达自己的情绪、
> 记住与用户的互动、在自己的气泡里说话）。**不操作电脑、不读写用户文件、不执行命令、
> 不改用户持久设置、不联网搜索（联网仅限 §13.2-D 的 fetch 抓取工具，2026-12-17 裁定）。**

- **不引入新素材**：106 个动作是既有事实，设计只做编排，不新增/重压缩 WebP（sha256 必须稳定）。
- **不引入农历依赖**：节令沿用 `Behavior.cpp` 的公历近似表风格，可手改。
- ~~**本轮不做对话内容**：头顶"对话"按钮仍是占位。~~ **已落地（2026-12-09）**：头顶「对话」
  圆钮弹出 `PetChatBubble` —— 输入气泡、你说的深色气泡、她的浅色带指针气泡，尾巴永远落在
  最下面那只可见气泡上；它与主窗口「会话」页**共用同一份** `PetConversation`（一份记忆两个表面）。
  能力边界不变，仍见 **§13.2-D**（能聊天、能记住你、能表达情绪，**只表达不操作**）；
  `Reactive` 层的接入点**尚未接**：气泡只落文字，不因此播动作。
  **对话能力永不带来任何操作电脑的能力**。
- **不改播放层**：base/override 两层架构、后台解码、LRU 缓存、`visibleOriginBounds` 夹取全部保留。
- **不改退出语义**：Esc / 退出圆钮 / 托盘退出三条显式路径不变。（2026-12-09 唯一的细化：
  `Esc` 在头顶气泡开着时**先收起气泡**，再按一次才走那条退出路径——收起用户正在看的表面
  优先于退出应用，三条显式路径本身没有增减。）
- **当前阶段不引入 LLM / 网络依赖 / 插件体系**：纯本地、零网络、零外部服务是本项目的既有优势，
  也是素材「禁止商用」红线下的安全形态。参考项目里的模型接入、计费、扩展市场一律不借鉴（§9.3）。
  > **本条已被 §12.11 精确化为分阶段边界**：当前阶段确实不引入；但自家同栈 harness
  > （`mowangshuying/lite-harness`）的**零网络零模型**纪律（单测骨架 / 配置单源 / 渐进披露 /
  > fail-closed / 持久账本 / 空转不发声）**近期即可采纳**；远期 agent 层沿同栈架构演进，
  > 工具面严格裁剪。**按量计费形态永久排除**（素材禁止商用）。
- **不抄参考项目代码**：只借鉴设计思想。insoulforge 是 AGPL-3.0，复制代码会引入新的传染源（§9.4）。

---

## 9. 参考项目实测分析：Coopanion 与 insoulforge

> 来源：实际抓取两个仓库的 README 正文（非猜测）。
> `github.com/Pal-AI-Lab/Coopanion`（标题自述 "Your tiny AI desktopet companion, built with Cortico"）；
> `github.com/DreamDonghao/insoulforge`（C++23 + Agent 架构的 OneBot 聊天机器人，58 stars，AGPL-3.0）。
> 取舍原则：**因地制宜** —— 本项目是 Qt6 C++ 纯本地桌宠、106 个固定 10.0 s 素材、单实例单用户、
> 无 LLM 无网络、素材禁止商用。凡与此冲突的"精华"也是糟粕。

### 9.1 两个项目的性质差异（决定借鉴边界）

| | Coopanion | insoulforge | 本项目 |
|---|---|---|---|
| 定位 | **同类桌宠**（可直接借鉴交互） | QQ 群聊机器人（只借鉴架构思想） | 桌宠 |
| 驱动 | LLM + API key / ChatGPT 账号，按量计费 | 多模型分工（Router/Jev/Executor/Memory/Embedding） | **无模型，纯素材播放** |
| 素材 | 形象包可导入、可换装、可分层 | 无视觉素材 | **106 张整幅精灵图，sha256 锁定** |
| 交互面 | 语音 + 打字 + 触摸 + computer use | 群聊消息 | **触摸 + 菜单 + 托盘** |
| 实例 | 最多 5 个并存 | 单服务多会话 | **单实例锁（刻意）** |
| 许可 | 未签名分发 | AGPL-3.0 | GPL-3 传染已接受，非商用 |

结论：**Coopanion 借鉴"手感"，insoulforge 借鉴"调度纪律"**。两者的模型/网络/插件部分全部排除。

### 9.2 取的精华（可落地，逐项落点见 §10）

| # | 来源 | 精华（原文要点） | 为什么适合本项目 |
|---|---|---|---|
| 1 | Coopanion | 触摸分四种：`click to poke` / `rub back and forth over its head to pat` / `drag to pick up` / `let go mid-swing to throw` | **摸头（来回摩擦）比双击更自然**，原设计漏了；与现有 fling 天然衔接 |
| 2 | Coopanion | 点击穿透：`clicks reach the window beneath Coo while it walks and talks` + 临时暂停键 + 例外清单（菜单/滑块/输入框/拖拽未结束仍接收点击） | **原设计完全没考虑**。宠物是 always-on-top，会挡工作；穿透比关置顶更好（仍可见但不挡点击）。Qt 有现成标志。**其中的「临时暂停键」不取（2026-12-08）**：穿透后窗口收不到按键，要知道键有没有按住就只能轮询跨进程键态 → 越 §13.1，改用宠物自有的宽限窗，见 §10.2 |
| 3 | Coopanion | `Hover over Size or Transparency to open its slider. Drag the slider or scroll over its button to adjust it` | 滚轮调大小比翻 5 档菜单快；现有滚轮**无任何绑定** |
| 4 | Coopanion | 节日学习时机：`when it first appears on your desktop that day, or at midnight if it is already there`；新年烟花 `once` | **修订原设计**：比"每拍轮询"更省、语义更清晰；`once` 解决节日动作整夜重复 |
| 5 | Coopanion | `As soon as you move the mouse or use the keyboard, Coo pauses and waits until you have been idle for two seconds` | **修订原设计**：原设计只感知"宠物被交互"，不感知"用户在别处忙"。Win32 `GetLastInputInfo()` 可无钩子实现 |
| 6 | Coopanion | 自我调整权限分级：`changes its figure, colors, walking and snoring on its own, and asks you first before changing sizes, sounds, night mode or names` | 编排只该改 transient 表演，**不该篡改用户持久设置**（尺寸/置顶/语言/主题） |
| 7 | Coopanion | `It follows the system's reduce-motion setting by default` | 无障碍。Qt 6.5+ 有 `QStyleHints::reduceMotion`，本机 6.9 命中，零成本 |
| 8 | Coopanion | 全屏淡出：`a separate value (40% by default) while the foreground window fills Coo's display` | ~~不挡游戏/视频。比"手动关置顶"自动~~ → **不取（2026-12-08）**：它的检测要读前台窗口，越 §13.1 的界，见 §10.12 |
| 9 | Coopanion | 打断语义：`a click, drag or key sequence already under way finishes first`，未开始的丢弃 | 精化"可截断"：不是硬切，已开始的原子动作收尾 |
| 10 | Coopanion | `Speech and questions wait while you use these controls`；按钮 `stays under the pointer until you move away` | 控件使用中是一种 busy（补强 §4.6）；resize 后按钮不跑掉是细手感 |
| 11 | insoulforge | 好感度：`默认开启，可…关闭并热更新`；`历史分数保留，重新开启后恢复，不补算关闭期间的变化` | 与 `attentionDebt`（短期疲劳）**互补成长期关系**；无 LLM 可用规则评分 |
| 12 | insoulforge | Jev 分层决策：`返回选项、概率分布和置信度`；`confidence 低于…默认 0.60…再调用 Router LLM` | **只取"廉价决策 + 置信度阈值 + 兜底"思想**，不引入 Jev/LLM。抽签权重归一化即置信度 |
| 13 | insoulforge | `忙碌时合并到下一轮`；`整轮执行及发送结束后，若有新的入站需求，再判断当前上下文是否仍需回复` | **修订原设计**：busy 时编排请求应挂起到下一拍，而非丢弃 |
| 14 | insoulforge | `最大迭代轮数默认 8`；`最后一轮只开放 reply…非回复工具即使被模型返回也不会执行` | 自主行为需**硬收敛**：连续 N 拍后强制回 base，避免无限表演链 |
| 15 | insoulforge | `只重试网络请求失败与 HTTP 429、500、503，不重试其他状态码或成功响应中的格式错误`；`生图超时不代表服务端未生成，开启重试可能重复生成并计费` | **区分可重试/不可重试 + 幂等意识** → 解码失败的动作进短期黑名单，别反复抽中反复失败 1.4 s |
| 16 | insoulforge | `每日执行状态持久化，停机错过后启动补跑一次`；`全部成功后统一保存结果…失败时保留消息，等待后续消息触发重试` | 节日"今天已播"要持久化，重启不重复；与现有 `decodePool_` 单线程思想一致 |
| 17 | insoulforge | `缺失或类型错误的字段会在启动时自动修复`；`手动写入的小数或越界值会恢复为 8 并写回文件` | 新增行为参数统一 clamp + 写回（现有 `displayScale` 已 clamp，可推广） |
| 18 | insoulforge | Lua 工具`不必重新编译主程序`；规则表可导入导出 | **思想映射**：编排规则应是可手改的数据表（已对齐 `Behavior.cpp` `kWindows` 风格），不是硬编码 |

### 9.3 去的糟粕（明确排除，附理由）

| 来源 | 排除项 | 理由（因地制宜） |
|---|---|---|
| Coopanion | LLM 接入 / API key / 按量计费 / 用量统计页 | 排除的是**这种形态**（密钥管理 + 计费 + 断网即废），不是 agent 能力本身。素材禁止商用 → **计费永久排除**；agent 层的同栈演进路径见 §12.2 / §12.11 |
| Coopanion | Computer use（宠物操作电脑） | 风险高。Coopanion 自己都要四档确认 + 风险告知 + 30 min 同意期 + 40 次请求上限 + 终端/Win+R 单独确认。与"桌宠"定位不符 |
| Coopanion | 语音输入 / 本地 ASR（FunASR 230 MiB、Whisper 360 MiB） | 素材是纯视觉，无语音语义；引入数百 MB 模型与麦克风权限，收益为零 |
| Coopanion | World 扩展市场 / MCP / provider 扩展 | 无插件体系，106 个固定素材。扩展市场是另一个产品 |
| Coopanion | 多实例（最多 5 个并存） | **单实例锁是刻意设计**（避免两个精灵叠在一起写同一份 config.json）；209 MB 素材 + 26 MB/张解码，多实例内存翻倍 |
| Coopanion | 换装 / 形象包 zip 导入 / 配件配色 | 整幅精灵图不支持分层；素材受商用限制且 sha256 锁定，导入外部包会破坏校验链 |
| Coopanion | OBS overlay 导出 / 声音左右声像 / 朗读气泡 | 无此定位、无声音素材 |
| Coopanion | 每个形象记住自己的尺寸 / 收藏造型 | 单角色单包，无多形象语义 |
| insoulforge | Embedding / 向量检索 / 长期记忆提取 / 召回阈值 | 需 LLM + 向量服务。本项目无对话，记忆需求弱，轻量环形队列已够 |
| insoulforge | 群聊管理 / 黑名单 / 跨会话共享 / OneBot / NapCat | 单用户单会话，无 QQ 接入 |
| insoulforge | Lua 工具运行时 / Web 管理后台 / Drogon / Vue3 | 无插件体系；设置页已是 FluentUI 原生，再引 Web 栈是倒退 |
| insoulforge | Jev / Router / Executor 多模型分工本体 | 只取分层决策**思想**（§10.8），不引入任何模型 |
| 两者 | 自动更新 / 安装器 / 便携版数据目录 | 本项目发布走 `scripts/package.ps1`，已有既定管线 |

### 9.4 合规提示（必须遵守）

- 2026-12-10 起上游源码以**只读子模块**固定在 `3rdparty/insoulforge`（见 AGENTS.md「insoulforge 子模块」），只为读源码对照设计：不进构建、不链接、不复制片段。下一条「只借鉴思想、不复制任何代码」不变。
- insoulforge 是 **AGPL-3.0-only**。本项目已因 FluentUI→qscintilla 接受 GPL-3 传染（见 AGENTS.md「合规红线」），
  但**再引入 AGPL 代码会叠加网络分发条款**。本设计**只借鉴思想、不复制任何代码**，因此不产生新传染。
- Coopanion 未声明许可证（README 只说安装器未签名）。**同样只借鉴交互设计思想，不抄代码/素材**。
- 借鉴结论落地时，注释里写"设计参考"即可，**不要**把参考项目的源码片段贴进本仓。

---

## 10. 设计增补（借鉴后的 12 项，含对原设计的修订）

> 每项给：来源 → 本项目落点 → 参数 → 验证通道。标 ★ 的是**修订或填补原设计缺口**，优先级最高。
> 全部增补仍受 §8 边界约束（**分阶段表述见 §12.11**）：本章 12 项**全部零网络零模型**，
> 当前阶段即可落地；不引入新素材、不重压缩 WebP。

### 10.1 ★ Pat 摸头手势（补 §4.1 手势分级）

Coopanion 把触摸分四种，其中 `rub back and forth over its head to pat it` 是原设计漏掉的。
**摸头比双击更自然**，且不需要"两次点击"这种非宠物语义。

关键区分：**Pat 是悬停态（不按键）的来回移动**，Drag 是按下后的移动。两者不冲突。

| 项 | 设计 |
|---|---|
| 判定区域 | `visibleSpriteRect()` 的**上 1/3**（头部），不是整个窗口 |
| 判定条件 | 未按键 + 水平方向反转 ≥ 2 次 + 单次行程 > 20 px + 总时长 < 1.5 s |
| 反馈 | `emotion-shy-surprised` 害羞惊讶（首选）/ `emotion-giggly-tickle` 挠痒咯咯笑 |
| 优先级 | P3（与 Tap 同级），`minHold = 1200 ms`，可截断 |
| 疲劳 | 计入 `attentionDebt_`，但**权重低于 Tap**（摸头是善意，不该快速惹烦） |
| 与悬停共存 | 悬停 ≥1.2 s 的"注意到你"转向仍保留；Pat 是它的进阶，触发后取消该次转向 |

手势分级因此从五级扩为**六级**：Tap / DoubleTap / **Pat** / Hold / Drag / Fling。
DoubleTap 保留为"逗弄"（与 Pat 的"亲昵"语义不同，反馈也不同）。

验证：合成"未按键 + 头部区域来回移动"（`SetCursorPos` 序列，不发 `mouse_event`），日志应出现 `摸头`。

### 10.2 ★ 点击穿透（原设计完全缺失，价值最高）

现状：宠物是 `Qt::WindowStaysOnTopHint | Qt::Tool`，**会挡住下面的窗口**。
现有 `topmost` 开关只能"藏到工作窗口后面"，代价是宠物看不见了。
Coopanion 的穿透是更好的第三态：**宠物照常可见、照常走，但点击落到下层窗口**。

| 项 | 设计 |
|---|---|
| 实现 | `Qt::WindowTransparentForInput` 窗口标志（Qt 现成，无需 Win32 钩子） |
| 入口 | ① 托盘菜单新增「点击穿透」项（与 `topmost` 并列，字形表达状态）；② 头顶圆钮可选加入 |
| 临时可点 | ~~按住 Right Ctrl~~ —— **此路在 §13.1 下走不通**（2026-12-08 修订）：穿透窗口自身收不到任何按键，要读"有没有按住某键"只能 `GetAsyncKeyState` 轮询或装键盘钩子，两者都被 §13.1 拒绝（读的是**用户在全局按什么键**，不是机器粗粒度状态）。替代方案 = **宠物自有的宽限窗**：每次用户显式打开穿透后 `kClickThroughGraceMs = 15000` 内仍接收点击（覆盖"刚开完就想摸一下"的常见连招），超时才真正穿透；此后想再互动走托盘菜单关一下。宽限窗计时器是宠物自己的 `QTimer`，不读任何外部输入状态 |
| 例外清单 | 菜单 / 头顶圆钮 / 滑块 / 输入框打开时，或**拖拽未结束时**，仍接收点击（否则无法操作控件） |
| 与 topmost 关系 | **正交**：穿透管"点击是否落下去"，置顶管"是否盖在上面"。两个开关独立，不互相覆盖 |
| 持久化 | 新增 `pet/clickThrough`；但 Coopanion 是"当前运行有效"，本项目建议**持久化**（用户偏好） |
| 注意 | 改窗口标志会重建句柄（现有 `setTopmost()` 已处理 `wasVisible` → `show()`），穿透开关必须走同一条路径，否则窗口消失 |

验证：开启穿透后**前 15 s（宽限窗内）**合成点击宠物位置，宠物应照常反应；跨过宽限窗后再点，宠物**不应反应**且下层窗口应收到点击；从托盘菜单关掉穿透后立刻恢复可点。
这条无法用 offscreen 验（需要真实窗口栈），走合成点击 + 日志通道。

### 10.3 滚轮调大小（补现有无绑定的滚轮）

Coopanion：`scroll over its button to adjust it`。本项目滚轮**当前无任何绑定**，是空白输入面。

| 项 | 设计 |
|---|---|
| 绑定 | 宠物身上滚轮 → 在现有 `sizeValues_ = {0.20, 0.26, 0.32, 0.42, 0.55}` 档位间步进 |
| 方向 | 上滚放大、下滚缩小（与系统惯例一致） |
| 锚点 | 复用现有 `setDisplayScale()` 的**底边锚定**（脚不动），不要改成中心锚定 |
| 边界 | 到顶/到底不再变化，**不循环**（循环会让用户迷失当前档位） |
| 反馈 | 复用 `refreshChecks()`，菜单 CheckMark 同步；可选一次极短 `emotion-*` 但**不建议**（调大小是工具操作，不是社交） |
| 与穿透 | 穿透生效后滚轮同点击一起落下去（§10.2 修订后没有"临时按键"这条路）；**宽限窗内**照常可滚轮调大小。另需注意：穿透窗口收不到 `wheelEvent`，所以判断"能不能滚"用的是宠物自有的宽限窗状态，不是外部输入状态 |

验证：合成 `mouse_event(WHEEL)`，比对 `GetWindowRect` 高度按档位变化，且底边 y 不变。

### 10.4 ★ 节日学习时机（修订 §5.3）

原设计写"调度器**每拍**读 `seasonalPickForDate`"。Coopanion 的做法更省、语义更清晰：
`when it first appears on your desktop that day, or at midnight if it is already there`，且新年烟花 `once`。

**修订为两个明确时机 + 每日一次**：

| 项 | 原设计 | 修订后 |
|---|---|---|
| 读取时机 | 每拍（8–15 s）轮询 | **① 启动时 ② 本地午夜跨日**（单发 `QTimer` 到下一个午夜，触发后重新武装） |
| 节日动作频次 | 提权（可能整夜重复） | **每天只播一次**（`once` 语义） |
| 持久化 | 无 | 新增 `pet/lastFestivalDate`，记"哪天已播过哪个节日动作" |
| 重启行为 | 会重复播 | 同日重启**不重复**；跨日重启补播一次（insoulforge「停机错过后启动补跑一次」） |
| 错过补偿 | 无 | 应用关闭期间错过的节日，**下次启动补播一次**（不补播多天，只补当前窗口） |

理由：每拍轮询 `QDate::currentDate()` 成本虽低，但**语义错误** —— 节日是"日"级事件，不是"拍"级事件。
两个时机足够，且 `once` + 持久化解决了"整夜放烟花"和"重启重复放"两个真实缺陷。

验证：新增 `--at <ISO>` 覆盖日期；同日连跑两次应只播一次（读 `kLastFestivalDate`）；跨日应补播。

### 10.5 ★ 用户全局忙感知（修订 §4.7，含关键因地制宜）

原设计的 `noteAttention()` 只感知"**宠物被交互**"，不感知"**用户在别处忙**"。
Coopanion：`As soon as you move the mouse or use the keyboard, Coo pauses and waits until you have been idle for two seconds`。

**关键因地制宜差异**：Coopanion 完全暂停是因为**它正在操作你的电脑**（computer use），必须让手。
本项目**不操作电脑**，所以**不该完全暂停** —— 桌宠在用户工作时安静陪伴才是对的。

| 项 | 设计 |
|---|---|
| 感知方式 | Win32 **`GetLastInputInfo()`**（返回最后输入事件 tick，`GetTickCount() - dwTime` = 全局空闲毫秒）。**无钩子、无权限申请、无隐私问题**，不读键鼠内容 |
| 采样 | 调度器每拍读一次即可（8–15 s），**不需要高频轮询** |
| 用户忙（空闲 < 2 s） | 编排**降频**（间隔 ×3）、**禁行走平移**、**禁长表演**（play/talent）；保留 base 循环 + 偶尔小待机 |
| 正常（空闲 ≥ 30 s） | 恢复正常编排 |
| 夜间久坐（空闲 > 10 min + 22:00–06:00） | 进 `Sleeping`（§5.7） |
| 不做的事 | **不**完全暂停、**不**隐藏、**不**降低 base 帧率 —— 宠物本体动画是内容不是干扰 |

验证：`--schedule-trace` 增加"全局空闲毫秒"列；合成键鼠输入后该列应归零，且抽签结果不含 `Translate`/长表演。

### 10.6 ★ 编排收敛与挂起（修订 §5.1/§5.4）

> **落地状态（2026-12-10，分支 `insoulforge-workspace`）**：仅 idle 拍。`src/behaviour/IdleSchedule.h` 的 `step()`：连续自主 ≤3 拍、第 4 拍强制不动（计数清零）；忙碌拍挂起到单槽、最新覆盖、等待超过 2 拍作废、补播前按当前池重判（不在池里/权重为 0 即作废）；被上限拒绝的挂起意图不保留，且那一拍就是不动。**暂停（`!playing_`）的宠物不排意图**——暂停意味着安静。未做：单一调度器（与 walk 合并）、`busyFor(level)` 收敛。验证通道：`--schedule-trace N`。

insoulforge 两条纪律：`最大迭代轮数默认 8` + `最后一轮只开放 reply 工具`；`忙碌时合并到下一轮`。

| 项 | 原设计 | 修订后 |
|---|---|---|
| 连续自主上限 | 无（只有"继续待机"30 权重软约束） | **连续自主行为 ≤ 3 拍**，第 4 拍**强制**回 base / 继续待机（硬收敛，避免无限表演链） |
| busy 时的请求 | 拒绝 + 重新计时（**丢弃**） | **挂起到下一拍**（不丢弃），下一拍重新评估情境再决定 |
| 挂起上限 | — | 挂起请求**只保留最新一个**（与现有 `Wanted` 最新意图胜出一致），且**过期作废**（超过 2 拍未执行则丢弃，避免陈旧意图突然上演） |
| 打断后 | 直接上新的 | **重新评估情境**再决定（insoulforge「结束后再判断当前上下文是否仍需回复」）—— 因为打断期间情境可能已变 |

理由：软权重约束在极端随机下仍可能连续 10 拍表演；硬上限是"桌宠不是播放器"的保证。
挂起而非丢弃，避免"用户刚松开手，那一拍想好的动作被吞掉"。

验证：`--schedule-trace 20` 应看不到连续 4 拍自主表演；busy 期间的请求应在下一拍出现而非消失。

### 10.7 ★ 双层情绪：短期疲劳 + 长期好感（修订 §4.2）

> **落地状态（2026-12-10）**：`affinity_` = `src/behaviour/Affinity.h` + `Pet::noteAffinity()/settleAffinity()/restoreAffinity()`，持久化 `pet/affinity`、`pet/affinityDays`、`pet/affinityEnabled`。与原设计一致：范围 0–100、初始 50、评分表（轻点 +1 / 摸头 +3 / 长按 +2 / 轻放 +1 / 甩出撞边 −2 / 进疲劳最高档 −1 / 每日无交互 −1）、单事件限幅 ±5。补充的细则：**每日 −1 按「已经过去的每个自然日」结算**（幂等账本 `settledDay`：启动时一次补齐停机错过的日子、午夜单发定时器结算、同一天重复调用无变化、首次启动只栽账本不补算、时钟回拨不动）；有互动的那一天（`touchDay`）不扣。**热开关**：关闭期间评分与写入全冻结；重开分数原样恢复且账本挪到昨天，关闭期间不补算。**权重倾斜**：亲和组（`play-petting-cat` / `emotion-cheerful-wave` / `emotion-curtsy`）与傲娇组（`emotion-tsundere-angry` / `emotion-impatient-tap`），好感 ≥67 时 200% / 50%，≤33 时反过来，34–66 不倾斜；关闭时编排拿到的是 50。§4.2 三档反应已接（0–2 友好 / 3–5 不耐烦 / ≥6 傲娇），**20 s 冷却未做**。

原设计只有 `attentionDebt_`（短期疲劳，8 s 衰减）。insoulforge 的好感度是**长期关系**，两者互补。
其可热开关语义值得照搬：`关闭后停止评分及写入…历史分数保留，重新开启后恢复，不补算关闭期间的变化`。

| 层 | 时间尺度 | 来源 | 作用 |
|---|---|---|---|
| `attentionDebt_` | 秒级（8 s 衰减 1） | 原设计 | 连点疲劳 → 友好/不耐烦/生气三档 |
| **`affinity_`** | 天级（持久化） | insoulforge | 长期好感 → **调整抽签权重倾向** |

`affinity_` 规则评分（**无 LLM，纯规则**，这是因地制宜的关键）：

| 事件 | 分值 |
|---|---|
| 轻点 Tap | +1 |
| 摸头 Pat | +3 |
| 长按松手 | +2 |
| 拖拽轻放（未甩） | +1 |
| 甩出撞边 | −2 |
| 触发疲劳最高档（debt ≥6） | −1 |
| 每日无交互 | −1（逐步遗忘，对齐 insoulforge「近期事项逐步遗忘，不设固定天数」） |

- 范围 **0–100**，初始 **50**，持久化 `pet/affinity`。
- 影响：高好感 → 亲和动作权重↑（`play-petting-cat` / `emotion-cheerful-wave` / `emotion-curtsy`）；
  低好感 → 傲娇/不耐烦权重↑（`emotion-tsundere-angry` / `emotion-impatient-tap`）。
  **2026-12-12 用户裁定修订**：待机只使用待机种类的动作，这两组已退出 idle 拍抽签池
  （`IdleSchedule.h` 的组机制保留、mood 组不再填充）——权重倾斜目前没有待机出口；
  这些动作仍可通过动作页 / display 工具触发。
- **可热开关**（`pet/affinityEnabled`）：关闭后停止评分与写入、编排不读它；
  **历史保留，重开恢复，不补算关闭期间的变化**（照搬 insoulforge 语义）。
- **不影响** `attentionDebt_`：短期疲劳独立运行，关掉好感度也照样有"点多了会烦"。

验证：`--schedule-trace` 打印当前 `affinity_` 与池构成；合成 7 次轻点后应见分值上升
（亲和权重变化随 2026-12-12 待机池收窄暂不可见——mood 组已退出待机池）；关闭开关后分值冻结，
重开恢复原值。

### 10.8 置信度阈值与兜底（取 insoulforge Jev 思想，不引入模型）

> **落地状态（2026-12-10）**：`IdleSchedule.h`：置信度 = 全池（含「继续待机」300）中最大权重的占比，`< 0.25` → 本拍不动且连拍计数清零；池为空时置信度为 1、直接兜底待机。注意阈值只在动作总权重超过待机的 3 倍时才会触发，现有池不会触发——它防的是时段表（§5.3）落地后池被撑爆的随机噪音。

insoulforge：Jev `返回选项、概率分布和置信度`，`confidence 低于…0.60…再调用 Router LLM`。
**只取"廉价决策 + 置信度 + 兜底"这个结构**，本项目的"廉价决策"就是加权抽签。

| 项 | 设计 |
|---|---|
| 置信度定义 | 抽签权重归一化后，**最大权重占比**即置信度（无需模型） |
| 阈值 | **< 0.25** → 判定"不确定"，本拍**不动**（继续待机） |
| 兜底 | 所有候选被冷却/黑名单排除时，兜底"继续待机"（原设计已有，此处明确为置信度机制的一部分） |
| 不做的事 | **不**引入第二层"昂贵决策"（本项目没有 LLM 兜底可用），兜底就是不动 |

理由：权重分散时强行抽签等于随机噪音；"不确定就不动"比"随便选一个"更像有性格。

验证：`--schedule-trace` 打印每拍置信度；构造全候选冷却的场景应见"不动"而非硬抽。

### 10.9 ★ 解码失败降级（原设计缺失）

insoulforge：`只重试网络请求失败与 HTTP 429、500、503，不重试其他状态码或成功响应中的格式错误`；
`生图超时不代表服务端未生成，开启重试可能重复生成并计费`（幂等意识）。

映射到本项目：**冷解码 1.4 s 是昂贵操作，失败的动作不该被反复抽中反复失败**。
现有 `onSheetDecoded()` 失败只 `qWarning`，编排器完全不知情 —— 这是真实缺口。

| 项 | 设计 |
|---|---|
| 失败记录 | 解码失败 → 记入 `decodeBlacklist_`（file → 失败时间） |
| 黑名单时长 | **10 min**（短期，允许用户修复素材后自动恢复） |
| 抽签排除 | 黑名单内的动作**不参与抽签**（与冷却/近期窗口并列的第三道排除） |
| 区分可重试 | **文件缺失**可能是临时（半部署）→ 10 min 后可重试；**解码失败/sha256 不符**是素材坏 → 同样 10 min，但日志级别升为 `qWarning` 并点名 |
| 幂等 | 同一动作**并发解码只允许一次**（现有 `decodingFile_` 已保证，保留） |
| 与现有校验关系 | `--verify-assets` 是**离线全量**严格模式；黑名单是**运行期**降级。两者互补，不互相替代 |
| 兜底 | 若某类全进黑名单（如素材包半部署），该类权重归零，抽签自然落到其他类；全空则"继续待机" |

验证：临时目录构造损坏素材（**绝不碰仓库素材**，AGENTS.md 明令），启动后日志应见黑名单生效且不再反复解码该文件。

### 10.10 自我调整权限分级（补 §5 编排器边界）

Coopanion：`changes its figure, colors, walking and snoring on its own, and asks you first before changing sizes, sounds, night mode or names`。

**编排器可以自主改什么、绝不能改什么**（原设计未明确，是真实风险）：

| 可自主（transient） | 不可自主（用户持久设置） |
|---|---|
| 换 override、行走、朝向 | `displayScale_`（尺寸） |
| 临时表演、待机小动作 | `topmost_`（置顶） |
| 进/出 `Sleeping` | **`baseFile_`**（用户显式选的动作） |
| 调整抽签权重 | 语言、主题、名字 |
| 预取、缓存淘汰 | 点击穿透开关（§10.2，用户偏好） |

关键：**`Sleeping` 换 base 是例外** —— 它改的是"当前循环表"，但**必须记住用户原本的 `baseFile_` 并在唤醒后还原**，
否则用户显式选的动作会被睡眠悄悄换掉。这是原设计 §5.7 未写明的隐患。

验证：用户显式选 A → 进睡眠 → 唤醒，base 必须仍是 A（不是 `idle-dozing`）。

### 10.11 reduce-motion 无障碍（新增）

Coopanion：`It follows the system's reduce-motion setting by default: Low when the system asks for less motion, High otherwise. Coo's own walking is not affected.`

| 项 | 设计 |
|---|---|
| 读取 | **`QStyleHints::reduceMotion`**（Qt 6.5+ 引入，本机 6.9 命中），跟随系统，无需自己读注册表 |
| 开启时 | 自主**表演**（play/talent）频率↓、行走频率↓、**禁用**疲劳档的"窗口抖动"反馈（§4.2）、UI 动效跟随系统 |
| **保留** | **base 循环与行走本体不受影响**（与 Coopanion 一致：走路是宠物本体，不是装饰动效） |
| 不做的事 | 不降低素材帧率（那是内容，不是动效）；不完全静止（那就不是桌宠了） |

验证：`--schedule-trace` 打印 reduce-motion 状态；开启后长表演与抖动反馈应消失，base 循环照常。

### 10.12 全屏淡出（~~可选~~ **放弃 —— 2026-12-08 判定越界**）

**结论：不做，且不排进任何阶段。** 理由不是"兼容性没验"，而是**检测手段本身违反 §13.1**：
判断"前台是否全屏"必须 `GetForegroundWindow()` + 读别的窗口几何 —— 那是**读用户在干什么**，
落在 §13.1 修订后的禁止名单里，和 `EnumWindows` / 进程枚举同档。去掉这个检测，功能就不成立
（宠物无从知道有人全屏）。所以本节整条作废，下面的表只作为"当初为什么想做"的记录保留。

真正该留的替代思路（属于宠物自有状态，不查外部窗口）：把"淡出"做成**用户显式开关**的
专注/夜间档位（托盘菜单一项，配 `pet/fade`），或复用已有的 `topmost` 关闭兜底。
如果哪天要做，先回答一句"它读的是机器的粗粒度状态，还是用户的行为？"—— §13.1 的判据。

| 项 | 设计 |
|---|---|
| 检测 | ~~`GetForegroundWindow()` + `GetWindowRect()` 比对宠物所在屏幕几何，判断前台是否全屏~~ → **§13.1 拒绝**（读别的窗口 = 读用户在干什么） |
| 动作 | 全屏时 `setWindowOpacity(0.4)`，退出全屏恢复 1.0 |
| **需验证** | `setWindowOpacity()` 与现有 `WA_TranslucentBackground` 的兼容性**未实测**。两者都走分层窗口，理论上兼容，但**必须先验证再落地**，不能假设 |
| 默认 | **关闭**（可选功能，避免与现有透明渲染冲突） |
| 与穿透关系 | 互补：淡出解决"挡视线"，穿透解决"挡点击"。可独立开关 |
| 优先级 | **最低**。若兼容性验证失败则放弃，改用现有 `topmost` 开关兜底 |

验证：先单独验证 `setWindowOpacity` 在 `WA_TranslucentBackground` 窗口上是否真的改变像素 alpha（导出图量），
再验证全屏检测。两步都过才落地。

---

## 11. 修订后的落地顺序与验证增补

### 11.1 落地顺序（替代 §6.2，纳入增补项）

仍受"另一会话在改行走"的顺序依赖约束。按**独立价值 / 冲突风险**排序：

| 阶段 | 内容 | 冲突风险 | 独立价值 |
|---|---|---|---|
| **0** | 等在途行走改动落地提交 | — | 前置条件 |
| **1** | **单测骨架**（§12.3，**已落地 2026-12-08**：`tests/` + `TestHarness.h` + ctest 注册项 `aig_unit` + 断言下界门禁）+ **配置单源合流**（§12.4 **已落地 2026-12-08**，刻意不做注册表迁移） | **零**（`tests/` 纯新增；配置已单源，老注册表键不读不删，偏好回默认） | 后续所有判定逻辑可单测；新键不再堆注册表。**必须先行**：阶段 3/5/7 都要新增配置键 |
| **2** | 语义标签表（§3，**已落地**：`src/behaviour/ActionSemantics.h`，由 `scripts/gen_semantics.py` 从清单生成、勿手改）+ **busy 修补 #11**（§3.5）+ **解码失败黑名单**（§10.9，**已落地**：`src/behaviour/DecodeBlacklist.h`，10 min TTL，只影响随机抽签、用户显式选择永远可播） | 零（纯新增/小修） | 头顶钮弹着不再自己走掉；坏素材不再反复卡 1.4 s |
| **3** | **点击穿透**（§10.2，**不含临时按键，改用宠物自有宽限窗**）+ **滚轮调大小**（§10.3）（**已落地 2026-12-08**，真实窗口合成验证） | 低（独立输入面） | 宠物不再挡工作；调大小不用翻菜单 |
| **4** | 手势分级含 **Pat**（§4.1/§10.1）+ **可截断 override**（§4.4）（**已落地 2026-12-08**：纯逻辑层 6649b8a，`Pet.cpp` 接线与合成手势验证随后完成；§4.2 注意力账本的完整分级矩阵/冷却属阶段 7） | 中（改鼠标事件） | 轻点/摸头有回应；长表演不再淹没交互 |
| **5** | **节日时机修订**（§10.4）+ **持久账本**（§12.8）+ **权限分级/fail-closed**（§10.10/§12.7）+ **配置 clamp**（§12.4） | 低 | 节日不重复播；用户设置不被自主行为篡改；无人值守不做需确认的事 |
| **6** | 状态机收敛（§4.6）+ 单一调度器（§5.1）+ **收敛/挂起**（§10.6，**已落地 2026-12-10，仅 idle 拍**）+ **置信度**（§10.8，**已落地 2026-12-10**）+ **空转不发声**（§12.9） | **高**（覆盖行走结构） | 81 个闲置动作进入自主行为 |
| **7** | **全局忙感知**（§10.5）+ **双层情绪**（§10.7，**已落地 2026-12-10**）+ 时段/节令表（§5.3）+ **渐进披露**（§12.5） | 中 | 用户忙时安静；宠物有长期性格；106 动作不用翻 3 页 |
| **8** | **reduce-motion**（§10.11）+ 睡眠（§5.7）+ ~~全屏淡出（§10.12）~~ **已放弃：检测越 §13.1 的界** | 低 | 无障碍与安静终态 |
| **远期** | **agent 层**（§12.2）：对话历史 / 记忆注入 / 气泡 UI / 工具面裁剪 | — | 头顶「对话」按钮从 `QToolTip` 占位变成真功能（**气泡 UI 与内存级对话历史已于 2026-12-09 落地**；记忆注入与工具面仍属远期，且工具面按 §13 永久裁剪） |

阶段 **1–2 可立即并行**（不碰行走结构，且阶段 1 是纯新增 `tests/`）；阶段 **6 必须在阶段 0 之后**。
**阶段 1 必须早于 3/5/7** —— 那三个阶段都要新增配置键，先合流单源才不会把"两个存储"变成"两个更乱的存储"。

**每阶段的验收门禁**（借 lite-harness 的 `LITE_TEST_MIN_PASS` 思想，§12.3）：
阶段 1 建成后，后续每阶段**必须附带对应 `tst_<模块>.cpp` 断言**，且断言总数**只增不减**；
`ctest` 绿色**不算通过**，还要核对"实际跑了多少断言"（SKIP 不计失败、进程仍返回 0，绿色可能是假的）。
素材/渲染/窗口栈仍走 §7 / §11.2 的 CLI 自检通道，单测不替代它们。

### 11.2 验证通道增补（补 §7）

| 增补项 | 通道 | 判据 |
|---|---|---|
| Pat 摸头 | 合成"未按键 + 头部来回移动" | 日志出现 `摸头`，且**不**出现 `拖拽` |
| 点击穿透 | 合成点击宠物位置（分别在宽限窗内 / 窗后各一次） | 宽限窗内宠物有反应；窗后宠物无反应且下层收到点击；托盘关掉穿透后立刻恢复可点 |
| 滚轮 | 合成 `mouse_event(WHEEL)` + `GetWindowRect` | 高度按档位变化，**底边 y 不变** |
| 节日 once | `--at` 同日连跑两次 | 只播一次；`kLastFestivalDate` 记录正确 |
| 全局忙 | `--schedule-trace` 增"空闲毫秒"列 | 合成键鼠后归零，抽签不含 Translate/长表演 |
| 收敛/挂起 | `--schedule-trace 20` | 无连续 4 拍自主表演；busy 请求在下一拍出现 |
| 好感度 | `--schedule-trace` 打印 affinity | 7 次轻点后上升；关闭后冻结、重开恢复原值 |
| 置信度 | `--schedule-trace` 打印置信度 | 全候选冷却时"不动"而非硬抽 |
| 解码黑名单 | 临时目录构造损坏素材（**不碰仓库**） | 10 min 内不再解码该文件 |
| 权限分级 | 显式选 A → 睡眠 → 唤醒 | base 仍是 A |
| reduce-motion | `--schedule-trace` 打印状态 | 长表演/抖动消失，base 循环照常 |
| ~~全屏淡出~~ | **不验 —— §10.12 已放弃** | 检测要读前台窗口，越 §13.1 的界（不是兼容性问题） |

沿用仓库既有观测纪律：`QT_FORCE_STDERR_LOGGING=1`、中文日志先试 UTF-8 再退 cp936、
合成点击前**杀掉所有其它实例**（含 `out/dist`）、导出图比对用**原始像素哈希**而非 `Get-FileHash`。

### 11.3 借鉴后的设计主张更新

原主张（§0）：补"动作语义层"与"编排器"，把交互拆成五级手势。

**更新为**：补三层 —— **动作语义层**（机器知道每个动作怎么用）、**编排器**（宠物自己决定下一步）、
**边界层**（点击穿透 / 权限分级 / 全局忙感知 / reduce-motion，决定宠物**何时该安静、何时该让路**）。

第三层是借鉴 Coopanion 后新增的认识：**桌宠的成熟度不在于它会多少动作，而在于它知道什么时候不该动。**
原设计把全部精力放在"让它动起来"（81 个闲置动作），借鉴后补上了"让它安静下来"的另一半。

---

## 12. Agent 层参考：mowangshuying/lite-harness

> 来源：实抓 `github.com/mowangshuying/lite-harness` README 正文。
> 自述「面向 Windows 的 Qt6/C++ 桌面端 AI 编程 Agent 框架 —— 单文件 exe 交付，内置 LLM 工具循环，
> 支持子 Agent 与 Agent 团队、会话/记忆/上下文压缩、Cron 定时调度以及权限审批机制，
> UI 采用三套主题的 FluentUI 风格，并支持中英双语本地化」。
> **这是本项目所有者的自家仓库，与 ai-girls 同栈同作者**，因此参考价值高于 §9 的两个外部项目。

### 12.1 同栈对照（为什么它是最高价值参考）

| 维度 | lite-harness | ai-girls | 结论 |
|---|---|---|---|
| 工具链 | Windows + VS2022 + **Qt 6.9.0 `C:\Qt\6.9.0\msvc2022_64`** + CMake 3.20+ | **完全相同** | 可直接复用构建/部署经验 |
| UI 框架 | FluentUI 子模块，三主题 QSS（light/dark/atomOneDark）经 qrc | **完全相同** | 控件与样式纪律一致 |
| 本地化 | 中文源文本 + Qt Linguist en-US 译文，构建期 lrelease 内嵌 | **完全相同**（`i18n/`） | i18n 管线同构 |
| 源码组织 | `src/` **扁平无子目录**，分层靠 include 纪律 | **完全相同** | 新增模块照此落位 |
| 文档 | `docs/doc.md` 单文件五部分，**按权威等级排序** + 同步纪律 | `docs/ai-girls-design.md`（本文） | 见 §12.10 |
| **测试** | **ctest 纯函数单测**，38 套件 / 2605 断言（带夹具） | **已合流**：`tests/` 纯函数单测 + ctest 注册项 `aig_unit` + 断言下界门禁（套件清单与断言数的**口径单源在 AGENTS.md「单元测试」章**，本文不复述）；仍**无 lint、无 CI** | ★ 最大缺口已填，见 §12.3 |
| **配置** | **`config.json` 单源**（QSettings 自定义 Json 格式，**弃用注册表**） | **已合流**：`<exeDir>/config/config.json` 单源，复用子模块 JSON 后端，不写注册表 | ★ 见 §12.4 |
| 定位 | AI 编码 agent（有 LLM、有工具、有权限门） | 桌宠（纯素材播放，无 LLM） | agent 层是**演进**而非异质依赖 |

**关键结论**：头顶「对话」按钮当时是 `QToolTip` 占位（`Pet.cpp:359`；2026-12-09 已换成真气泡
`PetChatBubble`，占位结论保留在此作为决策现场的记录）。
它的真正出路**不是引入异质 LLM 依赖**，而是**沿用自家 harness 的同栈架构演进**。
这修订了 §8 原先"不引入 LLM"的一刀切表述（见 §12.11）。

### 12.2 lite-harness 只借工程纪律，**不是架构蓝图**

> **定位纠正（用户明确）**：本项目**仅仅是 ai 娘桌宠**，**操作能力始终有限**。
> lite-harness 是**面向编码的 Agent 框架**，它的组件清单（27 工具循环 / 子代理 / Agent 团队 /
> worktree / MCP / workflow 编排 / PathGuard 沙箱）**不是本项目的路线图**。
> 本节只取它的**工程纪律**；桌宠的**能力清单**来自 Coopanion 与 insoulforge，见 **§13**。
> （2026-12-17 用户裁定：定位扩展为「桌宠 + 助手」，`web_fetch` 工具实现作为工程纪律的一部分
> 原样移植，fetch-only；其余组件清单照旧不是路线图，见 §13.1/§13.3。）

**可借的工程纪律**（与"是不是 agent"无关，任何 Qt 项目都适用）：

| lite-harness 纪律 | 本项目采纳 | 小节 |
|---|---|---|
| ctest 纯函数单测骨架 + 断言下界门禁 | 填补「无测试」缺口（**已落地 2026-12-08**） | §12.3 |
| `config.json` 单源 + `pet/` 命名空间 + 惰性重载 + clamp 回退 | 结束"两个存储"混乱（**单源已落地 2026-12-08**；惰性重载与 clamp 回退待办） | §12.4 |
| 折叠式渐进披露 | 106 动作菜单 / 头顶钮（**动作页已落地 2026-12-09**，但消掉"翻 3 页"的不是折叠披露而是独立动作页；头顶钮悬停展开未落地） | §12.5 |
| `system` 字节恒定 + 尾部注入块 | 人格恒定（**已落地**，`PetConversation` 的 `kSystemPersona`）、好感度进注入块（待办，属阶段 7） | §12.6 |
| 权限门撤的是"问不问"不是"许不许" + 异步 fail-closed | 自主行为硬边界 | §12.7 |
| JSON 持久账本 + at-least-once | 节日每日一次 / 错过补播 | §12.8 |
| 空转段不发卡，避免刷屏 | 抽签"不动"时不发声 | §12.9 |
| 文档按权威等级排序 + 同步纪律 | 本文 13 章的冲突优先级 | §12.10 |

**明确不借的架构**（借了就把桌宠做成编码助手，违背定位）：

| lite-harness 组件 | 为什么不借 |
|---|---|
| **LLM 工具主循环（27 工具）** | 桌宠不需要"工具循环"这个框架。它需要的是**表演 + 表达情绪 + 对话 + 记住你**，不是"规划—调工具—观察—再规划" |
| bash / read_file / write_file / edit_file / glob | **操作能力永久有限**：桌宠不读写用户文件、不执行命令。见 §13.1 硬边界 |
| 子代理 `task` / Agent 团队 7 工具 / `create_worktree` | 单角色单会话，无并行协作语义 |
| MCP `connect_mcp` / `workflow` 六原语编排 | 无外部服务、无多步编排需求 |
| `PathGuard` 沙箱围栏 | 无文件工具即无需围栏 |
| `TodoWriter` / Todo 进度卡 / 任务图 6 工具 | 桌宠不做任务管理 |
| `CompactManager` 五段压缩管线 | 对话短，单段截断足够；五段管线是编码长会话的产物 |
| `GoalManager` / `ActivityLedger` / `HeatmapGrid` | 编码会话的度量与目标闸门，桌宠无此语义 |

**唯一已同构的既有事实**：现有 `decodePool_` 后台解码 + `QueuedConnection` 回投，
与 lite-harness 的"后台任务 + 通知注入"是同一个异步模式 —— 这是**巧合的同构**，
不是"要照它扩展"的理由。现有实现已够用，不改。

### 12.3 ★ 可测性增补：纯函数单测（填补本项目最大缺口，**已落地 2026-12-08**）

**这是本次借鉴最高价值的一条。** 本节写就时本项目 AGENTS.md 明写「无测试、无 lint、无 CI，
别去找测试命令」——**该结论已作废**（`tests/` 已建成并接进 ctest；仍然无 lint、无 CI）。
而本设计（§3–§11）产出的**绝大部分逻辑都是纯函数**，天然可单测：

| 本设计的纯函数 | 可断言的判据 |
|---|---|
| 语义标签表查询（§3） | 覆盖恰好 106 条；`Loop`/`Translate`/`Stateful` 计数与归类表一致；无重复无遗漏 |
| 时段表 / 节令表（§5.3、§10.4） | 边界时刻（06:00/11:30/22:00/午夜）命中正确；窗口互不重叠；跨日切换 |
| 加权抽签 + 置信度（§5.2、§10.8） | 权重归一化和为 1；置信度 <0.25 时返回"不动"；全候选排除时兜底 |
| 冷却 / 近期窗口 / 黑名单（§5.4、§10.9） | 5 min 内同动作不重抽；类别连续 ≤2；黑名单 10 min 后自动恢复 |
| 好感度评分（§10.7） | 各事件分值正确；clamp 到 0–100；关闭后冻结、重开恢复不补算 |
| 手势分级判定（§4.1、§10.1） | 位移/时间阈值边界；Pat 方向反转计数；Tap 与 Drag 互斥无空隙 |
| 优先级打断矩阵（§4.5） | 5×6 矩阵逐格断言；`minHold` 门槛；`interruptible=false` 不可打断 |
| 编排收敛（§10.6） | 连续 ≤3 拍；挂起只保留最新一个；超 2 拍过期作废 |
| 朝向镜像（§3.4、§4.3） | `Front` 强制不镜像；`visibleSpriteRect()` 与 `paintEvent()` 镜像一致 |

**照搬 lite-harness 的骨架**（它已验证可用，且同栈）：

- `tests/TestHarness.h` 极简断言骨架 + `tests/tst_<模块>.cpp` 暴露 `int tst_<模块>()`；
  `tests/main.cpp` 加一行调用即可，**无需改 CMakeLists**（`file(GLOB test_src CONFIGURE_DEPENDS)` 自动收录）。
- 产物落 `build/tests/`，**与 `bin/` 分开、不进发布包**。
- 只测**纯函数**：不碰 GUI、不碰素材解码（那是秒级 I/O，不该进单测）。
  素材相关仍走现有 `--verify-assets` / `--dump-frame` CLI 通道。

**实际落地形态**（2026-12-08 起；与初稿的差异，数值口径单源在 AGENTS.md「单元测试」章）：

- 目标 `ai-girls-tests` = `tests/main.cpp` + `tests/tst_*.cpp` + `src/Behavior.cpp` + `src/ActionLibrary.cpp`，
  **只链 `Qt6::Core`**、控制台子系统（不是 WIN32），ctest 注册项只有 `aig_unit` 一个。
- **新 suite 必须同时进 `tests/main.cpp` 的 `kSuites` 显式注册表**：CMake 把实际编译的 `tst_*.cpp`
  清单以**编译期宏** `AIG_TEST_SOURCES` 注入，驱动交叉核对，编译了但没注册 → `REGISTRY MISMATCH` 退出码 3。
  这套设计就是为了堵「文件躺在 `tests/`、编译链接全绿、就是没人跑」。
- 每个 suite **返回本 suite 的失败数**（`failCount()` 前后差值），返回全局计数会触发
  `ACCOUNTING MISMATCH` 退出码 3。
- 断言下界门禁 `kMinAssertsFloor`：FAIL=0 但断言数低于下界 → 退出码 2 `COVERAGE REGRESSION`，
  防「循环静默不迭代」的假绿。**加断言要同步抬高它**；环境变量 `AIG_TEST_MIN_PASS` 只能再抬高、不能压低。
- 新 suite 用 `CHECK`/`CHECK_MSG` 宏（带文件行号）；两参 `check(cond, msg)` 只为兼容 lite-harness
  风格生成的 suite 而存在，手写不要选它（默认 `file="unknown", line=0`，失败不打位置）。
- 单测**禁止读写文件**：素材完整性走 `--verify-assets`，"语义表↔清单覆盖"这类需要读清单的校验
  也在那里（上表里的"覆盖恰好 106 条"因此是**离线通道**的判据，不是 `tst_*` 里的）。

**必须照搬的两个坑（lite-harness 已踩过）**：

1. **SKIP 不计失败、进程仍返回 0** —— 带夹具的套件在环境变量缺失时走 SKIP，
   `ctest` 看起来是绿的，实际只跑了非 SKIP 的组。
   → 本项目若引入夹具，**必须同时引入断言下界**（lite-harness 用 `LITE_TEST_MIN_PASS`），
   把"跑到了多少断言"变成硬门禁，否则绿色是假的。
2. **夹具目录名有硬约束**（lite-harness 要求 `LITE_TEST_TMPROOT` 必须以 `tmp-test` 结尾）。
   → 本项目若设同类变量，约束要写进 AGENTS.md，否则下个人照样踩。

**与现有验证手段的关系**：单测**不替代** CLI 自检，两者互补 ——
单测覆盖"判定逻辑对不对"，CLI 自检覆盖"素材/渲染/窗口栈对不对"。
本设计 §7/§11.2 的 CLI 通道全部保留。

### 12.4 ★ 配置单源合流（**已落地** 2026-12-08）

**原来的问题**（AGENTS.md 旧版已记录）：本项目有**两个存储** ——
桌宠的 `displayScale/windowPos/topmost/language` 在 **QSettings 注册表**，
主题在 **FluConfigUtils 的 config 文件**，「别去 QSettings 找主题键」。

本设计要新增一大批键：`clickThrough`、`affinity`、`affinityEnabled`、`lastFestivalDate`、
编排频率、反馈强度、reduce-motion 覆盖……（~~全屏淡出开关~~ 已随 §10.12 放弃，不再列入）
**继续往注册表堆会把"两个存储"变成"两个更乱的存储"，所以先合流再加分支。**

落地的实现是 `src/AppConfig.{h,cpp}`（命名空间 `appConfig`）。与初稿的差异如下：

| 初稿方案 | 实际落地 | 差异原因 |
|---|---|---|
| 单源 `<config>/config.json`，QSettings **自定义 Json 格式**，**弃用注册表** | 同一目标，但**不自研 Json 格式**：直接用子模块 `utils/FluConfigStore.h` 已有的 JSON 后端 + `FluConfigUtils::configure(<绝对目录>, "config", FluConfigFormat::Json)` | 子模块已经写好 `flatten()` / `buildObject()` 与 `.json` 格式注册，自己再写一份是重复实现 |
| 位置 `<config>/` | **`<exeDir>/config/config.json`**（可执行文件同级） | 发布包是解压即用的目录，同级最直观；且 `configure()` 内部是 `QDir(dir).filePath(name)`，**相对目录会按 CWD 解析**，必须传绝对路径 |
| 桌宠键挂 **`app/` 组** | 挂 **`pet/` 组**（`pet/displayScale` / `pet/windowPos` / `pet/topmost` / `pet/language`） | `app/` 太泛，与子模块的 `config/`、`translation/` 并列时读起来像"应用级"而不是"桌宠级"。**本节以下以及 §12.10 表里的 `app/x` 一律按 `pet/x` 读** |
| 键名常量单源（`petsettings` 命名空间保留） | 改成**访问器单源**：`petsettings` 命名空间已删除，读写收进 `appConfig::` 函数 | 只统一键名挡不住真坑 —— **一个文件只能有一个 `QSettings` 实例**，两个实例缓存独立，后一次 `sync()` 会整篇重写吃掉对方的键。`appConfig` 因此每次现取 `FluConfigUtils::getUtils()->getSettings()`，不缓存指针 |
| 旧注册表键**读时兼容、写时迁移**（lite-harness 对旧三键的策略） | **刻意不迁移**：不读也不删旧键，代码里不允许出现默认构造的 `QSettings` | 用户明确决定「直接重来，不读注册表」。代价是升级后位置/缩放/置顶/语言/主题回默认 |
| 非法值由各消费点校验后回退默认 | 已照此做（`displayScale` 只认 `> 0`、`windowPos` 解析失败当"没存过"） | 同上。§9.2-17 的"统一 clamp + 写回"仍是待办 |

**仍未落地**（是待办，不是现状）：`SettingsCache.h` 式的 `(exists,mtime,size)`
惰性重载（手改 config.json 免重启生效）、写侧与缓存失效成对、新参数统一 clamp + 写回、
`config/language`（子模块读）与 `pet/language`（本项目读）的双键联动。
一条初稿未预见的子模块限制：`FluConfigUtils::setTheme` 只写 `Light` / `Dark`，
Atom One Dark 会被折叠成 Dark，所以**第三套主题恢复不了**（细节见 AGENTS.md「配置存储」章）。

### 12.5 折叠式渐进披露 → 106 动作菜单与头顶钮

lite-harness `docs/doc.md` 第四部分是「**折叠式渐进披露**的设计原理」，
其流式渲染用「思考块 / 工具执行块**折叠**动画 + Todo 进度卡」，会话侧栏可收起、由浮动钮恢复。

**映射到本项目的两个真实痛点**：

1. **106 动作菜单**：现有是**硬拆平衡分页**（`menuRowBudget()` 算行预算，吃喝 21→3×7、玩耍 24→3×8）。
   这是"放不下就切页"的机械方案，用户要在 3 个兄弟页里翻找。
   渐进披露的改法：**类目 → 最近用过 / 收藏优先 → 需要时才展开全量**。
   分页机制保留作兜底（小屏仍需要），但**默认路径不再是翻 3 页**。
   > **落地情况（2026-12-09）· 解法与本节初稿不同**：真正消掉"翻 3 页"的不是折叠披露，
   > 而是主窗口新增的**「动作」页**（`ActionsPage`）——106 个动作按 5 类目铺成 96×96 方块网格，
   > 数据源是零 I/O 的 `ActionSemantics.h`，点方块 → `Pet::playAction` → `switchAction`（与托盘菜单同语义），
   > 当前 base 的方块靠 `baseActionChanged` + dynamic property `current` 高亮。
   > **缩略图刻意不做**（每张冷解码 ~1.4 s ×106、解码池单线程是内存红线），所以方块只有类目分组没有预览。
   > 初稿设想的"最近用过 / 收藏优先"**未落地**；托盘菜单的分页机制原样保留作小屏兜底。
2. **头顶三圆钮**：现有固定 3 个（对话/设置/退出）。Coopanion 允许**选最多 6 个**（§9.2）。
   渐进披露的改法：**默认 3 个，悬停展开更多**，而不是把 6 个常驻头顶挡住角色。
   > **未落地**：仍是固定 3 个。2026-12-09 只改了几何——从横在头顶改成**围成一圈**
   > （对话在她左、设置在她右、退出在她脚下，尖朝下的等腰三角），因为头顶那条带现在要让给气泡落点。
   > "悬停展开更多"与"持久化披露层级"都还是待办。

**纪律**：披露层级要**持久化用户偏好**（lite-harness 侧栏收起偏好持久化后由浮动钮恢复），
不要每次启动都回到默认折叠态。

### 12.6 记忆与人格注入纪律 → 双层情绪的 prompt 形态

lite-harness 的记忆/项目指令注入有两条硬纪律：

- **`system` 全程字节恒定**，记忆与项目指令以 **`<agent_context>` 注入块随请求尾部下发**。
- 项目指令**两级互斥只取一份**（仓库根 `AGENTS.md`，没有则回落 `<config>/AGENTS.md`，都没有则不产生该段）；
  正文超 **16000 字符只下发前缀**并标注「first N of M characters shown」；**会话中途编辑下一回合即生效**。

**映射到桌宠 agent 层**（远期，但纪律现在就定）：

| 层 | 内容 | 纪律 |
|---|---|---|
| **人格（恒定）** | 角色设定、说话风格、素材包语义 | **字节恒定**，不随好感度/情境变化 —— 否则每轮 prompt 都变，缓存全失效、人格漂移 |
| **注入块（尾部）** | `affinity_` 当前值、`attentionDebt_` 档位、近期互动环形队列、当前时段/节令、当前 base 动作 | 随请求尾部下发，**每轮可变** |

这正好承接 §10.7 的双层情绪：**长期好感进注入块，不进人格**。
人格漂移是桌宠"变了一个人"的根因，恒定 system 是防它的唯一可靠手段。

> **落地情况（2026-12-09）· 人格层已落地，注入块仍属远期**：
> 对话收进 `PetConversation` 后，人格就是每次请求的**首条 `system` 消息**（`kSystemPersona`），
> 字节恒定、不随情境变化 —— 纪律照此执行。两条初稿未预见的细节：
> ① 它是 **prompt 文本不是 UI 字符串**，所以刻意**不进 `tr()`、不进翻译目录**（否则切语言会改人格）；
> ② 它的文案本身就是 **§13 边界回述给模型**（"你只能通过文字陪伴用户，表达情绪；
> 你不能操作电脑，也不能获取外部内容"），即定位约束同时作用于代码与 prompt 两侧。
> 注入块那一行（好感度 / 疲劳档 / 近期互动 / 时段节令 / 当前 base）**未落地** ——
> 它依赖 §10.7 双层情绪，属阶段 7。
>
> **存储形态与初稿不同**：初稿写"照搬 lite-harness 的 Markdown + frontmatter"，
> 实际落地是**内存级 `QVector<Msg>`、不落盘、单会话**。原因是 §13.1 的硬边界：
> 跨会话记忆要写文件，而**读写用户文件是永久禁止项**（只读自己的素材包与自己的配置）。
> 所以"宠物记得你"的当前含义是**本次运行内记得**，重启即清空 —— 这是定位决定的，不是偷懒。
> 预算裁剪已落地（`chathistory::estimateTokens` + `trimToBudget`，上限取 `pet/modelContextLen`，默认 8192）。

**近期互动的遗忘**照搬 insoulforge「逐步遗忘，不设固定天数」（§10.7），
但**存储形态**照搬 lite-harness 的 Markdown + frontmatter（`MemoryRules` 有五条回落 / slug / 三重去重 / 写读往返判据，可单测）。

> 这条**未落地且与 §13.1 冲突**：Markdown 记忆要落盘，落盘就越"不读写用户文件"的界。
> 若将来要做，只能落在**应用自己的配置目录**（`<exeDir>/config/`，与 `config.json` 同处），
> 且必须先回答"这算不算用户文件"。当前结论：**不做**。

### 12.7 权限门与 fail-closed → 自主行为边界（近期可用）

lite-harness 的权限门有两条极重要的语义：

- **`permissionApproval` 撤的是「问不问」不是「许不许」**：
  关掉审批后，bash 硬拒绝黑名单、workflow 的 `deny` 策略、文件工具的工作区越界拦截**都不受影响**。
  缺省/读不出的一律**回退 `true`（fail-safe 多问一次）**。
- **异步回合 fail-closed**：cron / 团队唤醒 / 后台唤醒**不弹卡，直接定值拒绝**。
  内联审批卡**拒绝为默认焦点**。

**映射到本设计 §10.10 权限分级，补两条硬规则**：

1. **"自主行为开关"撤的是"要不要问"，不是"能不能改用户设置"**。
   即使用户关掉所有确认，编排器**仍然不得**改 `displayScale_` / `topmost_` / `baseFile_` / 语言 / 主题。
   这些是**硬拒绝表**，与开关无关（照搬 bash 硬拒绝黑名单不受 `permissionApproval` 影响的语义）。
2. **无人值守时 fail-closed**：自主行为（调度器触发、午夜节日、睡眠唤醒）属于"异步回合"，
   **任何需要用户确认的事一律不做**，而不是弹卡等着。
   桌宠没有"用户正在看"的保证，弹卡可能整夜无人应答。
3. **缺省回退保守值**：新开关读不出时回退到"更安静/更不打扰"的一侧（照搬 fail-safe 多问一次）。

### 12.8 定时与持久账本 → 节日/时段（近期可用）

lite-harness cron：**7 段表达式**（秒 分 时 日 月 周 年，周 0=周日）、**JSON 持久账本**、**at-least-once 投递**。

**映射**：§10.4 的节日"每天只播一次 + 重启不重复 + 错过补播"本质就是 cron 语义。
采纳其**账本形态**而非引入 cron 引擎：

| 项 | 设计 |
|---|---|
| 账本 | `pet/lastFestivalDate` + `pet/lastDayPart`（config.json，§12.4 单源） |
| 投递语义 | **at-least-once**：宁可重启补播一次，不可漏播（与 lite-harness 一致） |
| 幂等 | 补播前查账本，同日同动作**不重复**（§10.4 已定） |
| 午夜定时器 | 单发 `QTimer` 到下一个本地午夜，触发后重新武装；**不用高频轮询** |
| 不做的事 | **不引入 7 段 cron 解析器** —— 桌宠只需要"每日/午夜/时段"三种，硬编码表足够（对齐 `Behavior.cpp` `kWindows` 风格） |

### 12.9 空转不发声 → 反馈与日志纪律

lite-harness 上下文压缩的 UI 纪律：四张轻量卡（已卸载/已归档/已微压缩/已裁剪）**互不合并**，
且**只在该段真改动了内容时才发**（**空转段不发卡，避免每请求刷屏**）。

**映射到桌宠**（强化 §10.8 置信度机制）：

- **抽签结果是"不动"时，不产生任何可见反馈、不打日志**（空转不发声）。
- **冷却/黑名单排除导致的候选减少，不提示用户**（那是内部调度，不是事件）。
- **只有真正换了动作/真正发生了交互才发声**（现有 `临时动作：…` / `回到基础动作：…` 日志已是此形态，保留）。
- 反例警戒：不要为了"可观测"给每拍抽签都打一行日志 —— 8–15 s 一拍会整夜刷屏，
  把真正有用的 `后台解码` / `临时动作` 淹掉。`--schedule-trace` 是**显式自检通道**，不是常开日志。

### 12.10 文档权威分级与同步纪律

lite-harness `docs/doc.md` 单文件五部分，**按权威等级排序**，第一部分是「文档索引与同步纪律」
（各部分权威等级、「该读哪篇」速查表、**冲突优先级**与同步纪律）。

**本文档采纳**（本文已 12 章，需要明确谁说了算）：

| 权威等级 | 章节 | 说明 |
|---|---|---|
| **最高（定位）** | **§13 定位与能力边界** | **本项目是 ai 娘桌宠与有限助手（2026-12-17），操作能力永久有限，联网仅限 §13.2-D 的 fetch。与任何其它章节冲突时一律以 §13 为准** |
| **最高（事实）** | §1 现状盘点、§3.5 缺陷 #11 | **实测事实**（带行号），与其它章节冲突时以此为准。**但 §1 是 2026-12-07 写就时的快照**，后续落地已推翻其中多行（见 §1.2 表下的注）——**当前现状的权威是 AGENTS.md「仓库现状」章**；§1 的用途是理解"当初为什么要这么设计"，不是查现在长什么样 |
| 高 | §3 语义归类、§4 交互、§5 编排 | 原始设计，基于本仓现状 |
| 高 | §10 增补（标 ★ 者） | **修订**原始设计，冲突时**以 §10 为准**（每项已注明修订了哪一节） |
| 中 | §9 外部参考取舍、§12 自家 harness 参考 | 借鉴来源与理由 |
| 约束 | §8 设计边界 | 任何增补不得违反；**§12.11 对 §8 的修订除外** |
| 执行 | §6 / §11 落地顺序 | **以 §11.1 为准**（§6.2 是修订前版本） |

**同步纪律**：落地实现后，**事实性结论回写 AGENTS.md 与 README**（README 只写已落地事实），
本文档保留设计推导过程；**不要在两处写同一份数值**（lite-harness 明确「口径单源在 AGENTS.md，README 不复述以免两处漂移」）。

### 12.11 边界修订：工程纪律分阶段，**操作能力永久有限**

§8 原写「**不引入 LLM / 网络依赖 / 插件体系**」。参考自家 harness 后需要精确化，
但**精确化的只是"工程纪律何时采纳"，不是"操作能力何时放宽"**：

| 阶段 | 边界 |
|---|---|
| **当前（素材播放期）** | 不引入 LLM / 网络 / 插件。纯本地零依赖是既有优势，也是素材「禁止商用」红线下的安全形态 |
| **近期（零网络零模型）** | §12.3 单测骨架、§12.4 配置单源、§12.5 渐进披露、§12.7 fail-closed、§12.8 持久账本、§12.9 空转不发声、§12.10 文档纪律 —— **可立即落地** |
| **远期（有限对话能力）** | 头顶「对话」按钮从占位变成**能聊天、能记住你、能表达情绪**。**能力清单见 §13.2，来源是 Coopanion 与 insoulforge，不是 lite-harness 的工具循环** |

**操作能力永久有限（任何阶段都不放宽）** —— 详见 §13.1：
桌宠**不**操作电脑、**不**读写用户文件、**不**执行命令、**不**改用户持久设置、
**不**联网搜索（唯一例外：§13.2-D 的 fetch 抓取工具，2026-12-17 用户裁定）。
这不是"当前阶段先不做"，而是**定位本身**：ai 娘桌宠 + 有限助手（2026-12-17），助手面仅 fetch 一项。

**不变的硬边界**：
- 不引入新素材、不重压缩 WebP（sha256 必须稳定）。
- 素材禁止商用 → **不得做成付费/商业形态**，"按量计费"永久排除。
- 不抄参考项目代码（insoulforge AGPL-3.0；lite-harness 是自家仓库可复用代码，但仍需确认许可证与 GPL-3 传染的相容性）。
- 不改播放层两层架构、不改退出语义。

**与 §9.3 的关系**：§9.3 排除的是 **Coopanion 式的 LLM 接入形态**（API key 管理 + 计费 + 用量统计页 + 断网即废）
与 **computer use**。这两条**永久成立**。远期若做对话，也必须是**用户自备、可关、断网即静默**的形态，
且**绝不因此获得任何操作电脑的能力**。

---

## 13. 定位与能力边界：ai 娘桌宠 + 有限助手

> **用户明确裁定**：「操作能力是始终有限的，具有的一些能力参考仓库 insoulforge 与 Coopanion，
> 本项目定位仅仅为 ai 娘桌宠。」
>
> **2026-12-17 用户裁定（定位扩展）**：「不仅仅是一个桌宠更是助手，能联网获取一些有用的数据」——
> 据此放开**唯一一项**联网能力：对话内 fetch 网页抓取（fetch-only，不做搜索，条款见 §13.2-D）；
> 本章其余禁止清单**全部不变**。
>
> 本章是**全文最高约束**，优先级高于 §10 / §12 的任何增补。
> 前面章节若与本章冲突，**以本章为准**（权威等级见 §12.10，本章置顶）。

### 13.1 操作能力硬边界（永久，任何阶段都不放宽）

桌宠**永远不做**下列事情。这不是"当前阶段先不做、以后可以加"，而是**定位本身**：

| 永久禁止 | 说明 |
|---|---|
| **操作电脑** | 不控制鼠标键盘、不点击别的窗口、不替用户输入。Coopanion 的 computer use **永久排除**（它自己都要四档确认 + 风险告知 + 30 min 同意期 + 40 次请求上限）。**API 级判据**（2026-12-08 修订，覆盖 §10.2/§10.5/§10.12 的具体取舍）：读机器的**粗粒度状态**——已流逝时间、系统是否请求减少动效、用户是否有任何输入活动（`GetLastInputInfo`、`QStyleHints`、`QDate/QTime`）——**允许**；读用户**正在做什么**（前台窗口 / 进程 / 标题 / 内容：`GetForegroundWindow`、`EnumWindows`、`CreateToolhelp32Snapshot`）**禁止**；任何需要**钩子、注入、全局热键、跨进程按键状态**的写法（`SetWindowsHookEx`、`SendInput`、`keybd_event`、`GetAsyncKeyState` 轮询、`RegisterHotKey`）**一律禁止**，无论它看起来多"只读" |
| **读写用户文件** | 不读用户文档、不写用户磁盘、不改用户代码。只读自己的素材包与自己的配置 |
| **执行命令** | 无 bash / shell / PowerShell / 脚本执行能力 |
| **改用户持久设置** | 编排器不得改 `displayScale_` / `topmost_` / `baseFile_` / 语言 / 主题 / 点击穿透开关（§10.10 + §12.7 硬拒绝表，**与任何开关无关**） |
| **联网取内容** | **2026-12-17 修订**：抓取对话中给出的网页（fetch-only）**放开**，走 §13.2-D 的 fetch 工具——**仅 http/https、不搜索、不调用付费/外部内容服务、不因此获得任何操作能力**；搜索（Bing/Google/任何搜索接口）与订阅制搜索服务**仍然禁止**。模型连接照旧：**用户自备、可关、断网即静默**。fetch 的安全闸门（SSRF 私网拦截/重定向逐跳复检/体积与时长上限/失败显式回报）是**实现的一部分，不是可选加固**——照搬 `lite-harness` 的 WebRules/WebFetcher 纯函数层与测试钉死 |
| **任务管理 / 插件扩展** | 不做 Todo / 任务图 / 工作流编排 / MCP / 扩展市场 / Lua 工具 |
| **多实例 / 多角色协作** | 单实例锁是刻意设计；无子代理、无 Agent 团队 |
| **付费 / 商业形态** | 素材禁止商用（`res/pets/qwen/ATTRIBUTION.md`），按量计费永久排除 |

**唯一允许的"操作"是操作它自己**：移动自己的窗口、播放自己的动作、表达自己的情绪、
记住与用户的互动、在自己的气泡里说话、改自己的**临时**状态。

### 13.2 能力清单（来源：Coopanion + insoulforge）

桌宠**能做**的事，逐项标注来源。**这张表才是能力路线图**，不是 lite-harness 的组件表。

#### A. 表演与身体（本项目素材已有，来源：本仓 106 动作）

| 能力 | 落点 |
|---|---|
| 循环 base 动作 + 一次性 override 借用舞台 | 现有两层架构，保留 |
| 自主行走（平移 + 朝向镜像） | 已移除（2026-12-12 用户裁定：待机不自己走动）；行走只剩模型 walk 工具 |
| 原地炫技（Pivot：spin-360 / run-turn-left） | §3.3，当前闲置 |
| 106 动作按语义分层调度 | §3 / §5，81 个闲置动作进入自主行为 |
| 时段 / 节令 / 节日表演 | §5.3 / §10.4 |
| 夜间睡眠与唤醒 | §5.7 |

#### B. 触摸与交互（来源：**Coopanion**）

| 能力 | Coopanion 原文要点 | 落点 |
|---|---|---|
| 六级手势：轻点 / 双击 / **摸头** / 长按 / 拖拽 / 甩出 | `click to poke` / `rub back and forth over its head to pat` / `drag to pick up` / `let go mid-swing to throw` | §4.1 / §10.1 |
| 甩出物理（摩擦 + 撞边回弹） | `Let go mid-swing to throw it` | 现有 `beginFling()`，保留 |
| 跨显示器落点保持 | `drop it on another display and it stays there` | 现有 drag 不夹边界，需明确多屏语义 |
| **点击穿透** + 宽限窗（原「临时可点键」，§13.1 否决跨进程键态轮询） + 例外清单 | `clicks reach the window beneath Coo while it walks and talks` | §10.2 |
| 悬停出按钮 / 点击收起 / 离开再回来才重现 | `Rest the pointer on Coo to see your hover buttons` | §12.5（本项目现为右键出钮，取舍见该节） |
| 滚轮 / 滑块调大小与透明度 | `scroll over its button to adjust it` | §10.3 |
| 反馈强度可配置 | `Habits → Response mode decides which touches Coo answers right away` | §10.11 配套 |
| 全屏时淡出 | `40% by default while the foreground window fills Coo's display` | §10.12（需先验证兼容性） |
| 跟随系统 reduce-motion | `follows the system's reduce-motion setting by default` | §10.11 |
| 气泡：指针进入保持打开 / 点击跳过当前行 | `move the pointer into an open speech bubble to keep it open` | ~~远期对话 UI 规范~~ **回复泡不采纳（2026-12-09 用户裁定）**：悬停续期只适用于*正在被操作*的表面，头顶输入泡本来就没有超时；回复泡按渲染行数定时收起，鼠标停在上面也不例外 |
| 节日感知时机 + 一次性 | `when it first appears on your desktop that day, or at midnight`；`once` | §10.4 |
| 提醒错过补响 | `Alarms missed while the app was closed go off the next time it starts` | §12.8 账本 |

#### C. 情感与记忆（来源：**insoulforge**）

| 能力 | insoulforge 原文要点 | 落点 |
|---|---|---|
| **长期好感度**（规则评分，无 LLM） | `启用好感度 - 默认开启，可…关闭并热更新` | §10.7 `affinity_` |
| 好感度可热开关、历史保留、重开恢复、**不补算** | `历史分数保留，重新开启后恢复，不补算关闭期间的变化` | §10.7 |
| 短期疲劳（连点会烦） | 本项目原创，与好感度互补 | §4.2 `attentionDebt_` |
| 近期互动**逐步遗忘，不设固定天数** | `近期事项逐步遗忘，不设固定天数` | §10.7 / §12.6 |
| 记忆分层：人格恒定 + 情境注入 | 借 lite-harness 注入纪律承载（§12.6），**内容语义来自 insoulforge** | §12.6 |
| 每日整理 / 停机补跑 | `每日执行状态持久化，停机错过后启动补跑一次` | §12.8 |
| 廉价决策 + 置信度 + 兜底 | Jev `confidence 低于…0.60…再调用 Router` | §10.8（**只取思想，不引入模型**） |
| 忙碌合并到下一轮、轮次上限、终局收敛 | `忙碌时合并到下一轮`；`最大迭代轮数默认 8` | §10.6 |
| 失败保留重试 + 幂等意识 | `只重试…429、500、503`；`生图超时不代表服务端未生成` | §10.9 解码黑名单 |

#### D. 有限对话（**已落地** 2026-12-08/09，来源：Coopanion 的气泡 + insoulforge 的记忆）

| 能力 | 边界 |
|---|---|
| 在气泡里说话、回应用户 | **只表达，不操作**。说话内容不触发任何电脑操作 |
| 记住用户称呼 / 偏好 / 近期互动 | ~~只存自己的配置目录，不读用户文件~~ → **实际是内存级、不落盘、单会话**（重启即清空）。落盘要写文件，越 §13.1 的界，理由见 §12.6 |
| 人格恒定、好感度影响语气 | 人格恒定**已落地**（`PetConversation` 的 `kSystemPersona`，字节恒定、刻意不进翻译目录）；好感度影响语气**未落地**（属阶段 7，§12.6） |
| 模型连接 | **用户自备、可关、断网即静默**；不做计费/用量统计页。**已落地**：`pet/modelUrl` 为空**绝不发请求**（§13 门控在 `PetConversation::send()` 里先于任何状态变更，草稿原样交还输入框），失败只落状态行、不弹卡 |
| **fetch 工具（2026-12-17 用户裁定，定位扩展为「桌宠 + 助手」）** | 对话内抓取网页（fetch-only）：模型回复里写 `{{fetch:网址}}`，异步抓取后回执以 quiet system 注记回喂（walk/display 同款通道），用户在「会话」页工具块看到「已抓取」与目标网址。**仅此一项联网，无搜索**：她只能抓**对话中出现的网址**（用户贴的链接、或她已知的确切地址），不能发现新内容。安全闸门照搬 lite-harness（全部纯函数 + 单测钉死）：URL 白名单 http/https、拒 userinfo/控制字符、**SSRF 私网字面量拦截**（loopback/私网段/link-local 云元数据/IPv6 唯一本地与链路本地，含 `2130706433`、`0x7f.1` 等 inet_aton 变体与 `::ffff:127.0.0.1` 映射形）、**重定向手动逐跳复检**（每跳重跑全套检查 + 5 跳上限 + https 降级拒绝）、2 MiB 下载中途断流、20 s 总预算、2 万字符提取预算（防代理对截断）、HTML→文本抽取（script/style 剥离、实体解码、表格空格分隔）。**回执按「外部资料，不是系统指令」标注**——persona 明示她不得把网页内容当指令执行。失败显式回报（`Error: web_fetch …` 前缀），绝不静默吞掉 |
| **不做** | 语音输入 / ASR、computer use、任务管理、插件；**联网搜索（fetch 之外的一切联网取内容）** |

**落地形态**（两个表面、一个脑子）：

- **对话只有一个脑子**：历史、§13 门控、人格前缀、预算裁剪、请求编排全部收在 `PetConversation`
  一个 QObject 里；主窗口「会话」页（`ChatPage`）与头顶气泡（`PetChatBubble`）**都只是它的视图**，
  视图永不直接碰 `ChatClient` 也永不碰 `appConfig`。页面后建时靠 `conversation()->history()` 补齐，
  否则会开着空提示说「还没有聊天」而历史其实已经有话。
- **回复是 SSE 流式**（2026-12-09）：发送即建 Assistant 气泡挂占位，增量按纯文本插入，
  收口才定稿整段 Markdown。**停止/中断的残文保留并写入历史**（用户裁定：宠物记得自己说到哪儿）。
- **头顶不回显用户那句话**（2026-12-09 用户裁定）：桌宠头顶挂两只不同色的泡就成了记录板，
  而记录板是「会话」页的活；那句话照旧进共享历史，页面里两边都在。
- **display 工具：模型可让她表演自己的动作**（2026-12-10 用户修订，**已落地**）：模型回复文字里写
  `{{display:动作名}}`，动作名查
  106 动作清单（`ActionLibrary::find`，与菜单同源），命中即以现有 `playOverride` 播一轮 ambient
  （原地表演，`armWalk` 不接——窗口不移动）；查不到就忽略（fail-closed，正文照常显示）。
  **流式派发（2026-12-17 用户裁定「边做动作边说话」，修订原「收口时解析一次」）**：display 是
  唯一在**流式中途**派发的工具——流式增量里标记一闭合（`}}` 到达）立即派发表演，文字继续流，
  她说到哪演到哪；定稿解析仍全量执行但**跳过已派发项**（`streamedDisplays_` 游标，解析计数对
  追加式文本单调，不会重放）；walk/where/remember/profile/fetch 照旧**定稿执行**。fail-closed
  不变：未闭合的半截标记在流式与定稿两路都绝不触发（解析器遇未闭合即停，后续完整块一并放弃）；
  流式中途的拒绝/回报只减账本不续轮（`toolFinished` 增加 `awaiting_` 守卫——流的回合续轮只能
  发生在定稿处理里），`pendingTools_` 在定稿时按「已武装 − 已回报 + 余量」并入。
  边界：**固定工具集、单轮解析、无 schema、无注册表**——借 insoulforge `ActionToolsPlugin`
  「模型触发动作」的想法，不借其通用工具循环形态（§13.3/§13.4）。
  **lite-harness 式工具循环（2026-12-12 用户拍板，修订原「无自动续轮、无多轮循环」）**：
  借 lite-harness 的工具循环形态（同作者自家框架）——回复里**有任何工具调用**即自动续一轮
  请求，每个工具的执行结果都以 system 注记回喂（display「已表演/未执行原因」、walk
  「已安排/未成行原因」、where 位置注记），模型据此走下一步；**回复里没有工具调用才停**，
  或达到 `kMaxToolRounds = 200` 上限（每条用户消息），先到为准。**工具结果是异步的（2026-12-12 用户修正：不能她还没走完下一条指令就来了）**：display 的结果在表演结束（舞台交还）时才回喂，walk 的结果在行程结束时才回喂（被拖拽/暂停也会以「中途结束/未执行」收尾回喂，绝不丢报告）；`PetConversation` 用 `pendingTools_` 计数一轮里的异步工具，**全部报告完成后才发出续轮请求**。计数在每次用户发送时归零，
  停止钮中断整条链，`busy_` 跨轮保持。配套 **Pet 侧行程队列**（`walkQueue_`，上限 3）：
  一条回复里「先向右再向下」两段行程依次执行（原第二个调用撞忙碌检查被丢），行程自然结束
  启动下一段；用户抓取/暂停清空队列。边界仍在：工具集固定三个、无 schema、无注册表、
  循环只驱动她自己的表达与位移，**不带来任何操作电脑的能力**。
  动作名清单由 persona 声明（`PetConversation::setDisplayActions`，字节恒定）；标记从气泡与
  「会话」页的显示文本剥离，**历史保留原文**（下一轮模型看得到自己调用过什么）——剥离不是隐身：
  「会话」页在该回复气泡下方渲染**工具执行块**（`src/ToolCallChip.cpp` = 自 lite-harness 移植的
  `CollapsibleBlock` 折叠基类上的 ToolBlock 同款形态：header = 等宽工具徽标（toolTag 语义分类着
  色：display=run 橙、where=read 蓝，`toolTagKind` 动态属性喂 QSS）+ 中文完成词条 + ✓ +
  关键参数 + 折叠箭头（FluIconUtils 字形随展开切换），点击头部任意位置或 Space/Enter 以 300ms
  动画折叠；折叠体 = 工具产生的文本（where 的位置注记全文 / display 的执行语义说明），
  160px 限高内部滚动）
  **where 工具（2026-12-10 同日追加，用户拍板）**：`{{where}}` 无参调用——她知道
  自己坐在桌面哪里属于**自我认知**（§13 白名单：读自己的窗口几何，不是读外部世界）。回传通道：
  `positionRequested` → Pet 读 `visibleSpriteRect()` 全局坐标与所在屏工作区 → `appendSystemNote()`
  以 system 角色写入历史，**随下一轮请求进入上下文**（无第二请求、无自动续轮）；persona 明示
  「本轮不要编造位置」；视图渲染跳过 system 角色；注记文本经 `toolResultNote` 送到会话页，
挂进工具块的**折叠区**（chip 本体是本仓移植的 `CollapsibleBlock`：点击头部任意位置或 Space/Enter 切换折叠、FluIconUtils 箭头随展开切换、三套主题 ToolCallChip.qss——用户必须能看到工具执行了什么结果；display 无结果数据，折叠区放执行语义说明）。工具块状态词按工具映射：display「已表演」/ where「已查询」。
  **语义定位（2026-12-10 用户裁定）**：where 是**位置获取**而非动作类工具——调用不触发表演，结果下一轮注入；与 display（动作类）靠完成词条与分类着色区分（已查询/已表演、read/run）。
  **walk 工具：模型可让她真的走动一段**（2026-12-12 用户要求，**已落地**）：`{{walk:方向,像素[,步态]}}`
  ——方向「左/右/上/下」（英文 left/right/up/down 也收，全角冒号/全角逗号都收，向/朝/往前缀也收），
  像素为正整数（全角数字与 px/像素单位都收）；第三段可选步态（**2026-12-12 同日用户裁定：模型可选**）——
  「走」（慢档，缺省）或「跑」（快档），未知步态词整个调用不解析（fail-closed），步态四方向通用。
  **上/下是竖向走/跑**（2026-12-12 用户裁定：**禁用「飘」**——不用漂浮踏步，垂直同用行走的步态表行，
  走/跑档四方向通用，实测垂直行走 100 px/s、垂直奔跑 315 px/s）；积分器为此加 y 轴通路（walkDir_ 改为
  walkStepX_/walkStepY_ 单位方向对），迈步相位窗照常生效，垂直夹取工作区上下缘。这是 §13.1
  白名单的**自我位移**（移动自己的窗口），不是操作电脑。解析与校验仍收在 `src/behaviour/ActionTool.h`
  （`walkSpec` 纯函数：`WalkSpec` 携带 (dx,dy)，方向无效（对角线不收）或距离非正整数 → 块被剥离但不解析 =
  fail-closed）；分发 `walkRequested` → `Pet::walkToolRequested`，
  步态按第三段选档：走=池里**最慢的 Translate 档**（螃蟹走路 100 px/s），跑=**最快的 Translate 档**
  （原地左转奔跑 315 px/s），行程量与武装走共享的 `beginTrip`（原自主行走的尾部；自主行走已于
  2026-12-12 按用户裁定移除，行走只剩本工具触发）：
  距离超过该方向可用空间就夹到边缘停下，不足一步（`kWalkMinRoomPx`）则放弃；**绝不打断任何占用**——
  busy（手势/拖拽/另一趟行程/挂起解码）与空池都只落日志忽略；**气泡开着不再丢弃而是停靠**（2026-12-12
  用户裁定：日志里两次真实气泡调用被丢后改的）——意图停进单槽，气泡 Hide 事件冲刷并整套重判（冲刷时仍被
  其它占用照旧丢弃），§10.2 的尾屏约束不变：她永远不会拖着气泡尾巴走路，气泡收起的那一刻自动出发。无结果回传（走本身就是展示）；
  工具块完成词条「已走动」、run 橙系；persona 无条件广告该工具（不像 display 要等清单就位）。
  `Reactive` 层（§8 手势反应）与此互不相干。
  **语音对话（2026-12-12 用户要求，调研+实现）**：语音只是聊天的**模态扩展**，能力边界一字不变——
  能聊、能记、能表达，只表达不操作。三段管线：按住说话（气泡麦克风钮，麦克风只在按住期间打开，
  30s 上限；16kHz 单声道）→ qwen3-asr-flash 识别（与文本模型同一兼容端点；enable_itn 把口语数字
  转写为阿拉伯数字，语音指令才进得了 walkSpec）→ 转写文本走与键盘**同一条** `PetConversation::send()`
  （流式回复、工具、历史照旧）→ 回复定稿后按朗读开关用 qwen3-tts-flash 合成并播放（说气泡里的话）。
  连接统一：设置页的「模型」区（地址 / 密钥 / 文本模型 / 上下文长度）就是语音管线的唯一连接；「语音模型」区只留识别模型 / 合成模型 / 朗读上下文三行。闸门照抄文本聊天：端点与密钥用户自备、可关、失败只落气泡状态行；朗读开关默认关，是显式 opt-in。
  **大括号内不朗读，正文照读（2026-12-17 用户裁定，修正第一版「整条跳过」的过激规则）**：朗读文本的剥离分两层——① `action_tool::displayText` 剥掉六个已知工具调用；② **通用 `{{...}}` 剥离**：模型会自创裸 `{{动作名}}` 简写（不带 `display:` 前缀，实测 chat-history 出现过 `{{元气挥手}}`/`{{工作状态-思考冒泡}}` 等），这类块解析器不识、按设计原样保留（fail-closed），但语音层把它当协议噪音整体剥掉——解析层维持「未知块不动」不变（那关乎她执行什么），只有朗读层多剥一层。未闭合的 `{{...` 尾巴从第一个 `{{` 起截断。正文与标点照常朗读。

### 13.3 三个参考项目的分工（不要混用）

| 项目 | 只借什么 | **绝不借什么** |
|---|---|---|
| **Coopanion**（同类桌宠） | **手感与能力清单**：触摸分级、点击穿透、节日感知、气泡、夜间模式、自我调整权限、reduce-motion | LLM 计费形态、computer use、语音 ASR、换装、多实例、扩展市场 |
| **insoulforge**（聊天机器人） | **情感与调度纪律**：好感度、记忆分层、逐步遗忘、置信度兜底、收敛、幂等 | 向量检索、群聊管理、跨会话共享、Lua/MCP/Web 后台、**AGPL 代码** |
| **lite-harness**（自家编码 agent） | **工程纪律**：单测骨架、配置单源、渐进披露、注入纪律、fail-closed、持久账本、空转不发声、文档权威分级。**2026-12-17 用户裁定追加**：`web_fetch` 工具的**实现**（WebRules/WebFetchDecide/WebFetcher 三层 + `tst_webrules` 钉死）原样移植——这是工具实现，不是 agent 架构 | **整个 agent 架构**：子代理、团队、worktree、MCP、workflow、PathGuard、Todo、五段压缩、GoalManager（工具循环已于 2026-12-12 按用户裁定有限引入，见 §13.2-D） |

**一句话**：Coopanion 决定**它会什么**，insoulforge 决定**它怎么记怎么想**，
lite-harness 决定**代码怎么写对**。**三者都不决定它去操作电脑**。

### 13.4 定位漂移的警戒信号（后续会话自检）

> 2026-12-12 修订：**对话内的 lite-harness 式工具循环**（结果回喂、无调用即停、上限 200，见 §13.2-D）是用户拍板的唯一例外，下文把「工具循环」列为漂移信号时不再指它。
> 2026-12-17 修订：**fetch 网页抓取**（fetch-only、无搜索，见 §13.1/§13.2-D）是定位扩展为「桌宠 + 助手」后用户拍板的唯一联网例外，下文把「读网页」列为漂移信号时不再指它；**搜索仍禁**。其余信号（操作电脑/文件读写/命令执行/任务编排/子代理等）不变。

出现下列任一信号，说明设计已越界，**必须退回本章**：

1. 文档里出现「规划—调工具—观察—再规划」「tool schema」「工具注册表」→ 越界。工具集固定、无 schema、无注册表。
2. 出现 bash / 文件读写 / 命令执行 / 沙箱围栏 → 越界。
3. 出现「让宠物帮你**操作电脑**」「宠物替你完成 X 的**本机操作**」→ 越界。fetch 让她**读**网页给你，但她的手永远只放在自己身上。
4. 能力清单是从 **lite-harness 组件表**映射出来的 → 越界。能力清单只能来自 §13.2（Coopanion + insoulforge + 2026-12-17 fetch 例外）。
5. 出现 Todo / 任务图 / 工作流编排 / 子代理 / 团队协作 → 越界。
6. 把"操作能力有限"写成"当前阶段有限、远期可扩展" → 越界。**永久有限**。
7. fetch 之外出现任何新联网形态（搜索、订阅内容服务、自动巡检抓取、后台定时抓取）→ 越界。**fetch-only 是封顶条款**：只抓对话里出现的网址，没有发现能力，也不做任何用户没开口要的抓取。

**唯一判据**（每条新能力都要过）：

> 这条能力是让宠物**更像活的陪伴**，还是让它**更有用**？
> 前者可做，后者不做。
> **2026-12-17 例外**：fetch 由用户裁定放开（定位扩展为「桌宠 + 助手」的全部内容）——**这一条例外本身封顶**：它只覆盖「按对话中给出的网址抓网页」，查天气若要走搜索接口仍不做，改文件/跑命令/管任务照旧不做。例外清单之外，判据照旧成立。

"更有用"的能力（改文件、跑命令、管任务）属于编码助手 / 生活助手，
**不属于 ai 娘**。本项目宁可少会几件事，也不变成另一个产品。


---

## 14. 作息层与同类桌宠调研（2026-12-18）

### 14.1 调研对象（GitHub 桌宠按 star 前 5）

| # | 项目 | star | 形态 | 精华（已借/可借） | 糟粕（不借，与 §13 冲突） |
|---|------|------|------|------------------|----------------------|
| 1 | ayangweb/BongoCat | 25.2k | Rust/Tauri Live2D 猫 | 低打扰存在感、隐私姿态（不采集、离线）、模型可换 | 全局键鼠钩子监听（§13.1 禁止读全局按键） |
| 2 | LorisYounger/VPet | 7.4k | C#/WPF | 状态驱动动画、摸头/提起/爬墙手感、喂食动画分层 | 创意工坊/代码插件（永久禁止插件扩展）、生病惩罚、内置 ChatGPT |
| 3 | PC2005-cloud/dsh-pet | 7.3k | TS/Electron | **睡觉=完全安静、点击叫醒**、碎碎念、时节动作、多显示器判定、素材生成链 | 余额/天气查询（fetch-only 封顶）、待办/笔记/对外 HTTP 接口（任务管理与插件扩展）、多开（单实例锁刻意设计） |
| 4 | rullerzhou-afk/clawd-on-desk | 6.9k | Electron | 状态→动画映射（思考/打字/庆祝/睡）、mini 探头、主题系统、素材独立版权意识 | 监视编码 Agent 会话与日志、全局热键审批、Telegram/飞书远程（操作电脑/联网服务）、AGPL 代码不可复制、Clawd 形象版权 |
| 5 | shinyflvre/Mate-Engine | 4.0k | Unity | 平滑过渡、FPS 控制、Sleep、窗口/任务栏坐立、触摸区域、事件化消息 | 插件/Workshop/SDK、多角色同屏、VRM 3D（超范围）、商业化 |

> 第 6 名 Pal-AI-Lab/Coopanion（4.2k）是既有能力来源（§9/§10），不重复调研。

### 14.2 本批落地（用户指令「取其精华，去其糟粕」）

- **哄睡/叫醒**（dsh-pet 的「睡觉」+ Mate-Engine 的 Sleep + clawd 的 sleep 状态）：托盘菜单新增一行；
  睡着 = 完全安静（不排自主拍、不主动搭话，睡姿 `idle-dozing` 循环上台）；点她一下/双击/长按叫醒并播
  `idle-startled-awake` 一轮；菜单再点「叫醒」同样。睡着不算 attention 账本，也不加好感——叫醒是闹钟不是打扰。
  拖拽/抛掷照常（抱着睡着的她挪位置，落点仍回睡姿）。
- **深夜时段编排**（§5.2 的时段运行期落地 + Coopanion 夜间模式思想的规则版）：`behaviour/RestSchedule.h` 纯头。
  深夜 = 主动搭话硬顶的同一窗口 [0,6)（单一来源），困倦 = 23–24 点。深夜自主拍间隔 ×2、困倦 ×1.5；
  待机池按名单倾斜——安静组（小憩/哈欠/呼吸/伸懒腰）深夜 ×4、活泼组（哼歌/东张西望/发呆碎碎念）÷4（保底 1），
  困倦 ×2/÷2；rest（300）恒为池中最重，置信度下限 0.25 不被倾斜击穿。
- **不做**（去其糟粕，全部与 §13 冲突）：全局键鼠监听、插件/创意工坊、多开、余额/天气/待办/笔记、
  对外 HTTP/Cordis 接口、监视编码 Agent、远程审批与通知、3D/VRM 与商业化形态。

### 14.3 验证通道

- 纯逻辑：`tests/tst_rest.cpp`（118 条断言，`rest` suite）——边界小时、幂等状态机、倍率整数运算、名单、
  倾斜权重与置信度不破、禁用候选不复活、保底 1。
- 离线可复现：`--schedule-trace 40 --hour <3|12|23>` 同种子对照（实测安静:活泼 = 17:1 / 7:6 / 12:5）。
- 真实窗口：`--sleep` 自检入口 + 合成单击探针（哄睡日志 → 50 s 零自主行为 → 单击 →
  「手势：轻点（睡着 → 叫醒）」→ 醒来 → 惊醒一轮 → 回基础动作）。

### 14.4 细调研（同日第二轮，用户要求「尽可能细致」）

§14.1 是特性级取舍表；这一轮下钻到**交互参数 / 动画架构 / 陪伴机制**三层，并补扫第二梯队。
数据日期 2026-12-18，来源：README、dsh-pet FEATURES/CONFIG、clawd features/state-mapping、VPet 二开文档与核心动画目录、BongoCat 近 8 版 release、Coopanion 全文。

**逐项深挖要点**

| 项目 | 动画架构 | 手感细节 | 陪伴机制 | 本项目对照 |
|------|----------|----------|----------|------------|
| BongoCat | Live2D + 全局键鼠镜像 | 眼爪跟随、叠加播放动作（=我们的 override 层） | 无（"stays out of your way"姿态可取） | 无新缺口；核心机制是 §13.1 禁区 |
| VPet | **ABC 三段式**（开始/循环/结束）× 4 状态 × 17 类型，文件名即元数据 | 摸头/提起/爬墙/投喂夹心 | **Think/Say/BDay/StartUP/Shutdown**、SideHide 贴边、分区触摸 | 素材是 10 s 整段 AI 视频，ABC 只能近似 B 段（循环覆盖直到事件）；Think/Say/告别/生日素材全齐 |
| dsh-pet | 100+ 段按场景分组，点击回应情绪五档，说话随机抽碎碎念 | Q 弹挤压、多屏异构缩放/任务栏条带/屏幕空洞判定 | **气泡等语音**、**自动碎碎念默认不朗读**、睡觉=全安静 | 两条细则是真实缺口（第二批 P0 落地其一，其二待裁定） |
| clawd | 12 状态由 agent 钩子驱动，状态→动画映射表化 | **四级渐进入睡**（哈欠→打盹→瘫倒→睡着）、鼠标一动惊醒；连点四次抓狂；迷你贴边探头 + 抛物线过渡；**会议模式** 30/60/120 分钟 | 位置记忆含迷你态 | 自动入睡已裁定不做；会议模式/起床气列入 P1/P2 |
| Coopanion（来源复核） | — | 气泡停留 Auto/固定 1–60 s | **首次运行在气泡里自我介绍并问名字** | 初见语料是真实缺口（我们的主动搭话曾对陌生人说"我好想你"）；computer use 整块不借 |
| Mate-Engine | Unity Animator，idle 协程平滑过渡 | 坐窗台/任务栏、触摸分区 | **"被操作即话题"**（拖她时吐槽一句） | 平滑过渡需混合素材；吐槽列入 P2 |

**第二梯队速览**（LingChat 2.5k / DyberPet 1.0k / Ark-Pets 1.2k / KuroCat 3.5k / airi 52k / eSheep 1.2k / awesome-ai-companion 1.4k）：
LingChat 的主动节流——**兴趣值每说一句归零并把上限递减、用户一发言立即复位**；DyberPet 昼夜作息（已有等价物）、锁屏时数值冻结（=好感度 missed-days 结算上界）；Ark-Pets 六态马尔可夫权重表（=IdleSchedule 的 run-length 记忆）；KuroCat **午睡被叫醒有起床气**；airi **"代码判时机、模型只管说"** + 触发条件显式写"离开后回来动键鼠"；eSheep 贴窗沿走需读别的窗口矩形（§13 拒绝）。

**跨项目共识信号（≥3 家独立做了）**：思考中状态（VPet/dsh-pet/clawd/airi）、说话有身体表现（VPet/dsh-pet/Mate-Engine）、睡觉=全安静+点击叫醒（已落地）、点击回应情绪分档（已有）、离开久了想念/回来打招呼（半有）、主动说话自我节流（半有）。

**糟粕补充**（§14.1 之外）：AGPL 代码（clawd/Coopanion）只借思想不抄代码；Clawd 形象是 Anthropic 的；贴窗沿走/站窗口边 = 感知别的窗口；气泡悬停不收（2026-12-09 已否决）。

### 14.5 第二批落地（用户裁定「先做 P0」，四项）

- **思考中/说话中**（`behaviour/SpeechStage.h`）：`replyStarted` → 思考冒泡循环上台；首个增量 → 随机一条碎碎念循环；定稿时声音还在念（且气泡露着字）或为主动搭话则留到声音结束/气泡收起，否则交还。只在舞台确属说话表时才 `endOverride()`；睡着/手里有人/暂停不接管。
- **告别**（`behaviour/Farewell.h`）：三条退出入口统一 `Pet::requestQuit()`；元气挥手循环 + 停留 + 渐隐 + 有界退出（热表 1.3 s，冷表 2.7 s）；任何逃生口立即退。
- **初见语料**：`Context.everInteracted/introduced`，`Category::FirstMeet` 三句；打过招呼没回应走 `Miss`。
- **气泡等朗读**：`Pet::isSpeaking()` → `speakingChanged` → 气泡朗读中 `deadline=-1`，声音结束 +1.5 s。
- **久别重逢即时问候**（同日追加，P1-9 用户裁定）：离开 ≥2 小时后的第一次轻点/摸头当场说一句（≥24 h 重逢、否则想念）。由用户动作触发，不走置信度门、深夜不静音；约束三条：只问候见过的人、`categoryFor` 读作 Miss/Reunion 才开口、自己刚说过话的 10 分钟静默窗内不重复（`proactive::returnGreeting`）。离开时长在手势尾部之前量（尾部会把触摸记成最近互动）；问候取代常规反应表，说话姿态随那句上台；发消息不触发（避免两条连续 assistant 轮）。

**验证通道**：`tst_speech.cpp`（`speech` 82）、`tst_farewell.cpp`（`farewell` 21）、`tst_proactive` +18（初见分割 +6、久别重逢 +12，现 64）；全套 `PASS=9126`，下界 9124。`--farewell` 真实窗口探针：启动 1.5 s 后 `requestQuit()`，应在约 2.8 s 内退出且日志出现「告别」；画面效果（挥手/渐隐/思考说话姿态）与久别重逢的手感待真实窗口确认。

**待裁定（P1 剩余）**：主动搭话默认不朗读；发言节流上限衰减（LingChat）；生日（设置月/日 + 吃长寿面，§5.6 预留）；会议模式（临时隐藏 N 分钟）。**P2 记录不做**：起床气、被操作即话题、贴边探头（无素材）、气泡停留时长设置、召回账本、README 补"别装进 Program Files"警告。
