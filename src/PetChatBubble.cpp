#include "PetChatBubble.h"

#include "MessageBubble.h"
#include "Pet.h"
#include "PetConversation.h"
#include "behaviour/ActionTool.h"
#include "behaviour/BubbleLayout.h"

#include <FluDef.h>
#include <FluIconUtils.h>
#include <FluStyleSheetUtils.h>
#include <FluThemeUtils.h>

#include <QDebug>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

namespace {

// Shape padding around the text. The bubble body is the host widget's rect, so
// these margins are what the painted outline hugs; the text widget itself stays
// transparent (stylesheet/<theme>/PetChatBubble.qss).
constexpr int kBodyLeft = 12;
constexpr int kBodyRight = 12;
constexpr int kBodyTop = 8;
constexpr int kBodyBottom = 8;

constexpr int kToolGlyph = 18;
constexpr int kToolButtonWH = 26;

// The canned text for --chat-bubble. Not UI strings (no tr()): they exist only to
// give the exporter something to measure, so the tail and the hugging width are
// checkable without a model endpoint.
const char kCaptureUser[] = "你好呀";
const char kCaptureReply[] = "你好呀！我一直在这里，随时可以陪你说话。";

// A flat glyph button: no text, no frame; the QSS owns the hover circle.
QPushButton *toolButton(const QString &objectName, QWidget *parent)
{
  auto *button = new QPushButton(parent);
  button->setObjectName(objectName);
  button->setFixedSize(kToolButtonWH, kToolButtonWH);
  button->setIconSize(QSize(kToolGlyph, kToolGlyph));
  button->setCursor(Qt::PointingHandCursor);
  // Focus belongs to the input. A tool button that takes it would make the caret
  // vanish and the next Enter would not send.
  button->setFocusPolicy(Qt::NoFocus);
  return button;
}

// A bubble body host: the window paints the outline around this rect, so the
// host only has to keep its content off the edge.
QWidget *bodyHost(QLayout *inner, QWidget *parent)
{
  inner->setContentsMargins(kBodyLeft, kBodyTop, kBodyRight, kBodyBottom);
  auto *host = new QWidget(parent);
  host->setLayout(inner);
  return host;
}

} // namespace

PetChatBubble::PetChatBubble(Pet *pet, PetConversation *conversation)
    : QWidget(pet, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint),
      pet_(pet), conversation_(conversation)
{
  // Only the shapes and the buttons are pixels; everything around them is the
  // desktop. Same attribute the sprite window itself uses.
  setAttribute(Qt::WA_TranslucentBackground, true);
  setFocusPolicy(Qt::StrongFocus);

  column_ = new QVBoxLayout(this);
  // The bottom band is the tail's room; everything else is the shapes themselves,
  // including the close button, which lives inside the composer rather than floating
  // above it (the reply state has no X at all: it fades on its own, and Esc closes it).
  column_->setContentsMargins(0, 0, 0, bubble::kTailHeight);
  column_->setSpacing(6);

  input_ = new QLineEdit(nullptr);
  input_->setObjectName(QStringLiteral("bubbleInput"));
  input_->setFrame(false);
  mic_ = toolButton(QStringLiteral("bubbleMic"), nullptr);
  speaker_ = toolButton(QStringLiteral("bubbleSpeaker"), nullptr);
  expand_ = toolButton(QStringLiteral("bubbleExpand"), nullptr);
  send_ = toolButton(QStringLiteral("bubbleSend"), nullptr);
  close_ = toolButton(QStringLiteral("bubbleClose"), nullptr);
  auto *composerRow = new QHBoxLayout;
  composerRow->setContentsMargins(0, 0, 0, 0);
  composerRow->setSpacing(6);
  composerRow->addWidget(input_, 1);
  composerRow->addWidget(mic_);
  composerRow->addWidget(speaker_);
  composerRow->addWidget(expand_);
  composerRow->addWidget(send_);
  composerRow->addWidget(close_);
  composerHost_ = bodyHost(composerRow, this);

  replyBubble_ = new MessageBubble(MessageBubble::Assistant, nullptr);
  auto *replyRow = new QHBoxLayout;
  replyRow->addWidget(replyBubble_);
  replyHost_ = bodyHost(replyRow, this);

  // A status line is the pet's own voice, so it takes the reply shape -- but it
  // never goes through the markup parser: it may quote a server error verbatim.
  statusBubble_ = new MessageBubble(MessageBubble::Assistant, nullptr);
  auto *statusRow = new QHBoxLayout;
  statusRow->addWidget(statusBubble_);
  statusHost_ = bodyHost(statusRow, this);

  column_->addWidget(composerHost_, 0, Qt::AlignHCenter);
  column_->addWidget(replyHost_, 0, Qt::AlignHCenter);
  column_->addWidget(statusHost_, 0, Qt::AlignHCenter);

  settle_ = new QTimer(this);
  settle_->setInterval(120);
  connect(settle_, &QTimer::timeout, this, &PetChatBubble::onSettleTick);

  connect(send_, &QPushButton::clicked, this, [this] {
    // While a reply is in flight the round button is the stop control, exactly as
    // in the page's composer.
    if (conversation_->isBusy()) {
      conversation_->abort();
      return;
    }
    sendDraft();
  });
  connect(input_, &QLineEdit::returnPressed, this, [this] {
    if (!conversation_->isBusy()) {
      sendDraft();
    }
  });
  connect(mic_, &QPushButton::clicked, this, &PetChatBubble::micClicked);
  connect(speaker_, &QPushButton::clicked, this, &PetChatBubble::speakClicked);
  connect(expand_, &QPushButton::clicked, this, &PetChatBubble::expandRequested);
  connect(close_, &QPushButton::clicked, this, &PetChatBubble::closeBubble);
  input_->installEventFilter(this);

  bindConversation();

  applyTheme();
  // The bubble is not in the main window's widget tree, so AiGirls' own theme
  // handler never reaches it -- subscribe directly, the same single source of
  // truth the head buttons use.
  connect(FluThemeUtils::getUtils(), &FluThemeUtils::themeChanged, this,
          [this](FluTheme) { applyTheme(); });

  setShapesVisible();
  retranslateUi();
}

