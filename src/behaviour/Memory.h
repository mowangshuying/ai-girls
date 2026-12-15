#pragma once

// The long-term memory layer (user request 2026-12-15: 补齐长期记忆/记忆维护/
// UTF-8 安全截断/人物档案 -- items 1, 2, 4, 5 of the insoulforge-derived
// memory checklist; item 3, chat-history persistence, landed the same week).
//
// What lives here, all pure logic (Qt6::Core only, like every header in
// src/behaviour/, so tests/tst_memory.cpp can pin every rule without a window,
// a model endpoint or a file system):
//
//   * Item            -- one remembered thing: a "profile" entry (stable
//                      traits ABOUT the user: how to address them, likes,
//                      habits) or a "note" entry (things that happened). The
//                      split is the 人物档案 / 长期记忆 boundary; both ride in
//                      one ledger file so there is exactly one memory store.
//   * safeTruncate    -- item 4, the UTF-8-safe truncation: cuts at a code
//                      point boundary, never inside a surrogate pair, and
//                      backs off a combining mark so an accented grapheme is
//                      not split from its base. QString::left() alone cuts
//                      UTF-16 code units and does both of those wrong.
//   * dedupe /
//     enforceCeiling /
//     maintain        -- item 2, memory maintenance: repeated content is
//                      stored once (first timestamp wins -- the day you first
//                      learned it is the day you met it), ceilings are enforced
//                      per kind (notes forget first), and every stored text is
//                      single-line and length-clamped at write time.
//   * injectionText   -- items 1/5, the read side: the ledger becomes one
//                      system message injected after the persona. Empty ledger
//                      yields an empty string -- nothing is injected, the
//                      request shape stays exactly what it was before this
//                      layer existed.
//
// The byte contract mirrors behaviour/ChatHistory.h: persistToJson produces
// the file, loadFromJson is fail-soft (a mangled file reads as an empty
// ledger, never as an error), and both sides clamp. The file I/O legs live in
// AppConfig next to chat-history's (same config/ directory, same discipline);
// the write trigger lives in PetConversation, which owns the ledger in memory.
//
// Chinese literals below are written as \uXXXX escapes so this header stays
// ASCII under any source charset, like behaviour/ActionTool.h.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace memory {

constexpr char kKindProfile[] = "profile"; // stable traits about the user
constexpr char kKindNote[] = "note";       // things that happened

// Ceilings, part of the on-disk contract and pinned by tests. Notes forget
// first: a profile entry is "who the user is" and survives longer than any
// single event. Together the two ceilings bound the file at 140 entries.
constexpr int kMaxNoteItems = 100;
constexpr int kMaxProfileItems = 40;

// One remembered thing may not be longer than this many code points -- a
// memory is a sentence, not a transcript (the transcript already lives in
// config/chat-history.json).
constexpr int kMaxItemChars = 200;

// How many of the newest notes ride along with each request. The ledger can
// hold 100; injecting all of them every turn would burn the context budget on
// stale events, so only the most recent window travels.
constexpr int kMaxInjectedNotes = 20;

struct Item
{
    QString kind;        // kKindProfile or kKindNote
    QString text;        // single-line, already clamped
    qint64 created = 0;  // epoch seconds; the moment it was learned
};

// ---------------------------------------------------------------------------
// 4. UTF-8-safe truncation.
// ---------------------------------------------------------------------------

