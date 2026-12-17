#pragma once

// Server-Sent-Events framing for the streaming chat reply (docs/ai-girls-design.md §13).
//
// Pure logic on purpose: Qt6::Core only, no widget and no network includes, so the
// byte-splitting and frame-decoding surface is testable in tests/tst_chat.cpp without
// a window, a socket or a server - the same discipline as the sibling ChatHistory.h /
// ChatParse.h headers.  src/ChatClient.cpp owns the transport and feeds us raw bytes.
//
// The two-tier byte buffer (LineSplitter) plus the frame-to-event decode (parseFrame)
// are a faithful port of lite-harness' QOpenAi::readIncoming + processFrame.  The
// byte domain is deliberate: UTF-8 sequences are never decoded until a whole frame is
// assembled and handed to QJsonDocument, so a multi-byte character split across two
// TCP reads cannot become U+FFFD.  Never feed this class QString::fromUtf8() fragments.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>

namespace sse {

// Cursor-based SSE framing.  append() takes raw transport bytes; the caller pulls
// complete events with nextFrame(), which yields a frame only once its terminating
// blank line has arrived.  An unterminated tail (a stream that ends without the final
// blank line) is promoted by flush(), and whatever never even formed a line stays
// visible through pending()/leftover() so an error body can be reconstructed.
//
// Semantics mirrored from QOpenAi.cpp:292-310 (line cursor + CRLF self-heal +
// blank-line frame boundary + multi-line data joined by '\n').
class LineSplitter
{
public:
  // Absorb a transport chunk.  O(n) over the chunk via a moving cursor; consumed bytes
  // are trimmed from the front so buffer_ never grows unbounded.
  void append(const QByteArray &chunk)
  {
    buffer_.append(chunk);

    int pos = 0;
    while (pos < buffer_.size())
    {
      const int nl = buffer_.indexOf('\n', pos);
      if (nl < 0)
      {
        break; // no complete line yet - leave the rest in buffer_
      }
      QByteArray line = buffer_.mid(pos, nl - pos);
      pos = nl + 1;
      // A CRLF pair split across two chunks lands here as "...frame\r"; the '\r' is
      // stripped at the line's tail, which is why the split heals itself with no
      // look-ahead state.
      if (line.endsWith('\r'))
      {
        line.chop(1);
      }

      if (line.isEmpty())
      {
        // Blank line = end of event.  Seal the accumulated frame if it carried data.
        if (!pendingFrame_.trimmed().isEmpty())
        {
          frames_.append(pendingFrame_);
        }
        pendingFrame_.clear();
        continue;
      }

      // A frame is one or more non-empty field lines; SSE joins continuation lines
      // with '\n'.  event:/id:/comment lines ride along and are filtered by parseFrame.
      if (!pendingFrame_.isEmpty())
      {
        pendingFrame_ += '\n';
      }
      pendingFrame_ += line;
    }

    if (pos > 0)
    {
      buffer_.remove(0, pos);
    }
  }

  // Pop the next fully-sealed frame (blank line seen).  Returns false when none is
  // ready - the caller stops here and waits for more bytes.
  bool nextFrame(QByteArray *out)
  {
    if (frames_.isEmpty())
    {
      return false;
    }
    if (out)
    {
      *out = frames_.takeFirst();
    }
    else
    {
      frames_.removeFirst();
    }
    return true;
  }

  // Drain whatever remains once the stream has closed: first any queued frames, then
  // a pending frame never terminated by a blank line, then a trailing line that never
  // even got its newline.  Call repeatedly until it returns false.  (In practice every
  // OpenAI event, [DONE] included, is newline-terminated, but this keeps a truncated
  // tail from being silently lost.)
  bool flush(QByteArray *out)
  {
    if (frames_.isEmpty())
    {
      if (!buffer_.isEmpty())
      {
        QByteArray line = buffer_;
        if (line.endsWith('\r'))
        {
          line.chop(1);
        }
        if (!line.isEmpty())
        {
          if (!pendingFrame_.isEmpty())
          {
            pendingFrame_ += '\n';
          }
          pendingFrame_ += line;
        }
        buffer_.clear();
      }
      if (!pendingFrame_.trimmed().isEmpty())
      {
        frames_.append(pendingFrame_);
        pendingFrame_.clear();
      }
    }
    return nextFrame(out);
  }

