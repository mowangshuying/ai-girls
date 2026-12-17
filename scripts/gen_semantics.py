#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Generate src/behaviour/ActionSemantics.h from res/pets/qwen/manifest.json.

Why a generator: the (file, name, category) triple must be byte-identical to the
manifest, never hand-copied out of docs/ai-girls-design.md §3.3.  Only the semantic
columns (playback / motion / facing / trigger / stride window / balanceLevel)
are human verdicts, transcribed from §3.2-§3.4 and §5.6 below.

Run:  python scripts/gen_semantics.py <repo-root>   (from the repository root)
Writes <repo-root>/src/behaviour/ActionSemantics.h (UTF-8, no BOM, CRLF).
Reads nothing else, touches nothing else.
"""

import json
import os
import sys
from collections import Counter

# --------------------------------------------------------------------------
# Human verdicts, keyed by the manifest slug WITHOUT the .webp suffix.
# tuple = (playback, motion, facing, trigger, window, balance, note)
#   playback : 'L' Loop | 'O' Once
#   motion   : 'IP' InPlace | 'TR' Translate | 'PV' Pivot
#   facing   : 'U' Unverified | 'L' Left | 'R' Right | 'F' Front
#   trigger  : tokens joined by '|': A Ambient, R Reactive, S Scheduled, ST Stateful
#   window   : (stepFirstFrame, stepLastFrame) or None  -- only for 'TR'
#   balance  : 0..5 or None                             -- only for balance-*
#   note     : comment line printed ABOVE the row ('' for none)
# Source of every verdict is cited in the note or in the group comments of the
# emitted table.
# --------------------------------------------------------------------------

K_WALK_NOTE = ('// authoritative runtime copy lives in src/Pet.cpp '
               '(kWalkProfiles) until phase 6 absorbs it')

# --------------------------------------------------------------------------
# English display names (2026-12-14, user-approved draft). Keyed by the same
# slug as SEMANTICS. The Chinese name/category stay the data key (manifest
# verbatim) and the matching key (ActionLibrary::find()); these are display
# columns only -- the actions page and the tray menu pick a column by the UI
# language (appConfig::language). The generator refuses a manifest entry that
# lacks an English name, so regeneration can never silently drop one.
# --------------------------------------------------------------------------
CATEGORY_EN = {
    "吃喝": "Food & Drink",
    "待机": "Idle",
    "移动": "Movement",
    "玩耍": "Play",
    "工作状态": "Work",
    "碎碎念": "Muttering",
    "时节": "Seasonal",
    "余额": "Balance",
    "拖拽": "Dragged",
    "情绪": "Emotions",
    "才艺": "Talents",
    "起居": "Daily Life",
}

NAME_EN = {
    "eat-mid-autumn-mooncake": "Mid-Autumn Mooncake",
    "eat-snatch-snacks-caught": "Caught Snacking",
    "eat-tokens": "Eating Tokens",
    "eat-melting-ice-cream": "Melting Ice Cream",
    "eat-lunch": "Lunch",
    "eat-hairy-crab": "Hairy Crab",
    "eat-rice-cake": "Rice Cake",
    "eat-breakfast": "Breakfast",
    "eat-dinner": "Dinner",
    "eat-tangyuan": "Tangyuan",
    "eat-plain-rice": "Plain Rice",
    "eat-zongzi": "Zongzi",
    "eat-tanghulu": "Tanghulu",
    "eat-laba-congee": "Laba Congee",
    "eat-watermelon": "Watermelon",
    "eat-chongyang-cake": "Chongyang Cake",
    "eat-longevity-noodles": "Longevity Noodles",
    "eat-qingtuan": "Qingtuan",
    "eat-dumplings": "Dumplings",
    "eat-snacks-heartily": "Devouring Snacks",
    "eat-hotpot": "Hotpot",
    "idle-looking-around": "Looking Around",
    "idle-dozing": "Dozing Off",
    "idle-yawning": "Yawning",
    "idle-breathing": "Relaxed Breathing",
    "idle-humming": "Humming",
    "idle-startled-awake": "Startled Awake",
    "idle-blank-mutter": "Blank Muttering",
    "idle-stretching": "Big Stretch",
    "move-run-turn-left": "Run Turning Left",
    "move-float-step": "Floating Steps",
    "move-spin-360": "360° Spin",
    "move-crab-walk": "Crab Walk",
    "play-juggling-3-balls": "3-Ball Juggling",
    "play-gomoku": "Playing Gomoku",
    "play-fan-dance": "Elegant Fan Dance",
    "play-summon-flowers": "Conjuring Flowers",
    "play-animals-around": "Animals Circling",
    "play-rubiks-cube": "Solving Rubik's Cube",
    "play-tap-desk": "Tapping the Desk",
    "play-jump-grab-overhead": "Jump-Grab Overhead",
    "play-toy-car": "Playing with a Toy Car",
    "play-gravity-squat": "Gravity Squat",
    "play-dove-trick": "Dove Trick",
    "play-blow-balloon": "Blowing a Balloon",
    "play-badge-sparrow": "Badge Sparrow Summon",
    "play-card-trick": "Card Trick",
    "play-fan-bubbles": "Fan-Blown Bubbles",
    "play-spinning-top": "Spinning a Top",
    "play-petting-cat": "Petting the Cat",
    "play-kite": "Flying a Kite",
    "play-water-gun": "Water Gun",
    "play-game-rage": "Gamer Rage",
    "play-swing": "Swinging",
    "play-butterfly-bee-bloom": "Butterflies Circling",
    "play-shuttlecock": "Kicking Shuttlecock",
    "play-rocking-horse": "Rocking Horse",
    "work-coding": "Coding",
    "work-pacing": "Pacing and Glancing",
    "work-sighing-sweat": "Sighing and Sweating",
    "work-busy-clicking": "Busy Clicking",
    "work-thinking-bubbles": "Thinking Bubbles",
    "work-inventory": "Filing Inventory",
    "work-celebrating": "Celebrating",
    "work-deep-think-mutter": "Deep-Thought Muttering",
    "work-quick-notes": "Quick Notes",
    "mutter-screen": "Muttering at the Screen",
    "mutter-wiping-desk": "Muttering While Wiping",
    "season-write-fu": "Writing Fu",
    "season-snowman": "Building a Snowman",
    "season-opening-gift": "Unwrapping a Gift",
    "season-cornel-chrysanthemum": "Cornel & Chrysanthemum",
    "season-red-envelope": "Receiving Red Envelope",
    "season-sky-lantern": "Releasing a Sky Lantern",
    "season-river-lantern": "Releasing a River Lantern",
    "season-fireworks": "Fireworks",
    "season-threading-needle": "Threading the Needle",
    "season-lion-dance": "Lion Dance",
    "season-cute-ghost": "Cute Little Ghost",
    "season-fallen-leaves": "Buried in Leaves",
    "season-christmas-tree": "Decorating the Tree",
    "season-halloween-pumpkin": "Trick-or-Treat Pumpkin",
    "balance-empty-pockets": "Stone Broke",
    "balance-counting-coins": "Frowning at Coins",
    "balance-bag-empty": "Empty Pouch",
    "balance-bag-jingling": "Jingling Pouch",
    "balance-bag-normal": "Pouch as Usual",
    "balance-bag-full": "Overflowing Pouch",
    "drag-by-cursor": "Dragged by Cursor",
    "emotion-tsundere-angry": "Tsundere Angry",
    "emotion-cheerful-wave": "Cheerful Wave",
    "emotion-impatient-tap": "Impatient Tap",
    "emotion-shy-surprised": "Shy Surprise",
    "emotion-happy-bounce": "Happy Bounce",
    "emotion-giggly-tickle": "Tickled Giggles",
    "emotion-what-to-eat": "Yeah, What to Eat?",
    "emotion-curtsy": "Lady's Curtsy",
    "emotion-startled": "Startled",
    "talent-anime-dance": "Cute Otaku Dance",
    "talent-flute": "Playing the Flute",
    "talent-violin": "Playing Violin",
    "talent-swing-dance": "Swing Dance",
    "life-fan-cooling": "Cooling with a Fan",
    "life-outfit-tryon": "Trying on Outfits",
    "life-morning-brush": "Morning Brush",
    "life-mirror": "Looking in the Mirror",
}
FACING_NOTE = ('// facing eyeballed 2026-12-07 on frames 0/45/85 (§3.4): '
               '3/4 left, mirrored when travelling right')
NO_FACING_NOTE = ('// kWalkProfiles verified the motion only; its '
                  'WalkFacing::None means "not applicable here", not a '
                  'verified facing (§3.4 debt)')

SEMANTICS = {
    # ---- 吃喝 (§3.3 L151-174: every row O / IP) ----
    'eat-breakfast':          ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-lunch':              ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-dinner':             ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-mid-autumn-mooncake': ('O', 'IP', 'U', 'S',  None, None, ''),
    'eat-zongzi':             ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-tangyuan':           ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-qingtuan':           ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-laba-congee':        ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-chongyang-cake':     ('O', 'IP', 'U', 'S',   None, None, ''),
    'eat-rice-cake':          ('O', 'IP', 'U', 'S|A', None, None, ''),
    'eat-hairy-crab':         ('O', 'IP', 'U', 'S|A', None, None, ''),
    'eat-watermelon':         ('O', 'IP', 'U', 'S|A', None, None, ''),
    'eat-melting-ice-cream':  ('O', 'IP', 'U', 'S|A', None, None, ''),
    'eat-hotpot':             ('O', 'IP', 'U', 'S|A', None, None, ''),
    'eat-longevity-noodles':  ('O', 'IP', 'U', 'S',   None, None,
                               '// §5.6 L608: a birthday needs an external signal too, but the spec\'d\n'
                               '// struct has no data-availability field, so entersRandomPool() cannot say it'),
    'eat-snacks-heartily':    ('O', 'IP', 'U', 'A',   None, None, ''),
    'eat-snatch-snacks-caught': ('O', 'IP', 'U', 'A|R', None, None, ''),
    'eat-tokens':             ('O', 'IP', 'U', 'A',   None, None, ''),
    'eat-tanghulu':           ('O', 'IP', 'U', 'A',   None, None, ''),
    'eat-plain-rice':         ('O', 'IP', 'U', 'A',   None, None, ''),
    'eat-dumplings':          ('O', 'IP', 'U', 'A|S', None, None,
                               '// §3.3 gained this row on 2026-12-08: the 吃喝 heading said 21 rows but the\n'
                               '// table listed 20.  Its S+A verdict there agrees with this A|S row'),

    # ---- 待机 (§3.3 L176-187) ----
    'idle-breathing':         ('L', 'IP', 'U', 'A',   None, None, ''),
    'idle-humming':           ('L', 'IP', 'U', 'A',   None, None, ''),
    'idle-dozing':            ('L', 'IP', 'U', 'A|S', None, None, ''),
    'idle-looking-around':    ('O', 'IP', 'U', 'A|R', None, None, ''),
    'idle-yawning':           ('O', 'IP', 'U', 'A|S', None, None, ''),
    'idle-stretching':        ('O', 'IP', 'U', 'A',   None, None, ''),
    'idle-startled-awake':    ('O', 'IP', 'U', 'R',   None, None, ''),
    'idle-blank-mutter':      ('O', 'IP', 'U', 'A',   None, None, ''),

    # ---- 移动 (§3.3 L189-196) ----
    'move-crab-walk':         ('L', 'TR', 'L', 'A', (14, 102), None,
                               K_WALK_NOTE + '\n    ' + FACING_NOTE),
    'move-run-turn-left':     ('L', 'TR', 'L', 'A', (6, 111), None,
                               K_WALK_NOTE + '\n    ' + FACING_NOTE + '\n'
                               '    // §3.3 tags it L while its own note says "play one round as Once";\n'
                               '    // Loop is eligibility, not obligation (§3.2)'),
    'move-float-step':        ('L', 'IP', 'U', 'A', None, None,
                               K_WALK_NOTE + '\n    ' + NO_FACING_NOTE),
    'move-spin-360':          ('O', 'PV', 'U', 'A', None, None,
                               K_WALK_NOTE + '\n    ' + NO_FACING_NOTE),

    # ---- 玩耍 (§3.3 L198-225: every row O / IP / A) ----
    'play-juggling-3-balls':  ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-gomoku':            ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-fan-dance':         ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-summon-flowers':    ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-animals-around':    ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-rubiks-cube':       ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-tap-desk':          ('O', 'IP', 'U', 'A|R', None, None, ''),
    'play-jump-grab-overhead': ('O', 'IP', 'U', 'A|R', None, None, ''),
    'play-toy-car':           ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-gravity-squat':     ('O', 'IP', 'U', 'A|R', None, None, ''),
    'play-dove-trick':        ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-blow-balloon':      ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-badge-sparrow':     ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-card-trick':        ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-fan-bubbles':       ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-spinning-top':      ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-petting-cat':       ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-kite':              ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-water-gun':         ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-game-rage':         ('O', 'IP', 'U', 'A|R', None, None, ''),
    'play-swing':             ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-butterfly-bee-bloom': ('O', 'IP', 'U', 'A', None, None, ''),
    'play-shuttlecock':       ('O', 'IP', 'U', 'A',   None, None, ''),
    'play-rocking-horse':     ('O', 'IP', 'U', 'A',   None, None, ''),

    # ---- 工作状态 (§3.3 L227-239) ----
    'work-coding':            ('L', 'IP', 'U', 'A|S', None, None, ''),
    'work-busy-clicking':     ('L', 'IP', 'U', 'A|S', None, None, ''),
    'work-pacing':            ('L', 'IP', 'U', 'A',   None, None,
                               K_WALK_NOTE + '\n'
                               '    // the id says pacing but §3.3 tags it IP and Pet.cpp agrees\n'
                               '    // (widthsPerSecond 0): it never carries the window'),
    'work-thinking-bubbles':  ('O', 'IP', 'U', 'A',   None, None, ''),
    'work-deep-think-mutter': ('O', 'IP', 'U', 'A',   None, None, ''),
    'work-quick-notes':       ('O', 'IP', 'U', 'A',   None, None, ''),
    'work-inventory':         ('O', 'IP', 'U', 'A',   None, None, ''),
    'work-sighing-sweat':     ('O', 'IP', 'U', 'A|R', None, None, ''),
    'work-celebrating':       ('O', 'IP', 'U', 'R',   None, None,
                               '// §5.6 L608: task completion is an external signal, but the spec\'d\n'
                               '// struct has no data-availability field, so entersRandomPool() cannot say it'),

    # ---- 碎碎念 (§3.3 L241-244) ----
    'mutter-screen':          ('O', 'IP', 'U', 'A', None, None, ''),
    'mutter-wiping-desk':     ('O', 'IP', 'U', 'A', None, None, ''),

    # ---- 时节 (§3.3 L246-248: every row O / IP / S) ----
    'season-write-fu':        ('O', 'IP', 'U', 'S', None, None, ''),
    'season-snowman':         ('O', 'IP', 'U', 'S', None, None, ''),
    'season-opening-gift':    ('O', 'IP', 'U', 'S', None, None, ''),
    'season-cornel-chrysanthemum': ('O', 'IP', 'U', 'S', None, None, ''),
    'season-red-envelope':    ('O', 'IP', 'U', 'S', None, None, ''),
    'season-sky-lantern':     ('O', 'IP', 'U', 'S', None, None, ''),
    'season-river-lantern':   ('O', 'IP', 'U', 'S', None, None, ''),
    'season-fireworks':       ('O', 'IP', 'U', 'S', None, None, ''),
    'season-threading-needle': ('O', 'IP', 'U', 'S', None, None, ''),
    'season-lion-dance':      ('O', 'IP', 'U', 'S', None, None, ''),
    'season-cute-ghost':      ('O', 'IP', 'U', 'S', None, None, ''),
    'season-fallen-leaves':   ('O', 'IP', 'U', 'S', None, None, ''),
    'season-christmas-tree':  ('O', 'IP', 'U', 'S', None, None, ''),
    'season-halloween-pumpkin': ('O', 'IP', 'U', 'S', None, None, ''),

    # ---- 余额 (§3.3 L250-261: every row O / IP / ST; balanceLevel per §5.6) ----
    'balance-empty-pockets':  ('O', 'IP', 'U', 'ST', None, 0, ''),
    'balance-bag-empty':      ('O', 'IP', 'U', 'ST', None, 1, ''),
    'balance-counting-coins': ('O', 'IP', 'U', 'ST', None, 2, ''),
    'balance-bag-normal':     ('O', 'IP', 'U', 'ST', None, 3, ''),
    'balance-bag-jingling':   ('O', 'IP', 'U', 'ST', None, 4, ''),
    'balance-bag-full':       ('O', 'IP', 'U', 'ST', None, 5, ''),

    # ---- 拖拽 (§3.3 L263) ----
    'drag-by-cursor':         ('L', 'IP', 'U', 'R', None, None, ''),

    # ---- 情绪 (§3.3 L265-277: every row O / IP / R) ----
    'emotion-tsundere-angry': ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-cheerful-wave':  ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-impatient-tap':  ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-shy-surprised':  ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-happy-bounce':   ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-giggly-tickle':  ('O', 'IP', 'U', 'R',   None, None, ''),
    'emotion-what-to-eat':    ('O', 'IP', 'U', 'R|S', None, None,
                               '// the row overrides the group heading: Scheduled before a meal,\n'
                               '// Reactive when the meal question is clicked'),
    'emotion-curtsy':         ('O', 'IP', 'U', 'R', None, None, ''),
    'emotion-startled':       ('O', 'IP', 'U', 'R', None, None, ''),

    # ---- 才艺 (§3.3 L279-281: every row O / IP / A, low weight) ----
    'talent-anime-dance':     ('O', 'IP', 'U', 'A', None, None, ''),
    'talent-flute':           ('O', 'IP', 'U', 'A', None, None, ''),
    'talent-violin':          ('O', 'IP', 'U', 'A', None, None, ''),
    'talent-swing-dance':     ('O', 'IP', 'U', 'A', None, None, ''),

    # ---- 起居 (§3.3 L283-290) ----
    'life-morning-brush':     ('O', 'IP', 'U', 'S',   None, None, ''),
    'life-fan-cooling':       ('O', 'IP', 'U', 'A|S', None, None, ''),
    'life-outfit-tryon':      ('O', 'IP', 'U', 'A',   None, None, ''),
    'life-mirror':            ('O', 'IP', 'U', 'A|R', None, None, ''),
}

PLAYBACK = {'L': 'Playback::Loop', 'O': 'Playback::Once'}
MOTION = {'IP': 'Motion::InPlace', 'TR': 'Motion::Translate', 'PV': 'Motion::Pivot'}
FACING = {'U': 'Facing::Unverified', 'L': 'Facing::Left',
          'R': 'Facing::Right', 'F': 'Facing::Front'}
TRIGGER = {'A': 'TriggerAmbient', 'R': 'TriggerReactive',
           'S': 'TriggerScheduled', 'ST': 'TriggerStateful'}
NO_BALANCE = 0xff

HEADER_TOP = '''#pragma once

// ---------------------------------------------------------------------------
// ActionSemantics.h -- the five-dimension action tag table of
// docs/ai\u5a18\u8bbe\u8ba1.md \u00a73 (\u00a73.2 dimensions, \u00a73.3 the per-action
// verdicts, \u00a73.4 the facing debt, \u00a75.6 the balance mapping).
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
//   recorded at src/main.cpp:372 (\u8bed\u4e49\u8868...\u523b\u610f\u4e0d\u5199\u8fdb manifest.json).
//   Regeneration of the (file, name, category) triple is scripted; the four
//   semantic columns stay hand-maintained.  nameEn/categoryEn come from the
//   generator's NAME_EN/CATEGORY_EN tables (display only -- Chinese remains
//   the data key).
//
// KNOWN GAP -- coverage is not checked here
//   "does the table still cover the manifest" needs to read manifest.json, and
//   \u00a712.3 forbids I/O in the unit tests, so tests/tst_semantics.cpp cannot
//   assert it.  That check belongs to --verify-assets in src/main.cpp and is
//   wired separately.  Do not "fix" this by adding file access to the tests.
//
// FACING IS MOSTLY UNVERIFIED, ON PURPOSE
//   \u00a73.3 says facing still has to be eyeballed per action (\u00a73.4).  Only the two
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
//   speed, trip fractions -- and this table only mirrors the part \u00a73 needs.
//   Phase 6 absorbs kWalkProfiles; until then do not delete either copy, and do
//   not edit one without the other.
//
// LENGTH AND EMOTION ARE DELIBERATELY ABSENT
//   \u00a73.2 derives length from frames/fps (all 106 sheets are 120 frames @ 12 fps
//   = 10.0 s), so a stored length could only drift.  \u00a73.3 has no emotion or
//   affinity column; adding one would mean inventing 106 numbers the design
//   document does not define.  Affinity is phase 7 work.
//
// Landing spot: \u00a76.1 suggested src/ActionTraits.h; the orchestrator chose
// src/behaviour/ActionSemantics.h instead, which is why src/ is on the include
// path and the header is included as "behaviour/ActionSemantics.h".
// ---------------------------------------------------------------------------

#include <QString>
#include <QtGlobal>

namespace semantics {

enum class Playback : quint8 { Loop, Once };

enum class Motion : quint8 { InPlace, Translate, Pivot };

enum class Facing : quint8 { Unverified, Left, Right, Front };

// Bitmask: \u00a73.2 says an action may carry several triggers at once.
enum Trigger : quint8 {
    TriggerNone = 0,
    TriggerAmbient = 1 << 0,   // \u81ea\u4e3b\u6c60\uff1a\u65e0\u4e8b\u53d1\u751f\u65f6\u81ea\u5df1\u6311
    TriggerReactive = 1 << 1,  // \u53cd\u5e94\uff1a\u70b9\u51fb / \u62d6\u62fd / \u60c5\u7eea\u56de\u5e94
    TriggerScheduled = 1 << 2, // \u65f6\u6bb5 / \u8282\u4ee4\uff1aBehavior.cpp \u7684\u516c\u5386\u7a97\u53e3
    TriggerStateful = 1 << 3,  // \u72b6\u6001\u9a71\u52a8\uff1a\u4f59\u989d\u7b49\u5916\u90e8\u6570\u636e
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
'''

HEADER_BOTTOM = '''};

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

// \u00a75.6: the balance rows are a numeric mapping of external data, not a
// performance, and they are the one class that must never be drawn at random
// (the pet counting coins for no reason).  Stateful is therefore excluded.
//
// Gap, stated rather than papered over: \u00a75.6 L608 also wants work-celebrating
// (task completed) and eat-longevity-noodles (birthday) out of the autonomous
// pool until an external signal exists.  The table has no data-availability
// field, so this predicate cannot express that yet; both rows are tagged in the
// table and phase 7 has to widen the struct when the signal source lands.
inline bool entersRandomPool(const Action& action) {
    return (action.trigger & TriggerStateful) == 0;
}

} // namespace semantics
'''


def trigger_expr(text):
    parts = [TRIGGER[tok] for tok in text.split('|')]
    return ' | '.join(parts)


def emit_row(file_name, name, category, name_en, category_en, sem):
    playback, motion, facing, trigger, window, balance, note = sem
    if (motion == 'TR') != (window is not None):
        raise SystemExit('stride window must be present for TR rows only: ' + file_name)
    if motion != 'TR' and window is not None:
        raise SystemExit('non-TR row carries a stride window: ' + file_name)
    if (category == '\u4f59\u989d') != (balance is not None):
        raise SystemExit('balanceLevel must be set exactly for the balance rows: ' + file_name)
    first, last = window if window else (0, 0)
    level = balance if balance is not None else NO_BALANCE
    lines = []
    if note:
        for line in note.split('\n'):
            lines.append('    ' + line.lstrip())  # every note line is a // comment
    lines.append('    {"%s", "%s", "%s", "%s", "%s", %s, %s, %s, %s, %d, %d, %s},' % (
        file_name, name, category, name_en, category_en,
        PLAYBACK[playback], MOTION[motion], FACING[facing],
        trigger_expr(trigger), first, last,
        ('0x%02x' % level) if level == NO_BALANCE else str(level)))
    return '\n'.join(lines)


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: python gen_semantics.py <repo-root>')
    root = sys.argv[1]
    manifest_path = os.path.join(root, 'res', 'pets', 'qwen', 'manifest.json')
    with open(manifest_path, encoding='utf-8') as handle:
        manifest = json.load(handle)
    actions = manifest['actions']

    used = set()
    rows = []
    last_category = None
    per_category = Counter()
    for entry in actions:
        file_name = entry['file']
        if not file_name.endswith('.webp'):
            raise SystemExit('manifest file without .webp suffix: ' + file_name)
        slug = file_name[:-len('.webp')]
        if slug not in SEMANTICS:
            raise SystemExit('no semantic verdict for manifest entry: ' + slug)
        if slug not in NAME_EN:
            raise SystemExit('no English name for manifest entry: ' + slug)
        if slug in used:
            raise SystemExit('duplicate slug in manifest: ' + slug)
        used.add(slug)
        category = entry['category']
        per_category[category] += 1
        if category not in CATEGORY_EN:
            raise SystemExit('no English category for: ' + category)
        if category != last_category:
            if rows:
                rows.append('')
            rows.append('    // ---- %s ----' % category)
            last_category = category
        rows.append(emit_row(file_name, entry['id'], category,
                             NAME_EN[slug], CATEGORY_EN[category], SEMANTICS[slug]))

    unused = sorted(set(SEMANTICS) - used)
    if unused:
        raise SystemExit('semantic verdicts without a manifest entry: ' + ', '.join(unused))
    unused_en = sorted(set(NAME_EN) - used)
    if unused_en:
        raise SystemExit('English names without a manifest entry: ' + ', '.join(unused_en))

    body = '\n'.join(rows)
    text = HEADER_TOP + body + '\n' + HEADER_BOTTOM
    out_path = os.path.join(root, 'src', 'behaviour', 'ActionSemantics.h')
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, 'w', encoding='utf-8', newline='') as handle:
        handle.write(text.replace('\n', '\r\n'))

    # ---- report (ASCII on stdout, detail in a UTF-8 file) ----
    def count(pred):
        return sum(1 for entry in actions if pred(SEMANTICS[entry['file'][:-5]]))

    playback = Counter(SEMANTICS[e['file'][:-5]][0] for e in actions)
    motion = Counter(SEMANTICS[e['file'][:-5]][1] for e in actions)
    facing = Counter(SEMANTICS[e['file'][:-5]][2] for e in actions)
    triggers = Counter()
    for entry in actions:
        for tok in SEMANTICS[entry['file'][:-5]][3].split('|'):
            triggers[tok] += 1
    balanced = [e['file'] for e in actions if SEMANTICS[e['file'][:-5]][5] is not None]
    levels = sorted(SEMANTICS[f[:-5]][5] for f in balanced)

    lines = []
    lines.append('manifest entries : %d' % len(actions))
    lines.append('table rows       : %d' % len(used))
    lines.append('per category     : %s' % ', '.join(
        '%s=%d' % (k, v) for k, v in per_category.most_common()))
    lines.append('playback         : Loop=%d Once=%d' % (playback['L'], playback['O']))
    lines.append('motion           : InPlace=%d Translate=%d Pivot=%d'
                 % (motion['IP'], motion['TR'], motion['PV']))
    lines.append('facing           : Unverified=%d Left=%d Right=%d Front=%d'
                 % (facing['U'], facing['L'], facing['R'], facing['F']))
    lines.append('trigger bits     : Ambient=%d Reactive=%d Scheduled=%d Stateful=%d'
                 % (triggers['A'], triggers['R'], triggers['S'], triggers['ST']))
    lines.append('balance rows     : %d levels=%s (%s)'
                 % (len(balanced), levels, ', '.join(balanced)))
    lines.append('translate rows   : %s' % ', '.join(
        '%s=%s' % (e['file'], SEMANTICS[e['file'][:-5]][4])
        for e in actions if SEMANTICS[e['file'][:-5]][1] == 'TR'))
    lines.append('output           : %s (%d bytes)'
                 % (out_path, os.path.getsize(out_path)))
    report = '\n'.join(lines)
    print(report.encode('ascii', 'backslashreplace').decode('ascii'))


if __name__ == '__main__':
    main()
