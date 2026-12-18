#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QWidget>

class QLineEdit;
class MessageBubble;
class Pet;
class PetConversation;
class QPushButton;
class QTimer;
class QVBoxLayout;

// The speech bubble the pet talks through, floating over its own head.
//
// This is the surface the 对话 round button opens: a bubble with a single-line
// input, an expand affordance that hands a longer conversation to the 会话 page,
// and a send control. After a turn goes out the composer closes and only HER answer
// stays over the head -- the user's own line is not echoed here (user decision
// 2026-12-09: a desktop pet speaking to itself in two colours is a transcript, and
// a transcript is what the 会话 page is for). It still goes into the shared history,
// so the page shows both sides. The composer wears the same card surface as her
// reply: it is the pet's own input box, not one of her messages yet.
//
// Why a separate window and not a widget inside the sprite: the sprite is a
// WA_TranslucentBackground Qt::Tool window whose paintEvent owns every pixel of
// the character and is repainted at 12 fps, so text inside it would be redrawn by
// the animation tick and could not host a focused input. A sibling Qt::Tool window
// parented to the pet gets its own surface, shares the pet's z-band and follows it
// when it moves (Pet::moveEvent re-anchors this one).
//
// It is deliberately NOT Qt::Popup: a popup grabs every mouse event and dismisses
// on the first click outside, which is the wrong shape for a field someone has to
// type into. Dismissal here is explicit -- the close button, Esc, or the dwell
// deadline.
//
// §13 boundary: this window only shows the pet's own words and takes text from the
// keyboard. It moves nothing, reads nothing, executes nothing. It is one of the
// surfaces the click-through exception list has to keep clickable
// (docs/ai-girls-design.md §10.2): a transparent bubble could not be typed into.
//
// Colours are QSS driven like every other surface here, but the bubble *shape* --
// body and tail as one stroked outline -- is painted in paintEvent, which QSS
// cannot express. The four qproperty-* entries in
// stylesheet/<theme>/PetChatBubble.qss are therefore the real colour source and
// nothing here hardcodes one, so Light / Dark / Atom One Dark stay in sync. Text
// inside the shapes is styled by the same file through #msgBrowser[role="..."]
// with a transparent background, because the outline is already painted behind it.
class PetChatBubble : public QWidget
{
  Q_OBJECT

  Q_PROPERTY(QColor assistantFill READ assistantFill WRITE setAssistantFill)
  Q_PROPERTY(QColor assistantBorder READ assistantBorder WRITE setAssistantBorder)
  // The pen the two tool glyphs are drawn with. They live inside the accent shape,
  // so they must match the accent's text colour, not the theme's control pen -- a
  // theme-pen glyph on the Light accent is dark-on-dark-blue and simply disappears.
  Q_PROPERTY(QColor toolPen READ toolPen WRITE setToolPen)

public:
  // `pet` is both the window parent (so the bubble is destroyed with the pet and
  // shares its z-band) and the geometry reference the tail points at.
  explicit PetChatBubble(Pet *pet, PetConversation *conversation);

  // Shows the composer and takes keyboard focus. Called by the 对话 button; a
  // second call while it is open only re-anchors and re-focuses.
  void openComposer();

  // Opens the REPLY state only (2026-12-15, proactive speech): her one bubble,
  // no composer, no activateWindow -- a line she volunteers must not steal the
  // user's keyboard. Must be called BEFORE the proactive turn's replyStarted
  // reaches the bound conversation: a hidden bubble ignores replies by design
  // (空转不发声), and this open is the explicit exception.
  void openForProactive();

  // Hides the bubble and forgets the dwell deadline. A reply still in flight
  // keeps streaming into the shared history; this window just stops drawing it.
  void closeBubble();
  // D-14 (2026-12-17): Esc -- stops a live stream first, then closes.
  void dismiss();

  // Re-fits the window to its content and re-anchors the tail to the head. Cheap
  // and idempotent: called on every pet move/resize, on a scale or topmost change
  // and by the settle tick while a reply is growing.
  void syncWithPet();

  // Mirrors the pet's own topmost flag into the window flags, so the bubble sits
  // in the same z-band as the head it points at. Changing the flags of a visible
  // window destroys its handle, so the show() has to follow.
  void applyWindowFlags(bool topmost);

  // Renders both states into PNGs for the --chat-bubble self-check: `path` gets
  // the reply pair, `path` with "-composer" before the suffix gets the composer.
  // No network and no model: the text is canned.
  bool captureTo(const QString &path);

  // One status line in the reply shape (a quiet line of text, §13 style). The
  // voice flow reports "listening / recognising / failed" through this.
  void showStatus(const QString &text);

  void retranslateUi();

  // The two voice glyphs, driven by Pet (it owns the truth): the mic swaps
  // Microphone/MicOff while a capture is running, the speaker swaps
  // Volume/Mute for the speak-back toggle.
  void setRecording(bool on);
  void setSpeaking(bool on);
  // Her voice's edge, driven by Pet::speakingChanged (2026-12-18): while true a
  // settled exchange has no deadline -- the words stay until the sound stops --
  // and on the falling edge it gets bubble::kPostSpeechHoldMs.
  void setSpeechActive(bool active);

