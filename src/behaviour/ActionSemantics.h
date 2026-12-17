#pragma once

// ---------------------------------------------------------------------------
// ActionSemantics.h -- the five-dimension action tag table of
// docs/ai-girls-design.md §3 (§3.2 dimensions, §3.3 the per-action
// verdicts, §3.4 the facing debt, §5.6 the balance mapping).
//
// WHAT THIS FILE IS
//   Pure data plus pure queries over it: 106 rows, one per action of
//   res/pets/qwen/manifest.json, and nothing that can fail at runtime.
//
//   Constraints, because tests/ includes this header:
//     * no Q_OBJECT, no QObject, no QWidget, no I/O, no globals with
//       constructors -- only a constexpr table and inline functions;
//     * must compile and link against Qt6::Core alone (QString is the only
//       Qt type used, and only at the query boundary);
//     * strings are stored as const char* and converted at the boundary with
//       QString::fromUtf8 / QLatin1String, exactly like the kWindows table in
//       src/Behavior.cpp does;
//     * the project sets CMAKE_AUTOMOC ON globally, which only generates code
//       for headers that contain Q_OBJECT -- adding a QObject here would drag
//       moc into the test target for no benefit.
//   The sources are UTF-8 without a BOM and contain Chinese action ids, so any
//   target that compiles this header needs /utf-8 (the ai-girls target already
//   has it; a tests target must add it too) or MSVC reads the literals in the
//   system code page.
//
// WHY THE TABLE LIVES IN CODE, NOT IN manifest.json
//   scripts/fetch_pet_anims.py rewrites the manifest wholesale on every run, so
//   anything stored there is either lost or silently stale.  The semantic
//   verdicts are human work and belong to the repository.  The same decision is
//   recorded at src/main.cpp:372 (语义表...刻意不写进 manifest.json).
//   Regeneration of the (file, name, category) triple is scripted; the four
//   semantic columns stay hand-maintained.  nameEn/categoryEn come from the
//   generator's NAME_EN/CATEGORY_EN tables (display only -- Chinese remains
//   the data key).
//
// KNOWN GAP -- coverage is not checked here
//   "does the table still cover the manifest" needs to read manifest.json, and
//   §12.3 forbids I/O in the unit tests, so tests/tst_semantics.cpp cannot
//   assert it.  That check belongs to --verify-assets in src/main.cpp and is
//   wired separately.  Do not "fix" this by adding file access to the tests.
//
// FACING IS MOSTLY UNVERIFIED, ON PURPOSE
//   §3.3 says facing still has to be eyeballed per action (§3.4).  Only the two
//   rows that src/Pet.cpp kWalkProfiles already verified carry a real value;
//   everything else is Facing::Unverified rather than a guess, because a guessed
//   facing turns into a wrong mirror (moonwalk) and a unit test would then
//   assert the guess as truth.  tests/tst_semantics.cpp pins the current
//   Unverified count so the debt is a visible number that only goes down.
//
// TWO AUTHORITATIVE COPIES UNTIL PHASE 6
//   The five rows that src/Pet.cpp kWalkProfiles also lists (move-crab-walk,
//   move-run-turn-left, move-float-step, move-spin-360, work-pacing) are marked
//   in the table: Pet.cpp keeps the authoritative runtime copy -- stride window,
//   speed, trip fractions -- and this table only mirrors the part §3 needs.
//   Phase 6 absorbs kWalkProfiles; until then do not delete either copy, and do
//   not edit one without the other.
//
// LENGTH AND EMOTION ARE DELIBERATELY ABSENT
//   §3.2 derives length from frames/fps (all 106 sheets are 120 frames @ 12 fps
//   = 10.0 s), so a stored length could only drift.  §3.3 has no emotion or
//   affinity column; adding one would mean inventing 106 numbers the design
//   document does not define.  Affinity is phase 7 work.
//
// Landing spot: §6.1 suggested src/ActionTraits.h; the orchestrator chose
// src/behaviour/ActionSemantics.h instead, which is why src/ is on the include
// path and the header is included as "behaviour/ActionSemantics.h".
// ---------------------------------------------------------------------------

