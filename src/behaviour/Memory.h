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

#include <algorithm>
#include <limits>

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

// Consolidation threshold (item 2's second half): a NOTE re-remembered this
// many times is promoted into the profile -- the user keeps saying it, so it
// is no longer an event, it is who they are. Promoting is what makes the
// expiry below safe: what matters has solidified, the raw line may go.
constexpr int kConsolidateHits = 3;

// Notes expire (memory maintenance's daily sweep): an event older than this
// many days is forgotten unless it consolidated into the profile. Profiles
// never expire -- who the user is does not go stale. Entries with created == 0
// (hand-written files without a timestamp) are kept: unknown age is never a
// reason to delete.
constexpr int kNoteMaxAgeDays = 30;

// How many of the newest notes ride along with each request. The ledger can
// hold 100; injecting all of them every turn would burn the context budget on
// stale events, so only the most recent window travels.
constexpr int kMaxInjectedNotes = 20;

// The notes half of the injection also respects a CHARACTER ceiling: count
// ceilings alone do not bound tokens, and the injection rides EVERY request
// as overhead. The profile block always travels whole (who the user is is
// not negotiable), so the notes get whatever this ceiling has left after it;
// when the profiles spend it all, no notes ride that turn.
constexpr int kInjectionMaxChars = 2000;

struct Item
{
    QString kind;        // kKindProfile or kKindNote
    QString text;        // single-line, already clamped
    qint64 created = 0;  // epoch seconds; the moment it was learned
    int hits = 1;        // consolidation counter: how often the same thing was
                         // re-remembered. Missing in an old file reads as 1.
    bool followup = false;  // a note worth FOLLOWING UP on (an appointment, an
                            // unfinished thing and its progress) -- she asks
                            // after it when a proactive moment comes, then the
                            // flag clears. Missing in an old file reads false.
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
        entry.insert(QStringLiteral("hits"), it.hits);
        entry.insert(QStringLiteral("followup"), it.followup);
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
        // Files written before the consolidation counter existed have no hits
        // member: the first sighting reads as 1, never as 0.
        const QJsonValue hitsValue = object.value(QStringLiteral("hits"));
        it.hits = hitsValue.isDouble() && hitsValue.toDouble() >= 1 ? int(hitsValue.toDouble()) : 1;
        // Files written before follow-up existed have no member: not pending.
        it.followup = object.value(QStringLiteral("followup")).toBool(false);
        items.append(it);
    }
    return items;
}

// ---------------------------------------------------------------------------
// 2. Memory maintenance.
// ---------------------------------------------------------------------------