  // A frame assembled but not yet sealed by a blank line.
  QByteArray pending() const { return pendingFrame_; }
  // Raw bytes that have not formed a complete line yet.
  QByteArray leftover() const { return buffer_; }

  void reset()
  {
    buffer_.clear();
    pendingFrame_.clear();
    frames_.clear();
  }

private:
  QByteArray buffer_;            // un-framed tail (no newline seen yet)
  QByteArray pendingFrame_;      // assembled lines of the event currently open
  QList<QByteArray> frames_;     // sealed, not-yet-consumed events
};

// The decoded meaning of one SSE event, in the OpenAI chat-completions shape.
struct Event
{
  enum class Kind
  {
    None,           // noise: event:/id:/comment, or a frame with no usable content
    Delta,          // non-empty choices[0].delta.content -> append and repaint
    Done,           // the "[DONE]" sentinel
    ProtocolError,  // a data: payload that is not a JSON object
    Finish,         // non-empty choices[0].finish_reason (may carry a final delta too)
  };

  Kind kind = Kind::None;
  QString delta;         // content increment, when present
  QString finishReason;  // populated for Kind::Finish
  QString error;         // populated for Kind::ProtocolError
};

// Decode one frame.  Non-data lines are ignored, matching the SSE spec and lite's
// processFrame guard.  When a frame carries both content and a finish_reason (some
// endpoints fold the last token into the terminal frame) the event is tagged Finish -
// the stronger terminal signal - but still carries the delta so the caller emits the
// text before closing the stream.
inline Event parseFrame(const QByteArray &frame)
{
  Event ev;

  // Collect every "data:" payload line; a real event has exactly one, but joining
  // continuation lines with '\n' is the correct SSE behaviour and costs nothing.
  QByteArray payload;
  bool haveData = false;
  const QList<QByteArray> lines = frame.split('\n');
  for (const QByteArray &raw : lines)
  {
    QByteArray line = raw;
    if (line.endsWith('\r'))
    {
      line.chop(1); // defensive - the splitter already healed CRLF
    }
    line = line.trimmed();
    if (!line.startsWith("data:"))
    {
      continue; // event:/id:/comment heartbeat -> not our business
    }
    const QByteArray data = line.mid(5).trimmed();
    if (haveData)
    {
      payload += '\n';
    }
    payload += data;
    haveData = true;
  }

  if (!haveData)
  {
    return ev; // Kind::None - pure noise frame
  }
  if (payload == "[DONE]")
  {
    ev.kind = Event::Kind::Done;
    return ev;
  }
  if (payload.isEmpty())
  {
    // An empty data field dispatches no event (SSE spec): some gateways send bare
    // "data:" lines as keep-alives. Treating them as protocol errors used to kill
    // a whole reply mid-stream.
    return ev; // Kind::None
  }

  const QJsonDocument doc = QJsonDocument::fromJson(payload);
  if (!doc.isObject())
  {
    // payload holds a whole, line-complete frame, so decoding it fully and only then
    // truncating by characters never splits a multi-byte sequence.  This ordering is
    // the fix for the byte-truncate-first bug called out in the reference.
    ev.kind = Event::Kind::ProtocolError;
    ev.error = QStringLiteral("SSE 帧 JSON 解析失败: ") + QString::fromUtf8(payload).left(200);
    return ev;
  }

  const QJsonObject root = doc.object();
  const QJsonValue choicesVal = root.value(QStringLiteral("choices"));
  if (!choicesVal.isArray())
  {
    return ev; // Kind::None - a usage-only or role-only tail without choices
  }
  const QJsonArray choices = choicesVal.toArray();
  if (choices.isEmpty())
  {
    return ev; // Kind::None - e.g. the final usage frame with "choices":[]
  }

  const QJsonObject choice = choices.first().toObject();
  const QJsonObject deltaObj = choice.value(QStringLiteral("delta")).toObject();
  const QString text = deltaObj.value(QStringLiteral("content")).toString();
  const QString finish = choice.value(QStringLiteral("finish_reason")).toString();

  if (!finish.isEmpty())
  {
    ev.kind = Event::Kind::Finish;
    ev.finishReason = finish;
    ev.delta = text; // same-frame trailing content, if any
    return ev;
  }
  if (!text.isEmpty())
  {
    ev.kind = Event::Kind::Delta;
    ev.delta = text;
    return ev;
  }
  return ev; // empty delta (first role-only frame) - Kind::None
}

} // namespace sse
