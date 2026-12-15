// Chat payload helpers: reply parsing and context-window trimming.
//
// Covers src/behaviour/ChatParse.h and src/behaviour/ChatHistory.h - the two
// pure-logic headers behind the chat page.  Both depend on Qt6::Core only, so
// this suite links nothing else: no widget, no network session, and no file I/O
// (design doc 12.3 - asset and configuration I/O is not testable here).
//
// Everything is fed synthetic JSON bytes.  No request is made and no endpoint is
// contacted: the parse layer is a pure function of (status, body).
//
// Non-ASCII literals are written as \u escapes so this file stays ASCII and the
// suite does not depend on the source-character-set flag.

#include "TestHarness.h"

#include "behaviour/ActionTool.h"
#include "behaviour/ChatHistory.h"
#include "behaviour/ChatParse.h"
#include "behaviour/SseParser.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

namespace
{

// One CJK character (U+4F60), reused by the token and body cases.  Written as a UTF-8
// escape on purpose: MSVC only makes char16_t a keyword under /Zc:char16_t, which is
// default-on from C++20 only, so u'' literals (and QString::fromUtf16) do not compile
// in this project's C++17 build.  Hex escapes keep the file ASCII either way.
const QString kHan = QString::fromUtf8("\xE4\xBD\xA0");

// QVector<Msg> has no operator== (Msg is a plain struct and stays one), so the
// "unchanged input" cases compare their turns by hand.
bool sameTurns(const QVector<chathistory::Msg> &a, const QVector<chathistory::Msg> &b)
{
  if (a.size() != b.size())
    return false;
  for (int i = 0; i < a.size(); ++i)
  {
    if (a.at(i).role != b.at(i).role || a.at(i).text != b.at(i).text)
      return false;
  }
  return true;
}

// The reply shape a healthy OpenAI-compatible endpoint returns.
QByteArray okBody(const QString &content)
{
  QJsonObject message;
  message.insert(QStringLiteral("role"), QStringLiteral("assistant"));
  message.insert(QStringLiteral("content"), content);

  QJsonObject choice;
  choice.insert(QStringLiteral("index"), 0);
  choice.insert(QStringLiteral("message"), message);

  QJsonArray choices;
  choices.append(choice);

  QJsonObject root;
  root.insert(QStringLiteral("id"), QStringLiteral("chatcmpl-test"));
  root.insert(QStringLiteral("choices"), choices);

  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// The error shape the endpoint returns for a bad request.
QByteArray errorBody(const QString &message)
{
  QJsonObject err;
  err.insert(QStringLiteral("message"), message);
  err.insert(QStringLiteral("type"), QStringLiteral("invalid_request_error"));

  QJsonObject root;
  root.insert(QStringLiteral("error"), err);

  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

chathistory::Msg turn(const QString &role, const QString &text)
{
  chathistory::Msg m;
  m.role = role;
  m.text = text;
  return m;
}

// A reply with text in it is handed back verbatim.
void testParseHappyPath()
{
  const QString reply = QStringLiteral("hello there");
  const chatparse::ParseResult r = chatparse::parseCompletion(200, okBody(reply));

  CHECK(r.ok);
  CHECK(r.error.isEmpty());
  CHECK(r.content == reply);
  CHECK(!r.content.isEmpty());
}

// A 200 with no usable choices array is the "nothing to show" case.
void testParseNoChoices()
{
  const chatparse::ParseResult emptyArray =
      chatparse::parseCompletion(200, QByteArray(R"({"choices":[]})"));
  CHECK(!emptyArray.ok);
  CHECK(emptyArray.content.isEmpty());
  CHECK(!emptyArray.error.isEmpty());

  const chatparse::ParseResult missing =
      chatparse::parseCompletion(200, QByteArray(R"({"id":"x"})"));
  CHECK(!missing.ok);
  CHECK(missing.content.isEmpty());
  CHECK(!missing.error.isEmpty());

  // choices present, but message is not an object
  const chatparse::ParseResult notObject =
      chatparse::parseCompletion(200, QByteArray(R"({"choices":[{"message":"nope"}]})"));
  CHECK(!notObject.ok);
  CHECK(notObject.content.isEmpty());
}

// content missing, wrong type, or whitespace-only all mean "nothing to show".
void testParseEmptyContent()
{
  const chatparse::ParseResult absent = chatparse::parseCompletion(
      200, QByteArray(R"({"choices":[{"message":{"role":"assistant"}}]})"));
  CHECK(!absent.ok);
  CHECK(absent.content.isEmpty());

  const chatparse::ParseResult wrongType =
      chatparse::parseCompletion(200, QByteArray(R"({"choices":[{"message":{"content":7}}]})"));
  CHECK(!wrongType.ok);
  CHECK(wrongType.content.isEmpty());

  const chatparse::ParseResult blank = chatparse::parseCompletion(200, okBody(QStringLiteral("   ")));
  CHECK(!blank.ok);
  CHECK(blank.content.isEmpty());

  const chatparse::ParseResult noMessage =
      chatparse::parseCompletion(200, QByteArray(R"({"choices":[{}]})"));
  CHECK(!noMessage.ok);
  CHECK(noMessage.content.isEmpty());
}

// 2xx with a body that is not JSON at all (a proxy page, an empty 204).
void testParseInvalidJson()
{
  const chatparse::ParseResult garbage =
      chatparse::parseCompletion(200, QByteArray("<html>gateway</html>"));
  CHECK(!garbage.ok);
  CHECK(garbage.content.isEmpty());
  CHECK(!garbage.error.isEmpty());

  const chatparse::ParseResult emptyBody = chatparse::parseCompletion(200, QByteArray());
  CHECK(!emptyBody.ok);
  CHECK(emptyBody.content.isEmpty());

  // A JSON array is valid JSON but not the object we can read.
  const chatparse::ParseResult arrayBody =
      chatparse::parseCompletion(200, QByteArray("[1,2,3]"));
  CHECK(!arrayBody.ok);
  CHECK(arrayBody.content.isEmpty());
}

// Non-2xx: the endpoint's error.message wins over the bare status line.
void testParseHttpError()
{
  const chatparse::ParseResult withMessage =
      chatparse::parseCompletion(401, errorBody(QStringLiteral("Invalid API key")));
  CHECK(!withMessage.ok);
  CHECK(withMessage.content.isEmpty());
  CHECK(withMessage.error == QStringLiteral("Invalid API key"));

  // error present but message empty -> fall back to the status
  const chatparse::ParseResult blankMessage =
      chatparse::parseCompletion(400, QByteArray(R"({"error":{"type":"x"}})"));
  CHECK(!blankMessage.ok);
  CHECK(blankMessage.error.startsWith(QStringLiteral("HTTP")));
  CHECK(blankMessage.error.contains(QStringLiteral("400")));

  // no error body at all
  const chatparse::ParseResult noBody = chatparse::parseCompletion(503, QByteArray());
  CHECK(!noBody.ok);
  CHECK(noBody.error.contains(QStringLiteral("503")));

  // non-JSON error body
  const chatparse::ParseResult htmlError =
      chatparse::parseCompletion(502, QByteArray("<html>bad gateway</html>"));
  CHECK(!htmlError.ok);
  CHECK(htmlError.error.contains(QStringLiteral("502")));

  // a 4xx carrying a normal-looking reply must not be surfaced as content
  const chatparse::ParseResult deceptive = chatparse::parseCompletion(429, okBody(QStringLiteral("x")));
  CHECK(!deceptive.ok);
  CHECK(deceptive.content.isEmpty());
  CHECK(deceptive.error.contains(QStringLiteral("429")));
}

// Boundary statuses: only 200..299 counts as a reply.
void testParseStatusBoundaries()
{
  const chatparse::ParseResult low = chatparse::parseCompletion(199, okBody(QStringLiteral("x")));
  CHECK(!low.ok);

  const chatparse::ParseResult high = chatparse::parseCompletion(300, okBody(QStringLiteral("x")));
  CHECK(!high.ok);

  const chatparse::ParseResult lastGood = chatparse::parseCompletion(299, okBody(QStringLiteral("fine")));
  CHECK(lastGood.ok);
  CHECK(lastGood.content == QStringLiteral("fine"));

  const chatparse::ParseResult firstGood = chatparse::parseCompletion(200, okBody(QStringLiteral("fine")));
  CHECK(firstGood.ok);
  CHECK(firstGood.content == QStringLiteral("fine"));
}

// A model that answers in CJK comes back untouched.
void testParseUnicode()
{
  const QString reply = QString::fromUtf8(
      "\xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x8C\xE6\x88\x91\xE5\x9C\xA8\xE3\x80\x82"); // 你好，我在。
  const chatparse::ParseResult r = chatparse::parseCompletion(200, okBody(reply));
  CHECK(r.ok);
  CHECK(r.content == reply);
  CHECK(r.content.size() == 6);
}

// Latin text amortises at four characters per token.
void testEstimateAscii()
{
  CHECK(chathistory::estimateTokens(QString()) == 0);
  CHECK(chathistory::estimateTokens(QStringLiteral("a")) == 1);
  CHECK(chathistory::estimateTokens(QStringLiteral("ab")) == 1);
  CHECK(chathistory::estimateTokens(QStringLiteral("abc")) == 1);
  CHECK(chathistory::estimateTokens(QStringLiteral("abcd")) == 1);
  CHECK(chathistory::estimateTokens(QStringLiteral("abcde")) == 2);
  CHECK(chathistory::estimateTokens(QStringLiteral("hello world")) == 3); // 11 chars
  CHECK(chathistory::estimateTokens(QString(20, QChar(QLatin1Char('x')))) == 5);
}

// CJK code points cost one token each; kana and Hangul too.
void testEstimateCjk()
{
  CHECK(chathistory::estimateTokens(kHan) == 1);
  CHECK(chathistory::estimateTokens(QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD")) == 2); // 你好
  CHECK(chathistory::estimateTokens(QString::fromUtf8("\xE3\x81\x82")) == 1); // hiragana
  CHECK(chathistory::estimateTokens(QString::fromUtf8("\xED\x95\x9C")) == 1); // hangul
  CHECK(chathistory::estimateTokens(kHan.repeated(8)) == 8);
}

// Mixed runs add the two parts, not the worst case of the whole string.
void testEstimateMixed()
{
  CHECK(chathistory::estimateTokens(kHan + QStringLiteral("abcd")) == 2); // 1 + 1

  const QString spaced = QStringLiteral("hi ") + kHan;
  CHECK(chathistory::estimateTokens(spaced) == 2); // ceil(3/4) + 1

  CHECK(chathistory::estimateTokens(kHan + QStringLiteral("a")) == 2);

  // An astral code point is one code point, not two units.
  const QString astral = QString::fromUtf8("\xF0\x9F\x8C\xB8");
  CHECK(astral.size() == 2);
  CHECK(chathistory::estimateTokens(astral) == 1);
}

// Comfortably inside the budget: nothing is dropped and order is kept.
void testTrimWithinBudget()
{
  QVector<chathistory::Msg> history;
  history << turn(QStringLiteral("user"), QStringLiteral("one"))
          << turn(QStringLiteral("assistant"), QStringLiteral("two"))
          << turn(QStringLiteral("user"), QStringLiteral("three"));

  // 10 overhead + 1 + 1 + 2 tokens
  const int whole = 14;
  const QVector<chathistory::Msg> kept = chathistory::trimToBudget(history, 10, whole);

  CHECK(kept.size() == 3);
  CHECK(kept.at(0).text == QStringLiteral("one"));
  CHECK(kept.at(1).text == QStringLiteral("two"));
  CHECK(kept.at(2).text == QStringLiteral("three"));

  // Exactly at the limit is still inside it.
  CHECK(chathistory::trimToBudget(history, 10, whole + 50).size() == 3);

  // One token over forces a drop.
  CHECK(chathistory::trimToBudget(history, 10, whole - 1).size() == 2);

  const QVector<chathistory::Msg> empty;
  CHECK(chathistory::trimToBudget(empty, 10, 100).isEmpty());
}

// The oldest turns go first.
void testTrimDropsOldest()
{
  const QString filler = QString(40, QChar(QLatin1Char('q'))); // 10 tokens each
  QVector<chathistory::Msg> history;
  for (int i = 0; i < 6; ++i)
  {
    history << turn((i % 2) ? QStringLiteral("assistant") : QStringLiteral("user"), filler);
  }

  const QVector<chathistory::Msg> kept = chathistory::trimToBudget(history, 0, 30);
  CHECK(kept.size() == 3);
  CHECK(kept.last().role == QStringLiteral("assistant"));
  CHECK(kept.last().text == history.last().text);
  CHECK(history.size() == 6); // the input list is not modified

  CHECK(chathistory::trimToBudget(history, 0, 60).size() == 6);
  CHECK(chathistory::trimToBudget(history, 0, 55).size() == 5);
  CHECK(chathistory::trimToBudget(history, 0, 50).size() == 5);
  CHECK(chathistory::trimToBudget(history, 0, 25).size() == 2); // 3 turns = 30 > 25
  CHECK(chathistory::trimToBudget(history, 0, 20).size() == 2);
  CHECK(chathistory::trimToBudget(history, 0, 10).size() == 1);
  CHECK(chathistory::trimToBudget(history, 5, 30).size() == 2); // overhead counts
}

// The newest turn survives even when it alone busts the budget.
void testTrimKeepsLatest()
{
  QVector<chathistory::Msg> history;
  history << turn(QStringLiteral("user"), QStringLiteral("old"))
          << turn(QStringLiteral("assistant"), QString(400, QChar(QLatin1Char('x'))));

  CHECK(chathistory::estimateTokens(history.at(1).text) == 100);

  const QVector<chathistory::Msg> kept = chathistory::trimToBudget(history, 0, 5);
  CHECK(kept.size() == 1);
  CHECK(kept.last().role == QStringLiteral("assistant"));
  CHECK(kept.at(0).text == history.last().text);

  // Overhead larger than the budget still leaves the last turn standing.
  const QVector<chathistory::Msg> starved = chathistory::trimToBudget(history, 90, 5);
  CHECK(starved.size() == 1);
  CHECK(starved.last().text == history.last().text);
}

// A non-positive budget means "not configured", not "send nothing".
void testTrimInvalidBudget()
{
  QVector<chathistory::Msg> history;
  history << turn(QStringLiteral("user"), QStringLiteral("a"))
          << turn(QStringLiteral("assistant"), QStringLiteral("b"));

  CHECK(sameTurns(chathistory::trimToBudget(history, 0, 0), history));
  CHECK(sameTurns(chathistory::trimToBudget(history, 0, -1), history));
  CHECK(chathistory::trimToBudget(history, 5000, -100).size() == 2);
  CHECK(chathistory::trimToBudget(history, 5000, -1).last().text == QStringLiteral("b"));

  const QVector<chathistory::Msg> empty;
  CHECK(chathistory::trimToBudget(empty, 0, 0).isEmpty());
}

// The body carries the model and the turns in order; each turn has role+content.
void testBuildBodyShape()
{
  QVector<chathistory::Msg> messages;
  messages << turn(QStringLiteral("system"), QStringLiteral("persona"))
           << turn(QStringLiteral("user"), QStringLiteral("hi"))
           << turn(QStringLiteral("assistant"), QStringLiteral("hello"));

  const QByteArray body = chathistory::buildChatBody(QStringLiteral("gpt-4o-mini"), messages);
  CHECK(body.contains("\"model\":\"gpt-4o-mini\""));
  CHECK(body.contains("\"messages\""));
  CHECK(body.contains("\"role\":\"system\""));
  CHECK(body.contains("\"content\":\"persona\""));

  const QJsonDocument doc = QJsonDocument::fromJson(body);
  CHECK(!doc.isNull());
  CHECK(doc.isObject());

  const QJsonArray turns = doc.object().value(QStringLiteral("messages")).toArray();
  CHECK(turns.size() == 3);

  const QStringList wantRoles = {QStringLiteral("system"), QStringLiteral("user"),
                                 QStringLiteral("assistant")};
  const QStringList wantTexts = {QStringLiteral("persona"), QStringLiteral("hi"),
                                 QStringLiteral("hello")};
  bool ordered = turns.size() == 3;
  for (int i = 0; ordered && i < turns.size(); ++i)
  {
    const QJsonObject obj = turns.at(i).toObject();
    ordered = obj.value(QStringLiteral("role")).toString() == wantRoles.at(i) &&
              obj.value(QStringLiteral("content")).toString() == wantTexts.at(i) &&
              obj.keys().size() == 2; // no temperature, no tools, no stream flag
  }
  CHECK(ordered);

  const QStringList rootKeys = doc.object().keys();
  CHECK(rootKeys.size() == 2);
  CHECK(rootKeys.contains(QStringLiteral("model")));
}

// Unicode content survives the round trip; an empty list is still an array.
void testBuildBodyContent()
{
  const QString cjk = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD"); // 你好
  QVector<chathistory::Msg> messages;
  messages << turn(QStringLiteral("user"), cjk);

  const QByteArray body = chathistory::buildChatBody(QStringLiteral("m"), messages);
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  const QJsonArray turns = doc.object().value(QStringLiteral("messages")).toArray();
  CHECK(turns.size() == 1);
  CHECK(turns.at(0).toObject().value(QStringLiteral("content")).toString() == cjk);
  CHECK(doc.object().value(QStringLiteral("model")).toString() == QStringLiteral("m"));
  CHECK(turns.at(0).toObject().contains(QStringLiteral("role")));

  const QByteArray empty = chathistory::buildChatBody(QStringLiteral("m"), QVector<chathistory::Msg>());
  const QJsonDocument emptyDoc = QJsonDocument::fromJson(empty);
  CHECK(emptyDoc.object().value(QStringLiteral("messages")).isArray());
  CHECK(emptyDoc.object().value(QStringLiteral("messages")).toArray().isEmpty());

  const QByteArray blankModel = chathistory::buildChatBody(QString(), messages);
  CHECK(QJsonDocument::fromJson(blankModel).object().value(QStringLiteral("model")).toString().isEmpty());
}

// What the page sends is what the budget function decided to keep.
void testTrimAndBuildTogether()
{
  QVector<chathistory::Msg> history;
  history << turn(QStringLiteral("user"), QStringLiteral("first question about the weather"))
          << turn(QStringLiteral("assistant"), QStringLiteral("a long answer that is not needed any more"))
          << turn(QStringLiteral("user"), QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD\xE5\x91\x80")); // 你好呀

  const int personaTokens = chathistory::estimateTokens(QStringLiteral("persona")); // 2
  CHECK(personaTokens == 2);

  const QVector<chathistory::Msg> window = chathistory::trimToBudget(history, personaTokens, 12);
  CHECK(window.size() == 1);
  CHECK(window.last().role == QStringLiteral("user"));

  QVector<chathistory::Msg> withSystem;
  withSystem << turn(QStringLiteral("system"), QStringLiteral("persona"));
  for (const chathistory::Msg &m : window)
  {
    withSystem << m;
  }

  const QByteArray body = chathistory::buildChatBody(QStringLiteral("gpt"), withSystem);
  const QJsonArray turns = QJsonDocument::fromJson(body).object().value(QStringLiteral("messages")).toArray();
  CHECK(turns.size() == 2);
  CHECK(turns.at(0).toObject().value(QStringLiteral("role")).toString() == QStringLiteral("system"));
  CHECK(turns.at(1).toObject().value(QStringLiteral("role")).toString() == QStringLiteral("user"));

  int total = personaTokens;
  for (const chathistory::Msg &m : window)
  {
    total += chathistory::estimateTokens(m.text);
  }
  CHECK(total <= 12);

  // Same history, generous budget: everything stays.
  CHECK(chathistory::trimToBudget(history, personaTokens, 4000).size() == 3);
}

// The memory tools resolve like display: a non-empty argument, any casing,
// ASCII or full-width colon; empty stays stripped but unresolved; an unclosed
// block is fail-closed.  Receipts ride as system notes -- that half lives in
// PetConversation and is not parseable here.
void testRememberResolvesWithArgument()
{
  const action_tool::Parsed parsed = action_tool::parse(QStringLiteral("{{remember:likes cats}}"));
  CHECK(parsed.calls.size() == 1);
  CHECK(parsed.calls.at(0).tool == QStringLiteral("remember"));
  CHECK(parsed.calls.at(0).argument == QStringLiteral("likes cats"));
  CHECK(!parsed.displayText.contains(QStringLiteral("remember")));
  CHECK(parsed.displayText.trimmed().isEmpty());
}

void testProfileResolvesWithArgument()
{
  const action_tool::Parsed parsed = action_tool::parse(QStringLiteral("{{profile:likes cats}}"));
  CHECK(parsed.calls.size() == 1);
  CHECK(parsed.calls.at(0).tool == QStringLiteral("profile"));
  CHECK(parsed.calls.at(0).argument == QStringLiteral("likes cats"));
}

void testMemoryCasingAndFullWidthColon()
{
  const action_tool::Parsed upper = action_tool::parse(QStringLiteral("{{REMEMBER:ab}}"));
  CHECK(upper.calls.size() == 1);
  CHECK(upper.calls.at(0).tool == QStringLiteral("remember"));

  const action_tool::Parsed mixed = action_tool::parse(QStringLiteral("{{Profile:ab}}"));
  CHECK(mixed.calls.size() == 1);
  CHECK(mixed.calls.at(0).tool == QStringLiteral("profile"));

  const action_tool::Parsed full = action_tool::parse(QStringLiteral("{{remember\xEF\xBC\x9A" "ab}}"));
  CHECK(full.calls.size() == 1);
  CHECK(full.calls.at(0).argument == QStringLiteral("ab"));
}

void testMemoryEmptyArgumentFailsClosed()
{
  const action_tool::Parsed empty = action_tool::parse(QStringLiteral("{{remember:}}"));
  CHECK(empty.calls.isEmpty());
  CHECK(!empty.displayText.contains(QStringLiteral("remember")));

  const action_tool::Parsed blank = action_tool::parse(QStringLiteral("{{remember:   }}"));
  CHECK(blank.calls.isEmpty());
}

void testMemoryUnclosedBlockFailsClosed()
{
  const action_tool::Parsed cut = action_tool::parse(QStringLiteral("talk {{remember:half sent"));
  CHECK(cut.calls.isEmpty());
  CHECK(cut.displayText.contains(QStringLiteral("half sent")));
}

void testMemoryCallsStripFromDisplay()
{
  const action_tool::Parsed parsed = action_tool::parse(
      QStringLiteral("before {{remember:x}} middle {{profile:y}} after"));
  CHECK(parsed.calls.size() == 2);
  // Each removed block was squeezed between two spaces, so one of the two
  // goes with it -- the prose keeps single spacing (the ported squeeze rule).
  CHECK(parsed.displayText == QStringLiteral("before middle after"));
  // Squeezed spaces collapse one, not both -- same rule as the other tools.
  const action_tool::Parsed tight = action_tool::parse(QStringLiteral("before {{remember:x}} after"));
  CHECK(tight.displayText == QStringLiteral("before after"));
}

void testMemoryMixedWithOtherToolsKeepOrder()
{
  const action_tool::Parsed parsed = action_tool::parse(
      QStringLiteral("{{remember:a}}{{where}}{{profile:b}}"));
  CHECK(parsed.calls.size() == 3);
  CHECK(parsed.calls.at(0).tool == QStringLiteral("remember"));
  CHECK(parsed.calls.at(1).tool == QStringLiteral("where"));
  CHECK(parsed.calls.at(2).tool == QStringLiteral("profile"));
}

// ---- Cross-session persistence (behaviour/ChatHistory.h persistToJson / loadFromJson)
//
// The same byte-domain discipline: the file I/O lives in AppConfig, what is
// tested here is the wire format itself, fed synthetic bytes both ways.  The
// read side must be fail-soft (a mangled file yields an empty history, never
// an error) and both sides must clamp to kMaxPersistedTurns from the FRONT,
// keeping the newest turns -- deliberate forgetting in the direction of what
// she said last.

// The ceiling is part of the on-disk contract; pin the exact number so a
// change of it is a conscious format change, not a drive-by edit.
void testPersistCeilingIsPinned()
{
  CHECK(chathistory::kMaxPersistedTurns == 500);
}

// All three roles, CJK and an astral character survive the round trip verbatim.
void testPersistRoundTripsAllRoles()
{
  // UTF-8 byte escapes keep this file ASCII: "你好" and one emoji (U+1F60A,
  // a surrogate pair in UTF-16 -- the format must carry astral text intact).
  const QString cjk = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD");
  const QString astral = QString::fromUtf8("\xF0\x9F\x98\x8A");

  QVector<chathistory::Msg> history;
  history << turn(QStringLiteral("user"), QStringLiteral("hi ") + cjk)
          << turn(QStringLiteral("assistant"), QStringLiteral("oh, ") + astral)
          << turn(QStringLiteral("system"), QStringLiteral("note: a tool result"));

  const QByteArray bytes = chathistory::persistToJson(history);
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);
  CHECK(doc.isObject());
  CHECK(doc.object().value(QStringLiteral("version")).toInt() == 1);

  const QVector<chathistory::Msg> loaded = chathistory::loadFromJson(bytes);
  CHECK(loaded.size() == 3);
  CHECK(loaded.at(0).role == QStringLiteral("user"));
  CHECK(loaded.at(0).text == history.at(0).text);
  CHECK(loaded.at(1).role == QStringLiteral("assistant"));
  CHECK(loaded.at(1).text == history.at(1).text);
  CHECK(loaded.at(2).role == QStringLiteral("system"));
  CHECK(loaded.at(2).text == history.at(2).text);
  CHECK(sameTurns(history, loaded));
}

// An empty history is a valid document with an empty turns array, not a
// special case: a fresh install writes and reads the same shape.
void testPersistEmptyHistoryIsValid()
{
  const QByteArray bytes = chathistory::persistToJson({});
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);
  CHECK(doc.isObject());
  CHECK(doc.object().value(QStringLiteral("turns")).toArray().size() == 0);
  CHECK(chathistory::loadFromJson(bytes).isEmpty());
}

// Anything that does not parse to an object with a turns array comes back
// empty: a truncated or hand-mangled file must never block the pet from
// talking.
void testLoadFailSoftOnGarbage()
{
  CHECK(chathistory::loadFromJson(QByteArray()).isEmpty());
  CHECK(chathistory::loadFromJson(QByteArray("not json at all")).isEmpty());
  CHECK(chathistory::loadFromJson(QByteArray("[1,2,3]")).isEmpty());
  CHECK(chathistory::loadFromJson(QByteArray("42")).isEmpty());
  CHECK(chathistory::loadFromJson(QByteArray("{\"turns\":\"not an array\"}")).isEmpty());
  CHECK(chathistory::loadFromJson(QByteArray("{\"version\":1}")).isEmpty());
}

// Per-entry fail-soft: a broken entry is skipped, the valid rest loads in
// order.  An unknown role is dropped, not coerced.
void testLoadSkipsBrokenEntries()
{
  QJsonArray turns;
  QJsonObject noRole;
  noRole.insert(QStringLiteral("text"), QStringLiteral("no role"));
  turns.append(noRole);
  turns.append(QStringLiteral("just a string"));
  QJsonObject good1;
  good1.insert(QStringLiteral("role"), QStringLiteral("user"));
  good1.insert(QStringLiteral("text"), QStringLiteral("kept 1"));
  turns.append(good1);
  QJsonObject unknownRole;
  unknownRole.insert(QStringLiteral("role"), QStringLiteral("tool"));
  unknownRole.insert(QStringLiteral("text"), QStringLiteral("unknown role"));
  turns.append(unknownRole);
  QJsonObject textNotString;
  textNotString.insert(QStringLiteral("role"), QStringLiteral("user"));
  textNotString.insert(QStringLiteral("text"), 42);
  turns.append(textNotString);
  QJsonObject good2;
  good2.insert(QStringLiteral("role"), QStringLiteral("assistant"));
  good2.insert(QStringLiteral("text"), QStringLiteral("kept 2"));
  turns.append(good2);

  QJsonObject root;
  root.insert(QStringLiteral("version"), 1);
  root.insert(QStringLiteral("turns"), turns);

  const QVector<chathistory::Msg> loaded =
      chathistory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 2);
  CHECK(loaded.at(0).role == QStringLiteral("user"));
  CHECK(loaded.at(0).text == QStringLiteral("kept 1"));
  CHECK(loaded.at(1).role == QStringLiteral("assistant"));
  CHECK(loaded.at(1).text == QStringLiteral("kept 2"));
}

// The load side clamps from the FRONT: a hand-grown file loses its oldest
// turns the same way an over-long in-memory history would.
void testLoadClampsToTheCeiling()
{
  QVector<chathistory::Msg> history;
  for (int i = 0; i < chathistory::kMaxPersistedTurns + 3; ++i)
  {
    history << turn((i % 2) ? QStringLiteral("assistant") : QStringLiteral("user"),
                    QStringLiteral("turn %1").arg(i));
  }
  const QVector<chathistory::Msg> loaded =
      chathistory::loadFromJson(chathistory::persistToJson(history));
  CHECK(loaded.size() == chathistory::kMaxPersistedTurns);
  CHECK(loaded.first().text == QStringLiteral("turn 3"));  // 0..2 dropped
  CHECK(loaded.last().text ==
        QStringLiteral("turn %1").arg(chathistory::kMaxPersistedTurns + 2));
}

// The write side cannot smuggle an over-ceiling file past the reader either:
// persistToJson trims from the front itself.
void testPersistClampsFromTheFront()
{
  QVector<chathistory::Msg> history;
  for (int i = 0; i < chathistory::kMaxPersistedTurns + 5; ++i)
  {
    history << turn(QStringLiteral("user"), QStringLiteral("t%1").arg(i));
  }
  const QJsonArray turns = QJsonDocument::fromJson(chathistory::persistToJson(history))
                               .object()
                               .value(QStringLiteral("turns"))
                               .toArray();
  CHECK(turns.size() == chathistory::kMaxPersistedTurns);
  CHECK(turns.first().toObject().value(QStringLiteral("text")).toString() == QStringLiteral("t5"));
  CHECK(turns.last().toObject().value(QStringLiteral("text")).toString() ==
        QStringLiteral("t%1").arg(chathistory::kMaxPersistedTurns + 4));
}

// A future version number is ignored on read: the format is forward-compatible
// by shape, and that stays true.
void testLoadIgnoresForeignVersion()
{
  QJsonObject entry;
  entry.insert(QStringLiteral("role"), QStringLiteral("user"));
  entry.insert(QStringLiteral("text"), QStringLiteral("kept"));
  QJsonArray turns;
  turns.append(entry);
  QJsonObject root;
  root.insert(QStringLiteral("version"), 99);
  root.insert(QStringLiteral("turns"), turns);

  const QVector<chathistory::Msg> loaded =
      chathistory::loadFromJson(QJsonDocument(root).toJson());
  CHECK(loaded.size() == 1);
  CHECK(loaded.at(0).text == QStringLiteral("kept"));
}

// ---- Streaming SSE framing + decode (behaviour/SseParser.h, ChatParse::streamErrorBody)
//
// The same byte-domain discipline as the parse cases above: every input is synthetic
// bytes, no transport, no server.  The whole point of the two-tier splitter is that
// feeding a stream one byte at a time yields exactly the frames feeding it in one go, so
// the first matrix case asserts that equivalence directly.

// Collect every sealed frame from a splitter as UTF-8 text.  No assertion lives in here:
// it is a drain helper, not a test.
QStringList drainFrames(sse::LineSplitter &sp)
{
  QStringList out;
  QByteArray f;
  while (sp.nextFrame(&f))
    out << QString::fromUtf8(f);
  return out;
}

// Whole-buffer feed and one-byte-at-a-time feed must produce the identical frame list.
void testSseWholeVsBytewise()
{
  const QByteArray stream =
      "data: {\"choices\":[{\"delta\":{\"content\":\"ab\"}}]}\r\n\r\n"
      "data: {\"choices\":[{\"delta\":{\"content\":\"cd\"}}]}\r\n\r\n"
      "data: [DONE]\r\n\r\n";

  sse::LineSplitter whole;
  whole.append(stream);
  const QStringList fromWhole = drainFrames(whole);

  sse::LineSplitter bytewise;
  for (int i = 0; i < stream.size(); ++i)
    bytewise.append(stream.mid(i, 1));
  const QStringList fromBytes = drainFrames(bytewise);

  CHECK(fromWhole.size() == 3);
  CHECK(fromBytes.size() == 3);
  CHECK(fromWhole == fromBytes);
  // The CRLF pairs were healed: no sealed frame carries a stray carriage return.
  CHECK(!fromWhole.at(0).contains('\r'));
  CHECK(fromWhole.at(2) == QStringLiteral("data: [DONE]"));
}

// A \r\n pair severed between two reads heals via the tail chop with no look-ahead.
void testSseCrlfSplitAcrossAppends()
{
  sse::LineSplitter sp;
  sp.append("data: {\"choices\":[{\"delta\":{\"content\":\"x\"}}]}\r");
  CHECK(drainFrames(sp).isEmpty()); // not sealed until the terminating blank line lands
  sp.append("\n\r\n");
  const QStringList frames = drainFrames(sp);
  CHECK(frames.size() == 1);
  CHECK(!frames.isEmpty() && !frames.at(0).contains('\r'));
  CHECK(!frames.isEmpty() &&
        frames.at(0) == QStringLiteral("data: {\"choices\":[{\"delta\":{\"content\":\"x\"}}]}"));
}

// A line that got its newline but never a blank line is recovered only by flush().
void testSseNoTrailingBlankFlush()
{
  sse::LineSplitter sp;
  sp.append("data: [DONE]\n");
  CHECK(drainFrames(sp).isEmpty()); // nextFrame refuses to emit an unsealed event
  QByteArray out;
  const bool got = sp.flush(&out);
  CHECK(got);
  CHECK(QString::fromUtf8(out) == QStringLiteral("data: [DONE]"));
}

// A trailing fragment with no newline at all is promoted into a frame by flush().
void testSseFlushRawTail()
{
  sse::LineSplitter sp;
  sp.append("data: hello");
  QByteArray out;
  CHECK(sp.flush(&out));
  CHECK(QString::fromUtf8(out) == QStringLiteral("data: hello"));
  CHECK(!sp.flush(&out)); // flush drains; a second call has nothing left
}

// Two data: lines in one event are joined by '\n' inside the frame and the payload.
void testSseMultiDataOneFrame()
{
  sse::LineSplitter sp;
  sp.append("data: line1\ndata: line2\n\n");
  QByteArray frame;
  CHECK(sp.nextFrame(&frame));
  CHECK(frame == QStringLiteral("data: line1\ndata: line2"));
  const sse::Event ev = sse::parseFrame(frame);
  CHECK(ev.kind == sse::Event::Kind::ProtocolError);
  CHECK(ev.error.contains(QStringLiteral("line1")));
  CHECK(ev.error.contains(QStringLiteral("line2")));
}

// The [DONE] sentinel, with and without the space after the colon.
void testParseFrameDone()
{
  CHECK(sse::parseFrame("data: [DONE]").kind == sse::Event::Kind::Done);
  CHECK(sse::parseFrame("data:[DONE]").kind == sse::Event::Kind::Done);
}

// Non-data lines and empty-delta frames are noise: Kind::None, never a fake token.
void testParseFrameNoise()
{
  CHECK(sse::parseFrame("event: message\nid: 42").kind == sse::Event::Kind::None);
  CHECK(sse::parseFrame(": heartbeat").kind == sse::Event::Kind::None);
  CHECK(sse::parseFrame("data: {\"choices\":[]}").kind == sse::Event::Kind::None); // usage tail
  CHECK(sse::parseFrame("data: {\"id\":\"x\"}").kind == sse::Event::Kind::None);   // no choices
}

// A content delta is surfaced; a role-only handshake frame is not.
void testParseFrameDelta()
{
  const sse::Event roleOnly =
      sse::parseFrame("data: {\"choices\":[{\"delta\":{\"role\":\"assistant\"}}]}");
  CHECK(roleOnly.kind == sse::Event::Kind::None);

  const sse::Event d = sse::parseFrame("data: {\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}");
  CHECK(d.kind == sse::Event::Kind::Delta);
  CHECK(d.delta == QStringLiteral("hi"));
  CHECK(d.finishReason.isEmpty());
}

// Streaming a reply across frames then concatenating the deltas rebuilds the original.
void testParseFrameDeltaAccumulate()
{
  sse::LineSplitter sp;
  sp.append("data: {\"choices\":[{\"delta\":{\"content\":\"He\"}}]}\n\n");
  sp.append("data: {\"choices\":[{\"delta\":{\"content\":\"llo\"}}]}\n\n");
  sp.append("data: {\"choices\":[{\"delta\":{\"content\":\"!\"}}]}\n\n");
  QString built;
  QByteArray frame;
  while (sp.nextFrame(&frame))
  {
    const sse::Event ev = sse::parseFrame(frame);
    if (ev.kind == sse::Event::Kind::Delta)
      built += ev.delta;
  }
  CHECK(built == QStringLiteral("Hello!"));
}

// A bare finish_reason closes the stream.
void testParseFrameFinish()
{
  const sse::Event e =
      sse::parseFrame("data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}");
  CHECK(e.kind == sse::Event::Kind::Finish);
  CHECK(e.finishReason == QStringLiteral("stop"));
  CHECK(e.delta.isEmpty());
}

// The same-frame tradeoff: content folded into the terminal frame -> kind is Finish (the
// stronger signal) but the delta is preserved so the caller emits it before closing.
void testParseFrameFinishWithContent()
{
  const sse::Event e = sse::parseFrame(
      "data: {\"choices\":[{\"delta\":{\"content\":\"end\"},\"finish_reason\":\"stop\"}]}");
  CHECK(e.kind == sse::Event::Kind::Finish);
  CHECK(e.delta == QStringLiteral("end"));
  CHECK(e.finishReason == QStringLiteral("stop"));
}

// A data payload that is not a JSON object is a protocol error whose text is character-
// truncated after decoding, never byte-truncated (that would manufacture U+FFFD).
void testParseFrameProtocolError()
{
  const sse::Event e = sse::parseFrame("data: not-json{");
  CHECK(e.kind == sse::Event::Kind::ProtocolError);
  CHECK(!e.error.isEmpty());
  CHECK(!e.error.contains(QChar(0xFFFD)));

  const QString cjk = QString::fromUtf8("\xE4\xBD\xA0").repeated(300); // 你 x300
  const sse::Event big = sse::parseFrame("data: " + cjk.toUtf8());
  CHECK(big.kind == sse::Event::Kind::ProtocolError);
  CHECK(!big.error.contains(QChar(0xFFFD)));
  CHECK(big.error.length() >= 200); // prefix + the 200 decoded chars it kept
}

// A multi-byte character split across byte-by-byte appends decodes cleanly with no U+FFFD.
void testSseHalfMultibyte()
{
  const QString han = QString::fromUtf8("\xE4\xBD\xA0\xE5\xA5\xBD"); // 你好
  QByteArray frame = "data: {\"choices\":[{\"delta\":{\"content\":\"";
  frame += han.toUtf8();
  frame += "\"}}]}\n\n";

  sse::LineSplitter sp;
  for (int i = 0; i < frame.size(); ++i)
    sp.append(frame.mid(i, 1));

  QByteArray out;
  CHECK(sp.nextFrame(&out));
  const sse::Event ev = sse::parseFrame(out);
  CHECK(ev.kind == sse::Event::Kind::Delta);
  CHECK(ev.delta == han);
  CHECK(!ev.delta.contains(QChar(0xFFFD)));
}

// streamErrorBody: the three-way merge, the {"error":{message,code}} shape, and the
// decode-then-char-truncate fallback for non-JSON bodies.
void testStreamErrorBody()
{
  const QString both = chatparse::streamErrorBody(
      QByteArray(), QByteArray(),
      QByteArray("{\"error\":{\"message\":\"Invalid API key\",\"code\":\"invalid_api_key\"}}"));
  CHECK(both == QStringLiteral("Invalid API key [invalid_api_key]"));

  const QString onlyMsg =
      chatparse::streamErrorBody(QByteArray(), QByteArray(),
                                 QByteArray("{\"error\":{\"message\":\"Quota exceeded\"}}"));
  CHECK(onlyMsg == QStringLiteral("Quota exceeded"));

  // error object present but message blank -> raw JSON text, which still mentions "error"
  const QString raw = chatparse::streamErrorBody(
      QByteArray(), QByteArray(), QByteArray("{\"error\":{\"type\":\"x\"}}"));
  CHECK(raw.contains(QStringLiteral("error")));

  // all three sources merge: pendingFrame + buffer + replyBody each survive
  const QString merged =
      chatparse::streamErrorBody(QByteArray("alpha"), QByteArray("beta"), QByteArray("gamma"));
  CHECK(merged.contains(QStringLiteral("alpha")));
  CHECK(merged.contains(QStringLiteral("beta")));
  CHECK(merged.contains(QStringLiteral("gamma")));

  // nothing to show -> the fixed Chinese fallback (服 = \xE6\x9C\x8D)
  const QString fallback = chatparse::streamErrorBody(QByteArray(), QByteArray(), QByteArray());
  CHECK(fallback.contains(QString::fromUtf8("\xE6\x9C\x8D")));

  // non-JSON CJK body: decoded whole then cut to exactly 400 characters, no U+FFFD
  const QString cjk = QString::fromUtf8("\xE4\xBD\xA0").repeated(500);
  const QString cut = chatparse::streamErrorBody(QByteArray(), QByteArray(), cjk.toUtf8());
  CHECK(cut.size() == 400);
  CHECK(!cut.contains(QChar(0xFFFD)));
}

// ------------------------------------------------------- tool call parsing
//
// The fixed tools the model can call (docs §13.2-D, user decisions
// 2026-12-10, walk added 2026-12-12): a literal {{display:...}} / {{where}} /
// {{walk:方\u5411,\u50CF\u7D20}} block inside the reply. Pure parsing rules here -- the
// catalogue lookup, the geometry and the gait live in Pet, the loop lives
// nowhere.

void testDisplayPassthroughWithoutCalls()
{
    const action_tool::Parsed none = action_tool::parse(QStringLiteral("just talking"));
    CHECK(none.calls.isEmpty());
    CHECK(none.displayText == QStringLiteral("just talking"));
    CHECK(action_tool::displayText(QStringLiteral("")).isEmpty());
}

void testDisplayExtractsTheAction()
{
    const action_tool::Parsed one = action_tool::parse(
        QStringLiteral("{{display: wave}} hello"));
    CHECK(one.calls.size() == 1);
    CHECK(one.calls.at(0).tool == QStringLiteral("display"));
    CHECK(one.calls.at(0).argument == QStringLiteral("wave"));
    CHECK(one.displayText == QStringLiteral(" hello"));
}

void testDisplayMatchingIsLooseWhereItShouldBe()
{
    // any casing of the fixed tool name
    const action_tool::Parsed cased = action_tool::parse(QStringLiteral("{{Display:wave}}"));
    CHECK(cased.calls.size() == 1);
    CHECK(cased.calls.at(0).tool == QStringLiteral("display"));
    CHECK(cased.calls.at(0).argument == QStringLiteral("wave"));
    // full-width colon (U+FF1A), which a Chinese-trained model types too
    const action_tool::Parsed full = action_tool::parse(
        QStringLiteral("{{display\xEF\xBC\x9Awave}}"));
    CHECK(full.calls.size() == 1 && full.calls.at(0).argument == QStringLiteral("wave"));
    CHECK(full.displayText.isEmpty());
}

void testDisplayStripsEveryCallKeepsFirstAction()
{
    const action_tool::Parsed two = action_tool::parse(
        QStringLiteral("a {{display:one}} b {{display:two}} c"));
    CHECK(two.calls.size() == 2);
    CHECK(two.calls.at(0).argument == QStringLiteral("one"));
    CHECK(two.calls.at(1).argument == QStringLiteral("two"));
    CHECK(two.displayText == QStringLiteral("a b c"));
}

void testDisplayIgnoresEmptyArgumentsAndForeignBraces()
{
    // an empty call strips but resolves to nothing; a later call still wins.
    // The second block sits at the very end, so its leading space is NOT
    // squeezed (the absorber needs a space on both sides) -- one space remains.
    const action_tool::Parsed mixed = action_tool::parse(
        QStringLiteral("{{display:}} {{display:real}}"));
    CHECK(mixed.calls.size() == 1 && mixed.calls.at(0).argument == QStringLiteral("real"));
    CHECK(mixed.displayText == QStringLiteral(" "));
    // foreign braces are prose, untouched
    const action_tool::Parsed p = action_tool::parse(QStringLiteral("{{keep}} {{display:x}}"));
    CHECK(p.calls.size() == 1 && p.calls.at(0).argument == QStringLiteral("x"));
    CHECK(p.displayText == QStringLiteral("{{keep}} "));
}

void testDisplayFailsClosedOnUnclosedBlock()
{
    const QString cut = QStringLiteral("hello {{display:wa");
    const action_tool::Parsed p = action_tool::parse(cut);
    CHECK(p.calls.isEmpty());
    CHECK(p.displayText == cut);
    // a nested `{{` before the closing braces makes the whole span one argument:
    // the rule is "first }} closes", kept simple on purpose
    const QString nested = QStringLiteral("{{display:x {{display:real}}");
    const action_tool::Parsed q = action_tool::parse(nested);
    CHECK(q.calls.size() == 1 && q.calls.at(0).argument == QStringLiteral("x {{display:real"));
    CHECK(q.displayText.isEmpty());
}

void testDisplayTrimsTheArgument()
{
    const action_tool::Parsed spaced = action_tool::parse(QStringLiteral("{{display:   }}"));
    CHECK(spaced.calls.isEmpty());
    CHECK(spaced.displayText.isEmpty());
}

void testGetPositionResolvesWithoutArgument()
{
    const action_tool::Parsed bare = action_tool::parse(QStringLiteral("{{where}}"));
    CHECK(bare.calls.size() == 1);
    CHECK(bare.calls.at(0).tool == QStringLiteral("where"));
    CHECK(bare.calls.at(0).argument.isEmpty());
    CHECK(bare.displayText.isEmpty());
}

void testGetPositionCasingAndArgument()
{
    // any casing resolves, normalised to lower case
    const action_tool::Parsed cased = action_tool::parse(QStringLiteral("{{Where}}"));
    CHECK(cased.calls.size() == 1);
    CHECK(cased.calls.at(0).tool == QStringLiteral("where"));
    // an argument is accepted and deliberately dropped: the tool takes none
    const action_tool::Parsed withArg = action_tool::parse(QStringLiteral("{{where:now}}"));
    CHECK(withArg.calls.size() == 1 && withArg.calls.at(0).argument.isEmpty());
    CHECK(withArg.displayText.isEmpty());
}

void testMixedCallsKeepOrder()
{
    const action_tool::Parsed both = action_tool::parse(
        QStringLiteral("{{where}} then {{display:wave}}"));
    CHECK(both.calls.size() == 2);
    CHECK(both.calls.at(0).tool == QStringLiteral("where"));
    CHECK(both.calls.at(1).tool == QStringLiteral("display"));
    CHECK(both.calls.at(1).argument == QStringLiteral("wave"));
    // neither block gets its spaces squeezed: the first opens the line, the
    // second closes it -- the absorber only fires with spaces on BOTH sides.
    CHECK(both.displayText == QStringLiteral(" then "));
}

void testGetPositionFailsClosedOnUnclosedBlock()
{
    const QString cut = QStringLiteral("hi {{where");
    const action_tool::Parsed p = action_tool::parse(cut);
    CHECK(p.calls.isEmpty());
    CHECK(p.displayText == cut);
}

void testWalkResolvesDirectionAndDistance()
{
    // \u5DE6 = left, \u53F3 = right, \u53BB\u55BD = a short Chinese exclamation
    const action_tool::Parsed one = action_tool::parse(
        QStringLiteral("{{walk:\u5DE6,150}} \u53BB\u55BD"));
    CHECK(one.calls.size() == 1);
    CHECK(one.calls.at(0).tool == QStringLiteral("walk"));
    CHECK(one.calls.at(0).argument == QStringLiteral("\u5DE6,150"));
    CHECK(one.displayText == QStringLiteral(" \u53BB\u55BD"));
    action_tool::WalkSpec spec;
    CHECK(action_tool::walkSpec(one.calls.at(0).argument, &spec));
    CHECK(spec.dx == -1 && spec.dy == 0);
    CHECK(spec.distancePx == 150);
    // the other side, and a spec extracted without keeping the parse
    const action_tool::Parsed right = action_tool::parse(QStringLiteral("{{walk:\u53F3,80}}"));
    CHECK(right.calls.size() == 1);
    action_tool::WalkSpec rightSpec;
    CHECK(action_tool::walkSpec(right.calls.at(0).argument, &rightSpec));
    CHECK(rightSpec.dx == 1 && rightSpec.dy == 0);
    CHECK(rightSpec.distancePx == 80);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,1"), nullptr));
}

void testWalkMatchingIsLooseWhereItShouldBe()
{
    // any casing of the fixed tool name
    const action_tool::Parsed cased = action_tool::parse(QStringLiteral("{{Walk:\u5DE6,10}}"));
    CHECK(cased.calls.size() == 1 && cased.calls.at(0).tool == QStringLiteral("walk"));
    // full-width colon (U+FF1A) and full-width comma (U+FF0C), which a
    // Chinese-trained model types
    const action_tool::Parsed full = action_tool::parse(QStringLiteral("{{walk\uFF1A\u53F3\uFF0C120}}"));
    CHECK(full.calls.size() == 1);
    action_tool::WalkSpec spec;
    CHECK(action_tool::walkSpec(full.calls.at(0).argument, &spec));
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 120);
    // spaces around the tokens survive the split (both trimmed)
    const action_tool::Parsed spaced = action_tool::parse(QStringLiteral("{{walk: \u5DE6 , 25 }}"));
    CHECK(spaced.calls.size() == 1);
    CHECK(action_tool::walkSpec(spaced.calls.at(0).argument, &spec));
    CHECK(spec.dx == -1 && spec.dy == 0 && spec.distancePx == 25);
    // English directions, any casing
    action_tool::WalkSpec en;
    CHECK(action_tool::walkSpec(QStringLiteral("Left,40"), &en));
    CHECK(en.dx == -1 && en.dy == 0);
    CHECK(action_tool::walkSpec(QStringLiteral("RIGHT,40"), &en));
    CHECK(en.dx == 1 && en.dy == 0);
}

void testWalkToleratesChineseModelHabits()
{
    // a Chinese model habitually writes a preposition, full-width digits or a
    // unit; all three resolve, anything beyond them still does not
    // (\u5411, \u671D, \u5F80, \uFF10.. full-width digits,
    //  \u50CF\u7D20, \u5929 = up-sky)
    action_tool::WalkSpec spec;
    const action_tool::Parsed xiang = action_tool::parse(QStringLiteral("{{walk:\u5411\u53F3,120}}"));
    CHECK(xiang.calls.size() == 1);
    CHECK(action_tool::walkSpec(xiang.calls.at(0).argument, &spec));
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 120);
    CHECK(action_tool::walkSpec(QStringLiteral("\u671D\u5DE6,80"), &spec));
    CHECK(spec.dx == -1 && spec.dy == 0 && spec.distancePx == 80);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5F80\u53F3,55"), &spec));
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 55);
    const action_tool::Parsed wide = action_tool::parse(
        QStringLiteral("{{walk:\u53F3\uFF0C\uFF11\uFF15\uFF10}}"));
    CHECK(wide.calls.size() == 1);
    CHECK(action_tool::walkSpec(wide.calls.at(0).argument, &spec));
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 150);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,200px"), &spec));
    CHECK(spec.dx == -1 && spec.dy == 0 && spec.distancePx == 200);
    CHECK(action_tool::walkSpec(QStringLiteral("\u53F3,300\u50CF\u7D20"), &spec));
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 300);
    // the preposition strip must not rescue an unknown axis
    const action_tool::Parsed bad = action_tool::parse(QStringLiteral("{{walk:\u5411\u5929,100}}"));
    CHECK(bad.calls.isEmpty());
    // a preposition word standing alone is still not a direction
    CHECK(!action_tool::walkSpec(QStringLiteral("\u5411,100"), &spec));
}

