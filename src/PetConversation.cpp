#include "PetConversation.h"

#include "AppConfig.h"
#include "ChatClient.h"
#include "behaviour/ActionTool.h"

#include <QDate>
#include <QDateTime>
#include <QStringList>
#include <QTimer>

namespace {

// The persona sent as the first message of every request. Not a UI string: it is
// prompt text, so it stays out of tr() and out of the translation catalogue.
// Its wording is the boundary from AGENTS.md 项目定位 repeated back to the model.
const char kSystemPersona[] =
    "你是ai娘，一只桌面宠物女孩。你只能通过文字陪伴用户，表达情绪；"
    "你不能操作电脑，也不能获取外部内容。回答口语化、简短、温暖。";

// Idle ceiling for a streaming round: ChatClient restarts this on every chunk, so
// a reply that keeps trickling in is never cut off -- only a silent server is.
constexpr int kRequestTimeoutMs = 60000;

// Tool-loop ceiling per user turn (user decision 2026-12-12: lite-harness
// loop, cap 200). The loop ends on its own when a reply carries no call;
// the cap only catches a model that never stops calling.
constexpr int kMaxToolRounds = 200;

QString userRole() { return QStringLiteral("user"); }
QString assistantRole() { return QStringLiteral("assistant"); }

} // namespace

PetConversation::PetConversation(QObject *parent) : QObject(parent)
{
  client_ = new ChatClient(this);

  // The cross-session memory (user decision 2026-12-14): whatever she said last
  // run is back in the transcript before any view asks for it, so the first
  // bubble and the page both wake up already knowing the user. Fail-soft: an
  // absent or mangled file means an empty history, i.e. exactly what a first
  // launch looks like.
  history_ = appConfig::loadChatHistory();

  // The long-term memory ledger (user request 2026-12-15): whatever she has
  // learned about the user comes back before the first request is ever built,
  // so the injected system message is part of the very first turn.
  memoryItems_ = appConfig::loadMemory();

  // The daily sweep runs before the first request too (the machine may have
  // been off for days: events past their age are forgotten now, profiles
  // stay), then an hourly tick watches for the local day rolling over.
  lastMemorySweepDay_ = QDate::currentDate().toJulianDay();
  runDailyMemoryMaintenance();
  dailyMemorySweepTimer_ = new QTimer(this);
  dailyMemorySweepTimer_->setInterval(60 * 60 * 1000);
  connect(dailyMemorySweepTimer_, &QTimer::timeout, this, [this] {
    const int today = QDate::currentDate().toJulianDay();
    if (today != lastMemorySweepDay_) {
      lastMemorySweepDay_ = today;
      runDailyMemoryMaintenance();
    }
  });
  dailyMemorySweepTimer_->start();

  // The transport emits a run of textDelta then at most one terminal signal.
  // Connecting all of them here (before any send) lets the synchronous guard
  // failures inside ChatClient::send() emit replyFailed on the same call stack
  // without reaching a half-built turn.
  connect(client_, &ChatClient::textDelta, this, [this](const QString &delta) {
    if (!awaiting_) {
      return; // a settled or aborted turn has nowhere left to stream to
    }
    emit replyDelta(delta);
  });

  connect(client_, &ChatClient::streamFinished, this, [this](const QString &fullText) {
    if (!awaiting_) {
      return;
    }
    awaiting_ = false;
    // The client's full-text ledger is authoritative (it is the concatenation of
    // every delta), so history_ records what the model said, not what a bubble
    // happened to render.
    if (fullText.isEmpty()) {
      emit statusNotice(tr("模型没有返回内容。"));
    } else {
      commitAssistant(fullText);
      emit replyTextSettled(fullText);
    }
    bool anyCall = false;
    dispatchToolCalls(fullText, &anyCall);  // arms pendingTools_ before it emits
    emit replySettled();
    // The tool loop (user decision 2026-12-12, §13.2-D amended). The turn
    // ends when a reply carries no call -- that is the stop condition -- or
    // at the cap. busy_ stays true across the whole chain; the stop control
    // aborts it. display/walk are ASYNC: they report through toolFinished()
    // when they actually finish, and only then does the turn continue -- the
    // model never plans the next step against a trip still in flight.
    if (!anyCall || fullText.isEmpty()) {
      toolRounds_ = 0;
      pendingTools_ = 0;
      setBusy(false);
      return;
    }
    // A round whose calls were all refused has already reported every one of
    // them from inside its own signal, so the ledger can be back at zero before
    // this handler regains the stack; anything still counted is a performance or
    // a trip actually running on stage.
    if (pendingTools_ <= 0) {
      continueTurn();  // where-only rounds land here too: their note is already in the history
    }
  });

  connect(client_, &ChatClient::replyFailed, this, [this](const QString &reason) {
    if (!awaiting_) {
      return;
    }
    awaiting_ = false;
    // The user's turn always stays in the transcript, and so does whatever the
    // pet managed to say before the failure (user decision): a half-spoken
    // sentence is remembered rather than erased.
    commitAssistant(client_->partialText());
    if (!client_->partialText().isEmpty()) {
      emit replyTextSettled(client_->partialText());
    }
    // Deliberately no dispatchToolCalls() here: a round that fell over executes
    // no tool. The half-written block stays in the history as what it is -- words
    // she never got to act on -- and the loop ends instead of continuing on a
    // result nobody produced.
    toolRounds_ = 0;
    pendingTools_ = 0;
    setBusy(false);
    emit replySettled();
    emit statusNotice(tr("发送失败：%1").arg(reason));
  });
}

