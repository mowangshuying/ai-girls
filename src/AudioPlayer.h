#pragma once

#include <atomic>

#include <QByteArray>
#include <QObject>
#include <QVector>

class QTimer;

// windows.h ships min/max macros that break std::min/qMin in every
// translation unit that includes this header (Pet.cpp measured).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>

// Speak-back playback behind the bubble's speaker control. Speaks the legacy
// winmm waveOut API on purpose: Qt Multimedia's QAudioSink renders into a
// silent void on the Wuying cloud desktop's virtual sound card (both the
// FFmpeg and the windowsmedia backends drain the stream without a sound, and
// the windowsmedia one stops after exactly 500 ms), while the waveOut path --
// the one every Windows system sound takes -- is audible there (measured
// 2026-12-12). Input is one format: 24 kHz mono s16le raw PCM, exactly what
// the TTS stream emits; drivers that reject it get a converted 48 kHz stereo
// s16 buffer.
//
// Swallow/truncation audit (user request 2026-12-12), the two guarantees this
// class gives the voice path:
//   - a new clip NEVER cuts the one already playing: it queues behind it and
//     the queue drains clip by clip (the tool loop makes every round speak,
//     so two replies can settle within one synthesis time);
//   - a WOM_DONE that belongs to an already-reset stream is ignored by
//     handle, so a stale callback can no longer close the clip that just
//     started (the race that beheaded the second sentence).
class AudioPlayer : public QObject
{
  Q_OBJECT

public:
  explicit AudioPlayer(QObject *parent = nullptr);
  ~AudioPlayer() override;

  bool isPlaying() const { return wave_ != nullptr; }
  bool hasPending() const { return !queue_.isEmpty(); }

  // Queues raw 24 kHz mono s16le PCM: plays now when idle, otherwise after
  // the clips already queued. False when no output device accepts either
  // format (the clip is discarded, nothing is queued).
  bool play(const QByteArray &pcm);

  // Drops everything: the clip playing and every queued one. Emits nothing.
  void stop();

signals:
  // The queue ran dry and the last clip has played out.
  void finished();

public:
  // Internal: queued from the waveOut callback thread on WOM_DONE.
  void onWaveDone(HWAVEOUT hwo);

private:
  struct Clip
  {
    QByteArray data;
    WAVEFORMATEX format = {};
  };

  // Picks the format (source verbatim, else 48 kHz stereo s16) and fills the
  // converted payload. False when the device takes neither.
  bool buildClip(const QByteArray &pcm, Clip *clip) const;
  // Puts one clip on stage. False when the device refuses it at any step, in which
  // case nothing is playing and the caller decides whether the next clip is worth
  // trying -- the queue must not stall on one rejection.
  bool startClip(const Clip &clip);
  // Watchdog tick: force-closes a clip whose deadline has passed with no
  // WOM_DONE (a dead device never completes its buffer), then reports the
  // queue as drained so the voice path does not wait for ever.
  void checkPlaybackAlive();

  QVector<Clip> queue_;   // clips waiting for the one on stage
  HWAVEOUT wave_ = nullptr;
  QByteArray data_;       // the clip on stage; must outlive its header
  WAVEHDR header_ = {};
  // Watchdog for a device that dies mid-clip: winmm has no error callback, so
  // a WOM_DONE that never arrives is otherwise indistinguishable from a slow
  // driver -- without this the player wedged until the process restarted
  // (2026-12-12 defect review, C-1).
  QTimer* watchdog_ = nullptr;
  qint64 deadlineMs_ = 0;
  // onWaveDone()'s entry checks this gate: the destructor stores false BEFORE
  // resetting the device, so a WOM_DONE racing the destructor is filtered
  // before any member is touched (2026-12-12 defect review, C-2).
  std::atomic<bool> alive_{true};
};
