#pragma once

// Conversation window for the chat page (docs/ai-girls-design.md §13: the pet can
// talk, remember and express itself - it never operates the computer).
//
// This header is deliberately pure logic: it depends on Qt6::Core only, so it
// is covered by the unit-test target (tests/tst_chat.cpp) which links nothing
// but Qt6::Core.  No widget class, no network class, no file I/O.  Keeping the
// budget maths here is what makes "how much history survives before we send"
// testable without a window or a server.
//
// Nothing in here reads the configuration or performs a request: the caller
// (src/ChatPage.cpp) decides the budget from appConfig and hands us the
// messages.  That keeps the §13 gate ("no modelUrl configured -> no request")
// in exactly one place.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace chathistory {

// One turn of the conversation.  `role` is the role string the OpenAI-style
// endpoint expects: "user" / "assistant" for turns produced by the page, and
// "system" for the persona line the caller prepends before sending.  `text` is
// plain text - the UI never renders markup.
struct Msg
{
  QString role;
  QString text;
};

// A rough token estimate; the real tokenizer belongs to the endpoint.
//
// Deliberately conservative in the direction that protects the request:
// East Asian text counts one token per character (a CJK character really is
// around one token), everything else is amortised at four characters per
// token.  Code points above U+2E7F are treated as CJK - that is the boundary
// where the common unified script blocks start, so it also catches kana,
// Hangul and the CJK punctuation ranges.  It is a heuristic, not a claim:
// the budget below is the same heuristic on both sides of the comparison.
inline int estimateTokens(const QString &text)
{
  int cjk = 0;
  int other = 0;
  for (int i = 0; i < text.size(); ++i)
  {
    const QChar ch = text.at(i);
    uint code = ch.unicode();
    if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
    {
      // One astral code point, counted once.  Everything above the BMP is far
      // past the CJK cut-off, so it lands in the one-token-per-glyph branch,
      // which is the safe direction for a budget.
      code = QChar::surrogateToUcs4(ch, text.at(i + 1));
      ++i;
    }
    if (code > 0x2E7F)
    {
      ++cjk;
    }
    else
    {
      ++other;
    }
  }
  return cjk + (other + 3) / 4; // ceil(other / 4)
}

// Drop the oldest turns until the whole payload fits the budget.
//
// `overheadTokens` is the cost of everything that is not history (the system
// persona plus request framing).  Turns are removed from the front, one at a
// time, and the newest turn is never dropped - dropping it would let the user
// send a message that arrives empty.  A non-positive budget is treated as
// "no trimming configured" and returns the history untouched rather than
// silently swallowing the conversation.
inline QVector<Msg> trimToBudget(const QVector<Msg> &history, int overheadTokens, int budgetTokens)
{
  if (budgetTokens <= 0)
  {
    return history;
  }

  QVector<Msg> kept = history;

  auto total = [&overheadTokens](const QVector<Msg> &msgs) {
    int sum = overheadTokens;
    for (const Msg &m : msgs)
    {
      sum += estimateTokens(m.text);
    }
    return sum;
  };

  while (kept.size() > 1 && total(kept) > budgetTokens)
  {
    kept.removeFirst();
  }
  return kept;
}

// The JSON body for a /chat/completions call.
//
// Only `model` and `messages` are sent here: no temperature and no tools.  The stream
// flag is intentionally absent from this pure builder - ChatClient::send() injects
// "stream": true at the transport layer (mirroring lite-harness, where the request-body
// builder never mentions stream), so this function stays a testable, side-effect-free
// shape of the payload.  The endpoint is the user's own (§13), so the base shape is the
// smallest one that endpoint accepts.
inline QByteArray buildChatBody(const QString &model, const QVector<Msg> &messages)
{
  QJsonArray turns;
  for (const Msg &m : messages)
  {
    QJsonObject turn;
    turn.insert(QStringLiteral("role"), m.role);
    turn.insert(QStringLiteral("content"), m.text);
    turns.append(turn);
  }

  QJsonObject root;
  root.insert(QStringLiteral("model"), model);
  root.insert(QStringLiteral("messages"), turns);

  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// ---------------------------------------------------------------------------
// Cross-session persistence (user decision 2026-12-14).  The conversation used
// to be memory-only, so a restart forgot her; "remembering the user" is one of
// the allowed operations of a companion (AGENTS.md positioning), and it needs
// the same kind of file the API key already has.  These two functions are the
// whole byte format: both sides stay here so the file on disk is exactly the
// shape the tests pin, and the file I/O itself lives in AppConfig next to
// model.key's (the same config/ directory, the same fail-soft behaviour).
//
// Still zero I/O in this header: the caller hands over bytes or takes bytes.
// ---------------------------------------------------------------------------

// The history file never grows without bound: this many newest turns survive a
// restart, the oldest are dropped (deliberate forgetting, in the direction of
// what she said last).  500 turns is several years of casual chatting.
constexpr int kMaxPersistedTurns = 500;

// Serialize the conversation for config/chat-history.json.  Newest last, like
// the in-memory history.  Turns beyond kMaxPersistedTurns are dropped from the
// FRONT here as well, so a caller that forgot to trim cannot write a file that
// loadFromJson() would then silently shorten again.
inline QByteArray persistToJson(const QVector<Msg> &history)
{
  QJsonArray turns;
  const int first = (history.size() > kMaxPersistedTurns) ? history.size() - kMaxPersistedTurns : 0;
  for (int i = first; i < history.size(); ++i)
  {
    QJsonObject turn;
    turn.insert(QStringLiteral("role"), history.at(i).role);
    turn.insert(QStringLiteral("text"), history.at(i).text);
    turns.append(turn);
  }

  QJsonObject root;
  root.insert(QStringLiteral("version"), 1);
  root.insert(QStringLiteral("turns"), turns);
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// The read side is fail-soft, like the config document: anything that does not
// parse to the expected shape comes back as an EMPTY history rather than an
// error -- a hand-mangled or truncated file must never block the pet from
// talking.  Per-entry rules: an entry that is not an object, or whose role is
// not one of the three roles the conversation actually stores, or whose text
// is not a string, is skipped; the valid rest still loads.  Newest-turn
// keeping applies on load too, so a hand-grown file is clamped the same way a
// written one is.
inline QVector<Msg> loadFromJson(const QByteArray &bytes)
{
  QVector<Msg> history;
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);
  if (!doc.isObject())
  {
    return history;
  }
  const QJsonValue turnsValue = doc.object().value(QStringLiteral("turns"));
  if (!turnsValue.isArray())
  {
    return history;
  }
  const QJsonArray turns = turnsValue.toArray();
  history.reserve(turns.size());
  for (const QJsonValue &entry : turns)
  {
    if (!entry.isObject())
    {
      continue;
    }
    const QJsonObject object = entry.toObject();
    const QString role = object.value(QStringLiteral("role")).toString();
    const QJsonValue textValue = object.value(QStringLiteral("text"));
    const bool roleKnown = (role == QStringLiteral("user") || role == QStringLiteral("assistant") ||
                            role == QStringLiteral("system"));
    if (!roleKnown || !textValue.isString())
    {
      continue;
    }
    history.append({role, textValue.toString()});
  }
  if (history.size() > kMaxPersistedTurns)
  {
    history.remove(0, history.size() - kMaxPersistedTurns);
  }
  return history;
}

} // namespace chathistory
