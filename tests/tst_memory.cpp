// The long-term memory layer: behaviour/Memory.h (items 1/2/4/5 of the
// insoulforge-derived checklist -- long-term memory, memory maintenance,
// UTF-8-safe truncation, the user profile).  Pure logic, like every suite in
// here: fed synthetic bytes and strings, no file I/O, no endpoint, no window.
//
// Covers the four sub-layers of the header:
//   4. safeTruncate -- code-point cuts, surrogate pairs kept whole, combining
//      marks never stranded;
//   the byte contract -- persistToJson / loadFromJson, fail-soft on load,
//      version-agnostic, per-entry tolerance for a missing timestamp;
//   2. maintenance -- dedupe (first wins), per-kind ceilings (notes forget
//      first, the profile cannot be crowded out), the maintain() pipeline;
//   1/5. injectionText -- profile block first, then a newest-wins note
//      window, empty ledger yields an empty string.
//
// Non-ASCII literals are written as \u escapes or UTF-8 byte escapes so this
// file stays ASCII and the suite does not depend on the source-character-set
// flag.

#include "TestHarness.h"

#include "behaviour/Memory.h"

#include <QByteArray>
#include <QChar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace
{

memory::Item item(const char *kind, const QString &text, qint64 created = 1000)
{
  memory::Item it;
  it.kind = QString::fromLatin1(kind);
  it.text = text;
  it.created = created;
  return it;
}

// QVector<Item> has no operator==; compare field by field (hits included --
// it is part of the on-disk contract).
bool sameItems(const QVector<memory::Item> &a, const QVector<memory::Item> &b)
{
  if (a.size() != b.size())
    return false;
  for (int i = 0; i < a.size(); ++i)
  {
    if (a.at(i).kind != b.at(i).kind || a.at(i).text != b.at(i).text || a.at(i).created != b.at(i).created ||
        a.at(i).hits != b.at(i).hits)
      return false;
  }
  return true;
}

int countKind(const QVector<memory::Item> &items, const char *kind)
{
  int n = 0;
  const QString k = QString::fromLatin1(kind);
  for (const memory::Item &it : items)
  {
    if (it.kind == k)
      ++n;
  }
  return n;
}

// ---- 4. UTF-8-safe truncation -------------------------------------------------

void testTruncateKeepsShortTextVerbatim()
{
  CHECK(memory::safeTruncate(QStringLiteral("hello"), 10) == QStringLiteral("hello"));
  CHECK(memory::safeTruncate(QStringLiteral("hello"), 5) == QStringLiteral("hello"));
  CHECK(memory::safeTruncate(QString(), 5).isEmpty());
}

void testTruncateAsciiCutPoint()
{
  CHECK(memory::safeTruncate(QStringLiteral("abcdefgh"), 4) == QStringLiteral("abcd"));
}

void testTruncateCjkBoundary()
{
  // "你好" -- two code points, six UTF-8 bytes; the cut lands BETWEEN glyphs,
  // never inside one.
  const QString cjk = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD");
  CHECK(cjk.size() == 2);
  CHECK(memory::safeTruncate(cjk, 1) == QString::fromUtf8("\xE4\xBD\xA0"));
  CHECK(memory::safeTruncate(cjk, 2) == cjk);
  CHECK(memory::safeTruncate(cjk, 3) == cjk);
}

void testTruncateSurrogatePairStaysWhole()
{
  // U+1F600, one astral code point, two UTF-16 units.  maxChars counts code
  // points, so 1 keeps the whole pair and QString::left(1) would have cut it.
  const QString emoji = QString::fromUtf8("\xF0\x9F\x98\x80");
  CHECK(emoji.size() == 2); // UTF-16 units
  const QString two = emoji + emoji;
  CHECK(memory::safeTruncate(two, 1) == emoji);
  CHECK(memory::safeTruncate(two, 2) == two);
  CHECK(memory::safeTruncate(two, 99) == two);
}

void testTruncateBacksOffCombiningMarks()
{
  // "e" + combining acute (U+0301): cutting between them would strand the
  // mark, so the whole grapheme is given up instead.
  const QString accent = QString(QStringLiteral("e")) + QChar(0x0301);
  CHECK(memory::safeTruncate(accent, 1).isEmpty());
  CHECK(memory::safeTruncate(accent, 2) == accent);
  // Two stacked marks: backing off walks past both, not just the first.
  const QString stacked = QString(QStringLiteral("e")) + QChar(0x0301) + QChar(0x0308);
  CHECK(memory::safeTruncate(stacked, 2).isEmpty());
  CHECK(memory::safeTruncate(stacked, 3) == stacked);
  // A mark on a middle character: everything from the mark onward goes.
  const QString middle = QString(QStringLiteral("ab")) + QChar(0x0301);
  CHECK(memory::safeTruncate(middle, 2) == QStringLiteral("a"));
  CHECK(memory::safeTruncate(middle, 3) == middle);
}

void testTruncateNonPositiveMaxIsEmpty()
{
  CHECK(memory::safeTruncate(QStringLiteral("abc"), 0).isEmpty());
  CHECK(memory::safeTruncate(QStringLiteral("abc"), -1).isEmpty());
}

// ---- the byte contract ---------------------------------------------------------

void testPersistRoundTripAllKinds()
{
  QVector<memory::Item> items;
  items << item("profile", QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD"), 1700000000)
        << item("note", QStringLiteral("event text"), 1700000001);

  const QByteArray bytes = memory::persistToJson(items);
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);
  CHECK(doc.isObject());
  CHECK(doc.object().value(QStringLiteral("version")).toInt() == 1);

  const QVector<memory::Item> loaded = memory::loadFromJson(bytes);
  CHECK(loaded.size() == 2);
  CHECK(loaded.at(0).kind == QStringLiteral("profile"));
  CHECK(loaded.at(0).text == items.at(0).text);
  CHECK(loaded.at(0).created == 1700000000);
  CHECK(loaded.at(1).kind == QStringLiteral("note"));
  CHECK(sameItems(items, loaded));
}

void testPersistEmptyLedgerIsValidDocument()
{
  const QByteArray bytes = memory::persistToJson({});
  CHECK(QJsonDocument::fromJson(bytes).isObject());
  CHECK(memory::loadFromJson(bytes).isEmpty());
}

void testLoadFailSoftOnGarbage()
{
  CHECK(memory::loadFromJson(QByteArray()).isEmpty());
  CHECK(memory::loadFromJson(QByteArray("not json at all")).isEmpty());
  CHECK(memory::loadFromJson(QByteArray("[]")).isEmpty());
  CHECK(memory::loadFromJson(QByteArray("42")).isEmpty());
  CHECK(memory::loadFromJson(QByteArray("{\"items\":\"not an array\"}")).isEmpty());
  CHECK(memory::loadFromJson(QByteArray("{\"version\":1}")).isEmpty());
}

void testLoadSkipsBrokenEntries()
{
  QJsonArray entries;
  QJsonObject noText;
  noText.insert(QStringLiteral("kind"), QStringLiteral("note"));
  entries.append(noText);
  entries.append(42);
  QJsonObject unknownKind;
  unknownKind.insert(QStringLiteral("kind"), QStringLiteral("secret"));
  unknownKind.insert(QStringLiteral("text"), QStringLiteral("x"));
  entries.append(unknownKind);
  QJsonObject good;
  good.insert(QStringLiteral("kind"), QStringLiteral("note"));
  good.insert(QStringLiteral("text"), QStringLiteral("kept"));
  good.insert(QStringLiteral("created"), 5.0);
  entries.append(good);
  QJsonObject textNotString;
  textNotString.insert(QStringLiteral("kind"), QStringLiteral("note"));
  textNotString.insert(QStringLiteral("text"), 7);
  entries.append(textNotString);

  QJsonObject root;
  root.insert(QStringLiteral("version"), 1);
  root.insert(QStringLiteral("items"), entries);

  const QVector<memory::Item> loaded = memory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 1);
  CHECK(loaded.at(0).kind == QStringLiteral("note"));
  CHECK(loaded.at(0).text == QStringLiteral("kept"));
  CHECK(loaded.at(0).created == 5);
}

