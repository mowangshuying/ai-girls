#pragma once

#include "behaviour/ChatHistory.h"

#include <QObject>
#include <QStringList>
#include <QVector>

class ChatClient;

// The one conversation the pet has. Both surfaces are views of it: the 会话 page
// inside the main window and the speech bubble over the pet's head.
//
// This exists so "the pet remembers you" means one thing rather than two. Before
// it, each surface kept its own QVector of turns, so what you told the pet in the
// bubble was invisible to the page -- a companion with two unrelated brains. The
// history is still memory-only (docs/ai娘设计.md §13: a cross-session log would
// need files, and files are out of bounds), and it is still a single session.
//
// Everything that decides *whether and what* to send lives here:
//   * the §13 gate -- an empty pet/modelUrl means no request and no state change,
//     and the draft is handed back to whoever typed it;
//   * one request at a time (a second send while busy is dropped, not queued);
//   * the system persona and the context-budget trim;
//   * what gets committed to history, including a half-spoken reply (user
//     decision: the pet remembers how far it got rather than losing the sentence).
//
// Views only render. They never talk to ChatClient and never touch appConfig.
class PetConversation : public QObject
{
  Q_OBJECT

public:
  explicit PetConversation(QObject *parent = nullptr);

  // The turns shown as bubbles, oldest first, without the system persona. Views
  // that appear later (opening the page after talking in the bubble) read this to
  // catch up; it is the same vector the request body is built from.
  const QVector<chathistory::Msg> &history() const { return history_; }
  bool isBusy() const { return busy_; }

  // The display tool's catalogue (docs/ai娘设计.md §13.2-D, user decision
  // 2026-12-10): the CJK action names the model may call with
  // `{{display:动作名}}`. Set once by Pet from its ActionLibrary, before the
  // first send; the persona is rebuilt per request, so the very first turn
  // already carries it. An empty catalogue (no library loaded) means the
  // persona advertises no tool, while the parser still runs fail-closed: a
  // call nobody can resolve simply never emits.
  void setDisplayActions(const QStringList &names);

  // Appends a tool-result note as a "system" turn. This is the only result
  // channel the tools have (display has none; where's is this note):
  // the note rides along with the NEXT request, no second request is fired and
  // no turn continues automatically. Views skip the role; the budget trim
  // treats the note like any other turn, so a stale position ages out.
  void appendSystemNote(const QString &text);

public slots:
  // Sends one turn. Silently drops an empty text or a send while a reply is in
  // flight; otherwise emits, in order, either sendRejected+statusNotice (no
  // endpoint) or userTurn, busyChanged(true), replyStarted and then the stream.
  void send(const QString &text);

  // Cancels the reply in flight. The client emits nothing for a user abort, so
  // this is the only place the stopped state is finalised: the partial text is
  // committed to history, then replySettled/busyChanged(false)/statusNotice follow.
  // A no-op when nothing is in flight.
  void abort();

signals:
  void userTurn(const QString &text);
  void replyStarted();
  void replyDelta(const QString &delta);
  // The model asked -- through the one fixed `{{display:...}}` block in its
  // reply -- to perform one of her own actions. The argument is the RAW name as
  // written; resolving it against the action catalogue (and deciding to play)
  // is Pet's job. Emitted at most once per settled reply, after
  // commitAssistant: the transcript keeps the block verbatim, so the model sees
  // next turn what it called this turn.
  void displayRequested(const QString &action);
  // The model asked -- through the fixed `{{where}}` block -- where the
  // pet sits on the desktop. The pet's own geometry is the data source (§13:
  // self-knowledge, not world-reading); Pet reads it and appends a system note
  // via appendSystemNote(), so the model sees the result on its NEXT turn. No
  // second request is fired and no turn continues automatically.
  void positionRequested();
  // The model asked -- through the fixed `{{walk:方向,像素[,步态]}}` block --
  // to walk a real distance across the desktop (user request 2026-12-12). The
  // triple is already validated by the parser: direction is -1 left / +1
  // right, distancePx is positive, run selects the fast tier (false = the
  // slow stroll, the default when the call names no gait). Self-motion is the
  // §13.1 whitelist -- moving her own window. No result channel: the walk
  // itself is the visible answer.
  void walkRequested(int direction, int distancePx, bool run);
  // Emitted by appendSystemNote: the text a tool produced this turn (currently
  // only where's position note). The 会话 page parks it and shows it in
  // the call chip's fold once the turn settles -- without this the user would
  // never see what the model learned from the call.
  void toolResultNote(const QString &text);
  // The assistant turn is over, however it ended: finished, failed or stopped.
  // Views finalise whatever they have on screen; the text that belongs in history
  // was already committed here.
  void replySettled();
  // One request at a time was violated, or the endpoint is not configured: the
  // view should hand the draft back to its composer.
  void sendRejected(const QString &text);
  void busyChanged(bool busy);
  // A quiet line of status text (§13: failures never arrive as a dialog). The
  // strings are already translated; a view that shows an older language's line is
  // honest, rewriting it would need a stored key.
  void statusNotice(const QString &text);

private:
  void setBusy(bool busy);
  void commitAssistant(const QString &text);
  // The persona is prompt text (never tr()): the fixed boundary wording plus,
  // once a catalogue is set, the tool advertisement with its names.
  QString personaText() const;
  // One parse per finished reply, on the full text only. display calls forward
  // to displayRequested; where calls forward to positionRequested; walk calls
  // forward to walkRequested.
  void emitToolCalls(const QString &reply);

  QVector<chathistory::Msg> history_;
  ChatClient *client_ = nullptr;
  bool busy_ = false;
  QStringList displayActions_;
  // True between replyStarted and the terminal outcome. Guards every client
  // signal: a late delta or a stray terminal from a turn that was already
  // settled (or aborted) must not open a second assistant turn.
  bool awaiting_ = false;
};