// Cut `text` down to at most `maxChars` Unicode code points, never splitting
// a surrogate pair and never leaving a combining mark stranded behind the
// cut. A non-positive maxChars yields an empty string; text already short
// enough comes back verbatim (same QString, no re-allocation of meaning).
inline QString safeTruncate(const QString &text, int maxChars)
{
    if (maxChars <= 0) {
        return QString();
    }
    int units = 0;    // UTF-16 code units that make up `maxChars` code points
    int points = 0;
    while (units < text.size()) {
        if (points >= maxChars) {
            break;
        }
        const QChar ch = text.at(units);
        if (ch.isHighSurrogate() && units + 1 < text.size() && text.at(units + 1).isLowSurrogate()) {
            units += 2; // one astral code point
        } else {
            units += 1;
        }
        ++points;
    }
    // A combining mark (Mn/Mc/Me) directly after the cut belongs to a base
    // character we are cutting away -- back off until the cut no longer
    // strands any marks, so "e" + U+0301 survives as a whole or not at all.
    while (units > 0 && units < text.size() && text.at(units).isMark()) {
        --units;
        if (units > 0 && text.at(units).isLowSurrogate() && text.at(units - 1).isHighSurrogate()) {
            --units; // the mark rode on an astral base: keep the pair together
        }
    }
    return text.left(units);
}

// Collapse a remembered line into storage shape: whitespace runs (including
// newlines -- a memory is one line) become single spaces.
inline QString normalizeLine(const QString &text)
{
    return text.simplified();
}

// ---------------------------------------------------------------------------
// The byte contract (config/memory.json). Newest last, like the ledger order.
// ---------------------------------------------------------------------------

inline QByteArray persistToJson(const QVector<Item> &items)
{
    QJsonArray entries;
    for (const Item &it : items) {
        QJsonObject entry;
        entry.insert(QStringLiteral("kind"), it.kind);
        entry.insert(QStringLiteral("text"), it.text);
        entry.insert(QStringLiteral("created"), double(it.created));
        entries.append(entry);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("items"), entries);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// Fail-soft like every other store in this project: a mangled or truncated
// file reads as an empty ledger (or the valid prefix of one), never as an
// error. Per-entry rules: unknown kinds and non-string texts are skipped;
// a missing or non-numeric `created` reads as 0 and keeps the entry (the
// timestamp only feeds ordering and display, it carries no behaviour).
inline QVector<Item> loadFromJson(const QByteArray &bytes)
{
    QVector<Item> items;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) {
        return items;
    }
    const QJsonValue itemsValue = doc.object().value(QStringLiteral("items"));
    if (!itemsValue.isArray()) {
        return items;
    }
    const QJsonArray entries = itemsValue.toArray();
    items.reserve(entries.size());
    for (const QJsonValue &entry : entries) {
        if (!entry.isObject()) {
            continue;
        }
        const QJsonObject object = entry.toObject();
        const QString kind = object.value(QStringLiteral("kind")).toString();
        const QJsonValue textValue = object.value(QStringLiteral("text"));
        const bool kindKnown = (kind == QLatin1String(kKindProfile) || kind == QLatin1String(kKindNote));
        if (!kindKnown || !textValue.isString()) {
            continue;
        }
        Item it;
        it.kind = kind;
        it.text = textValue.toString();
        it.created = qint64(object.value(QStringLiteral("created")).toDouble());
        items.append(it);
    }
    return items;
}

// ---------------------------------------------------------------------------
// 2. Memory maintenance.
// ---------------------------------------------------------------------------

// The same (kind, text) seen twice is stored once, keeping the FIRST entry:
// the day it was first learned is the day it was met. Order is otherwise
// preserved.
inline QVector<Item> dedupe(const QVector<Item> &items)
{
    QVector<Item> out;
    out.reserve(items.size());
    for (const Item &it : items) {
        bool seen = false;
        for (const Item &kept : out) {
            if (kept.kind == it.kind && kept.text == it.text) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            out.append(it);
        }
    }
    return out;
}

