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

// QVector<Item> has no operator==; compare field by field.
bool sameItems(const QVector<memory::Item> &a, const QVector<memory::Item> &b)
{
  if (a.size() != b.size())
    return false;
  for (int i = 0; i < a.size(); ++i)
  {
    if (a.at(i).kind != b.at(i).kind || a.at(i).text != b.at(i).text || a.at(i).created != b.at(i).created)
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

// ---- 1/5. injection -------------------------------------------------------------

void testInjectionEmptyLedgerIsEmpty()
{
  CHECK(memory::injectionText({}, memory::kMaxInjectedNotes).isEmpty());
}

void testInjectionProfileBlockFirst()
{
  QVector<memory::Item> items;
  items << item("note", QStringLiteral("n"), 1) << item("profile", QStringLiteral("p"), 2);
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes);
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
  const QString text = memory::injectionText(items, 20);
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
  const QString text = memory::injectionText(items, memory::kMaxInjectedNotes);
  CHECK(text.indexOf(QStringLiteral("e1")) < text.indexOf(QStringLiteral("e2")));
  CHECK(text.indexOf(QStringLiteral("e2")) < text.indexOf(QStringLiteral("e3")));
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

  testInjectionEmptyLedgerIsEmpty();
  testInjectionProfileBlockFirst();
  testInjectionNoteWindowKeepsNewest();
  testInjectionReadsInLedgerOrder();

  return tst::failCount() - before;
}
