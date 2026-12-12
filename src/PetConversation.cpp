#include "PetConversation.h"

#include "AppConfig.h"
#include "ChatClient.h"
#include "behaviour/ActionTool.h"

#include <QStringList>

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

QString userRole() { return QStringLiteral("user"); }
QString assistantRole() { return QStringLiteral("assistant"); }

} // namespace

PetConversation::PetConversation(QObject *parent) : QObject(parent)
{
  client_ = new ChatClient(this);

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
    }
    emitToolCalls(fullText);
    setBusy(false);
    emit replySettled();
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
    emitToolCalls(client_->partialText());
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
  emit userTurn(text);

  chathistory::Msg persona;
  persona.role = QStringLiteral("system");
  persona.text = personaText();

  QVector<chathistory::Msg> withSystem;
  withSystem.reserve(history_.size() + 1);
  withSystem.append(persona);
  withSystem.append(chathistory::trimToBudget(history_,
                                              chathistory::estimateTokens(persona.text),
                                              appConfig::modelContextLen(8192)));

  const QByteArray body = chathistory::buildChatBody(appConfig::modelName(QStringLiteral("gpt-4o-mini")),
                                                    withSystem);

  setBusy(true);
  awaiting_ = true;
  // replyStarted comes after busy so a view that flips its composer into stop
  // mode is already ready when the assistant bubble appears.
  emit replyStarted();
  client_->send(baseUrl, appConfig::modelKey(), body, kRequestTimeoutMs);
}

void PetConversation::abort()
{
  if (!awaiting_) {
    return; // nothing in flight: a stop must not fabricate a turn
  }
  awaiting_ = false;

  // abort() detaches the reply, so no terminal signal arrives. partialText() is
  // preserved across the call, which is what makes the half-spoken reply
  // committable here.
  const QString spoken = client_->partialText();
  client_->abort();
  commitAssistant(spoken);
  emitToolCalls(spoken);
  setBusy(false);
  emit replySettled();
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
  }
}

void PetConversation::setDisplayActions(const QStringList &names)
{
  displayActions_ = names;
}

void PetConversation::appendSystemNote(const QString &text)
{
  if (!text.isEmpty()) {
    history_.append({QStringLiteral("system"), text});
    // Let the page park the note text: the 会话 chip's fold shows it (the raw
    // note is otherwise invisible to the user -- it rides to the model only).
    emit toolResultNote(text);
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
                           "结果会在你的下一轮以系统注记出现，本轮不要编造位置。");
  }
  // The third fixed tool (user request 2026-12-12): a real walk. Advertised
  // unconditionally -- unlike display it has no catalogue to wait for -- and
  // with the exact grammar spelled out, because the parser only resolves a
  // well-formed 方向,像素 pair. Horizontal only: no gait in this pack climbs.
  // The optional gait token (2026-12-12, user decision: model-selectable
  // speed) is taught with both choices spelled out -- anything else the model
  // writes there fails the whole call, so the wording shows the exact words.
  text += QStringLiteral("\n你也可以用 {{walk:方向,像素}} 让自己在桌面上走动一段："
                         "方向写「左」或「右」，像素是正整数距离，如 {{walk:左,150}}。"
                         "末尾可再加一段选步态：「走」（慢）或「跑」（快），"
                         "如 {{walk:右,300,跑}}，不写就是走。");
  return text;
}

void PetConversation::emitToolCalls(const QString &reply)
{
  // One parse per finished reply, on the full text only. A half-streamed block
  // is unresolvable by design, and the tools have no mid-flight state.
  const auto parsed = action_tool::parse(reply);
  for (const action_tool::Call &call : parsed.calls) {
    if (call.tool == QLatin1String(action_tool::kDisplayName)) {
      emit displayRequested(call.argument);
    } else if (call.tool == QLatin1String(action_tool::kWhereName)) {
      emit positionRequested();
    } else if (call.tool == QLatin1String(action_tool::kWalkName)) {
      // The parser already resolved the block, so this re-check is the
      // dispatch-side half of the same rule and cannot fail; guarding anyway
      // keeps walkRequested impossible to emit with an unvalidated triple.
      action_tool::WalkSpec spec;
      if (action_tool::walkSpec(call.argument, &spec)) {
        emit walkRequested(spec.direction, spec.distancePx, spec.run);
      }
    }
  }
}