void PetConversation::send(const QString &text)
{
  if (text.isEmpty()) {
    return;
  }
  if (busy_) {
    return; // one request at a time
  }

  // The gate from §13: no configured endpoint means no network traffic and no
  // change of state. Checked before anything is written to the transcript, so the
  // pet never claims to have said something that could not go anywhere.
  const QString baseUrl = appConfig::modelUrl(QString());
  if (baseUrl.isEmpty()) {
    emit sendRejected(text);
    emit statusNotice(tr("还没有配置模型地址：请先在「设置 → 模型」填写地址、密钥与模型名称。"));
    return;
  }

  history_.append({userRole(), text});
  persistHistory_();
  emit userTurn(text);
  toolRounds_ = 0;
  pendingTools_ = 0;

  const QByteArray body = buildRequestBody();
  setBusy(true);
  awaiting_ = true;
  // replyStarted comes after busy so a view that flips its composer into stop
  // mode is already ready when the assistant bubble appears.
  emit replyStarted();
  client_->send(baseUrl, appConfig::modelKey(), body, kRequestTimeoutMs);
}

QByteArray PetConversation::buildRequestBody() const
{
  chathistory::Msg persona;
  persona.role = QStringLiteral("system");
  persona.text = personaText();

  QVector<chathistory::Msg> withSystem;
  withSystem.reserve(history_.size() + 2);
  withSystem.append(persona);

  // The long-term memory rides right behind the persona (user request
  // 2026-12-15): the profile block first, then the newest notes. An empty
  // ledger injects nothing -- the request is byte-identical to the shape it
  // had before the memory layer existed. Its tokens count as overhead, so a
  // big ledger trims the transcript a little harder, never overflows.
  int overhead = chathistory::estimateTokens(persona.text);
  const QString memText = memory::injectionText(memoryItems_, memory::kMaxInjectedNotes,
                                                QDateTime::currentSecsSinceEpoch());
  if (!memText.isEmpty()) {
    chathistory::Msg mem;
    mem.role = QStringLiteral("system");
    mem.text = memText;
    withSystem.append(mem);
    overhead += chathistory::estimateTokens(memText);
  }

  withSystem.append(chathistory::trimToBudget(history_,
                                              overhead,
                                              appConfig::modelContextLen(8192)));

  return chathistory::buildChatBody(appConfig::modelName(QStringLiteral("gpt-4o-mini")),
                                    withSystem);
}