void testLoadToleratesMissingCreated()
{
  QJsonObject entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("profile"));
  entry.insert(QStringLiteral("text"), QStringLiteral("who they are"));
  QJsonArray entries;
  entries.append(entry);
  QJsonObject root;
  root.insert(QStringLiteral("items"), entries);

  const QVector<memory::Item> loaded = memory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 1);
  CHECK(loaded.at(0).created == 0); // timestamp is display-only, entry survives
  CHECK(loaded.at(0).kind == QStringLiteral("profile"));
}

void testLoadIgnoresForeignVersion()
{
  QJsonObject entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("note"));
  entry.insert(QStringLiteral("text"), QStringLiteral("kept"));
  QJsonArray entries;
  entries.append(entry);
  QJsonObject root;
  root.insert(QStringLiteral("version"), 99);
  root.insert(QStringLiteral("items"), entries);

  const QVector<memory::Item> loaded = memory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 1);
  CHECK(loaded.at(0).text == QStringLiteral("kept"));
}

// ---- 2. memory maintenance ------------------------------------------------------

void testDedupeKeepsFirstTimestamp()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("a"), 1)
        << item("note", QStringLiteral("a"), 2)
        << item("note", QStringLiteral("a"), 3)
        << item("note", QStringLiteral("b"), 4);
  const QVector<memory::Item> deduped = memory::dedupe(items);
  CHECK(deduped.size() == 2);
  CHECK(deduped.at(0).text == QStringLiteral("a"));
  CHECK(deduped.at(0).created == 1); // the day first learned wins
  CHECK(deduped.at(1).text == QStringLiteral("b"));
}

