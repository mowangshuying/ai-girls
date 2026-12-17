#pragma once

#include <QPoint>
#include <QString>
#include <QVector>

namespace chathistory {
struct Msg;  // src/behaviour/ChatHistory.h -- defined in full in the .cpp
}

namespace memory {
struct Item;  // src/behaviour/Memory.h -- defined in full in the .cpp
}

// Everything the app persists lives in ONE document: config/config.json next to the
// executable. That file is owned by FluentUI's FluConfigUtils in its JSON format, so the
// library's own keys (its theme and language copies) and the pet's keys are members of the
// same document. QSettings' default store (the registry on Windows) is never used at all:
// the app's keys sit in their own "pet/" group and are reached through the accessors below
// instead of a locally constructed QSettings.
//
// Building a second QSettings on the same path would be a bug rather than a simplification:
// the two instances cache the document independently and whichever syncs last rewrites the
// whole file, dropping what the other one had written.
//
// Nothing is migrated from an earlier install on purpose. A machine that used to run the
// registry-backed build starts from the defaults below the first time it launches this one.
namespace appConfig {

// Resolve the location and create the store. Must be called exactly once, right after the
// QApplication exists and before any FluentUI widget or utility is constructed, because the
// backend is bound on first use and a later configure() does not carry data across.
void init();

// Absolute path of the config document, for logging and diagnostics.
QString filePath();

// Display scale relative to the 640x360 frame. A missing or unparsable entry falls back to
// `fallback`, as does a non-positive one: the pet must never restore to zero size.
qreal displayScale(qreal fallback);
void setDisplayScale(qreal scale);

bool topmost(bool fallback);
void setTopmost(bool value);

// Whether the user wants clicks to pass through the pet to the window underneath
// (docs/ai-girls-design.md §10.2). Orthogonal to topmost: this one decides where a click lands,
// that one decides whether the pet covers the window at all. A bool is safe for the JSON
// backend, unlike QPoint. The grace window that follows an enable is NOT stored here -- it is
// transient state in behaviour/ClickThrough.h.
bool clickThrough(bool fallback);
void setClickThrough(bool value);

// Position of the pet window. Stored as "x,y" text because the JSON backend converts values
// with QJsonValue::fromVariant(), which has no QPoint case and would write a null member.
// A missing or unparsable entry yields a null QPoint, the same "never saved" signal the
// caller already branches on.
// The last resting spot, written by saveState and read back at launch. False when
// nothing usable is stored. The value comes out through a pointer on purpose:
// (0,0) is a legal spot -- the top-left of the primary screen, and the usual origin
// of a joined multi-monitor set -- so the QPoint could not also mean "never saved".
// Reading QPoint::isNull() for that made a pet parked there jump back to the
// bottom-right corner on the next launch.
bool windowPos(QPoint* pos);
void setWindowPos(const QPoint& pos);
// D-12 (2026-12-17): the four window keys in ONE sync -- see Pet::saveState().
void saveWindowState(const QPoint& pos, qreal scale, bool topmost, bool clickThrough);

// UI language ("zh-CN" / "en-US"). Independent of FluentUI's own language key, which the
// library keeps for itself and which does not drive our translator.
QString language(const QString& fallback);
void setLanguage(const QString& language);

// Model-access settings (the user's own connection for the chat page: 用户自备、可关、
// 断网即静默, see the project-positioning chapter of AGENTS.md). URL and context length are
// not secret, so they live in config.json ("pet/modelUrl", "pet/modelName",
// "pet/modelContextLen"). An empty/blank URL means "not configured" and reads back as the
// caller's fallback -- and it is the gate ChatPage checks before it will send anything.
QString modelUrl(const QString& fallback);
void setModelUrl(const QString& url);

// The model identifier ChatPage puts in the "model" field of every request body. Same
// storage and trimming rules as the URL: blank means unconfigured, and saving a blank
// clears the entry.
QString modelName(const QString& fallback);
void setModelName(const QString& name);

int modelContextLen(int fallback);
void setModelContextLen(int value);

// The long-term relationship score (docs/ai-girls-design.md §10.7). 0-100; a missing or
// unparsable entry yields `fallback`, and an out-of-range one is clamped on read and
// on write alike -- the first key that repairs itself instead of only guarding.
int affinity(int fallback);
void setAffinity(int value);

// The hot switch of the same chapter. While false the pet neither scores nor reads
// the score; the stored score is kept for when it is switched back on. This is a
// user setting: autonomous behaviour never writes it.
bool affinityEnabled(bool fallback);
void setAffinityEnabled(bool value);

// The day ledger of the score, as "settled,touch" text (two ints in one member,
// same reason as windowPos). Missing or unparsable yields `fallback` for both.
int affinitySettledDay(int fallback);
int affinityTouchDay(int fallback);
void setAffinityDays(int settledDay, int touchDay);

// Voice conversation (2026-12-12). Same gates as the text chat: the endpoints are
// the user's own connection, a blank model name reads as "feature off", and the
// microphone is only ever opened while the user is holding the bubble's mic
// control. The speak-back toggle is persisted so a restart keeps the choice.
// The recognition (listening) model id; blank uses the built-in default. The
// voice pipeline shares the unified 模型 connection (modelUrl + model.key) --
// there is no separate voice URL/key any more (2026-12-12 user decision).
QString voiceName(const QString& fallback);
void setVoiceName(const QString& name);

// Caps the characters a settled reply may hand to speech synthesis (the TTS
// endpoint itself allows 600 per request).
int voiceContextLen(int fallback);
void setVoiceContextLen(int value);

QString voiceTtsModel(const QString& fallback);
void setVoiceTtsModel(const QString& name);

QString voiceTtsVoice(const QString& fallback);
void setVoiceTtsVoice(const QString& voice);

bool voiceSpeak(bool fallback);
void setVoiceSpeak(bool value);

// The API key deliberately does NOT go into config.json: it gets its own file,
// config/model.key beside it (AGENTS.md: token/key 保持独立存储). The value is never
// logged, and writing an empty key removes the file.
QString modelKey();
void setModelKey(const QString& key);

// The conversation itself (user decision 2026-12-14): the chat history now
// survives a restart, so "she remembers you" holds across sessions. It lives in
// its own file, config/chat-history.json beside config.json, because it is
// transcript data rather than a setting -- it must never appear inside the
// document QSettings rewrites on every key change. The byte format and the
// newest-500-turns ceiling live in behaviour/ChatHistory.h (unit-tested); these
// two are only the file legs. Reading is fail-soft like the config document: a
// missing file (first launch), a mangled one or a truncated one all come back
// as an empty history, never as an error. Writing overwrites the file in place
// and logs the path only -- the words of the conversation never reach a log
// line.
QVector<chathistory::Msg> loadChatHistory();
void saveChatHistory(const QVector<chathistory::Msg>& history);

// The long-term memory ledger (user request 2026-12-15): config/memory.json
// beside config.json -- the pet's own notes about the user (events) and about
// who the user is (profile), written through the {{remember:}}/{{profile:}}
// tools and injected back into every request. Same discipline as the chat
// history: fail-soft reads, path-only failure logs, the words never reach a
// log line. The byte format, the per-kind ceilings and the maintenance
// pipeline live in behaviour/Memory.h (unit-tested); these are only the file
// legs.
QVector<memory::Item> loadMemory();
void saveMemory(const QVector<memory::Item>& items);

}
