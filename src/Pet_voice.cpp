// Theme slice of the Pet class implementation: the voice pipeline. Mic
// capture state machine (onBubbleMic / cancelRecording / sendRecorded), the
// speak queue (pumpSpeakQueue / speakReply) and the endpoint helper
// (nativeVoiceBase), plus the spoken-text helpers only they use. Every line
// moved verbatim out of Pet.cpp, behaviour unchanged. This file carries tr()
// strings -- it MUST stay in the lupdate file list (see CMakeLists.txt and
// AGENTS.md).

#include "Pet.h"

#include <QRegularExpression>

#include "AppConfig.h"
#include "AudioPlayer.h"
#include "AudioRecorder.h"
#include "PetChatBubble.h"
#include "PetConversation.h"
#include "VoiceClient.h"
#include "behaviour/ActionTool.h"

// The voice path (2026-12-12). Push-to-talk: the first mic click opens the
// microphone, the second closes it and sends the recording through the SAME
// conversation send the keyboard uses -- so voice commands reach the tools and
// the memory exactly like typed ones. Every refusal is a quiet status line in
// the bubble, never a dialog (§13).
void Pet::onBubbleMic()
{
    if (recording_) {
        recording_ = false;
        chatBubble_->setRecording(false);
        recorder_->stop();  // captured() follows into sendRecorded(), on this same stack
        // A push-to-talk with nothing said has no audio to transcribe, and stop()
        // deliberately emits nothing for it. Without this line the bubble would just
        // sit on "正在听…" with no explanation and no way to tell it ended.
        if (!awaitingAsr_) {
            chatBubble_->showStatus(tr("没听到什么，再说一次试试。"));
        }
        return;
    }
    if (awaitingAsr_) {
        chatBubble_->showStatus(tr("还在识别上一句…"));
        return;
    }
    if (conversation_->isBusy()) {
        chatBubble_->showStatus(tr("她还在回话，稍后再说"));
        return;
    }
    const QString baseUrl = appConfig::modelUrl(QString());
    if (baseUrl.isEmpty()) {
        chatBubble_->showStatus(tr("还没有配置模型地址：请先在「设置 → 模型」填写地址、密钥与模型名称。"));
        return;
    }
    if (nativeVoiceBase(baseUrl).isEmpty()) {
        chatBubble_->showStatus(tr("语音识别端点不可用：模型地址需要是 DashScope 兼容地址（…/compatible-mode/v1）。"));
        return;
    }
    // Barge-in, two layers: the playing voice stops above, and a synthesis still
    // in flight is aborted here -- otherwise ttsFinished() would fire mid-recording
    // and player_->play() would broadcast her voice into the microphone. The lines
    // waiting to be spoken are dropped with it: pressing the mic is an explicit
    // "be quiet and listen".
    bargeInVoice();
    if (!recorder_->start()) {
        chatBubble_->showStatus(tr("没有可用的麦克风"));
        return;
    }
    recording_ = true;
    chatBubble_->setRecording(true);
    chatBubble_->showStatus(tr("正在听…"));
}

void Pet::onBubbleSpeak()
{
    const bool next = !appConfig::voiceSpeak(false);
    appConfig::setVoiceSpeak(next);
    chatBubble_->setSpeaking(next);
    // D-15 (2026-12-17): speakReply() stays silent on a non-DashScope address by
    // design (the voice half is off there). The user flipping the speaker on
    // deserves to hear why nothing will ever be read -- a lit icon that never
    // speaks was a silent dead switch.
    if (next && nativeVoiceBase(appConfig::modelUrl(QString())).isEmpty()) {
        chatBubble_->showStatus(
            tr("朗读已开，但模型地址不是 DashScope 兼容地址（需 …/compatible-mode/v1），她不会读出声。"));
    }
}

// The bubble is the only surface that ever holds the microphone, so its dismissal
// has to end the capture. This is a cancellation rather than a stop: audio gathered
// behind a window the user already closed is neither worth sending nor worth
// keeping, and the 30 s cap used to deliver it anyway -- a transcript of whatever the
// room said after the user hung the bubble up, sent as if it had just been asked.
void Pet::cancelRecording()
{
    if (!recording_) {
        return;
    }
    recording_ = false;
    recorder_->cancel();
    if (chatBubble_) {
        chatBubble_->setRecording(false);
    }
    qInfo().noquote() << QStringLiteral("语音：气泡收起，本次录音已取消（未发送）");
}