void PetConversation::sendContinuation()
{
  // No user turn is added: the history already holds the assistant reply with
  // its {{where}} block and the system note the where handler appended, so the
  // model sees what it asked and what it got. busy_ is still true from the
  // turn that opened this chain.
  awaiting_ = true;
  emit replyStarted();
  client_->send(appConfig::modelUrl(QString()), appConfig::modelKey(),
                buildRequestBody(), kRequestTimeoutMs);
}

void PetConversation::abort()
{
  // The stop covers the whole chain, not just the bytes on the wire. Between one
  // round settling and the next starting, awaiting_ is false while busy_ is still
  // true -- she is mid-performance or mid-trip -- and the old !awaiting_ guard
  // made the stop button a no-op exactly there, so the chain kept talking after
  // the user asked her to stop.
  if (!busy_ && !awaiting_) {
    return; // nothing in flight: a stop must not fabricate a turn
  }
  const bool midStream = awaiting_;
  awaiting_ = false;
  toolRounds_ = 0;
  pendingTools_ = 0;
  // abort() detaches the reply, so no terminal signal arrives. partialText() is
  // preserved across the call, which is what makes the half-spoken reply
  // committable here.
  const QString spoken = client_->partialText();
  client_->abort();
  if (midStream) {
    commitAssistant(spoken);
    if (!spoken.isEmpty()) {
      emit replyTextSettled(spoken);
    }
    // No tool dispatch on a stopped round either: the user asked for this turn to
    // end, so a half-written {{walk:…}} must not still move the window.
    setBusy(false);
    emit replySettled();
  } else {
    // A chain stopped between rounds. Its reply is already in the history and
    // already settled on screen; committing or settling it again would double the
    // turn, because a view with no live bubble renders history.last() as a catch-up.
    setBusy(false);
  }
  emit statusNotice(tr("已停止。"));
}

void PetConversation::setBusy(bool busy)
{
  if (busy_ == busy) {
    return;
  }
  busy_ = busy;
  emit busyChanged(busy);
}

void PetConversation::commitAssistant(const QString &text)
{
  if (!text.isEmpty()) {
    history_.append({assistantRole(), text});
    persistHistory_();
  }
}

void PetConversation::persistHistory_()
{
  // Synchronous and small, and there is no flush-later: the pet can be killed
  // from the tray at any moment. A failed write logs its path only and the
  // conversation goes on from memory.
  appConfig::saveChatHistory(history_);
}

void PetConversation::sayProactive(const QString &text)
{
  if (text.isEmpty() || busy_) {
    return;  // a real reply in flight owns the moment; her own words wait
  }
  // Into the history first: the views read it through the same ledger the
  // requests are built from, so the next request sees the line she said.
  history_.append({assistantRole(), text});
  persistHistory_();
  // Then the standard reply chain, replayed synchronously -- the same order
  // the stream-finish path uses (commit, spoken, settled), with the delta
  // carrying the whole line at once. Nothing sets busy_: no request is in
  // flight, and the stop control has nothing to stop.
  emit replyStarted();
  emit replyDelta(text);
  emit replyTextSettled(text);
  emit replySettled();
}

void PetConversation::setDisplayActions(const QStringList &names)
{
  displayActions_ = names;
}

void PetConversation::appendSystemNote(const QString &text, bool quiet)
{
  if (!text.isEmpty()) {
    history_.append({QStringLiteral("system"), text});
    persistHistory_();
    if (!quiet) {
      // Let the page park the note text: the 会话 chip's fold shows it (the
      // raw note is otherwise invisible to the user -- it rides to the model
      // only).
      emit toolResultNote(text);
    }
  }
}