void PetChatBubble::bindConversation()
{
  // Both surfaces listen to the same object; the bubble only ever renders the
  // current exchange, and only while it is on screen. A turn started from the
  // 会话 page while this window is hidden stays hidden -- the pet does not talk
  // over the desktop unprompted (the same "空转不发声" discipline as §12.9).
  connect(conversation_, &PetConversation::userTurn, this, [this]() {
    if (mode_ == Mode::Hidden) {
      return;
    }
    // The user's own line is deliberately not echoed over the head: this surface
    // shows what the pet says, and both sides live in the 会话 page. The turn still
    // reaches the shared history, so nothing is lost -- only the picture changes.
    showExchangeMode();
  });

  connect(conversation_, &PetConversation::replyStarted, this, [this] {
    if (mode_ == Mode::Hidden) {
      return;
    }
    clearStatus();
    streaming_ = true;
    dismissDeadline_ = -1; // a live stream is never dismissed
    replyBubble_->startStreaming(tr("处理中…"));
    relayoutAndAnchor();
  });

  connect(conversation_, &PetConversation::replyDelta, this, [this](const QString &delta) {
    if (!streaming_) {
      return;
    }
    replyBubble_->appendText(delta);
  });

  connect(conversation_, &PetConversation::replySettled, this, [this] {
    if (!streaming_) {
      return;
    }
    streaming_ = false;
    replyBubble_->finishStreaming();
    // The display tool's call block is protocol, not prose: strip it before the
    // dwell is measured against the rendered lines. During streaming the raw
    // text shows as it arrives (half a block is unparseable and honestly shown);
    // the settled pass is where it comes off.
    const QString settledText = action_tool::displayText(replyBubble_->streamedText());
    // The multi-part carousel (2026-12-15): a reply with blank-line paragraphs
    // is shown one paragraph at a time -- each held for its own reading time,
    // the settle tick advances to the next one. The 会话 page keeps showing the
    // whole reply as one message; only the dwell is paragraph-paced here.
    replySegments_ = bubble::splitReplySegments(settledText);
    replySegmentIndex_ = 0;
    if (replySegments_.size() > 1) {
      replyBubble_->setContent(replySegments_.constFirst(), true);
    } else {
      replySegments_.clear();  // single paragraph: exactly the old behaviour
      // P2-6 (2026-12-17): finishStreaming() has already rendered the live text.
      // Re-setting the identical text would parse the Markdown a second time; the
      // two only differ when a display-tool call block came off above.
      if (settledText != replyBubble_->streamedText()) {
        replyBubble_->setContent(settledText, true);
      }
    }
    // Reading time, not a fixed timeout: how long the bubble stays is what the
    // rendered reply costs (see bubble::dismissHoldMs). The voice holds it
    // longer: her synthesis started on replyTextSettled (before this edge), so
    // a reply she is about to read aloud gets no deadline until the sound stops.
    dismissHoldMs_ = bubble::dismissHoldMs(replyBubble_->displayLines());
    dismissDeadline_ = speechActive_
        ? -1
        : bubble::dismissDeadline(clock_.elapsed(), dismissHoldMs_);
    relayoutAndAnchor();
  });

  connect(conversation_, &PetConversation::sendRejected, this,
          [this](const QString &text, PetConversation::Surface surface) {
    // P2-4: only a rejection of THIS surface's own draft comes back here.
    if (surface != PetConversation::Surface::Bubble || mode_ != Mode::Composing) {
      return;
    }
    // The draft comes back: the user should not have to retype it after being
    // told to configure an endpoint.
    input_->setText(text);
    input_->setFocus();
  });

  connect(conversation_, &PetConversation::statusNotice, this, [this](const QString &text) {
    if (mode_ == Mode::Hidden) {
      return;
    }
    setStatus(text);
    // Only an exchange that is already finished can be on a clock: while the user
    // is composing there is nothing to dismiss, and while a reply streams the
    // settle tick must not close the bubble under a half-spoken sentence.
    // The status line is usually shorter than the reply it follows, so the hold
    // never shrinks -- a failure notice must not cut the answer it is explaining.
    // "朗读中…" is no reason to start a clock either: while the voice reads, the
    // bubble is held and only its end sets the deadline (setSpeechActive).
    if (mode_ == Mode::Showing && !streaming_ && !speechActive_) {
      dismissHoldMs_ = qMax(dismissHoldMs_, bubble::dismissHoldMs(statusBubble_->displayLines()));
      dismissDeadline_ = bubble::dismissDeadline(clock_.elapsed(), dismissHoldMs_);
    }
  });

  connect(conversation_, &PetConversation::busyChanged, this, [this](bool) {
    // The glyph and the name are the only stop indicator this surface has.
    applyToolGlyphs();
  });
}