void testDedupeKeepsSameTextAcrossKinds()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("likes cats"), 1)
        << item("profile", QStringLiteral("likes cats"), 2);
  CHECK(memory::dedupe(items).size() == 2); // different kinds are different memories
}

void testCeilingDropsOldestNotes()
{
  QVector<memory::Item> items;
  for (int i = 0; i < memory::kMaxNoteItems + 2; ++i)
  {
    items << item("note", QStringLiteral("n%1").arg(i), i);
  }
  const QVector<memory::Item> kept = memory::enforceCeiling(items);
  CHECK(kept.size() == memory::kMaxNoteItems);
  CHECK(kept.first().text == QStringLiteral("n2")); // 0..1 dropped from the front
  CHECK(kept.last().text == QStringLiteral("n%1").arg(memory::kMaxNoteItems + 1));
}

void testCeilingProfileSurvivesNoteBurst()
{
  // A burst of notes can never crowd the profile out: separate ceilings.
  QVector<memory::Item> items;
  items << item("profile", QStringLiteral("p0"), 0);
  for (int i = 0; i < memory::kMaxNoteItems + 30; ++i)
  {
    items << item("note", QStringLiteral("n%1").arg(i), i + 1);
  }
  const QVector<memory::Item> kept = memory::enforceCeiling(items);
  CHECK(countKind(kept, "profile") == 1);
  CHECK(countKind(kept, "note") == memory::kMaxNoteItems);
  CHECK(kept.first().kind == QStringLiteral("profile")); // still there, still first
}

void testCeilingProfileHasItsOwnCount()
{
  QVector<memory::Item> items;
  for (int i = 0; i < memory::kMaxProfileItems + 5; ++i)
  {
    items << item("profile", QStringLiteral("p%1").arg(i), i);
  }
  const QVector<memory::Item> kept = memory::enforceCeiling(items);
  CHECK(countKind(kept, "profile") == memory::kMaxProfileItems);
  CHECK(kept.first().text == QStringLiteral("p5")); // oldest five dropped
}

void testMaintainClampsAndSingleLines()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("line one\nline two\ttabbed"), 1);
  QVector<memory::Item> kept = memory::maintain(items);
  CHECK(kept.size() == 1);
  CHECK(kept.at(0).text == QStringLiteral("line one line two tabbed"));

  QString longText(300, QChar(QLatin1Char('x')));
  kept = memory::maintain(QVector<memory::Item>{item("note", longText, 1)});
  CHECK(kept.at(0).text.size() == memory::kMaxItemChars);
}

void testMaintainDropsBlankEntries()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("   "), 1) << item("note", QStringLiteral("kept"), 2);
  const QVector<memory::Item> kept = memory::maintain(items);
  CHECK(kept.size() == 1);
  CHECK(kept.at(0).text == QStringLiteral("kept"));
}

void testMaintainFullPipeline()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("dup"), 1)
        << item("note", QStringLiteral("dup "), 2)        // same after normalize
        << item("note", QString(400, QChar(QLatin1Char('y'))), 3)
        << item("profile", QStringLiteral("p"), 4);
  const QVector<memory::Item> kept = memory::maintain(items);
  CHECK(kept.size() == 3);
  CHECK(countKind(kept, "note") == 2);
  CHECK(countKind(kept, "profile") == 1);
  CHECK(kept.at(0).created == 1); // dedupe kept the first
  CHECK(kept.at(1).text.size() == memory::kMaxItemChars);
}

// ---- consolidation + expiry (the maintenance sweep) ----------------------------

// Re-remembered sightings accumulate on the FIRST entry: the counter that
// feeds consolidation.
void testDedupeAccumulatesHits()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("a"), 1) << item("note", QStringLiteral("a"), 2)
        << item("profile", QStringLiteral("a"), 3) << item("profile", QStringLiteral("a"), 4);
  const QVector<memory::Item> deduped = memory::dedupe(items);
  CHECK(deduped.size() == 2);
  CHECK(deduped.at(0).hits == 2);
  CHECK(deduped.at(1).hits == 2);
}

