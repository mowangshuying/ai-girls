#include "VoiceClient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

namespace {

// Whole-request ceiling for both voice calls. Unlike the streaming text chat
// (an idle ceiling), these are bounded one-shot exchanges: a transcript for a
// sentence or a spoken reply never takes a minute.
constexpr int kVoiceTimeoutMs = 45000;

// The server's own message out of an error body, or a plain fallback. The JSON is
// parsed whatever the status code: a 400 from this API family still carries
// {"message": ...}, and this is only ever reached on a failed request.
QString errorText(const QByteArray &body)
{
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QString message = root.value(QLatin1String("message")).toString();
    if (!message.isEmpty()) {
        return message;
    }
    // The compatible-mode family wraps the reason one level down:
    // {"error":{"message": ...}} -- without this the user only ever sees
    // the plain fallback and the server's own explanation is lost.
    const QString wrapped = root.value(QLatin1String("error")).toObject()
                                .value(QLatin1String("message")).toString();
    if (!wrapped.isEmpty()) {
        return wrapped;
    }
    return QStringLiteral("请求失败");
}

} // namespace

VoiceClient::VoiceClient(QObject *parent)
    : QObject(parent), manager_(new QNetworkAccessManager(this))
{
}

void VoiceClient::asr(const QString &baseUrl, const QString &key, const QString &model,
                      const QByteArray &wav)
{
    if (active_) {
        // Never silent: the caller set its awaiting flag before calling, and
        // a return without a terminal signal would leave it stuck.
        emit asrFailed(QStringLiteral("语音通道正忙，这次没听成，请再说一次。"));
        return;
    }
    isTts_ = false;
    const quint64 gen = ++requestGen_;
    done_ = false;
    pcm_.clear();
    splitter_.reset();

    // Both dialects carry the same Data URI, and a 30 s capture is ~1 MB of PCM: the
    // base64 pass runs ONCE here rather than once per branch (the native shape used
    // to encode the audio, build the compatible-mode message array on the side, and
    // then throw that array away).
    const QString audioDataUri =
        QLatin1String("data:audio/wav;base64,") + QString::fromLatin1(wav.toBase64());
    QJsonObject body;
    body.insert(QLatin1String("model"), model);
    // The Qwen-Audio-ASR family speaks the DashScope-native dialect: a wrapped
    // input.messages and a REQUIRED parameters.format (without it the gateway
    // answers a bare 400 -- measured 2026-12-12). Everything else
    // (qwen3-asr-flash) speaks the OpenAI-compatible chat/completions the text
    // client uses. The native route lives one /api/v1 away from the compatible
    // base, same derivation nativeVoiceBase applies for the TTS side.
    const bool audioFamily = model.startsWith(QLatin1String("qwen-audio"));
    QString requestUrl;
    if (audioFamily) {
        const int marker = baseUrl.lastIndexOf(QLatin1String("/compatible-mode/v1"));
        const QString native = marker < 0 ? baseUrl : baseUrl.left(marker) + QLatin1String("/api/v1");
        requestUrl = native + QLatin1String("/services/aigc/multimodal-generation/generation");
        QJsonArray nativeContent;
        QJsonObject nativeAudio;
        nativeAudio.insert(QLatin1String("type"), QLatin1String("input_audio"));
        QJsonObject nativeData;
        nativeData.insert(QLatin1String("data"), audioDataUri);
        nativeAudio.insert(QLatin1String("input_audio"), nativeData);
        nativeContent.append(nativeAudio);
        QJsonObject nativeUser;
        nativeUser.insert(QLatin1String("role"), QLatin1String("user"));
        nativeUser.insert(QLatin1String("content"), nativeContent);
        QJsonArray nativeMessages;
        nativeMessages.append(nativeUser);
        QJsonObject input;
        input.insert(QLatin1String("messages"), nativeMessages);
        QJsonObject parameters;
        parameters.insert(QLatin1String("format"), QLatin1String("wav"));
        // Numeric, like the TTS path below: the DashScope native API defines the
        // field as an integer, and a string risks being rejected or ignored.
        parameters.insert(QLatin1String("sample_rate"), 16000);
        body.insert(QLatin1String("input"), input);
        body.insert(QLatin1String("parameters"), parameters);
    } else {
        requestUrl = baseUrl + QLatin1String("/chat/completions");
        QJsonObject audio;
        audio.insert(QLatin1String("data"), audioDataUri);
        QJsonObject audioPart;
        audioPart.insert(QLatin1String("type"), QLatin1String("input_audio"));
        audioPart.insert(QLatin1String("input_audio"), audio);
        QJsonArray content;
        content.append(audioPart);
        QJsonObject user;
        user.insert(QLatin1String("role"), QLatin1String("user"));
        user.insert(QLatin1String("content"), content);
        QJsonArray messages;
        messages.append(user);
        body.insert(QLatin1String("messages"), messages);
        body.insert(QLatin1String("stream"), false);
        // Inverse text normalisation: a spoken "向右走一百" must reach the walk
        // parser as "100", not as the spelled-out numeral.
        QJsonObject asrOptions;
        asrOptions.insert(QLatin1String("enable_itn"), true);
        body.insert(QLatin1String("asr_options"), asrOptions);
    }

    // Two statements on purpose: QNetworkRequest request(QUrl(requestUrl)) is
    // the most vexing parse -- MSVC reads it as a function DECLARATION
    // (QUrl(requestUrl) parses as "QUrl parameter"), and every later use of
    // request then fails as an overloaded function.
    const QUrl requestAddr(requestUrl);
    QNetworkRequest request(requestAddr);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QLatin1String("application/json"));
    request.setRawHeader(QByteArrayLiteral("Authorization"), "Bearer " + key.toUtf8());
    // HTTP/1.1, as everywhere else in this app: h2 failures are not actionable text.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    active_ = manager_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    // The callbacks below hold the reply they were connected to rather than reading
    // active_: cleanupReply() nulls that member, and a signal already posted when it
    // does would otherwise dereference null -- or, if the caller started the next
    // request from inside a terminal signal, drain that request's bytes here.
    QNetworkReply *reply = active_;
    QTimer::singleShot(kVoiceTimeoutMs, this, [this, gen] {
        if (gen == requestGen_ && active_ && !done_) {
            done_ = true;
            cleanupReply();
            fail(QStringLiteral("语音请求超时"));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, audioFamily, reply] {
        if (done_) {
            return;
        }
        done_ = true;
        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool transportOk = reply->error() == QNetworkReply::NoError
            && status >= 200 && status < 300;
        cleanupReply();
        if (!transportOk) {
            fail(errorText(body));
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        // Native family: output.text (the accumulated transcript); compatible
        // family: choices[0].message.content.
        QString text;
        if (audioFamily) {
            const QJsonObject output = doc.object().value(QLatin1String("output")).toObject();
            text = output.value(QLatin1String("text")).toString();
            if (text.isEmpty()) {
                text = output.value(QLatin1String("sentence")).toObject()
                           .value(QLatin1String("text")).toString();
            }
        } else {
            const QJsonArray choices = doc.object().value(QLatin1String("choices")).toArray();
            text = choices.at(0).toObject()
                       .value(QLatin1String("message")).toObject()
                       .value(QLatin1String("content")).toString();
        }
        text = text.trimmed();
        if (text.isEmpty()) {
            fail(QStringLiteral("没有识别到内容"));
            return;
        }
        emit asrFinished(text);
    });
}

void VoiceClient::tts(const QString &nativeBaseUrl, const QString &key, const QString &model,
                      const QString &voice, const QString &text)
{
    if (active_) {
        emit ttsFailed(QStringLiteral("语音通道正忙"));
        return;
    }
    isTts_ = true;
    const quint64 gen = ++requestGen_;
    done_ = false;
    pcm_.clear();
    splitter_.reset();

    QJsonObject input;
    input.insert(QLatin1String("text"), text);
    input.insert(QLatin1String("voice"), voice);
    // Endpoint per family: the Qwen-Audio-3.0 TTS series lives on the
    // SpeechSynthesizer route and takes an explicit pcm/24000 format (raw
    // chunks -- exactly what AudioPlayer consumes); qwen3-tts-flash lives on
    // the multimodal-generation route. Both answer SSE with
    // output.audio.data base64 chunks.
    const bool audioFamily = model.startsWith(QLatin1String("qwen-audio"));
    const QString ttsPath = audioFamily
        ? QLatin1String("/services/audio/tts/SpeechSynthesizer")
        : QLatin1String("/services/aigc/multimodal-generation/generation");
    // Both families get an explicit pcm/24000 request: the service default
    // is mp3, and mp3 bytes fed to the player as raw PCM are noise (the
    // qwen3-tts path used to rely on that default).
    input.insert(QLatin1String("format"), QLatin1String("pcm"));
    input.insert(QLatin1String("sample_rate"), 24000);
    QJsonObject body;
    body.insert(QLatin1String("model"), model);
    body.insert(QLatin1String("input"), input);

    QNetworkRequest request(QUrl(nativeBaseUrl + ttsPath));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QLatin1String("application/json"));
    request.setRawHeader(QByteArrayLiteral("Authorization"), "Bearer " + key.toUtf8());
    // HTTP/1.1 on purpose, same as the streaming text request and for the same
    // reason: an h2 teardown arrives mid-stream after chunks were already played and
    // reports itself as a bare "Unknown error". One POST gains nothing from h2.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    // The SSE switch is what makes the response carry base64 PCM chunks instead
    // of an OSS URL -- the chunks feed AudioPlayer directly.
    request.setRawHeader(QByteArrayLiteral("X-DashScope-SSE"), QByteArrayLiteral("enable"));
    // Same identity rule as the asr side: these two callbacks belong to THIS reply.
    // A readyRead that lands after cleanupReply() while a fresh request owns active_
    // used to steal that request's bytes into this stream's parser.
    active_ = manager_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    QNetworkReply *reply = active_;
    QTimer::singleShot(kVoiceTimeoutMs, this, [this, gen] {
        if (gen == requestGen_ && active_ && !done_) {
            done_ = true;
            cleanupReply();
            fail(QStringLiteral("语音请求超时"));
        }
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (done_) {
            return; // this round is over; anything still arriving belongs to none
        }
        splitter_.append(reply->readAll());
        QByteArray frame;
        while (splitter_.nextFrame(&frame)) {
            collectTtsChunk(frame);
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (done_) {
            return;
        }
        done_ = true;
        // The SSE tail may still hold a buffered frame; drain before judging.
        splitter_.append(reply->readAll());
        QByteArray frame;
        while (splitter_.nextFrame(&frame)) {
            collectTtsChunk(frame);
        }
        // A last event that arrived without its terminating blank line is only
        // promoted by flush(); skipping it silently dropped the final chunk --
        // the tail of her sentence.
        while (splitter_.flush(&frame)) {
            collectTtsChunk(frame);
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool transportOk = reply->error() == QNetworkReply::NoError
            && status >= 200 && status < 300;
        const QByteArray body = reply->readAll();
        cleanupReply();
        if (!transportOk) {
            fail(errorText(body));
            return;
        }
        if (pcm_.isEmpty()) {
            fail(QStringLiteral("没有返回语音数据"));
            qInfo().noquote() << QStringLiteral("语音合成：一个音频块都没收到");
            return;
        }
        qInfo().noquote() << QStringLiteral("语音合成：完成，共 %1 字节 PCM").arg(pcm_.size());
        emit ttsFinished(pcm_);
    });
}

void VoiceClient::abort()
{
    if (active_) {
        QNetworkReply *reply = active_;
        active_ = nullptr;
        done_ = true;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

// One SSE frame -> zero or more decoded PCM bytes. A frame is field lines
// ("event:result", "data:{json}"); only data lines carry payload, and the
// "data:" prefix must be stripped before the JSON parse -- feeding the raw
// frame to QJsonDocument always yields a null document (this is exactly the
// silent all-chunks-dropped bug that ate the speak-back audio on first run).
void VoiceClient::collectTtsChunk(const QByteArray &frame)
{
    const QList<QByteArray> lines = frame.split('\n');
    for (const QByteArray &line : lines) {
        if (!line.startsWith("data:")) {
            continue;  // event:/comment field lines carry no audio
        }
        const QJsonDocument doc = QJsonDocument::fromJson(line.mid(5));
        const QJsonObject audio = doc.object().value(QLatin1String("output"))
                                      .toObject().value(QLatin1String("audio")).toObject();
        const QString data = audio.value(QLatin1String("data")).toString();
        if (!data.isEmpty()) {
            pcm_.append(QByteArray::fromBase64(data.toUtf8()));
        }
    }
}

void VoiceClient::fail(const QString &reason)
{
    if (isTts_) {
        emit ttsFailed(reason);
    } else {
        emit asrFailed(reason);
    }
}

void VoiceClient::cleanupReply()
{
    if (!active_) {
        return;
    }
    QNetworkReply *reply = active_;
    active_ = nullptr;
    // Disconnect first, then abort, then deleteLater -- the text client's order and
    // for its reasons. deleteLater() does not detach anything: the reply stays alive
    // and connected until the event loop reaps it, so a signal already posted in that
    // window used to reach the lambdas above with active_ either null (a crash on
    // readAll) or pointing at the NEXT request (its bytes parsed as this one's). And
    // aborting without disconnecting makes abort() itself emit finished() straight
    // back into a handler the caller already considers closed.
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}