void PetChatBubble::retranslateUi()
{
  input_->setPlaceholderText(tr("输入想说的话…"));
  expand_->setToolTip(tr("在会话页继续"));
  close_->setToolTip(tr("关闭"));
  // The send/stop pair is re-run through applyToolGlyphs(), which owns the glyph,
  // the tooltip and the accessible name together.
  applyToolGlyphs();
}

void PetChatBubble::applyTheme()
{
  const FluTheme theme = FluThemeUtils::getUtils()->getTheme();
  // The QSS goes first: it is what sets toolPen_, and the glyphs are rendered from it.
  FluStyleSheetUtils::setQssByFileName(QStringLiteral("PetChatBubble.qss"), this, theme);
  applyToolGlyphs();
}

void PetChatBubble::applyToolGlyphs()
{
  // QSS cannot recolour a pixmap, hence the pen here. FullScreen reads as "展开" (the
  // affordance the user asked for); ChromeClose is the X that now sits inside the
  // composer, to the right of the send circle. Both are drawn in the accent shape's own
  // text colour, which is why the pen comes from the QSS and not from the theme's control
  // pen -- a dark glyph on the Light accent is dark-on-dark-blue and simply disappears.
  expand_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(FluAwesomeType::FullScreen, toolPen_, kToolGlyph, kToolGlyph)));
  close_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(FluAwesomeType::ChromeClose, toolPen_, kToolGlyph, kToolGlyph)));
  // The send control is the same flat glyph button as the other two: the filled
  // accent circle the 会话 page wears would be the only solid thing inside the bubble
  // (user decision 2026-12-09). It is never disabled -- while a reply is in flight it
  // IS the stop control, so the glyph and the accessible name swap here instead.
  const bool busy = conversation_->isBusy();
  send_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(busy ? FluAwesomeType::Stop : FluAwesomeType::Send,
                                                         toolPen_, kToolGlyph, kToolGlyph)));
  send_->setToolTip(busy ? tr("停止") : tr("发送"));
  send_->setAccessibleName(busy ? tr("停止") : tr("发送"));
  // The voice pair (2026-12-12). The mic flips while a capture runs; the
  // speaker shows whether her replies are spoken aloud. Both swap through the
  // same pen the other glyphs use.
  mic_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(
      recording_ ? FluAwesomeType::MicOff : FluAwesomeType::Microphone,
      toolPen_, kToolGlyph, kToolGlyph)));
  mic_->setToolTip(recording_ ? tr("停止录音") : tr("语音输入"));
  mic_->setAccessibleName(recording_ ? tr("停止录音") : tr("语音输入"));
  const bool speaking = speakOn_;
  speaker_->setIcon(QIcon(FluIconUtils::getFluentIconPixmap(
      speaking ? FluAwesomeType::Volume : FluAwesomeType::Mute,
      toolPen_, kToolGlyph, kToolGlyph)));
  speaker_->setToolTip(speaking ? tr("朗读开着，点按关闭") : tr("朗读关着，点按开启"));
  speaker_->setAccessibleName(speaker_->toolTip());
}