QString PetConversation::personaText() const
{
  QString text = QString::fromUtf8(kSystemPersona);
  if (!displayActions_.isEmpty()) {
    // The display tool (docs §13.2-D, user decision 2026-12-10): ONE fixed tool
    // with its catalogue spelled out, so the model can only pick names that
    // exist. Byte-stable across turns like the rest of the persona -- the names
    // come from the manifest, never from the model or from a menu click.
    text += QStringLiteral("\n\n你可以用 {{display:动作名}} 让自己当场做出一个动作。"
                           "动作名必须从这个清单里选：");
    text += displayActions_.join(QStringLiteral("、"));
    text += QStringLiteral("。每次回复最多写一个调用，调用写在回复文字里。");
    // The second fixed tool: self-position (docs §13.2-D). The result comes
    // back as a system note on the NEXT turn -- saying so keeps the model from
    // inventing a position inside the same reply it called from.
    text += QStringLiteral("\n你也可以用 {{where}} 查看自己当前坐在桌面的什么位置："
                           "调用后你的位置会以系统注记自动提供，不要编造位置。");
    // The loop contract: every tool's result comes back as a system note and
    // the turn continues automatically, so the model plans in steps and says
    // so when it is done.
    text += QStringLiteral("\n你每次调用工具后，执行结果都会以系统注记自动告诉你，"
                           "你可以据此继续下一步；事情做完后，用不带任何工具调用的一句话收尾。");
  }
  // The third fixed tool (user request 2026-12-12): a real walk. Advertised
  // unconditionally -- unlike display it has no catalogue to wait for -- and
  // with the exact grammar spelled out, because the parser only resolves a
  // well-formed 方向,像素 pair. The gait token works on every direction (2026-12-12
  // user decision: no floating -- vertical trips walk or run with the same tiers).
  // The walk tool, described the way a tool schema would (there is no
  // schema: the persona is the only description surface, user request
  // 2026-12-12): what it does, every parameter, its limits, and what
  // comes back.
  text += QStringLiteral(
      "\n【工具 walk】让自己在桌面上真实地移动一段。格式 {{walk:方向,像素[,步态]}}："
      "方向写「左」「右」「上」或「下」；像素是要移动的距离（正整数，1 像素≈很小一步，"
      "横穿整个屏幕通常是一千多像素）；步态可选「走」（慢，约每秒一百像素）或「跑」（快，约为走的三倍），"
      "不写就是走。例如 {{walk:左,150}}、{{walk:右,300,跑}}。"
      "她走到屏幕边缘就会停下，不会超出工作区；同一条回复里可以写多个 walk，会按顺序依次走完。"
      "每段走完后系统会自动告诉你实际走了多少、停在哪（桌面坐标与屏幕工作区范围），"
      "请据此确认是否到达目标，没到就继续规划下一段，到了就收尾。");
  // The fourth and fifth fixed tools (user request 2026-12-15): the long-term
  // memory layer. remember stores an event, profile stores a stable trait
  // about the user; both land in the ledger behind config/memory.json and come
  // back injected behind the persona on every later request. Advertised
  // unconditionally -- like walk, they have no catalogue to wait for. The
  // wording keeps to the memory layer's own boundary: she records what the
  // user told her, never what she can read elsewhere (there is nowhere else).
  text += QStringLiteral(
      "\n\u3010\u5de5\u5177 remember\u3011\u628a\u503c\u5f97\u957f\u671f\u8bb0\u4f4f\u7684\u4e8b\u5199\u8fdb\u8bb0\u5fc6\u3002"
      "\u683c\u5f0f\uff1a{{remember:\u5185\u5bb9}}\uff0c\u5185\u5bb9\u4e00\u53e5\u8bdd\u3002"
      "\u53ea\u8bb0\u7528\u6237\u660e\u786e\u544a\u8bc9\u4f60\u7684\u3001\u6216\u660e\u786e\u8868\u73b0\u51fa\u7684\u4e8b\uff1b"
      "\u5df2\u7ecf\u77e5\u9053\u7684\u4e8b\u4e0d\u8981\u91cd\u590d\u8bb0\u3002"
      "\u7ed3\u679c\u4f1a\u4ee5\u7cfb\u7edf\u6ce8\u8bb0\u544a\u8bc9\u4f60\u3002");
  text += QStringLiteral(
      "\n\u3010\u5de5\u5177 profile\u3011\u628a\u5173\u4e8e\u7528\u6237\u7684\u7a33\u5b9a\u753b\u50cf\u5199\u8fdb\u6863\u6848"
      "\uff08\u600e\u4e48\u79f0\u547c\u3001\u559c\u597d\u3001\u4e60\u60ef\u8fd9\u7c7b\u957f\u671f\u4e0d\u53d8\u7684\u4e8b\uff09\u3002"
      "\u683c\u5f0f\uff1a{{profile:\u5185\u5bb9}}\u3002"
      "\u4e0e remember \u7684\u533a\u522b\uff1aprofile \u8bb0\u957f\u671f\u4e0d\u53d8\u7684\u7528\u6237\u753b\u50cf\uff0c"
      "remember \u8bb0\u53d1\u751f\u8fc7\u7684\u4e8b\u3002");
  return text;
}

