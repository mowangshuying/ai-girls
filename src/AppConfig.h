#pragma once

#include <QPoint>
#include <QString>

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
// (docs/ai娘设计.md §10.2). Orthogonal to topmost: this one decides where a click lands,
// that one decides whether the pet covers the window at all. A bool is safe for the JSON
// backend, unlike QPoint. The grace window that follows an enable is NOT stored here -- it is
// transient state in behaviour/ClickThrough.h.
bool clickThrough(bool fallback);
void setClickThrough(bool value);

// Position of the pet window. Stored as "x,y" text because the JSON backend converts values
// with QJsonValue::fromVariant(), which has no QPoint case and would write a null member.
// A missing or unparsable entry yields a null QPoint, the same "never saved" signal the
// caller already branches on.
QPoint windowPos();
void setWindowPos(const QPoint& pos);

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

// The long-term relationship score (docs/ai娘设计.md §10.7). 0-100; a missing or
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

// The API key deliberately does NOT go into config.json: it gets its own file,
// config/model.key beside it (AGENTS.md: token/key 保持独立存储). The value is never
// logged, and writing an empty key removes the file.
QString modelKey();
void setModelKey(const QString& key);

}