void PetChatBubble::showStatus(const QString &text)
{
  setStatus(text);
}

void PetChatBubble::setRecording(bool on)
{
  if (recording_ == on) {
    return;
  }
  recording_ = on;
  applyToolGlyphs();
}

void PetChatBubble::setSpeaking(bool on)
{
  if (speakOn_ == on) {
    return;
  }
  speakOn_ = on;
  applyToolGlyphs();
}

// The voice holds the reply (2026-12-18 survey, P0; dsh-pet's rule that a
// bubble never closes before she finishes reading its words). Pet reports its
// speaking edge here; only a finished exchange on screen is put on a clock --
// while composing there is nothing to dismiss, and a live stream owns -1
// already. When the sound stops the bubble gets kPostSpeechHoldMs, measured
// from this edge, so the words linger a moment after the voice.
void PetChatBubble::setSpeechActive(bool active)
{
  speechActive_ = active;
  if (mode_ != Mode::Showing || streaming_) {
    return;
  }
  dismissDeadline_ = active ? -1 : bubble::postSpeechDeadline(clock_.elapsed());
}

void PetChatBubble::openComposer()
{
  applyWindowFlags(pet_->isTopmost());
  showComposeMode();
  // D-7 (2026-12-16): bring back the draft an earlier cross-surface turn stashed.
  if (!draftStash_.isEmpty()) {
    if (input_->text().isEmpty()) {
      input_->setText(draftStash_);
    }
    draftStash_.clear();
  }
  if (!clock_.isValid()) {
    clock_.start();
  }
  settle_->start();
  show();
  raise();
  activateWindow();
  input_->setFocus();
}

// She speaks up on her own (2026-12-15, proactive speech): open the REPLY
// state only -- her one bubble, no composer, no focus steal. The window
//手续 match openComposer's, minus activateWindow()/setFocus(): a line she
// volunteers must not yank the user's keyboard away.
void PetChatBubble::openForProactive()
{
  applyWindowFlags(pet_->isTopmost());
  showExchangeMode();
  if (!clock_.isValid()) {
    clock_.start();
  }
  settle_->start();
  show();
  raise();
}

void PetChatBubble::dismiss()
{
  // D-14 (2026-12-17): Esc on a live stream is "stop", not just "hide". Closing
  // the bubble used to leave the stream running to completion behind it, and the
  // finished reply landed in the history as if she had been allowed to finish.
  // The send button already aborts while busy (above); Esc now agrees with it.
  if (streaming_ && conversation_->isBusy()) {
    conversation_->abort();
  }
  closeBubble();
}

void PetChatBubble::closeBubble()
{
  mode_ = Mode::Hidden;
  streaming_ = false;
  dismissDeadline_ = -1;
  // The carousel queue dies with the bubble: a stale paragraph from the last
  // reply must never resurface under a new one.
  replySegments_.clear();
  replySegmentIndex_ = 0;
  settle_->stop();
  hide();
  setShapesVisible();
}

void PetChatBubble::showComposeMode()
{
  mode_ = Mode::Composing;
  streaming_ = false;
  dismissDeadline_ = -1;
  dismissHoldMs_ = 0;
  clearStatus();
  setShapesVisible();
  applyTextWidths();
  relayoutAndAnchor();
}

void PetChatBubble::showExchangeMode()
{
  // D-7 (2026-12-16): a user turn from ANOTHER surface (the 会话 page) flips this
  // composer into reply mode -- stash whatever was being typed so the draft is
  // not stranded in a hidden input with no way back.
  if (mode_ == Mode::Composing && !input_->text().isEmpty()) {
    draftStash_ = input_->text();
    input_->clear();
  }
  mode_ = Mode::Showing;
  setShapesVisible();
  applyTextWidths();
  relayoutAndAnchor();
}