void PetConversation::toolFinished()
{
  // A report that arrives after the turn already ended (abort, failure) or
  // belongs to no round is ignored -- the flag pair below is the whole guard.
  // Draining the ledger in the middle of dispatchToolCalls() must not start the
  // next round either: that one belongs to the caller, after the reply settles.
  if (!busy_ || pendingTools_ <= 0) {
    return;
  }
  if (--pendingTools_ == 0 && !dispatchingTools_) {
    continueTurn();
  }
}

void PetConversation::continueTurn()
{
  if (toolRounds_ >= kMaxToolRounds) {
    toolRounds_ = 0;
    setBusy(false);
    return;
  }
  ++toolRounds_;
  sendContinuation();
}

void PetConversation::runDailyMemoryMaintenance()
{
  // The forgetting half of the maintenance sweep: events past their age are
  // dropped (what consolidated into the profile stays, who the user is does
  // not go stale). Only writes when something actually aged out -- a clean
  // sweep leaves the file untouched.
  const auto swept = memory::expireOldNotes(memoryItems_,
                                            QDateTime::currentSecsSinceEpoch(),
                                            memory::kNoteMaxAgeDays);
  if (swept.size() != memoryItems_.size()) {
    memoryItems_ = memory::maintain(swept);
    appConfig::saveMemory(memoryItems_);
  }
}

void PetConversation::rememberCall(const QString &text, bool asProfile)
{
  // The parser only hands over non-empty arguments. Clamping and single-line
  // normalization happen here so the receipt quotes exactly what got stored
  // (memory::maintain clamps again on the way to disk, but by then the ledger
  // entry and the receipt must already agree).
  const QString stored = memory::safeTruncate(memory::normalizeLine(text), memory::kMaxItemChars);
  if (stored.isEmpty()) {
    return;  // unreachable through the parser; kept for defence
  }
  const QString kind = QString::fromLatin1(asProfile ? memory::kKindProfile : memory::kKindNote);
  bool exists = false;
  for (memory::Item &it : memoryItems_) {
    if (it.kind == kind && it.text == stored) {
      exists = true;
      it.hits += 1;  // a repeated sighting is emphasis: the consolidation counter
      break;
    }
  }
  if (!exists) {
    memory::Item item;
    item.kind = kind;
    item.text = stored;
    item.created = QDateTime::currentSecsSinceEpoch();
    memoryItems_.append(item);
  }
  memoryItems_ = memory::maintain(memoryItems_);

  // The consolidation half: a note emphasized enough times becomes a profile
  // entry -- what kept being said is who the user is. Promoted first, so the
  // model reads the promotion before the plain receipt.
  QString promoted;
  const auto candidates = memory::consolidationCandidates(memoryItems_, memory::kConsolidateHits);
  if (!candidates.isEmpty()) {
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const memory::Item &c : candidates) {
      memory::Item entry;
      entry.kind = QString::fromLatin1(memory::kKindProfile);
      entry.text = c.text;
      entry.created = now;
      entry.hits = c.hits;
      memoryItems_.append(entry);
      if (!promoted.isEmpty()) {
        promoted += QStringLiteral("、");
      }
      promoted += c.text;
    }
    memoryItems_ = memory::maintain(memoryItems_);
  }
  appConfig::saveMemory(memoryItems_);

  if (!promoted.isEmpty()) {
    appendSystemNote(tr("（系统注记：这句话你已经说过 %1 次，我把它记进对你的档案了：%2）")
                         .arg(memory::kConsolidateHits)
                         .arg(promoted));
  }
  if (!exists) {
    appendSystemNote(asProfile ? tr("（系统注记：已记入用户档案：%1）").arg(stored)
                               : tr("（系统注记：已记住：%1）").arg(stored));
  } else {
    appendSystemNote(tr("（系统注记：这条我已经记着了：%1）").arg(stored));
  }
}

