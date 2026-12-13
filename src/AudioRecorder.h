#pragma once

#include <QByteArray>
#include <QObject>

class QAudioSource;
class QIODevice;
class QTimer;

// Push-to-talk microphone capture behind the bubble's mic control. The device is
// opened only between start() and stop() -- never at launch, never in the
// background -- which is the whole privacy story of the voice feature: no user
// action, no microphone. Capture is 16 kHz mono s16le (what the ASR endpoint
// wants), accumulated in memory and handed back as one ready-to-send WAV blob.
// A hard cap stops the capture by itself, so a forgotten click cannot record
// for ever.
class AudioRecorder : public QObject
{
  Q_OBJECT

public:
  explicit AudioRecorder(QObject *parent = nullptr);

  bool isRecording() const { return source_ != nullptr; }

  // Opens the default input and starts accumulating. False when there is no
  // usable input device (or it refuses the format): the caller just reports
  // "no microphone" and stays silent.
  bool start();

  // Closes the device and emits captured() with the WAV blob (44-byte canonical
  // header + the recorded PCM). Zero-length recordings emit nothing to send.
  void stop();

  // Closes the device and throws the buffer away, emitting nothing. stop() is the
  // user finishing a sentence; cancel() is the surface that asked for it going away
  // mid-sentence -- capture must not survive the bubble, and it must not be sent
  // either. The privacy promise is that no microphone is left listening behind a
  // window the user already dismissed.
  void cancel();

signals:
  void captured(const QByteArray &wav);

private:
  void onCapTimeout();
  // Shared teardown for stop() and cancel(): timer off, stream drained and closed,
  // device gone. The samples come back instead of staying in the member, so each
  // caller decides what they mean -- send them, or drop them.
  QByteArray closeDevice();

  QAudioSource *source_ = nullptr;
  QIODevice *sink_ = nullptr; // the push-mode stream QAudioSource hands out
  QByteArray pcm_;
  QTimer *capTimer_ = nullptr;
  // One-second liveness poll: a device that disappears mid-capture fires no
  // signal in Qt6, but error() leaves NoError -- this delivers the captured
  // audio early instead of waiting out the cap with a dead device.
  QTimer *errorTimer_ = nullptr;
};