void testLoadDefaultsHitsToOne()
{
  // Files written before the counter existed have no hits member; a present
  // but nonsensical one also reads as the first sighting, never as zero.
  QJsonObject noHits;
  noHits.insert(QStringLiteral("kind"), QStringLiteral("note"));
  noHits.insert(QStringLiteral("text"), QStringLiteral("old file"));
  QJsonObject zeroHits;
  zeroHits.insert(QStringLiteral("kind"), QStringLiteral("note"));
  zeroHits.insert(QStringLiteral("text"), QStringLiteral("weird file"));
  zeroHits.insert(QStringLiteral("hits"), 0);
  QJsonArray entries;
  entries.append(noHits);
  entries.append(zeroHits);
  QJsonObject root;
  root.insert(QStringLiteral("items"), entries);

  const QVector<memory::Item> loaded = memory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 2);
  CHECK(loaded.at(0).hits == 1);
  CHECK(loaded.at(1).hits == 1);
}

void testPersistRoundTripsHits()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("emphasized"), 10);
  items[0].hits = 7;
  const QVector<memory::Item> loaded = memory::loadFromJson(memory::persistToJson(items));
  CHECK(sameItems(items, loaded));
  CHECK(loaded.at(0).hits == 7);
}

// The threshold itself is part of the promotion contract; pin it.
void testConsolidationThresholdIsPinned()
{
  CHECK(memory::kConsolidateHits == 3);
}

void testConsolidationReachThreshold()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("spoken twice"), 1);
  items[0].hits = 2;
  CHECK(memory::consolidationCandidates(items, memory::kConsolidateHits).isEmpty());

  items[0].hits = 3;
  const QVector<memory::Item> candidates = memory::consolidationCandidates(items, memory::kConsolidateHits);
  CHECK(candidates.size() == 1);
  CHECK(candidates.at(0).text == QStringLiteral("spoken twice"));
  CHECK(candidates.at(0).hits == 3);
}

void testConsolidationSkipsAlreadyPromoted()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("said a lot"), 1)
        << item("profile", QStringLiteral("said a lot"), 2);
  items[0].hits = 9;
  CHECK(memory::consolidationCandidates(items, memory::kConsolidateHits).isEmpty());
}

void testConsolidationOnlyNotes()
{
  // A profile entry is never a candidate, however often it repeats -- the
  // counter only promotes events INTO the profile, not profiles into more.
  QVector<memory::Item> items;
  items << item("profile", QStringLiteral("who they are"), 1);
  items[0].hits = 12;
  CHECK(memory::consolidationCandidates(items, memory::kConsolidateHits).isEmpty());
}

// The expiry boundary: exactly maxAgeDays survives, one second past it goes;
// profiles of any age and entries of unknown age always survive.
void testExpireOldNotesBoundary()
{
  const qint64 now = 100LL * 24 * 60 * 60;
  const qint64 day = 24 * 60 * 60;
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("edge"), now - memory::kNoteMaxAgeDays * day)
        << item("note", QStringLiteral("gone"), now - memory::kNoteMaxAgeDays * day - 1)
        << item("note", QStringLiteral("fresh"), now - day);

  const QVector<memory::Item> swept =
      memory::expireOldNotes(items, now, memory::kNoteMaxAgeDays);
  CHECK(swept.size() == 2);
  CHECK(swept.at(0).text == QStringLiteral("edge"));
  CHECK(swept.at(1).text == QStringLiteral("fresh"));
}

void testExpireKeepsProfilesAndUnknownAge()
{
  const qint64 now = 1000LL * 24 * 60 * 60;
  QVector<memory::Item> items;
  items << item("profile", QStringLiteral("ancient profile"), 0)
        << item("note", QStringLiteral("unknown age"), 0)
        << item("profile", QStringLiteral("old profile"), 10);
  const QVector<memory::Item> swept =
      memory::expireOldNotes(items, now, memory::kNoteMaxAgeDays);
  CHECK(swept.size() == 3); // profiles never expire; unknown age never deletes
}

// ---- 1/5. injection -------------------------------------------------------------

void testInjectionEmptyLedgerIsEmpty()
{
  CHECK(memory::injectionText({}, memory::kMaxInjectedNotes, 1000).isEmpty());
}

void testInjectionProfileBlockFirst()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("n"), 1) << item("profile", QStringLiteral("p"), 2);
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes, 1000);
  // \u3010\u5173\u4e8e\u7528\u6237\u7684\u6863\u6848\u3011 = 【关于用户的档案】
  const QString profileHeader = QString::fromUtf8("\xE3\x80\x90\xE5\x85\xB3\xE4\xBA\x8E\xE7\x94\xA8\xE6\x88\xB7\xE7\x9A\x84\xE6\xA1\xA3\xE6\xA1\x88\xE3\x80\x91");
  // \u3010\u4f60\u4eec\u4e4b\u95f4\u7684\u8bb0\u5f55\u3011 = 【你们之间的记录】
  const QString noteHeader = QString::fromUtf8("\xE3\x80\x90\xE4\xBD\xA0\xE4\xBB\xAC\xE4\xB9\x8B\xE9\x97\xB4\xE7\x9A\x84\xE8\xAE\xB0\xE5\xBD\x95\xE3\x80\x91");
  CHECK(text.startsWith(profileHeader));
  CHECK(text.contains(noteHeader));
  CHECK(text.contains(QStringLiteral("- p")));
  CHECK(text.contains(QStringLiteral("- n")));
  CHECK(text.indexOf(profileHeader) < text.indexOf(noteHeader));
}