void testWalkVerticalDirections()
{
    // \u4E0A up = -y, \u4E0B down = +y (screen y grows downward): the same
    // walking tiers, no floating (2026-12-12 user decision). The gait token
    // selects the tier on every axis; diagonals do not exist at all.
    // (\u4E0A, \u4E0B, 左\u4E0A = a diagonal, \u4E2D = middle)
    action_tool::WalkSpec spec;
    const action_tool::Parsed up = action_tool::parse(QStringLiteral("{{walk:\u4E0A,150}}"));
    CHECK(up.calls.size() == 1);
    CHECK(up.calls.at(0).argument == QStringLiteral("\u4E0A,150"));
    CHECK(action_tool::walkSpec(up.calls.at(0).argument, &spec));
    CHECK(spec.dx == 0 && spec.dy == -1);
    CHECK(spec.distancePx == 150);
    CHECK(action_tool::walkSpec(QStringLiteral("\u4E0B,100"), &spec));
    CHECK(spec.dx == 0 && spec.dy == 1 && spec.distancePx == 100);
    CHECK(action_tool::walkSpec(QStringLiteral("UP,60"), &spec));
    CHECK(spec.dx == 0 && spec.dy == -1 && spec.distancePx == 60);
    CHECK(action_tool::walkSpec(QStringLiteral("Down,70"), &spec));
    CHECK(spec.dx == 0 && spec.dy == 1 && spec.distancePx == 70);
    // the preposition strip composes with vertical too
    CHECK(action_tool::walkSpec(QStringLiteral("\u5411\u4E0A,90"), &spec));
    CHECK(spec.dx == 0 && spec.dy == -1 && spec.distancePx == 90);
    // the gait token selects the fast tier on a vertical call too
    CHECK(action_tool::walkSpec(QStringLiteral("\u4E0A,100,\u8DD1"), &spec));
    CHECK(spec.dy == -1 && spec.run);
    // diagonals are not a direction
    const action_tool::Parsed diag = action_tool::parse(QStringLiteral("{{walk:左\u4E0A,100}}"));
    CHECK(diag.calls.isEmpty());
    CHECK(!action_tool::walkSpec(QStringLiteral("\u4E2D,100"), &spec));
}