  QColor assistantFill() const { return assistantFill_; }
  void setAssistantFill(const QColor &color) { assistantFill_ = color; update(); }
  QColor assistantBorder() const { return assistantBorder_; }
  void setAssistantBorder(const QColor &color) { assistantBorder_ = color; update(); }
  QColor toolPen() const { return toolPen_; }
  void setToolPen(const QColor &color) { toolPen_ = color; applyToolGlyphs(); }

signals:
  // The expand control was used: a longer conversation belongs on the 会话 page.
  void expandRequested();
  // The voice controls (2026-12-12). The mic toggles a push-to-talk capture --
  // press once to open the microphone, again to stop and send. The speaker
  // toggles whether her settled replies are spoken aloud. Both are pure
  // signals: Pet owns the recorder, the endpoints and the config keys.
  void micClicked();
  void speakClicked();

protected:
  void paintEvent(QPaintEvent *event) override;
  // Qt broadcasts LanguageChange to every top-level window when the app translator
  // is installed or removed, but only uic-generated code retranslates itself. This
  // window is not in the main window's widget tree, so AiGirls::retranslateUi() never
  // reaches it and the broadcast is the only notice it gets.
  void changeEvent(QEvent *event) override;
  // Esc closes the bubble. Without this the key would fall through to
  // Pet::keyPressEvent and the documented "Esc exits the app" would fire while
  // the user was only trying to dismiss a bubble.
  void keyPressEvent(QKeyEvent *event) override;
  // Only for Esc while the caret is in the input: QLineEdit handles that key
  // itself (deselect/undo) and the window would never see it.
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  enum class Mode
  {
    Hidden,
    Composing, // the input shape is on screen
    Showing    // the exchange is on screen, the composer is not
  };

  void showComposeMode();
  void showExchangeMode();
  void bindConversation();
  void sendDraft();
  void setStatus(const QString &text);
  void clearStatus();
  // The single on-screen tick: re-fits the geometry a streaming bubble grew and
  // applies the dwell deadline. 120 ms is far below the reading rate and costs
  // one sizeHint per tick.
  void onSettleTick();
  void relayoutAndAnchor();
  void applyAnchor();
  void applyTextWidths();
  void setShapesVisible();
  // Re-reads the theme: QSS for the shapes, pen colour for the tool glyphs.
  void applyTheme();
  // The glyphs are pixmaps, so QSS cannot recolour them: they are rendered from
  // toolPen_, which the same QSS file supplies as a qproperty.
  void applyToolGlyphs();

  Pet *pet_ = nullptr;
  PetConversation *conversation_ = nullptr;

  QVBoxLayout *column_ = nullptr;
  QWidget *composerHost_ = nullptr;
  QWidget *replyHost_ = nullptr;
  QWidget *statusHost_ = nullptr;
  MessageBubble *replyBubble_ = nullptr;
  MessageBubble *statusBubble_ = nullptr;
  QLineEdit *input_ = nullptr;
  // D-7 (2026-12-16): the draft a cross-surface userTurn stashed away when it
  // flipped this composer into reply mode; returned by the next openComposer().
  QString draftStash_;
  QPushButton *mic_ = nullptr;
  QPushButton *speaker_ = nullptr;
  QPushButton *expand_ = nullptr;
  QPushButton *send_ = nullptr;
  QPushButton *close_ = nullptr;
  // The mic control's second state: while true the glyph is MicOff and the
  // tooltip says the recording stops on the next click.
  bool recording_ = false;
  // Mirrors the persisted speak-back toggle; Pet keeps it in sync.
  bool speakOn_ = false;
  // Mirrors Pet::isSpeaking(): true while her voice reads a reply aloud. A
  // showing exchange is held (deadline -1) until the falling edge.
  bool speechActive_ = false;

  Mode mode_ = Mode::Hidden;
  // The only clock the dwell rule reads: monotonic elapsed milliseconds, never
  // the wall clock (see bubble::shouldDismiss). Same two-domain discipline as the
  // gesture classifier and the click-through grace window.
  QElapsedTimer clock_;
  QTimer *settle_ = nullptr;
  qint64 dismissDeadline_ = -1; // -1 = nothing is due (composing, or never settled)
  // The hold the deadline above was built from. Kept because a status line that
  // arrives after the reply must not shorten the time the answer already earned.
  qint64 dismissHoldMs_ = 0;
  // Guards the assistant shape between replyStarted and replySettled, so a late
  // delta or a statusNotice cannot reopen a finished stream.
  bool streaming_ = false;
  // The multi-part carousel (2026-12-15): a reply with blank-line paragraphs
  // is shown one paragraph at a time, each held for its own dismissHoldMs.
  // Empty = single-segment replies behave exactly as before.
  QStringList replySegments_;
  int replySegmentIndex_ = 0;

  // Tail centre in window coordinates, from bubble::place().
  int tailX_ = 0;
  // Last width pushed onto the composer, so a resize is not forced on every tick.
  int composerWidth_ = 0;

  QColor assistantFill_;
  QColor assistantBorder_;
  QColor toolPen_;
};
