# 通义千问娘动作包 · 素材来源与署名

本目录下的 106 张透明 WebP 精灵图（sprite sheet）为第三方二次创作素材，**不是本项目原创**，
使用时必须遵守下列来源项目的许可。

## 素材信息

| 项目 | 内容 |
| --- | --- |
| 素材包 | 通义千问娘动作包（`qwen`），共 106 个动作 |
| 获取页面 | <https://aigengtu.com/pet-anims> |
| 数据清单 | <https://aigengtu.com/public/pet-anims.json> |
| 图片域名 | `https://img.aigengtu.com/pets/qwen/` |
| 抓取日期 | 2026-12-03 |
| 抓取脚本 | [`scripts/fetch_pet_anims.py`](../../scripts/fetch_pet_anims.py) |
| 清单文件 | 本目录 [`manifest.json`](manifest.json) |
| 命名映射 | 本目录 [`name-map.json`](name-map.json)（中文动作名 → 英文文件名） |

## 上游项目（须署名）

1. **dsh-pet** — 作者 PC2005-cloud，<https://github.com/PC2005-cloud/dsh-pet>
   蓝毛小女仆桌宠原始素材项目，角色设定与动作设计的最初来源。
2. **hunmer/aboutme-pets** — <https://github.com/hunmer/aboutme-pets>
   将素材转换为透明精灵图，并维护 GPT娘 / Claude娘 / Gemini娘 / 通义千问娘 的 AI 生成批次；
   aigengtu.com 的 `pet-anims` 数据即由该仓库的 `scripts/sync-pet-anims.mjs` 生成。

## 许可与限制（重要）

来源页面「素材来源与版权」与常见问题中的原文约定：

> 蓝毛小女仆动作包素材来自开源项目 dsh-pet（作者 PC2005-cloud，经 hunmer/aboutme-pets 转换为透明精灵图），非商用展示。
>
> GPT娘 / Claude娘 / Gemini娘 / 通义千问娘 动作包来自 hunmer/aboutme-pets 的 AI 生成批次，同样非商用展示。
>
> **这些桌宠素材可以商用吗？—— 不可以。** 蓝毛小女仆素材遵循 dsh-pet 项目「禁止商用、二创须署名」的许可；
> GPT娘 / Claude娘 / Gemini娘 / 通义千问娘动作包为 AI 生成批次，本站同样只作非商用展示。
> 个人桌宠、视频、表情包二创请保留对 dsh-pet 与 aboutme-pets 的署名。

因此，在本仓库使用本目录素材时：

- ❌ **禁止商用**：不得用于任何商业产品、付费分发或商业运营的场景。
- ✅ **允许个人非商用二创**：个人桌宠、视频、表情包等，但**必须保留对 dsh-pet 与 hunmer/aboutme-pets 的署名**。
- ⚠️ 本仓库为公开仓库；若仓库或其产物转为商用，必须先从发布物中移除本目录（或替换为自行取得授权的素材）。
- 保留本文件与 `manifest.json`，不要删除署名信息。

## 文件命名

目录内图片文件名统一使用英文 `kebab-case`，并按动作类别加前缀，避免中文文件名带来的编码与跨平台问题：

| 前缀 | 类别 | 前缀 | 类别 |
| --- | --- | --- | --- |
| `eat-` | 吃喝 | `season-` | 时节 |
| `idle-` | 待机 | `balance-` | 余额 |
| `move-` | 移动 | `drag-` | 拖拽 |
| `play-` | 玩耍 | `emotion-` | 情绪 |
| `work-` | 工作状态 | `talent-` | 才艺 |
| `mutter-` | 碎碎念 | `life-` | 起居 |

- `manifest.json` 中 `id` 保留来源站的中文动作名，`file` 为英文文件名；完整对应关系见 `name-map.json`。
- 抓取脚本优先读取同目录 `name-map.json` 生成文件名，映射缺失时才会退回 ASCII 转换或序号命名。

## 精灵图规格

- 格式：WebP，透明背景（Alpha），逐帧动画网格。
- 单张表：`8` 列 × `15` 行 = `120` 帧，整体 `5120 × 5400` px。
- 单帧：`640 × 360` px。
- 播放帧率：`12 fps`（可按需变速）。
- 切帧顺序：从左到右、从上到下；可用九参 `drawImage` / `QImage::copy(QRect)` 按
  `x = (frame % cols) * frameWidth`，`y = (frame / cols) * frameHeight` 计算。

> 存储说明：本目录 `*.webp` 作为普通 Git 对象随仓库分发，根目录 `.gitattributes`
> 仅将其标记为 `binary`。克隆后即可直接得到真实图片，无需任何额外工具。
