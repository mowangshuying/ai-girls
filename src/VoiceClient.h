#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include "behaviour/SseParser.h"

class QNetworkAccessManager;
class QNetworkReply;

// The voice halves of the user-brought model connection (2026-12-12): speech
// to text and text to speech, both gated exactly like ChatClient -- nothing is
// sent unless the caller passes the configured endpoint and key, no retry, no
// queue, one request at a time, the key never logged.
//
//   asr():  one non-streaming POST to <baseUrl>/chat/completions with the
//           recorded WAV as a base64 Data URI (OpenAI-compatible shape, model
//           qwen3-asr-flash). Emits asrFinished(transcript) or asrFailed(reason).
//   tts():  one streaming POST to the DashScope-native generation endpoint
//           (X-DashScope-SSE: enable, model qwen3-tts-flash, voice Cherry).
//           The SSE frames carry output.audio.data as base64 24 kHz mono s16le
//           PCM; the chunks are concatenated and handed back as one buffer for
//           AudioPlayer. Emits ttsFinished(pcm) or ttsFailed(reason).
//
// The TTS endpoint is the DashScope-native /api/v1 path, NOT the
// compatible-mode path the text chat uses, so the caller passes its root
// explicitly (derived from the configured URL by Pet, which owns the rules).
class VoiceClient : public QObject
{
  Q_OBJECT

public:
  explicit VoiceClient(QObject *parent = nullptr);

  void asr(const QString &baseUrl, const QString &key, const QString &model, const QByteArray &wav);
  void tts(const QString &nativeBaseUrl, const QString &key, const QString &model,
           const QString &voice, const QString &text);

  // Cancels whatever is in flight. Emits no terminal signal -- the caller that
  // cancelled owns the outcome line.
  void abort();

  bool isBusy() const { return active_ != nullptr; }

signals:
  void asrFinished(const QString &text);
  void asrFailed(const QString &reason);
  void ttsFinished(const QByteArray &pcm);
  void ttsFailed(const QString &reason);

private:
  void finishAsr(const QString &text);
  void finishTts();
  void collectTtsChunk(const QByteArray &frame);
  void fail(const QString &reason);
  void cleanupReply();

  QNetworkAccessManager *manager_ = nullptr;
  QNetworkReply *active_ = nullptr;
  sse::LineSplitter splitter_;
  bool isTts_ = false;
  QByteArray pcm_;
  // Request generation. The whole-request timeout timer captures the
      // generation it was armed for; a timer outliving its own request must
      // not kill whatever request is in flight when it fires.
  quint64 requestGen_ = 0;
  bool done_ = false;
};
