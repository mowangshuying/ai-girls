#pragma once

// Conversation window for the chat page (docs/ai娘设计.md §13: the pet can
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

} // namespace chathistory