void PetConversation::dispatchToolCalls(const QString &reply, bool *anyCall)
{
  // One parse per finished reply, on the full text only. A half-streamed block
  // is unresolvable by design, and the tools have no mid-flight state.
  const auto parsed = action_tool::parse(reply);
  // Pass one counts and settles the ledger; pass two hands the calls out. The
  // order is the whole fix: display and walk report when they actually finish,
  // but a REFUSAL reports from inside its own signal, so a ledger armed after the
  // dispatch loop is armed too late for every call that was refused -- and the
  // leftover count kept busy_ true with no way to drain it.
  bool calledAnyTool = false;
  int asyncTools = 0;
  for (const action_tool::Call &call : parsed.calls) {
    if (call.tool == QLatin1String(action_tool::kDisplayName)) {
      calledAnyTool = true;
      ++asyncTools;  // reports when the performance ends (or right away if refused)
    } else if (call.tool == QLatin1String(action_tool::kWhereName)) {
      calledAnyTool = true;  // synchronous: its note is in the history on return
    } else if (call.tool == QLatin1String(action_tool::kWalkName)) {
      // The parser already resolved the block, so this re-check is the
      // dispatch-side half of the same rule and cannot fail; guarding anyway
      // keeps walkRequested impossible to emit with an unvalidated tuple.
      action_tool::WalkSpec spec;
      if (action_tool::walkSpec(call.argument, &spec)) {
        calledAnyTool = true;
        ++asyncTools;  // reports when the trip ends (or right away if refused)
      }
    } else if (call.tool == QLatin1String(action_tool::kRememberName)) {
      calledAnyTool = true;  // synchronous: its receipt note is in the history on return
    } else if (call.tool == QLatin1String(action_tool::kProfileName)) {
      calledAnyTool = true;  // synchronous, same pattern as remember
    }
  }
  if (anyCall) {
    *anyCall = calledAnyTool;
  }
  pendingTools_ = asyncTools;
  if (!calledAnyTool) {
    return;
  }
  // While this loop runs, a report that drains the ledger must not start the next
  // round: the reply these calls belong to has not been settled on screen yet.
  // The caller picks that round up once the loop is over.
  dispatchingTools_ = true;
  for (const action_tool::Call &call : parsed.calls) {
    if (call.tool == QLatin1String(action_tool::kDisplayName)) {
      emit displayRequested(call.argument);
    } else if (call.tool == QLatin1String(action_tool::kWhereName)) {
      emit positionRequested();
    } else if (call.tool == QLatin1String(action_tool::kWalkName)) {
      action_tool::WalkSpec spec;
      if (action_tool::walkSpec(call.argument, &spec)) {
        emit walkRequested(spec.dx, spec.dy, spec.distancePx, spec.run);
      }
    } else if (call.tool == QLatin1String(action_tool::kRememberName)) {
      rememberCall(call.argument, false);
    } else if (call.tool == QLatin1String(action_tool::kProfileName)) {
      rememberCall(call.argument, true);
    }
  }
  dispatchingTools_ = false;
}