void PetChatBubble::setShapesVisible()
{
  const bool onScreen = mode_ != Mode::Hidden;
  composerHost_->setVisible(mode_ == Mode::Composing);
  replyHost_->setVisible(mode_ == Mode::Showing);
  // A status line is shown in BOTH modes: the §13 gate ("no endpoint configured")
  // rejects a send while the composer is still open, and hiding the line there
  // would leave the user staring at a bubble that swallowed their text silently.
  statusHost_->setVisible(onScreen && !statusBubble_->content().isEmpty());
}

void PetChatBubble::applyTextWidths()
{
  QRect available = QRect(0, 0, 1280, 720);
  if (QScreen *screen = QGuiApplication::screenAt(pet_->frameGeometry().center())) {
    available = screen->availableGeometry();
  }
  const int textWidth = bubble::maxTextWidth(available.width());
  replyBubble_->setMaxBubbleWidth(textWidth);
  statusBubble_->setMaxBubbleWidth(textWidth);
  const int wanted = bubble::composerWidth(available.width());
  if (wanted != composerWidth_) {
    composerWidth_ = wanted;
    composerHost_->setFixedWidth(wanted);
  }
}

void PetChatBubble::relayoutAndAnchor()
{
  // The layout hugs the painted shapes, so the window is exactly as large as its
  // content plus the tail band under it. Fitting before anchoring is what lets a
  // reply grow upwards while its bottom edge stays put.
  resize(column_->sizeHint());
  applyAnchor();
}

void PetChatBubble::applyAnchor()
{
  // The crown and her own midline, not the window and not the whole-body box: the
  // frame is 16:9 with a wide band of transparent padding, and a sheet whose
  // character leans or holds a prop has its body centroid away from her head.
  // Pet owns that measurement (SpriteSheet::headCentreOffset).
  const QPoint head = pet_->headAnchorGlobal();

  QRect available = QRect(0, 0, 1280, 720);
  if (QScreen *screen = QGuiApplication::screenAt(pet_->frameGeometry().center())) {
    available = screen->availableGeometry();
  }

  const bubble::Placement placed = bubble::place(head.x(), head.y(), size(), available);
  move(placed.topLeft);
  tailX_ = placed.tailX;
}

void PetChatBubble::syncWithPet()
{
  if (!isVisible()) {
    return;
  }
  relayoutAndAnchor();
}

void PetChatBubble::applyWindowFlags(bool topmost)
{
  Qt::WindowFlags flags = Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
  if (topmost) {
    flags |= Qt::WindowStaysOnTopHint;
  }
  if (flags == windowFlags()) {
    return;
  }
  // Same wasVisible dance the pet uses for its own toggles: setWindowFlags
  // destroys the handle, and a window that was on screen has to be shown again.
  const bool wasVisible = isVisible();
  setWindowFlags(flags);
  setAttribute(Qt::WA_TranslucentBackground, true);
  if (wasVisible) {
    show();
    relayoutAndAnchor();
  }
}

void PetChatBubble::sendDraft()
{
  const QString text = input_->text().trimmed();
  if (text.isEmpty()) {
    return;
  }
  input_->clear();
  draftStash_.clear();  // sent: any stash is consumed too (D-7)
  conversation_->send(text, PetConversation::Surface::Bubble);
}

void PetChatBubble::setStatus(const QString &text)
{
  statusBubble_->setContent(text, false);
  setShapesVisible();
  relayoutAndAnchor();
}

void PetChatBubble::clearStatus()
{
  statusBubble_->setContent(QString(), false);
  setShapesVisible();
}

void PetChatBubble::onSettleTick()
{
  if (mode_ == Mode::Showing && !streaming_ &&
      bubble::shouldDismiss(clock_.elapsed(), dismissDeadline_)) {
    // The carousel (2026-12-15): the hold expired but more paragraphs remain --
    // advance to the next one and hold again for ITS reading time. The bubble
    // closes only after the last paragraph has had its dwell.
    if (replySegmentIndex_ < replySegments_.size() - 1) {
      ++replySegmentIndex_;
      replyBubble_->setContent(replySegments_.at(replySegmentIndex_), true);
      dismissHoldMs_ = bubble::dismissHoldMs(replyBubble_->displayLines());
      dismissDeadline_ = bubble::dismissDeadline(clock_.elapsed(), dismissHoldMs_);
      relayoutAndAnchor();
      return;
    }
    closeBubble();
    return;
  }
  // A streamed reply only grows taller and the document layout tells us nothing,
  // so the fit is re-checked here instead of from the bubble. The anchor is
  // re-derived every tick rather than only on a size change: she sways, steps and
  // turns inside a window that does not move, and the tail should follow her head
  // rather than the frame.
  // P2-5 (2026-12-17): sizeHint() is a full layout pass; ask once, not twice a tick.
  const QSize want = column_->sizeHint();
  if (want != size()) {
    resize(want);
  }
  applyAnchor();
}

