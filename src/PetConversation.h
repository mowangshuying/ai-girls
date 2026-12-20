#pragma once

#include "behaviour/ChatHistory.h"
#include "behaviour/Memory.h"

#include <QObject>
#include <QStringList>
#include <QVector>

class ChatClient;
class QTimer;
namespace webfetch { class Request; }

// The one conversation the pet has. Both surfaces are views of it: the 会话 page
// inside the main window and the speech bubble over the pet's head.
//
// This exists so "the pet remembers you" means one thing rather than two. Before
// it, each surface kept its own QVector of turns, so what you told the pet in the
// bubble was invisible to the page -- a companion with two unrelated brains. The
// history persists across sessions now (user decision 2026-12-14): it is loaded
// from config/chat-history.json in the constructor and saved back through
// appConfig on every change, the newest chathistory::kMaxPersistedTurns turns
// surviving (deliberate forgetting in the direction of what she said last).
// Within a run it is still a single session.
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
  // D-23 (2026-12-17): the pet's own status line, for callers outside this class
  // (the voice pipeline lives on Pet). Both surfaces consume statusNotice -- the
  // bubble with its dwell extension, the 会话 page with its own label -- so a TTS
  // failure behind a hidden bubble is no longer silent. An empty text clears.
  void postStatus(const QString &text) { emit statusNotice(text); }

  // The display tool's catalogue (docs/ai-girls-design.md §13.2-D, user decision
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
  // `quiet` keeps the note for the model only: the 会话 page's chip fold
  // pairing stays reserved for where's position note (a single parked slot),
  // so display/walk result notes ride into history without touching it.
  void appendSystemNote(const QString &text, bool quiet = false);

  // Async tool completion (user report 2026-12-12: the next command must not
  // arrive while she is still moving). display and walk report here when they
  // actually finish -- a performance or a trip takes seconds -- and only when
  // every tool of the round has reported does the turn continue. A refused
  // call reports immediately.
  void toolFinished();

  // P2-4 (2026-12-17): which surface handed the text over. A rejection (no
  // endpoint configured) goes back to the composer it came from and nowhere
  // else -- the page and the bubble used to write each other's drafts. Lives
  // here, not inside the slots block: moc rejects anything but functions there.
  enum class Surface { Bubble, Page };

public slots:
  // Sends one turn. Silently drops an empty text or a send while a reply is in
  // flight; otherwise emits, in order, either sendRejected+statusNotice (no
  // endpoint) or userTurn, busyChanged(true), replyStarted and then the stream.
  void send(const QString &text, Surface surface = Surface::Page);

  // Cancels the reply in flight. The client emits nothing for a user abort, so
  // this is the only place the stopped state is finalised: the partial text is
  // committed to history, then replySettled/busyChanged(false)/statusNotice follow.
  // A no-op when nothing is in flight.
  void abort();

  // She speaks up on her own (user request 2026-12-15: proactive speech, the
  // local-corpus version -- zero network, one pre-decided line). The line
  // enters the history like any assistant turn (she said it, she remembers it)
  // and then rides the SAME signal chain a streamed reply uses --
  // replyStarted/replyDelta/replyTextSettled/replySettled -- so both views and
  // the speaker render it with zero special-casing. Dropped while a real
  // reply is in flight: her own words never interrupt the conversation.
  void sayProactive(const QString &text);

  // Pops the FIRST pending follow-up note (2026-12-15): clears its flag,
  // saves the ledger and returns the text -- the caller asks after it in her
  // own words. Empty when nothing waits. Pet's proactive path calls both of
  // these from behind the confidence gate (hasPendingFollowUp feeds the
  // context, takeFollowUp pops the entry once she has spoken).
  QString takeFollowUp();
  bool hasPendingFollowUp() const;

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
  // tuple is already validated by the parser: (dx, dy) is a unit direction
  // (-1/0/+1 on exactly one axis; up is -y because screen y grows downward),
  // distancePx is positive, run selects the fast tier for every direction
  // (no floating: vertical trips walk or run, 2026-12-12). Self-motion
  // is the §13.1 whitelist -- moving her own window. No result channel: the
  // walk itself is the visible answer.
  void walkRequested(int dx, int dy, int distancePx, bool run);
  // Emitted by appendSystemNote: the text a tool produced this turn (currently
  // only where's position note). The 会话 page parks it and shows it in
  // the call chip's fold once the turn settles -- without this the user would
  // never see what the model learned from the call.
  void toolResultNote(const QString &text);
  // The assistant turn is over, however it ended: finished, failed or stopped.
  // Views finalise whatever they have on screen; the text that belongs in history
  // was already committed here.
  void replySettled();
  // The settled assistant text, for the voice path (2026-12-12): the same
  // words commitAssistant stored -- the full reply, or the partial words of a
  // stopped one. Emitted after the history write, before replySettled; empty
  // never arrives. Pet speaks this aloud when the speaker control is on.
  void replyTextSettled(const QString &text);
  // One request at a time was violated, or the endpoint is not configured: the
  // view should hand the draft back to its composer.
  void sendRejected(const QString &text, Surface surface);
  void busyChanged(bool busy);
  // A quiet line of status text (§13: failures never arrive as a dialog). The
  // strings are already translated; a view that shows an older language's line is
  // honest, rewriting it would need a stored key.
  void statusNotice(const QString &text);