void testWalkRejectsMalformedArguments()
{
    // stripped like every recognised block, but resolving none of these:
    // no direction the pack can walk, no distance, not a positive number
    // (\u5DE6\u4E0A up-left and \u53F3\u4E0B down-right:
    //  diagonals are not directions, \u5411\u524D forward)
    const QStringList bad = {
        QStringLiteral("{{walk:\u5DE6\u4E0A,100}}"),
        QStringLiteral("{{walk:\u53F3\u4E0B,100}}"),
        QStringLiteral("{{walk:\u5DE6}}"),
        QStringLiteral("{{walk:150}}"),
        QStringLiteral("{{walk:\u5DE6,0}}"),
        QStringLiteral("{{walk:\u5DE6,-5}}"),
        QStringLiteral("{{walk:\u5DE6,abc}}"),
        QStringLiteral("{{walk:\u5DE6,}}"),
        QStringLiteral("{{walk:,150}}"),
        QStringLiteral("{{walk:}}"),
        QStringLiteral("{{walk: \u5411\u524D ,100}}"),
    };
    for (const QString &reply : bad) {
        const action_tool::Parsed p = action_tool::parse(reply);
        CHECK_MSG(p.calls.isEmpty(), reply.toUtf8().constData());
    }
    // each block still vanishes from what the user reads (one of the two
    // squeezed spaces goes with it)
    const action_tool::Parsed stripped = action_tool::parse(
        QStringLiteral("\u8D70 {{walk:\u5DE6\u4E0A,100}} \u8D70"));
    CHECK(stripped.calls.isEmpty());
    CHECK(stripped.displayText == QStringLiteral("\u8D70 \u8D70"));
}