void testInjectionNoteWindowKeepsNewest()
{
  QVector<memory::Item> items;
  for (int i = 1; i <= 22; ++i)
  {
    items << item("note", QStringLiteral("e%1").arg(i), i);
  }
  // now sits at the newest entry: with equal hits the decay is monotone in
  // age, so the rule-based recall degenerates to exactly the newest-20 window.
  const QString text = memory::injectionText(items, 20, 22);
  CHECK(text.contains(QStringLiteral("- e3\n")));   // first of the newest 20
  CHECK(text.contains(QStringLiteral("- e22")));    // newest always rides
  CHECK(!text.contains(QStringLiteral("- e2\n")));  // oldest two dropped
  CHECK(!text.contains(QStringLiteral("- e1\n")));
}

void testInjectionReadsInLedgerOrder()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("e1"), 1)
        << item("note", QStringLiteral("e2"), 2)
        << item("note", QStringLiteral("e3"), 3);
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes, 1000);
  CHECK(text.indexOf(QStringLiteral("e1")) < text.indexOf(QStringLiteral("e2")));
  CHECK(text.indexOf(QStringLiteral("e2")) < text.indexOf(QStringLiteral("e3")));
}

// ---- 6. the rule-based recall ---------------------------------------------------

// Equal hits: the decay is monotone in age, so the recall degenerates to the
// newest-N window -- the old behaviour is a special case of the new one.
void testRankPrefersNewWhenEqualHits()
{
  QVector<memory::Item> notes;
  for (int i = 1; i <= 22; ++i)
  {
    notes << item("note", QStringLiteral("e%1").arg(i), i);
  }
  const QVector<memory::Item> chosen = memory::rankNotes(notes, 22, memory::kNoteMaxAgeDays, 20);
  CHECK(chosen.size() == 20);
  CHECK(chosen.constFirst().text == QStringLiteral("e3"));
  CHECK(chosen.last().text == QStringLiteral("e22"));
  // Presented in ledger order: a history reads oldest first.
  for (int i = 1; i < chosen.size(); ++i)
  {
    CHECK(chosen.at(i - 1).created < chosen.at(i).created);
  }
}

// Consolidation beats freshness: an old note emphasized five times outranks a
// brand-new one mentioned once.
void testRankResurrectsEmphasizedOldNotes()
{
  QVector<memory::Item> notes;
  notes << item("note", QStringLiteral("A"), 0);   // unknown age decays as fresh
  notes[0].hits = 5;
  notes << item("note", QStringLiteral("B"), 1000)
        << item("note", QStringLiteral("C"), 1001);
  const QVector<memory::Item> chosen = memory::rankNotes(notes, 1001, memory::kNoteMaxAgeDays, 2);
  CHECK(chosen.size() == 2);
  CHECK(chosen.at(0).text == QStringLiteral("A"));
  CHECK(chosen.at(1).text == QStringLiteral("C"));  // ties break toward the newer
}

// Past the decay horizon a once-emphasized note still loses to fresh ones,
// and the survivors come back oldest-first.
void testRankDecayZeroForAncient()
{
  const qint64 now = 100LL * 24 * 60 * 60;
  const qint64 day = 24 * 60 * 60;
  QVector<memory::Item> notes;
  notes << item("note", QStringLiteral("ancient"), now - 40 * day);
  notes[0].hits = 9;
  notes << item("note", QStringLiteral("fresh"), now);
  const QVector<memory::Item> chosen = memory::rankNotes(notes, now, memory::kNoteMaxAgeDays, 1);
  CHECK(chosen.size() == 1);
  CHECK(chosen.at(0).text == QStringLiteral("fresh"));
}

void testRankRespectsTopK()
{
  QVector<memory::Item> notes;
  notes << item("note", QStringLiteral("a"), 1)
        << item("note", QStringLiteral("b"), 2)
        << item("note", QStringLiteral("c"), 3);
  CHECK(memory::rankNotes(notes, 100, memory::kNoteMaxAgeDays, 2).size() == 2);
  // topK <= 0 means "no cap" is NOT a reading anyone needs: zero asks for
  // nothing and gets nothing.
  CHECK(memory::rankNotes(notes, 100, memory::kNoteMaxAgeDays, 0).isEmpty());
}