// The same (kind, text) seen twice is stored once, keeping the FIRST entry
// (the day it was first learned) and ACCUMULATING the hit counts -- the
// counter that feeds consolidation. Order is otherwise preserved.
inline QVector<Item> dedupe(const QVector<Item> &items)
{
    QVector<Item> out;
    out.reserve(items.size());
    for (const Item &it : items) {
        bool seen = false;
        for (Item &kept : out) {
            if (kept.kind == it.kind && kept.text == it.text) {
                seen = true;
                kept.hits += it.hits;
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
// Consolidation + expiry (the maintenance sweep's two halves).
// ---------------------------------------------------------------------------

// Notes whose hit count reached `threshold` and that do not have a profile
// entry with the same text yet: the consolidation candidates. The caller
// appends one profile entry per candidate (same text, fresh created, the
// note's hits carried over) and says so -- promotion is spoken, like every
// other tool effect.
inline QVector<Item> consolidationCandidates(const QVector<Item> &items, int threshold)
{
    QVector<Item> out;
    for (const Item &it : items) {
        if (it.kind != QLatin1String(kKindNote) || it.hits < threshold) {
            continue;
        }
        bool already = false;
        for (const Item &other : items) {
            if (other.kind == QLatin1String(kKindProfile) && other.text == it.text) {
                already = true;
                break;
            }
        }
        if (!already) {
            out.append(it);
        }
    }
    return out;
}

// The daily sweep's forgetting half: drop NOTE entries older than
// `maxAgeDays`, keep profiles of any age, keep entries of unknown age
// (created == 0). This is what "gradual forgetting" means for the ledger:
// events age out, what consolidated into the profile stays.
inline QVector<Item> expireOldNotes(const QVector<Item> &items, qint64 nowSecs, int maxAgeDays)
{
    QVector<Item> out;
    out.reserve(items.size());
    const qint64 cutoff = qint64(maxAgeDays) * 24 * 60 * 60;
    for (const Item &it : items) {
        const bool expirable = it.kind == QLatin1String(kKindNote) && it.created > 0;
        if (expirable && (nowSecs - it.created) > cutoff) {
            continue;
        }
        out.append(it);
    }
    return out;
}

// The rule-based recall (item 6, 2026-12-15, no embedding endpoint): every
// note is scored by consolidation hits times a linear decay across
// `maxAgeDays`, the top `topK` survive, and the survivors come back in ledger
// order (oldest first) so the injected text reads as a history. Equal scores
// break toward the newer entry. Notes of unknown age (created == 0) decay as
// if fresh -- unknown is not a reason to forget. `maxNoteChars` bounds the
// survivors' total text: when the budget runs out it is the LOWEST-scored
// notes that stay behind, never the best ones. The default is unlimited.
inline QVector<Item> rankNotes(const QVector<Item> &items, qint64 nowSecs, int maxAgeDays,
                               int topK,
                               int maxNoteChars = (std::numeric_limits<int>::max)())
{
    if (topK <= 0) {
        return {};  // asking for nothing gets nothing -- the safe default
    }
    struct Scored
    {
        Item item;
        double score;
    };
    QVector<Scored> scored;
    scored.reserve(items.size());
    const double maxAgeSecs = double(qint64(maxAgeDays) * 24 * 60 * 60);
    for (const Item &it : items) {
        const qint64 age = (it.created > 0 && nowSecs > it.created) ? nowSecs - it.created : 0;
        double decay = 1.0 - double(age) / maxAgeSecs;
        if (decay < 0.0) {
            decay = 0.0;
        }
        scored.append({it, double(it.hits) * decay});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
        if (a.score != b.score) {
            return a.score > b.score;  // higher consolidation-weighted recall first
        }
        return a.item.created > b.item.created;  // ties break toward the newer entry
    });
    if (topK > 0 && scored.size() > topK) {
        scored.resize(topK);
    }
    // The character budget: keep the highest-scored prefix that fits, so a
    // tight ceiling leaves behind the lowest-scored notes. The default is
    // "unlimited" and skips the accounting.
    if (maxNoteChars != (std::numeric_limits<int>::max)()) {
        int used = 0;
        int keep = 0;
        while (keep < scored.size() && used + scored.at(keep).item.text.size() <= maxNoteChars) {
            used += scored.at(keep).item.text.size();
            ++keep;
        }
        scored.resize(keep);
    }
    QVector<Item> out;
    out.reserve(scored.size());
    for (const Scored &s2 : scored) {
        out.append(s2.item);
    }
    // Present in ledger order: a history reads oldest first.
    std::stable_sort(out.begin(), out.end(), [](const Item &a, const Item &b) {
        return a.created < b.created;
    });
    return out;
}

// ---------------------------------------------------------------------------
// 1/5. The read side: what the model sees of the ledger.
// ---------------------------------------------------------------------------

// Build the one system message that carries the memory into the request: the
// profile block first (who the user is), then the notes the rule-based recall
// picked (item 6, 2026-12-15), in ledger order (oldest first, so the text
// reads as a history rather than a reversed feed). An empty ledger yields an
// EMPTY string -- the caller must not inject an empty message, and the
// request stays byte-identical to the pre-memory shape.
//
// The recall (rule version, no embedding endpoint): every note is scored by
// its consolidation hits times a linear time decay across kNoteMaxAgeDays --
// what kept being said stays recallable longer, fresh events beat stale ones
// -- and the top `maxNoteLines` notes are chosen. The chosen notes also
// respect kInjectionMaxChars: the profile block travels whole and the notes
// ride only within what the ceiling has left. Profiles are never ranked:
// who the user is belongs in every request.
inline QString injectionText(const QVector<Item> &items, int maxNoteLines, qint64 nowSecs)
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

    QString text;
    // \u3010\u5173\u4e8e\u7528\u6237\u7684\u6863\u6848\u3011 = 【关于用户的档案】
    if (!profiles.isEmpty()) {
        text += QStringLiteral("\u3010\u5173\u4e8e\u7528\u6237\u7684\u6863\u6848\u3011\n");
        for (const Item &it : profiles) {
            text += QStringLiteral("- ") + it.text + QLatin1Char('\n');
        }
    }
    // The notes' budget is what kInjectionMaxChars has left after the profile
    // block; the ranking drops the lowest-scored notes first when it is tight,
    // and a budget the profiles already spent means a notes-free injection.
    const int noteBudget = kInjectionMaxChars - text.size();
    QVector<Item> chosenNotes;
    if (!notes.isEmpty() && noteBudget > 0) {
        chosenNotes = rankNotes(notes, nowSecs, kNoteMaxAgeDays, maxNoteLines, noteBudget);
    }
    if (!chosenNotes.isEmpty()) {
        // \u3010\u4f60\u4eec\u4e4b\u95f4\u7684\u8bb0\u5f55\u3011 = 【你们之间的记录】
        text += QStringLiteral("\u3010\u4f60\u4eec\u4e4b\u95f4\u7684\u8bb0\u5f55\u3011\n");
        for (const Item &it : chosenNotes) {
            text += QStringLiteral("- ") + it.text + QLatin1Char('\n');
        }
    }
    if (text.isEmpty()) {
        return QString();
    }
    text.chop(1); // no trailing newline on the last line
    return text;
}

// ---------------------------------------------------------------------------
// LLM auto-extraction (user request 2026-12-15, the MemoryMaintenanceService
// idea -- the write half that does not rely on the model remembering to call
// {{remember:}}): every so many user turns, the recent transcript goes out as
// ONE ordinary request asking for worth-keeping facts as JSON. This function
// is the read side of that protocol: it takes the settled reply text and
// returns the extracted entries, or an empty vector when anything does not
// parse (fail-closed -- a malformed extraction silently skips the run, never
// invents memories). Per entry: kind must be one of the two ledger kinds, the
// text is single-lined and clamped here, blanks are dropped. The caller merges
// through the same dedupe/hits/consolidation path the {{remember:}} tool uses,
// stamps created itself, and stays SILENT -- an extraction is background
// bookkeeping, it never writes into the transcript and never speaks.
// ---------------------------------------------------------------------------

// At most this many entries survive one extraction run: the instruction asks
// the model for five, and the cap is enforced here too.
constexpr int kMaxExtractedPerRun = 5;

inline QVector<Item> parseExtractionReply(const QString &reply)
{
    QVector<Item> out;
    // Models wrap JSON in ```fences``` or prose. Everything between the first
    // '{' and the last '}' is the candidate payload; nothing outside is ours.
    const int head = reply.indexOf(QLatin1Char('{'));
    const int tail = reply.lastIndexOf(QLatin1Char('}'));
    if (head < 0 || tail <= head) {
        return out;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply.mid(head, tail - head + 1).toUtf8());
    if (!doc.isObject()) {
        return out;
    }
    const QJsonValue memValue = doc.object().value(QStringLiteral("memories"));
    if (!memValue.isArray()) {
        return out;
    }
    for (const QJsonValue &entry : memValue.toArray()) {
        if (out.size() >= kMaxExtractedPerRun) {
            break;
        }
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
        it.text = safeTruncate(normalizeLine(textValue.toString()), kMaxItemChars);
        if (it.text.isEmpty()) {
            continue;
        }
        // The extractor may flag a note worth following up on (an appointment,
        // an unfinished thing); a missing or non-bool member reads as false.
        it.followup = object.value(QStringLiteral("followup")).toBool(false);
        out.append(it);  // created is stamped by the caller when it merges
    }
    return out;
}

// The compression guard of a refinement run (user request 2026-12-15, the
// applyCompression rule): a rewritten ledger is accepted ONLY when it is a
// real compaction -- no MORE entries, STRICTLY fewer text characters, the
// profile never emptied (merging two similar profile entries is fine; losing
// who the user is is not), and never a total wipe: an ALL-notes ledger has no
// profile for that guard to protect, so the empty rewrite is rejected on its
// own. Anything else rejects the WHOLE rewrite and the caller leaves the
// ledger untouched -- a failed refinement never consumes what it failed to
// improve.
enum class RefineVerdict { Accept, RejectMoreEntries, RejectNotShorter, RejectLosesProfile, RejectEmpty };

inline RefineVerdict refineVerdict(const QVector<Item> &current, const QVector<Item> &refined)
{
    if (refined.size() > current.size()) {
        return RefineVerdict::RejectMoreEntries;
    }
    int currentChars = 0;
    int refinedChars = 0;
    int currentProfiles = 0;
    int refinedProfiles = 0;
    for (const Item &it : current) {
        currentChars += it.text.size();
        if (it.kind == QLatin1String(kKindProfile)) {
            ++currentProfiles;
        }
    }
    for (const Item &it : refined) {
        refinedChars += it.text.size();
        if (it.kind == QLatin1String(kKindProfile)) {
            ++refinedProfiles;
        }
    }
    if (refinedChars >= currentChars) {
        return RefineVerdict::RejectNotShorter;
    }
    if (currentProfiles > 0 && refinedProfiles == 0) {
        return RefineVerdict::RejectLosesProfile;
    }
    // Checked last so a wipe that also loses the profile reports the more
    // specific verdict; the all-notes ledger falls through to here.
    if (!current.isEmpty() && refined.isEmpty()) {
        return RefineVerdict::RejectEmpty;
    }
    return RefineVerdict::Accept;
}

} // namespace memory