#include <QString>
#include <QtGlobal>

namespace semantics {

enum class Playback : quint8 { Loop, Once };

enum class Motion : quint8 { InPlace, Translate, Pivot };

enum class Facing : quint8 { Unverified, Left, Right, Front };

// Bitmask: §3.2 says an action may carry several triggers at once.
enum Trigger : quint8 {
    TriggerNone = 0,
    TriggerAmbient = 1 << 0,   // 自主池：无事发生时自己挑
    TriggerReactive = 1 << 1,  // 反应：点击 / 拖拽 / 情绪回应
    TriggerScheduled = 1 << 2, // 时段 / 节令：Behavior.cpp 的公历窗口
    TriggerStateful = 1 << 3,  // 状态驱动：余额等外部数据
};

// balanceLevel of every action that is not a balance-* row.
inline constexpr quint8 kNoBalanceLevel = 0xff;

struct Action {
    const char* file;     // manifest value verbatim, ".webp" suffix included
    const char* name;     // manifest id, UTF-8 Chinese -- the data/matching key
    const char* category; // manifest category, kept so the table can be cross-checked
    const char* nameEn;     // English display name (generator NAME_EN, user-approved 2026-12-14)
    const char* categoryEn; // English display category (generator CATEGORY_EN)
    Playback playback;
    Motion motion;
    Facing facing;
    quint8 trigger;         // OR of Trigger bits
    quint8 stepFirstFrame;  // stride window, meaningful for Motion::Translate only
    quint8 stepLastFrame;   // inclusive; 0,0 for every non-Translate row
    quint8 balanceLevel;    // 0..5 for balance-*, kNoBalanceLevel otherwise
};

// One row per manifest entry, in manifest order.  Generated by
// scripts/gen_semantics.py from res/pets/qwen/manifest.json -- edit the semantic
// columns and the generator, never the (file, name, category) triple by hand.
inline constexpr Action kActions[] = {
    // ---- 吃喝 ----
    {"eat-mid-autumn-mooncake.webp", "中秋赏月吃月饼", "吃喝", "Mid-Autumn Mooncake", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-snatch-snacks-caught.webp", "偷吃零食被抓住", "吃喝", "Caught Snacking", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"eat-tokens.webp", "吃Token", "吃喝", "Eating Tokens", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"eat-melting-ice-cream.webp", "吃冰淇淋融化", "吃喝", "Melting Ice Cream", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled | TriggerAmbient, 0, 0, 0xff},
    {"eat-lunch.webp", "吃午餐", "吃喝", "Lunch", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-hairy-crab.webp", "吃大闸蟹", "吃喝", "Hairy Crab", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled | TriggerAmbient, 0, 0, 0xff},
    {"eat-rice-cake.webp", "吃年糕", "吃喝", "Rice Cake", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled | TriggerAmbient, 0, 0, 0xff},
    {"eat-breakfast.webp", "吃早餐", "吃喝", "Breakfast", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-dinner.webp", "吃晚餐", "吃喝", "Dinner", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-tangyuan.webp", "吃汤圆", "吃喝", "Tangyuan", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-plain-rice.webp", "吃白饭", "吃喝", "Plain Rice", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"eat-zongzi.webp", "吃粽子", "吃喝", "Zongzi", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-tanghulu.webp", "吃糖葫芦", "吃喝", "Tanghulu", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"eat-laba-congee.webp", "吃腊八粥", "吃喝", "Laba Congee", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-watermelon.webp", "吃西瓜", "吃喝", "Watermelon", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled | TriggerAmbient, 0, 0, 0xff},
    {"eat-chongyang-cake.webp", "吃重阳糕", "吃喝", "Chongyang Cake", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    // §5.6 L608: a birthday needs an external signal too, but the spec'd
    // struct has no data-availability field, so entersRandomPool() cannot say it
    {"eat-longevity-noodles.webp", "吃长寿面", "吃喝", "Longevity Noodles", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"eat-qingtuan.webp", "吃青团", "吃喝", "Qingtuan", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    // §3.3 gained this row on 2026-12-08: the 吃喝 heading said 21 rows but the
    // table listed 20.  Its S+A verdict there agrees with this A|S row
    {"eat-dumplings.webp", "吃饺子", "吃喝", "Dumplings", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    {"eat-snacks-heartily.webp", "大口吃零食", "吃喝", "Devouring Snacks", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"eat-hotpot.webp", "涮火锅", "吃喝", "Hotpot", "Food & Drink", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled | TriggerAmbient, 0, 0, 0xff},

    // ---- 待机 ----
    {"idle-looking-around.webp", "东张西望", "待机", "Looking Around", "Idle", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"idle-dozing.webp", "原地小憩沉眠", "待机", "Dozing Off", "Idle", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    {"idle-yawning.webp", "哈欠连天", "待机", "Yawning", "Idle", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    {"idle-breathing.webp", "待机呼吸休闲", "待机", "Relaxed Breathing", "Idle", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"idle-humming.webp", "悠闲哼歌", "待机", "Humming", "Idle", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"idle-startled-awake.webp", "打瞌睡被惊醒", "待机", "Startled Awake", "Idle", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"idle-blank-mutter.webp", "碎碎念-发呆碎碎念", "待机", "Blank Muttering", "Idle", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"idle-stretching.webp", "超大伸懒腰", "待机", "Big Stretch", "Idle", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},

    // ---- 移动 ----
    // authoritative runtime copy lives in src/Pet.cpp (kWalkProfiles) until phase 6 absorbs it
    // facing eyeballed 2026-12-07 on frames 0/45/85 (§3.4): 3/4 left, mirrored when travelling right
    // §3.3 tags it L while its own note says "play one round as Once";
    // Loop is eligibility, not obligation (§3.2)
    {"move-run-turn-left.webp", "原地左转奔跑", "移动", "Run Turning Left", "Movement", Playback::Loop, Motion::Translate, Facing::Left, TriggerAmbient, 6, 111, 0xff},
    // authoritative runtime copy lives in src/Pet.cpp (kWalkProfiles) until phase 6 absorbs it
    // kWalkProfiles verified the motion only; its WalkFacing::None means "not applicable here", not a verified facing (§3.4 debt)
    {"move-float-step.webp", "原地漂浮踏步", "移动", "Floating Steps", "Movement", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    // authoritative runtime copy lives in src/Pet.cpp (kWalkProfiles) until phase 6 absorbs it
    // kWalkProfiles verified the motion only; its WalkFacing::None means "not applicable here", not a verified facing (§3.4 debt)
    {"move-spin-360.webp", "小幅度原地360度旋转展示", "移动", "360° Spin", "Movement", Playback::Once, Motion::Pivot, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    // authoritative runtime copy lives in src/Pet.cpp (kWalkProfiles) until phase 6 absorbs it
    // facing eyeballed 2026-12-07 on frames 0/45/85 (§3.4): 3/4 left, mirrored when travelling right
    {"move-crab-walk.webp", "螃蟹走路", "移动", "Crab Walk", "Movement", Playback::Loop, Motion::Translate, Facing::Left, TriggerAmbient, 14, 102, 0xff},

    // ---- 玩耍 ----
    {"play-juggling-3-balls.webp", "三球抛接", "玩耍", "3-Ball Juggling", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-gomoku.webp", "下五子棋", "玩耍", "Playing Gomoku", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-fan-dance.webp", "优雅折扇舞", "玩耍", "Elegant Fan Dance", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-summon-flowers.webp", "凭空生花", "玩耍", "Conjuring Flowers", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-animals-around.webp", "动物环绕", "玩耍", "Animals Circling", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-rubiks-cube.webp", "原地专心玩魔方", "玩耍", "Solving Rubik's Cube", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-tap-desk.webp", "原地敲击桌面互动", "玩耍", "Tapping the Desk", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"play-jump-grab-overhead.webp", "原地跳跃抓碎头顶物品", "玩耍", "Jump-Grab Overhead", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"play-toy-car.webp", "原地蹲下玩玩具汽车", "玩耍", "Playing with a Toy Car", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-gravity-squat.webp", "原地重力下蹲压缩", "玩耍", "Gravity Squat", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"play-dove-trick.webp", "变鸽子", "玩耍", "Dove Trick", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-blow-balloon.webp", "吹气球", "玩耍", "Blowing a Balloon", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-badge-sparrow.webp", "徽章灵雀现世", "玩耍", "Badge Sparrow Summon", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-card-trick.webp", "扑克魔术", "玩耍", "Card Trick", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-fan-bubbles.webp", "折扇吹泡泡特效", "玩耍", "Fan-Blown Bubbles", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-spinning-top.webp", "抽陀螺", "玩耍", "Spinning a Top", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-petting-cat.webp", "撸猫", "玩耍", "Petting the Cat", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-kite.webp", "放风筝", "玩耍", "Flying a Kite", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-water-gun.webp", "玩水枪", "玩耍", "Water Gun", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-game-rage.webp", "玩游戏气急败坏", "玩耍", "Gamer Rage", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"play-swing.webp", "荡秋千", "玩耍", "Swinging", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-butterfly-bee-bloom.webp", "蝴蝶蜜蜂环绕头顶开花", "玩耍", "Butterflies Circling", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-shuttlecock.webp", "踢毽子", "玩耍", "Kicking Shuttlecock", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"play-rocking-horse.webp", "骑木马", "玩耍", "Rocking Horse", "Play", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},

    // ---- 工作状态 ----
    {"work-coding.webp", "写代码", "工作状态", "Coding", "Work", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    // authoritative runtime copy lives in src/Pet.cpp (kWalkProfiles) until phase 6 absorbs it
    // the id says pacing but §3.3 tags it IP and Pet.cpp agrees
    // (widthsPerSecond 0): it never carries the window
    {"work-pacing.webp", "工作状态-原地踱步张望", "工作状态", "Pacing and Glancing", "Work", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"work-sighing-sweat.webp", "工作状态-垂头叹气冒汗", "工作状态", "Sighing and Sweating", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
    {"work-busy-clicking.webp", "工作状态-忙碌点按", "工作状态", "Busy Clicking", "Work", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    {"work-thinking-bubbles.webp", "工作状态-思考冒泡", "工作状态", "Thinking Bubbles", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"work-inventory.webp", "工作状态-清点归档", "工作状态", "Filing Inventory", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    // §5.6 L608: task completion is an external signal, but the spec'd
    // struct has no data-availability field, so entersRandomPool() cannot say it
    {"work-celebrating.webp", "工作状态-雀跃庆祝", "工作状态", "Celebrating", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"work-deep-think-mutter.webp", "深度思考碎碎念", "工作状态", "Deep-Thought Muttering", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"work-quick-notes.webp", "轻快记录", "工作状态", "Quick Notes", "Work", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},

    // ---- 碎碎念 ----
    {"mutter-screen.webp", "碎碎念-对屏碎碎念", "碎碎念", "Muttering at the Screen", "Muttering", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"mutter-wiping-desk.webp", "碎碎念-擦桌碎碎念", "碎碎念", "Muttering While Wiping", "Muttering", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},

    // ---- 时节 ----
    {"season-write-fu.webp", "写福字", "时节", "Writing Fu", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-snowman.webp", "堆雪人", "时节", "Building a Snowman", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-opening-gift.webp", "拆礼物", "时节", "Unwrapping a Gift", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-cornel-chrysanthemum.webp", "插茱萸赏菊", "时节", "Cornel & Chrysanthemum", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-red-envelope.webp", "收红包", "时节", "Receiving Red Envelope", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-sky-lantern.webp", "放孔明灯", "时节", "Releasing a Sky Lantern", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-river-lantern.webp", "放河灯", "时节", "Releasing a River Lantern", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-fireworks.webp", "放烟花", "时节", "Fireworks", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-threading-needle.webp", "穿针乞巧", "时节", "Threading the Needle", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-lion-dance.webp", "舞狮头", "时节", "Lion Dance", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-cute-ghost.webp", "萌化小幽灵", "时节", "Cute Little Ghost", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-fallen-leaves.webp", "被落叶淹没", "时节", "Buried in Leaves", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-christmas-tree.webp", "装点圣诞树", "时节", "Decorating the Tree", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"season-halloween-pumpkin.webp", "讨糖南瓜灯", "时节", "Trick-or-Treat Pumpkin", "Seasonal", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},

    // ---- 余额 ----
    {"balance-empty-pockets.webp", "余额-分文不剩", "余额", "Stone Broke", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 0},
    {"balance-counting-coins.webp", "余额-数金皱眉", "余额", "Frowning at Coins", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 2},
    {"balance-bag-empty.webp", "余额-袋空如洗", "余额", "Empty Pouch", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 1},
    {"balance-bag-jingling.webp", "余额-金袋叮当", "余额", "Jingling Pouch", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 4},
    {"balance-bag-normal.webp", "余额-钱袋如常", "余额", "Pouch as Usual", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 3},
    {"balance-bag-full.webp", "余额-钱袋满溢", "余额", "Overflowing Pouch", "Balance", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerStateful, 0, 0, 5},

    // ---- 拖拽 ----
    {"drag-by-cursor.webp", "被鼠标拖拽悬空反馈", "拖拽", "Dragged by Cursor", "Dragged", Playback::Loop, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},

    // ---- 情绪 ----
    {"emotion-tsundere-angry.webp", "傲娇生气", "情绪", "Tsundere Angry", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-cheerful-wave.webp", "元气挥手", "情绪", "Cheerful Wave", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-impatient-tap.webp", "合扇敲掌·等待不耐烦", "情绪", "Impatient Tap", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-shy-surprised.webp", "害羞惊讶", "情绪", "Shy Surprise", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-happy-bounce.webp", "开心跃动", "情绪", "Happy Bounce", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-giggly-tickle.webp", "挠痒咯咯笑", "情绪", "Tickled Giggles", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    // the row overrides the group heading: Scheduled before a meal,
    // Reactive when the meal question is clicked
    {"emotion-what-to-eat.webp", "是啊，吃什么", "情绪", "Yeah, What to Eat?", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive | TriggerScheduled, 0, 0, 0xff},
    {"emotion-curtsy.webp", "淑女屈膝礼", "情绪", "Lady's Curtsy", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},
    {"emotion-startled.webp", "被吓一跳", "情绪", "Startled", "Emotions", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerReactive, 0, 0, 0xff},

    // ---- 才艺 ----
    {"talent-anime-dance.webp", "可爱宅舞", "才艺", "Cute Otaku Dance", "Talents", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"talent-flute.webp", "吹笛子", "才艺", "Playing the Flute", "Talents", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"talent-violin.webp", "小提琴演奏", "才艺", "Playing Violin", "Talents", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"talent-swing-dance.webp", "轻快摇摆舞", "才艺", "Swing Dance", "Talents", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},

    // ---- 起居 ----
    {"life-fan-cooling.webp", "摇扇纳凉", "起居", "Cooling with a Fan", "Daily Life", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerScheduled, 0, 0, 0xff},
    {"life-outfit-tryon.webp", "整体换装试色", "起居", "Trying on Outfits", "Daily Life", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient, 0, 0, 0xff},
    {"life-morning-brush.webp", "晨间刷牙", "起居", "Morning Brush", "Daily Life", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerScheduled, 0, 0, 0xff},
    {"life-mirror.webp", "照镜子", "起居", "Looking in the Mirror", "Daily Life", Playback::Once, Motion::InPlace, Facing::Unverified, TriggerAmbient | TriggerReactive, 0, 0, 0xff},
};

// Strict lookup: the argument must be the manifest value verbatim, ".webp"
// suffix included (that is what kWalkProfiles, idlePool_ and walkPool_ store).
// A bare slug deliberately does NOT match -- ActionLibrary::find() is lenient
// because it faces user input, this one faces code and a silent slug/ filename
// mismatch is exactly the bug that broke one action's decode in 8b5bc60.
// Returns nullptr when unknown.
inline const Action* findByFile(const QString& file) {
    for (const Action& action : kActions) {
        if (file == QLatin1String(action.file)) {
            return &action;
        }
    }
    return nullptr;
}

// English display name for a manifest category. The Chinese category stays the
// data key (grouping, cross-checks); this only feeds display surfaces that
// follow the UI language (actions page, tray menu). Returns nullptr when
// unknown -- callers fall back to the Chinese category verbatim; that never
// happens for the twelve rows above, which tst_semantics pins.
struct CategoryEn {
    const char* zh;
    const char* en;
};

inline constexpr CategoryEn kCategoryEn[] = {
    {"吃喝", "Food & Drink"},
    {"待机", "Idle"},
    {"移动", "Movement"},
    {"玩耍", "Play"},
    {"工作状态", "Work"},
    {"碎碎念", "Muttering"},
    {"时节", "Seasonal"},
    {"余额", "Balance"},
    {"拖拽", "Dragged"},
    {"情绪", "Emotions"},
    {"才艺", "Talents"},
    {"起居", "Daily Life"},
};

inline const char* categoryEnOf(const char* category) {
    if (!category || *category == 0) {
        return nullptr;
    }
    for (const CategoryEn& row : kCategoryEn) {
        if (QLatin1String(category) == QLatin1String(row.zh)) {
            return row.en;
        }
    }
    return nullptr;
}

inline int countWith(Playback playback) {
    int n = 0;
    for (const Action& action : kActions) {
        if (action.playback == playback) {
            ++n;
        }
    }
    return n;
}

inline int countWith(Motion motion) {
    int n = 0;
    for (const Action& action : kActions) {
        if (action.motion == motion) {
            ++n;
        }
    }
    return n;
}

inline int countWith(Facing facing) {
    int n = 0;
    for (const Action& action : kActions) {
        if (action.facing == facing) {
            ++n;
        }
    }
    return n;
}

// Counts rows carrying every bit of `trigger`.  Single-bit queries are the
// common case; TriggerNone means "no trigger at all" and matches rows whose
// mask is exactly zero (a plain bitwise AND would match all of them).
inline int countWith(Trigger trigger) {
    int n = 0;
    for (const Action& action : kActions) {
        if (trigger == TriggerNone) {
            if (action.trigger == TriggerNone) {
                ++n;
            }
        } else if ((action.trigger & static_cast<quint8>(trigger))
                   == static_cast<quint8>(trigger)) {
            ++n;
        }
    }
    return n;
}

// §5.6: the balance rows are a numeric mapping of external data, not a
// performance, and they are the one class that must never be drawn at random
// (the pet counting coins for no reason).  Stateful is therefore excluded.
//
// Gap, stated rather than papered over: §5.6 L608 also wants work-celebrating
// (task completed) and eat-longevity-noodles (birthday) out of the autonomous
// pool until an external signal exists.  The table has no data-availability
// field, so this predicate cannot express that yet; both rows are tagged in the
// table and phase 7 has to widen the struct when the signal source lands.
inline bool entersRandomPool(const Action& action) {
    return (action.trigger & TriggerStateful) == 0;
}

} // namespace semantics