void Pet::sendRecorded(const QByteArray& wav)
{
    // Every recording ends through here -- the release branch in onBubbleMic() and
    // the 30 s cap inside the recorder alike -- so the state is released on this one
    // path: the cap path bypassed onBubbleMic's release branch, which used to leave
    // recording_ and the bubble's "listening" state on and swallow the next mic
    // click.
    recording_ = false;
    chatBubble_->setRecording(false);
    // Barge-in: the user spoke, so her voice yields. The synthesis in flight
    // is abandoned and everything waiting to be spoken is dropped -- without
    // this the ASR would hit a busy voice channel and the recording would be
    // lost with no feedback. abort() emits nothing, so the flags are cleared
    // here rather than by a terminal signal.
    bargeInVoice();
    awaitingAsr_ = true;
    chatBubble_->showStatus(tr("识别中…"));
    voiceClient_->asr(appConfig::modelUrl(QString()), appConfig::modelKey(),
                      appConfig::voiceName(QStringLiteral("qwen3-asr-flash")), wav);
}

namespace {

// Waiting lines cap for the synthesis queue (see Pet::speakQueue_). This is
// the courtesy budget between DIFFERENT replies; the sentences of one reply are
// never capped by it. The drop-oldest bottom exists for pathological tool
// chains only -- sized so that a normal chain never reaches it (D-5, 2026-12-16).
constexpr int kSpeakQueueMax = 10;

// Markdown -> plain speech. The bubble renders Markdown, so that is what the
// user reads; the markup itself must not reach the synthesizer.
QString spokenPlainText(QString text)
{
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]+)\\]\\([^)]*\\)"));
    text.replace(link, QStringLiteral("\\1"));
    static const QRegularExpression lineMarker(
        QStringLiteral("(?m)^\\s*(?:#{1,6}\\s+|>\\s?|[-*+]\\s+|\\d+[.)]\\s+)"));
    text.replace(lineMarker, QString());
    static const QRegularExpression emphasis(QStringLiteral("\\*\\*|__|~~|`|\\*"));
    text.replace(emphasis, QString());
    return text.simplified();
}

// The context-length cap cuts at a sentence boundary when it can: a hard
// left(n) would chop mid-word and the synthesizer would read half a thought.
QString cutAtSentenceBoundary(const QString& text, int limit)
{
    if (limit <= 0 || text.size() <= limit) {
        return limit <= 0 ? QString() : text;
    }
    QString head = text.left(limit);
    int cut = -1;
    for (const QChar mark : QStringLiteral("。！？!?…\n")) {
        cut = qMax(cut, head.lastIndexOf(mark));
    }
    if (cut >= limit / 2) {
        head = head.left(cut + 1);
    }
    return head.trimmed();
}

// Long replies are SPLIT into <= limit chunks at sentence boundaries instead of
// being cut to the first one: the bubble still shows the whole text, so reading
// only its first half made her stop mid-thought (s1.0.0 registered design risk).
// Every chunk is queued, so the spoken order matches the text order; the chunk
// count follows the reply length and is deliberately not capped by
// kSpeakQueueMax -- that cap is the courtesy budget for DIFFERENT replies, not
// for the sentences of the one the user is hearing right now.
QStringList splitForSpeaking(const QString& text, int limit)
{
    QStringList parts;
    QString rest = text;
    while (rest.size() > limit) {
        const QString part = cutAtSentenceBoundary(rest, limit);
        if (part.isEmpty() || part.size() >= rest.size()) {
            break;  // no sentence boundary to cut at: let the tail over-run the limit
        }
        parts.append(part);
        rest.remove(0, part.size());
    }
    if (!rest.trimmed().isEmpty()) {
        parts.append(rest.trimmed());
    }
    return parts;
}

} // namespace

void Pet::pumpSpeakQueue()
{
    if (awaitingTts_ || speakQueue_.isEmpty()) {
        return;
    }
    speakReply(speakQueue_.takeFirst());
}