private:
  void setBusy(bool busy);
  void commitAssistant(const QString &text);
  // Writes the whole history to config/chat-history.json through appConfig.
  // Called after every mutation of history_ (a user turn, an assistant commit,
  // a tool note): the pet can be killed from the tray at any moment, so there
  // is no flush-later. Synchronous and small; failures log the path only.
  void persistHistory_();
  // The fetch tool call (user ruling 2026-12-17, docs §13.2-D): starts one
  // async web request (behaviour/WebRules.h owns every judgment), arms the
  // pendingTools_ ledger through the dispatcher, and reports the receipt --
  // or the "Error: " failure line -- as a QUIET system note (walk/display's
  // channel: the model reads it next turn, the 会话 page's chip fold keeps
  // its semantics text) followed by toolFinished().
  void fetchCall(const QString &url);
  // The long-term memory write path (user request 2026-12-15): one
  // {{remember:}}/{{profile:}} call, already resolved by the parser. The text
  // is clamped to a single short line, deduped against the ledger, appended,
  // maintained and saved through appConfig, and the receipt rides back as a
  // system note -- the where pattern, so the model sees on its NEXT turn what
  // it stored and the 会话 page's chip fold shows it too. Synchronous: it
  // arms no async ledger. A repeated sighting bumps the item's consolidation
  // counter; enough repetitions promote the note into the profile, and the
  // promotion is spoken too.
  void rememberCall(const QString &text, bool asProfile);
  // The daily sweep (maintenance's service half): notes past kNoteMaxAgeDays
  // expire, profiles stay, unknown age stays. Runs once right after the
  // ledger is loaded (covering the days the machine was off) and again
  // whenever the local day rolls over mid-run, checked hourly by
  // dailyMemorySweepTimer_.
  void runDailyMemoryMaintenance();
  // The LLM auto-extraction (user request 2026-12-15, the
  // MemoryMaintenanceService idea): every kExtractInterval user turns, ONE
  // ordinary request on the DEDICATED extract client distills the recent
  // transcript into memory-ledger entries. Same §13 gate as send(): no
  // endpoint, no request. The merge is SILENT -- no receipt, no transcript
  // write, failures only log: the user never asked for this request.
  void maybeExtractMemories();
  // The silent ledger merge for extracted entries: same clamp/dedupe/hits/
  // consolidation/maintain/save path as rememberCall, minus every word spoken.
  void mergeExtractedItems(const QVector<memory::Item> &extracted);
  // The extraction request: the tail window of the shared history plus the
  // fixed task instruction as the last (tail-injected) system message. No
  // persona -- this is a distillation job, not a conversation.
  QByteArray buildExtractRequestBody() const;
  // The refinement request (2026-12-15, the applyCompression rule): the WHOLE
  // ledger as JSON plus the rewrite instruction -- no raw chat, the job is to
  // audit and compact what is already remembered, not to read the transcript.
  QByteArray buildRefineRequestBody() const;
  // Applies a rewritten ledger behind the three compression guards
  // (memory::refineVerdict): more entries, no fewer characters or a lost
  // profile reject the WHOLE rewrite silently and the ledger stays untouched.
  // Accepted, created/hits/followup are carried over from the surviving
  // entries by text; brand-new texts stamp fresh. Silent, like every merge.
  void applyRefinedLedger(const QVector<memory::Item> &refined);
  // The persona is prompt text (never tr()): the fixed boundary wording plus,
  // once a catalogue is set, the tool advertisement with its names.
  QString personaText() const;
  // One parse per finished reply, on the full text only. display calls forward
  // to displayRequested (the first streamedDisplays_ of them were already
  // dispatched mid-stream and are skipped here); where calls forward to
  // positionRequested; walk calls forward to walkRequested. Adjusts
  // pendingTools_ with the REMAINING async count BEFORE it emits anything:
  // a refusal reports from inside its own signal, and a report that finds an
  // empty ledger is dropped by toolFinished(), which used to leave the count
  // stuck above zero for the rest of the process -- send() is gated on busy_
  // and abort() was gated on awaiting_, so one refused call silenced the pet
  // permanently. The ledger is DELTA-accounted since streaming dispatch
  // (2026-12-17): it already holds the streamed arms minus mid-stream reports,
  // so an absolute assignment would double-count a performance that reported
  // during the stream and stall the loop on a count that never drains.
  // `anyCall` says whether the reply carried any call at all, which is the
  // loop's continue signal.
  void dispatchToolCalls(const QString &reply, bool *anyCall);
  // The streaming half of the display tool (user ruling 2026-12-17, 边做动作
  // 边说话): scans the accumulated stream text and dispatches every display
  // call whose closing brace has landed, the moment it lands -- she acts while
  // the words are still arriving. Fail-closed like the settle parse: an
  // unclosed block dispatches nothing, a malformed one stops the scan behind
  // it, and parse counts are monotonic over append-only text so this cursor
  // can never run ahead of what the settle pass finds.
  void dispatchStreamedDisplays();
  // One step of the loop: cap check, then the follow-up request.
  void continueTurn();
  // The lite-harness-style tool loop (user decision 2026-12-12, amends
  // §13.2-D): a reply that called any tool is followed by one more request
  // carrying the results (every tool appends a system note), and the turn
  // ends when a reply carries NO call -- or at kMaxToolRounds, whichever
  // comes first. The counter resets on every user send; abort ends the chain.
  void sendContinuation();
  // The request body shared by send() and sendContinuation(): persona plus
  // the budget-trimmed history.
  QByteArray buildRequestBody() const;

  QVector<chathistory::Msg> history_;
  ChatClient *client_ = nullptr;
  bool busy_ = false;
  // Continuation rounds used by the current user turn (see sendContinuation).
  int toolRounds_ = 0;
  // Async tools of the current round still running; the turn continues at 0.
  int pendingTools_ = 0;
  // True while a round's calls are being handed out. A refusal reports from
  // inside its own signal, and continueTurn() must not fire halfway through the
  // loop: the view has not settled the reply it belongs to yet.
  bool dispatchingTools_ = false;
  // The streaming display cursor (user ruling 2026-12-17): the accumulated
  // delta text of the round in flight, and how many display calls of this
  // round were already dispatched from it. Reset at every turn boundary
  // (send / settle / failure / abort); the settle parse reads the count
  // before the reset so the two dispatch passes always agree.
  QString streamedText_;
  int streamedDisplays_ = 0;
  QStringList displayActions_;
  // True between replyStarted and the terminal outcome. Guards every client
  // signal: a late delta or a stray terminal from a turn that was already
  // settled (or aborted) must not open a second assistant turn.
  bool awaiting_ = false;
  // The long-term memory ledger (user request 2026-12-15), loaded from
  // config/memory.json at construction and injected into every request after
  // the persona (memory::injectionText). Written through rememberCall().
  QVector<memory::Item> memoryItems_;
  // The daily-sweep clock: an hourly tick that watches for the local day
  // rolling over, plus the day the last sweep ran under.
  QTimer *dailyMemorySweepTimer_ = nullptr;
  int lastMemorySweepDay_ = 0;
  // The fetch tool (user ruling 2026-12-17, docs §13.2-D): the in-flight
  // web requests of the current round. fetch is ASYNC like display/walk --
  // it arms pendingTools_ and reports through toolFinished() when the
  // network settles; abort() cancels every live request and the callback
  // never fires (the zero-emit contract). Requests are parented to this
  // conversation, so destruction reaps them.
  QVector<webfetch::Request *> fetchRequests_;
  // The LLM auto-extraction (2026-12-15): a SECOND client (a background
  // extraction must never collide with a live reply), the settled-user-turn
  // counter, and the in-flight flag of one extraction run. Every
  // kRefineEvery-th run is a REFINEMENT instead: the whole ledger goes out for
  // audit-and-compact (2026-12-15, the applyCompression rule).
  ChatClient *extractClient_ = nullptr;
  int turnsSinceLastExtract_ = 0;
  bool extracting_ = false;
  int extractRunsSinceRefine_ = 0;
  bool extractRunIsRefine_ = false;
};