void testWalkGaitTokenSelectsTheTier()
{
    // the optional third token (user decision 2026-12-12): \u8DD1 = run arms
    // the fast tier, \u8D70 = walk keeps the stroll, anything else fails the
    // whole call fail-closed (\u8DF3 = jump)
    action_tool::WalkSpec spec;
    const action_tool::Parsed run = action_tool::parse(QStringLiteral("{{walk:\u53F3,100,\u8DD1}}"));
    CHECK(run.calls.size() == 1);
    CHECK(run.calls.at(0).argument == QStringLiteral("\u53F3,100,\u8DD1"));
    CHECK(action_tool::walkSpec(run.calls.at(0).argument, &spec));
    CHECK(spec.run);
    CHECK(spec.dx == 1 && spec.dy == 0 && spec.distancePx == 100);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,100,RUN"), &spec));
    CHECK(spec.run);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,100,\u8D70"), &spec));
    CHECK(!spec.run);
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,100,walk"), &spec));
    CHECK(!spec.run);
    // a two-token call stays the stroll
    CHECK(action_tool::walkSpec(QStringLiteral("\u5DE6,100"), &spec));
    CHECK(!spec.run);
    // the gait token composes with the other tolerances and either comma width
    CHECK(action_tool::walkSpec(QStringLiteral("\u5411\u53F3,200px,\u8DD1"), &spec));
    CHECK(spec.run && spec.distancePx == 200);
    const action_tool::Parsed full = action_tool::parse(
        QStringLiteral("{{walk:\u53F3\uFF0C100\uFF0C\u8DD1}}"));
    CHECK(full.calls.size() == 1);
    CHECK(action_tool::walkSpec(full.calls.at(0).argument, &spec));
    CHECK(spec.run);
    // unknown gait words fail the whole call
    const action_tool::Parsed jump = action_tool::parse(QStringLiteral("{{walk:\u53F3,100,\u8DF3}}"));
    CHECK(jump.calls.isEmpty());
    CHECK(!action_tool::walkSpec(QStringLiteral("\u53F3,100,fast"), &spec));
    CHECK(!action_tool::walkSpec(QStringLiteral("\u53F3,100,"), &spec));
}