// Per-kind ceilings, oldest entries dropped first (the vector is in ledger
// order, oldest first). A profile entry is who the user IS, so its ceiling
// is separate: a burst of notes can never crowd the profile out.
inline QVector<Item> enforceCeiling(const QVector<Item> &items)
{
    QVector<Item> out = items;
    int notes = 0;
    int profiles = 0;
    for (const Item &it : out) {
        if (it.kind == QLatin1String(kKindProfile)) {
            ++profiles;
        } else {
            ++notes;
        }
    }
    // Drop from the front until both counters fit. One pass per removal keeps
    // the order intact; the counts are tiny, so a recounting walk is fine.
    int first = 0;
    while (first < out.size() && (notes > kMaxNoteItems || profiles > kMaxProfileItems)) {
        if (out.at(first).kind == QLatin1String(kKindProfile) && profiles > kMaxProfileItems) {
            --profiles;
            ++first;
        } else if (out.at(first).kind != QLatin1String(kKindProfile) && notes > kMaxNoteItems) {
            --notes;
            ++first;
        } else {
            // The overflowing kind is not at the front; scan forward for the
            // oldest entry of that kind and remove it in place.
            const char *kind = (notes > kMaxNoteItems) ? kKindNote : kKindProfile;
            int victim = -1;
            for (int i = first; i < out.size(); ++i) {
                if (out.at(i).kind == QLatin1String(kind)) {
                    victim = i;
                    break;
                }
            }
            if (victim < 0) {
                break; // unreachable while a counter overflows, but never loop forever
            }
            out.remove(victim, 1);
            if (QLatin1String(kind) == QLatin1String(kKindNote)) {
                --notes;
            } else {
                --profiles;
            }
        }
    }
    if (first > 0) {
        out.remove(0, first);
    }
    return out;
}

// The one maintenance pipeline everything that stores a memory goes through:
// clamp each text, drop empties, dedupe, enforce the ceilings. Called before
// every persist, so the file on disk is always post-maintenance.
inline QVector<Item> maintain(const QVector<Item> &items)
{
    QVector<Item> cleaned;
    cleaned.reserve(items.size());
    for (const Item &it : items) {
        Item fixed = it;
        fixed.text = safeTruncate(normalizeLine(fixed.text), kMaxItemChars);
        if (!fixed.text.isEmpty()) {
            cleaned.append(fixed);
        }
    }
    return enforceCeiling(dedupe(cleaned));
}

// ---------------------------------------------------------------------------
// 1/5. The read side: what the model sees of the ledger.
// ---------------------------------------------------------------------------

// Build the one system message that carries the memory into the request:
// the profile block first (who the user is), then the newest
// `maxNoteLines` notes in ledger order (oldest first, so the text reads as a
// history rather than a reversed feed). An empty ledger yields an EMPTY
// string -- the caller must not inject an empty message, and the request
// stays byte-identical to the pre-memory shape.
inline QString injectionText(const QVector<Item> &items, int maxNoteLines)
{
    QVector<Item> profiles;
    QVector<Item> notes;
    for (const Item &it : items) {
        if (it.kind == QLatin1String(kKindProfile)) {
            profiles.append(it);
        } else {
            notes.append(it);
        }
    }
    if (profiles.isEmpty() && notes.isEmpty()) {
        return QString();
    }
    const int firstNote = (notes.size() > maxNoteLines) ? notes.size() - maxNoteLines : 0;

    QString text;
    // \u3010\u5173\u4e8e\u7528\u6237\u7684\u6863\u6848\u3011 = 【关于用户的档案】
    if (!profiles.isEmpty()) {
        text += QStringLiteral("\u3010\u5173\u4e8e\u7528\u6237\u7684\u6863\u6848\u3011\n");
        for (const Item &it : profiles) {
            text += QStringLiteral("- ") + it.text + QLatin1Char('\n');
        }
    }
    // \u3010\u4f60\u4eec\u4e4b\u95f4\u7684\u8bb0\u5f55\u3011 = 【你们之间的记录】
    if (!notes.isEmpty()) {
        text += QStringLiteral("\u3010\u4f60\u4eec\u4e4b\u95f4\u7684\u8bb0\u5f55\u3011\n");
        for (int i = firstNote; i < notes.size(); ++i) {
            text += QStringLiteral("- ") + notes.at(i).text + QLatin1Char('\n');
        }
    }
    text.chop(1); // no trailing newline on the last line
    return text;
}

} // namespace memory