// The character budget keeps the highest-scored prefix: a tight ceiling drops
// the LOW-scored note even when it is the newer one, and a spent budget (0)
// keeps nothing.
void testRankCapKeepsHighestScore()
{
  QVector<memory::Item> notes;
  notes << item("note", QStringLiteral("old but emphasized"), 1);
  notes[0].hits = 5;
  notes << item("note", QStringLiteral("a very long fresh aside line"), 2);
  const int emphasizedChars = QStringLiteral("old but emphasized").size();
  const QVector<memory::Item> chosen =
      memory::rankNotes(notes, 2, memory::kNoteMaxAgeDays, 20, emphasizedChars);
  CHECK(chosen.size() == 1);
  CHECK(chosen.at(0).text == QStringLiteral("old but emphasized"));
  CHECK(memory::rankNotes(notes, 2, memory::kNoteMaxAgeDays, 20, 0).isEmpty());
}

// The injection uses the ranking: an emphasized old note rides while a fresh
// low-value one stays home, and the profile block is untouched by any of it.
void testInjectionUsesRanking()
{
  QVector<memory::Item> items;
  items << item("profile", QStringLiteral("likes cats"), 1);
  items << item("note", QStringLiteral("old but emphasized"), 2);
  items[1].hits = 9;
  items << item("note", QStringLiteral("fresh aside"), 3)
        << item("note", QStringLiteral("another fresh aside"), 4);
  const QString text = memory::injectionText(items, 2, 1000);
  CHECK(text.contains(QStringLiteral("old but emphasized")));
  CHECK(text.contains(QStringLiteral("likes cats")));      // profile rides regardless
  CHECK(text.contains(QStringLiteral("- another fresh aside")));  // fresh enough to rank in
  CHECK(!text.contains(QStringLiteral("- fresh aside")));  // lowest score: ranked out
}

// The injection's character ceiling: the profile block travels whole and the
// notes get only what kInjectionMaxChars has left -- nothing, when the
// profile spent it all.
void testInjectionBudgetSkipsNotesWhenProfilesFillIt()
{
  QVector<memory::Item> items;
  QString longProfile(memory::kInjectionMaxChars, QChar(QLatin1Char('p')));
  items << item("profile", longProfile, 1) << item("note", QStringLiteral("e"), 2);
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes, 1000);
  CHECK(text.contains(longProfile));
  CHECK(!text.contains(QStringLiteral("- e")));
}

// A tight ceiling drops the LOW-scored notes: the emphasized one rides, the
// long fresh aside stays home even though both fit a bigger ceiling.
void testInjectionBudgetDropsLowScoreNote()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("old but emphasized"), 1);
  items[0].hits = 5;
  QString longAside(1990, QChar(QLatin1Char('x')));
  items << item("note", longAside, 2);
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes, 2);
  CHECK(text.contains(QStringLiteral("old but emphasized")));
  CHECK(!text.contains(longAside));
}

// ---- LLM auto-extraction: parseExtractionReply ----------------------------------

// A bare JSON payload parses into ledger entries; created stays 0 (the caller
// stamps the clock when it merges).
void testExtractionHappyPath()
{
  const QString reply = QStringLiteral(
      "{\"memories\":[{\"kind\":\"profile\",\"text\":\"likes cats\"},"
      "{\"kind\":\"note\",\"text\":\"meeting wednesday\"}]}");
  const QVector<memory::Item> out = memory::parseExtractionReply(reply);
  CHECK(out.size() == 2);
  CHECK(out.at(0).kind == QStringLiteral("profile"));
  CHECK(out.at(0).text == QStringLiteral("likes cats"));
  CHECK(out.at(1).kind == QStringLiteral("note"));
  CHECK(out.at(0).created == 0);
}

// Models wrap JSON in fences or chat prose: everything between the first '{'
// and the last '}' is the payload.
void testExtractionToleratesFenceAndProse()
{
  const QString fenced = QStringLiteral(
      "Sure, here is the JSON:\n```json\n{\"memories\":[{\"kind\":\"note\",\"text\":\"x\"}]}\n```\nhope it helps");
  const QVector<memory::Item> out = memory::parseExtractionReply(fenced);
  CHECK(out.size() == 1);
  CHECK(out.at(0).text == QStringLiteral("x"));
}

// Anything that does not parse yields an empty run -- fail-closed, the
// extraction silently skips instead of inventing memories.
void testExtractionFailsClosed()
{
  CHECK(memory::parseExtractionReply(QString()).isEmpty());
  CHECK(memory::parseExtractionReply(QStringLiteral("no braces here")).isEmpty());
  CHECK(memory::parseExtractionReply(QStringLiteral("{not json}")).isEmpty());
  CHECK(memory::parseExtractionReply(QStringLiteral("{\"other\":1}")).isEmpty());
  CHECK(memory::parseExtractionReply(QStringLiteral("{\"memories\":\"not an array\"}")).isEmpty());
}