void testWalkFailsClosedOnUnclosedBlock()
{
    const QString cut = QStringLiteral("\u597D {{walk:\u5DE6,10");
    const action_tool::Parsed p = action_tool::parse(cut);
    CHECK(p.calls.isEmpty());
    CHECK(p.displayText == cut);
}

void testWalkMixedWithOtherToolsKeepOrder()
{
    // \u597D = well, \u90A3 = then
    const action_tool::Parsed all = action_tool::parse(QStringLiteral(
        "{{where}} \u597D {{walk:\u5DE6,20}} \u90A3 {{display:wave}}"));
    CHECK(all.calls.size() == 3);
    CHECK(all.calls.at(0).tool == QStringLiteral("where"));
    CHECK(all.calls.at(1).tool == QStringLiteral("walk"));
    CHECK(all.calls.at(1).argument == QStringLiteral("\u5DE6,20"));
    CHECK(all.calls.at(2).tool == QStringLiteral("display"));
    CHECK(all.displayText == QStringLiteral(" \u597D \u90A3 "));
}

} // namespace

int tst_chat()
{
  const int before = tst::failCount();

  testParseHappyPath();
  testParseNoChoices();
  testParseEmptyContent();
  testParseInvalidJson();
  testParseHttpError();
  testParseStatusBoundaries();
  testParseUnicode();

  testEstimateAscii();
  testEstimateCjk();
  testEstimateMixed();

  testTrimWithinBudget();
  testTrimDropsOldest();
  testTrimKeepsLatest();
  testTrimInvalidBudget();

  testBuildBodyShape();
  testBuildBodyContent();
  testTrimAndBuildTogether();

  testSseWholeVsBytewise();
  testSseCrlfSplitAcrossAppends();
  testSseNoTrailingBlankFlush();
  testSseFlushRawTail();
  testSseMultiDataOneFrame();
  testParseFrameDone();
  testParseFrameNoise();
  testParseFrameDelta();
  testParseFrameDeltaAccumulate();
  testParseFrameFinish();
  testParseFrameFinishWithContent();
  testParseFrameProtocolError();
  testSseHalfMultibyte();
  testStreamErrorBody();

  testDisplayPassthroughWithoutCalls();
  testDisplayExtractsTheAction();
  testDisplayMatchingIsLooseWhereItShouldBe();
  testDisplayStripsEveryCallKeepsFirstAction();
  testDisplayIgnoresEmptyArgumentsAndForeignBraces();
  testDisplayFailsClosedOnUnclosedBlock();
  testDisplayTrimsTheArgument();

  testGetPositionResolvesWithoutArgument();
  testGetPositionCasingAndArgument();
  testMixedCallsKeepOrder();
  testGetPositionFailsClosedOnUnclosedBlock();

  testWalkResolvesDirectionAndDistance();
  testWalkMatchingIsLooseWhereItShouldBe();
  testWalkVerticalDirections();
  testWalkToleratesChineseModelHabits();
  testWalkGaitTokenSelectsTheTier();
  testWalkRejectsMalformedArguments();
  testWalkFailsClosedOnUnclosedBlock();
  testWalkMixedWithOtherToolsKeepOrder();

  testRememberResolvesWithArgument();
  testProfileResolvesWithArgument();
  testMemoryCasingAndFullWidthColon();
  testMemoryEmptyArgumentFailsClosed();
  testMemoryUnclosedBlockFailsClosed();
  testMemoryCallsStripFromDisplay();
  testMemoryMixedWithOtherToolsKeepOrder();

  testPersistCeilingIsPinned();
  testPersistRoundTripsAllRoles();
  testPersistEmptyHistoryIsValid();
  testLoadFailSoftOnGarbage();
  testLoadSkipsBrokenEntries();
  testLoadClampsToTheCeiling();
  testPersistClampsFromTheFront();
  testLoadIgnoresForeignVersion();

  return tst::failCount() - before;
}