void Pet::speakReply(const QString& text)
{
    qInfo().noquote() << QStringLiteral("朗读：回复定稿进入 speakReply（%1 字）").arg(text.size());
    if (!appConfig::voiceSpeak(false)) {
        qInfo().noquote() << QStringLiteral("朗读：开关关闭，跳过");
        return;
    }
    if (awaitingTts_) {
        // Serialize instead of dropping: the reply is kept and spoken right
        // after the synthesis in flight. Cap drops the OLDEST waiting line so
        // the newest words are never the ones lost.
        if (speakQueue_.size() >= kSpeakQueueMax) {
            speakQueue_.removeFirst();
            qInfo().noquote() << QStringLiteral("朗读：排队已满，丢弃最早一条");
        }
        speakQueue_.append(text);
        qInfo().noquote() << QStringLiteral("朗读：合成进行中，排队（队列长 %1）").arg(speakQueue_.size());
        return;
    }
    const QString baseUrl = appConfig::modelUrl(QString());
    const QString native = nativeVoiceBase(baseUrl);
    if (native.isEmpty()) {
        return;  // not a DashScope-compatible URL: the voice half stays off
    }
    // She reads what the user reads: tool-call blocks come out, and so does
    // the markup the bubble renders away -- asterisks and heading hashes read
    // aloud are not her words. User ruling 2026-12-17 (the fix of the
    // first attempt, which wrongly silenced the whole reply): ONLY the
    // braced part stays silent, the prose around it reads normally. The six
    // known tool calls are already gone via displayText(); the model ALSO
    // invents bare `{{动作名}}` blocks (catalogue names without the display:
    // prefix, seen live in chat-history.json) and occasionally leaves an
    // unclosed `{{...` tail behind -- parse() keeps both verbatim by design
    // (fail-closed execution must not guess), but for the synthesizer every
    // brace block is protocol noise. So the voice pass strips whatever is
    // left: every well-formed {{...}} pair, then any tail from the first
    // leftover "{{".
    QString stripped = action_tool::displayText(text);
    static const QRegularExpression braceBlock(QStringLiteral("\\{\\{[^}]*\\}\\}"));
    stripped.remove(braceBlock);
    const int leftoverBrace = stripped.indexOf(QStringLiteral("{{"));
    if (leftoverBrace >= 0) {
        qInfo().noquote() << QStringLiteral("朗读：剥离后残留未闭合工具块，截断尾部（%1 字起）")
                                     .arg(leftoverBrace);
        stripped = stripped.left(leftoverBrace);
    }
    const QString spokenFull = spokenPlainText(stripped);
    if (spokenFull.isEmpty()) {
        qInfo().noquote() << QStringLiteral("朗读：剥离工具调用后无正文，跳过");
        return;
    }
    // The default voice belongs to a family: Cherry is a qwen3-tts voice and is
    // INVALID on the qwen-audio-3.0 TTS models (measured: InvalidParameter
    // "Request voice is invalid"). Pick the family-matching default unless the
    // user stored a voice of their own.
    const bool ttsAudioFamily = appConfig::voiceTtsModel(
        QStringLiteral("qwen3-tts-flash")).startsWith(QLatin1String("qwen-audio"));
    const QString fallbackVoice = ttsAudioFamily
        ? QStringLiteral("longanlingxin")   // qwen-audio-3.0 system voice
        : QStringLiteral("Cherry");
    qInfo().noquote() << QStringLiteral("朗读：开始合成（%1 字，端点 %2）")
                              .arg(spokenFull.size()).arg(native);
    awaitingTts_ = true;
    // D-24: she is about to speak -- say so, on both surfaces. Cleared when the
    // player runs dry (Pet::setupVoice) or on any barge-in.
    conversation_->postStatus(tr("朗读中…"));
    // Long replies are read in sentence-boundary chunks (splitForSpeaking), the
    // first synthesised now and the rest queued by pumpSpeakQueue().
    const QStringList spokenParts = splitForSpeaking(spokenFull, appConfig::voiceContextLen(600));
    if (spokenParts.isEmpty()) {
        qInfo().noquote() << QStringLiteral("朗读：分段后为空，跳过");
        awaitingTts_ = false;
        return;
    }
    qInfo().noquote() << QStringLiteral("朗读：开始合成（%1 字，分 %2 段，端点 %3）")
                              .arg(spokenParts.at(0).size()).arg(spokenParts.size()).arg(native);
    voiceClient_->tts(native, appConfig::modelKey(),
                      appConfig::voiceTtsModel(QStringLiteral("qwen3-tts-flash")),
                      appConfig::voiceTtsVoice(fallbackVoice), spokenParts.first());
    for (int i = 1; i < spokenParts.size(); ++i) {
        speakQueue_.append(spokenParts.at(i));
    }
    // The synthesis in flight IS the speaking edge (2026-12-18): the bubble that
    // shows this reply holds from here, and the talk pose outlives the turn.
    updateSpeaking();
}

QString Pet::nativeVoiceBase(const QString& baseUrl) const
{
    // The TTS generation endpoint lives on the DashScope-native /api/v1 tree,
    // one level away from the compatible-mode tree the text chat uses. Deriving
    // keeps ONE configured address; a URL without the marker gets no voice at
    // all rather than a guessed endpoint.
    const int marker = baseUrl.lastIndexOf(QLatin1String("/compatible-mode/v1"));
    if (marker < 0) {
        return QString();
    }
    return baseUrl.left(marker) + QLatin1String("/api/v1");
}