// Per-entry fail-soft: foreign kinds, non-string texts and blank texts are
// skipped; the valid rest still lands.
void testExtractionSkipsBrokenEntries()
{
  const QString reply = QStringLiteral(
      "{\"memories\":["
      "{\"text\":\"no kind\"},"
      "\"just a string\","
      "{\"kind\":\"secret\",\"text\":\"unknown kind\"},"
      "{\"kind\":\"note\",\"text\":\"kept\"},"
      "{\"kind\":\"note\",\"text\":42},"
      "{\"kind\":\"profile\",\"text\":\"   \"}"
      "]}");
  const QVector<memory::Item> out = memory::parseExtractionReply(reply);
  CHECK(out.size() == 1);
  CHECK(out.at(0).text == QStringLiteral("kept"));
}

// The run cap is enforced here too, not just in the instruction.
void testExtractionCapsAtFive()
{
  QString reply = QStringLiteral("{\"memories\":[");
  for (int i = 0; i < 7; ++i)
  {
    if (i > 0)
      reply += QStringLiteral(",");
    reply += QStringLiteral("{\"kind\":\"note\",\"text\":\"e%1\"}").arg(i);
  }
  reply += QStringLiteral("]}");
  const QVector<memory::Item> out = memory::parseExtractionReply(reply);
  CHECK(out.size() == memory::kMaxExtractedPerRun);
  CHECK(memory::kMaxExtractedPerRun == 5);
}

// Texts are single-lined and clamped on parse, so the merge sees storage shape.
void testExtractionClampsText()
{
  QString longText(300, QChar(QLatin1Char('w')));
  const QString reply = QStringLiteral(
      "{\"memories\":[{\"kind\":\"note\",\"text\":\"line one\\nline two\"},"
      "{\"kind\":\"note\",\"text\":\"") + longText + QStringLiteral("\"}]}");
  const QVector<memory::Item> out = memory::parseExtractionReply(reply);
  CHECK(out.size() == 2);
  CHECK(out.at(0).text == QStringLiteral("line one line two"));
  CHECK(out.at(1).text.size() == memory::kMaxItemChars);
}

// ---- refinement guards + the follow-up flag -------------------------------------

// A rewrite that really compacts is accepted: same profile, a shortened note.
void testRefineAcceptsARealCompaction()
{
  QVector<memory::Item> current;
  current << item("profile", QStringLiteral("likes cats and dogs"), 1)
          << item("note", QStringLiteral("a somewhat long event line"), 2);
  QVector<memory::Item> refined;
  refined << item("profile", QStringLiteral("likes cats and dogs"), 1)
          << item("note", QStringLiteral("short event"), 2);
  CHECK(memory::refineVerdict(current, refined) == memory::RefineVerdict::Accept);
}

// More entries than before is never a compaction, however short they are.
void testRefineRejectsMoreEntries()
{
  QVector<memory::Item> current;
  current << item("note", QStringLiteral("a"), 1) << item("note", QStringLiteral("b"), 2);
  QVector<memory::Item> refined;
  refined << item("note", QStringLiteral("a"), 1)
          << item("note", QStringLiteral("b"), 2)
          << item("note", QStringLiteral("c"), 3);
  CHECK(memory::refineVerdict(current, refined) == memory::RefineVerdict::RejectMoreEntries);
}

// Equal or larger total text is not a compaction: the rule is STRICTLY fewer.
void testRefineRejectsNotShorter()
{
  QVector<memory::Item> current;
  current << item("note", QStringLiteral("abcdef"), 1);
  QVector<memory::Item> same;
  same << item("note", QStringLiteral("abcdef"), 2);
  CHECK(memory::refineVerdict(current, same) == memory::RefineVerdict::RejectNotShorter);
  QVector<memory::Item> longer;
  longer << item("note", QStringLiteral("abcdefgh"), 2);
  CHECK(memory::refineVerdict(current, longer) == memory::RefineVerdict::RejectNotShorter);
}

// Emptying the profile loses who the user is: rejected even when shorter.
void testRefineRejectsLostProfile()
{
  QVector<memory::Item> current;
  current << item("profile", QStringLiteral("who they are"), 1)
          << item("note", QStringLiteral("an event"), 2);
  QVector<memory::Item> refined;
  refined << item("note", QStringLiteral("kept"), 2);
  CHECK(memory::refineVerdict(current, refined) == memory::RefineVerdict::RejectLosesProfile);
}