bool PetChatBubble::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == input_ && event->type() == QEvent::KeyPress) {
    if (static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
      dismiss();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PetChatBubble::changeEvent(QEvent *event)
{
  if (event->type() == QEvent::LanguageChange) {
    retranslateUi();
    return;
  }
  QWidget::changeEvent(event);
}

void PetChatBubble::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    dismiss();
    return;
  }
  QWidget::keyPressEvent(event);
}

void PetChatBubble::paintEvent(QPaintEvent *event)
{
  Q_UNUSED(event)

  // The bottom-most visible shape carries the tail, so the pointer always hangs off
  // whatever she is saying right now -- the reply, or the status line when there is
  // no reply to show.
  QWidget *shapes[] = {composerHost_, replyHost_, statusHost_};
  QWidget *tailHost = nullptr;
  for (QWidget *host : shapes) {
    if (host->isVisibleTo(this)) {
      tailHost = host;
    }
  }

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  for (QWidget *host : shapes) {
    if (!host->isVisibleTo(this)) {
      continue;
    }
    const QColor &fill = assistantFill_;
    const QColor &border = assistantBorder_;

    // Half a pixel in on every side: a 1px cosmetic stroke centred on the path
    // would otherwise have half of it outside the window and read as a clipped
    // edge.
    const QRectF body = QRectF(host->geometry()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal r = bubble::kShapeRadius;
    const qreal half = bubble::kTailWidth / 2.0;

    QPainterPath path;
    path.moveTo(body.left() + r, body.top());
    path.quadTo(body.left(), body.top(), body.left(), body.top() + r);
    path.lineTo(body.left(), body.bottom() - r);
    path.quadTo(body.left(), body.bottom(), body.left() + r, body.bottom());
    if (host == tailHost) {
      // The tail is part of the outline, not a triangle laid over it: stroking
      // the two separately leaves a line across the mouth of the bubble.
      path.lineTo(tailX_ - half, body.bottom());
      path.lineTo(tailX_, body.bottom() + bubble::kTailHeight);
      path.lineTo(tailX_ + half, body.bottom());
    }
    path.lineTo(body.right() - r, body.bottom());
    path.quadTo(body.right(), body.bottom(), body.right(), body.bottom() - r);
    path.lineTo(body.right(), body.top() + r);
    path.quadTo(body.right(), body.top(), body.right() - r, body.top());
    path.closeSubpath();

    painter.setPen(QPen(border, 1));
    painter.setBrush(fill);
    painter.drawPath(path);
  }
}

bool PetChatBubble::captureTo(const QString &path)
{
  const int dot = path.lastIndexOf(QLatin1Char('.'));
  const QString composerPath = dot > 0 ? path.left(dot) + QStringLiteral("-composer") + path.mid(dot)
                                       : path + QStringLiteral("-composer.png");

  showComposeMode();
  input_->setText(QString::fromUtf8(kCaptureUser));
  resize(column_->sizeHint());
  const QPixmap composer = grab();

  replyBubble_->setContent(QString::fromUtf8(kCaptureReply), true);
  showExchangeMode();
  // The canned reply is final, not streaming, and no deadline may fire mid-grab.
  dismissDeadline_ = -1;
  resize(column_->sizeHint());
  const QPixmap exchange = grab();

  const bool saved = composer.save(composerPath) && exchange.save(path);
  input_->clear();
  closeBubble();

  if (!saved) {
    qWarning().noquote() << QStringLiteral("导出对话气泡失败：%1").arg(path);
    return false;
  }
  qInfo().noquote() << QStringLiteral("已导出对话气泡：%1（%2x%3），输入态：%4（%5x%6）")
                             .arg(path).arg(exchange.width()).arg(exchange.height())
                             .arg(composerPath).arg(composer.width()).arg(composer.height());
  return true;
}