// Merging two profile entries into one is FINE: the profile survives and the
// text is shorter. An empty rewrite on a non-empty current lands on the same
// rejection -- a wiped ledger loses the profile.
void testRefineAllowsProfileMerge()
{
  QVector<memory::Item> current;
  current << item("profile", QStringLiteral("likes cats"), 1)
          << item("profile", QStringLiteral("likes dogs"), 2)
          << item("note", QStringLiteral("e"), 3);
  QVector<memory::Item> refined;
  refined << item("profile", QStringLiteral("likes cats and dogs"), 4)
          << item("note", QStringLiteral("e"), 3);
  CHECK(memory::refineVerdict(current, refined) == memory::RefineVerdict::Accept);
  CHECK(memory::refineVerdict(current, {}) == memory::RefineVerdict::RejectLosesProfile);
}

// An ALL-notes ledger has no profile for the guard above to protect: the
// empty rewrite is rejected on its own, or a lazy {"memories":[]} would
// legally wipe every note.
void testRefineRejectsEmptyWipeOfAllNotes()
{
  QVector<memory::Item> current;
  current << item("note", QStringLiteral("first"), 1) << item("note", QStringLiteral("second"), 2);
  CHECK(memory::refineVerdict(current, {}) == memory::RefineVerdict::RejectEmpty);
}

// The extractor may flag a note worth following up; missing or non-bool
// reads as not-pending.
void testExtractionParsesFollowUp()
{
  const QString reply = QStringLiteral(
      "{\"memories\":[{\"kind\":\"note\",\"text\":\"meeting\",\"followup\":true},"
      "{\"kind\":\"note\",\"text\":\"plain\"},"      "{\"kind\":\"note\",\"text\":\"weird\",\"followup\":\"yes\"}]}");
  const QVector<memory::Item> out = memory::parseExtractionReply(reply);
  CHECK(out.size() == 3);
  CHECK(out.at(0).followup == true);
  CHECK(out.at(1).followup == false);
  CHECK(out.at(2).followup == false);
}

// The flag survives the round trip; files from before follow-ups existed
// read as not-pending.
void testPersistenceRoundTripsFollowUp()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("pending"), 1) << item("note", QStringLiteral("done"), 2);
  items[0].followup = true;
  const QVector<memory::Item> loaded = memory::loadFromJson(memory::persistToJson(items));
  CHECK(loaded.at(0).followup == true);
  CHECK(loaded.at(1).followup == false);
}

} // namespace

int tst_memory()
{
  const int before = tst::failCount();

  testTruncateKeepsShortTextVerbatim();
  testTruncateAsciiCutPoint();
  testTruncateCjkBoundary();
  testTruncateSurrogatePairStaysWhole();
  testTruncateBacksOffCombiningMarks();
  testTruncateNonPositiveMaxIsEmpty();

  testPersistRoundTripAllKinds();
  testPersistEmptyLedgerIsValidDocument();
  testLoadFailSoftOnGarbage();
  testLoadSkipsBrokenEntries();
  testLoadToleratesMissingCreated();
  testLoadIgnoresForeignVersion();

  testDedupeKeepsFirstTimestamp();
  testDedupeKeepsSameTextAcrossKinds();
  testCeilingDropsOldestNotes();
  testCeilingProfileSurvivesNoteBurst();
  testCeilingProfileHasItsOwnCount();
  testMaintainClampsAndSingleLines();
  testMaintainDropsBlankEntries();
  testMaintainFullPipeline();

  testDedupeAccumulatesHits();
  testLoadDefaultsHitsToOne();
  testPersistRoundTripsHits();
  testConsolidationThresholdIsPinned();
  testConsolidationReachThreshold();
  testConsolidationSkipsAlreadyPromoted();
  testConsolidationOnlyNotes();
  testExpireOldNotesBoundary();
  testExpireKeepsProfilesAndUnknownAge();

  testInjectionEmptyLedgerIsEmpty();
  testInjectionProfileBlockFirst();
  testInjectionNoteWindowKeepsNewest();
  testInjectionReadsInLedgerOrder();
  testRankPrefersNewWhenEqualHits();
  testRankResurrectsEmphasizedOldNotes();
  testRankDecayZeroForAncient();
  testRankRespectsTopK();
  testRankCapKeepsHighestScore();
  testInjectionUsesRanking();
  testInjectionBudgetSkipsNotesWhenProfilesFillIt();
  testInjectionBudgetDropsLowScoreNote();
  testExtractionHappyPath();
  testExtractionToleratesFenceAndProse();
  testExtractionFailsClosed();
  testExtractionSkipsBrokenEntries();
  testExtractionCapsAtFive();
  testExtractionClampsText();
  testRefineAcceptsARealCompaction();
  testRefineRejectsMoreEntries();
  testRefineRejectsNotShorter();
  testRefineRejectsLostProfile();
  testRefineAllowsProfileMerge();
  testRefineRejectsEmptyWipeOfAllNotes();
  testExtractionParsesFollowUp();
  testPersistenceRoundTripsFollowUp();

  return tst::failCount() - before;
}
