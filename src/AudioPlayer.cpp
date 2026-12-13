#include "AudioPlayer.h"

#include <QDateTime>
#include <QDebug>
#include <QTimer>

namespace {

// The source format every TTS backend hands us: 24 kHz mono s16le.
WAVEFORMATEX sourceWaveFormat()
{
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = 24000;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = 48000;
    return format;
}

// Fallback format for drivers that reject 24 kHz mono: 48 kHz stereo s16,
// the format the measured cloud-desktop endpoint prefers.
WAVEFORMATEX fallbackWaveFormat()
{
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = 48000 * 4;
    return format;
}

// Asks the driver whether it takes a format without opening the device
// (WAVE_FORMAT_QUERY): the format is chosen before anything is queued, so a
// queued clip carries the format it will be played in.
bool formatAccepted(const WAVEFORMATEX &format)
{
    return waveOutOpen(nullptr, WAVE_MAPPER, const_cast<WAVEFORMATEX*>(&format),
                       0, 0, WAVE_FORMAT_QUERY) == MMSYSERR_NOERROR;
}

// Convert 24 kHz mono s16le into 48 kHz stereo s16 (linear resample +
// channel duplication). waveOut takes s16 only, so no float branch.
QByteArray convertToFallback(const QByteArray& pcm)
{
    const int inCount = int(pcm.size() / 2);
    const int outCount = qMax(1, inCount * 2);
    const short* src = reinterpret_cast<const short*>(pcm.constData());
    QByteArray res;
    res.resize(outCount * 2 * 2);
    for (int i = 0; i < outCount; ++i) {
        const double pos = i * double(inCount - 1) / qMax(1, outCount - 1);
        const int j = qBound(0, int(pos), inCount - 1);
        const int k = qMin(j + 1, inCount - 1);
        const double value = src[j] + (src[k] - src[j]) * (pos - j);
        const short sv = short(qBound(-32768.0, value, 32767.0));
        memcpy(res.data() + i * 4, &sv, 2);
        memcpy(res.data() + i * 4 + 2, &sv, 2);
    }
    return res;
}

// The waveOut callback runs on the audio thread: hop back to the object's
// thread before touching members. The completing handle travels along so the
// main thread can tell this stream's WOM_DONE from a stale one.
void CALLBACK waveOutDone(HWAVEOUT hwo, UINT msg, DWORD_PTR instance, DWORD_PTR, DWORD_PTR)
{
    if (msg != WOM_DONE || instance == 0) {
        return;
    }
    auto* self = reinterpret_cast<AudioPlayer*>(instance);
    QMetaObject::invokeMethod(self, [self, hwo] { self->onWaveDone(hwo); }, Qt::QueuedConnection);
}

// Cap for the playback queue. The tool loop speaks once per round; four clips
// behind the one on stage is a conversation running ahead of its own voice.
constexpr int kMaxQueuedClips = 4;

} // namespace

AudioPlayer::AudioPlayer(QObject *parent)
    : QObject(parent)
{
    // Low-frequency liveness check: one tick per second while a clip is on
    // stage (armed per clip in startClip, stopped in stop).
    watchdog_ = new QTimer(this);
    watchdog_->setInterval(1000);
    connect(watchdog_, &QTimer::timeout, this, &AudioPlayer::checkPlaybackAlive);
}

AudioPlayer::~AudioPlayer()
{
    // The gate closes before the reset: the WOM_DONE the reset generates is
    // filtered at the callback's first line, on the audio thread.
    alive_.store(false, std::memory_order_release);
    stop();
}

bool AudioPlayer::buildClip(const QByteArray &pcm, Clip *clip) const
{
    if (formatAccepted(sourceWaveFormat())) {
        clip->format = sourceWaveFormat();
        clip->data = pcm;
        return true;
    }
    if (formatAccepted(fallbackWaveFormat())) {
        clip->format = fallbackWaveFormat();
        clip->data = convertToFallback(pcm);
        return true;
    }
    return false;
}

bool AudioPlayer::play(const QByteArray &pcm)
{
    // s16 PCM is two bytes per sample: an odd-sized payload is a corrupted or
    // wrongly-decoded stream, and convertToFallback's qBound asserts on it in
    // debug builds (and reads one byte out of bounds in release).
    if (pcm.isEmpty() || (pcm.size() % 2) != 0) {
        return false;
    }
    Clip clip;
    if (!buildClip(pcm, &clip)) {
        qInfo().noquote() << QStringLiteral("语音播放：24k 单声道与 48k 立体声 s16 都没有设备接受");
        return false;
    }
    if (wave_) {
        // Something is on stage: queue behind it instead of beheading it.
        if (queue_.size() >= kMaxQueuedClips) {
            qInfo().noquote() << QStringLiteral("语音播放：队列已满，丢掉最早的一段");
            queue_.removeFirst();
        }
        queue_.append(clip);
        return true;
    }
    return startClip(clip);
}

bool AudioPlayer::startClip(const Clip &clip)
{
    HWAVEOUT wave = nullptr;
    const MMRESULT opened = waveOutOpen(&wave, WAVE_MAPPER,
                                        const_cast<WAVEFORMATEX*>(&clip.format),
                                        reinterpret_cast<DWORD_PTR>(&waveOutDone),
                                        reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION);
    if (opened != MMSYSERR_NOERROR) {
        qInfo().noquote() << QStringLiteral("语音播放：waveOutOpen 失败，mmresult=%1（%2 Hz %3 声道）")
                                 .arg(int(opened)).arg(clip.format.nSamplesPerSec).arg(int(clip.format.nChannels));
        return false;
    }
    wave_ = wave;
    data_ = clip.data;
    header_ = {};
    header_.lpData = data_.data();
    header_.dwBufferLength = DWORD(data_.size());
    header_.dwFlags = 0;
    const MMRESULT prepared = waveOutPrepareHeader(wave_, &header_, sizeof(header_));
    if (prepared != MMSYSERR_NOERROR) {
        qInfo().noquote() << QStringLiteral("语音播放：waveOutPrepareHeader 失败，mmresult=%1").arg(int(prepared));
        waveOutClose(wave_);
        wave_ = nullptr;
        data_.clear();
        return false;
    }
    const MMRESULT written = waveOutWrite(wave_, &header_, sizeof(header_));
    if (written != MMSYSERR_NOERROR) {
        qInfo().noquote() << QStringLiteral("语音播放：waveOutWrite 失败，mmresult=%1").arg(int(written));
        waveOutUnprepareHeader(wave_, &header_, sizeof(header_));
        waveOutClose(wave_);
        wave_ = nullptr;
        data_.clear();
        return false;
    }
    qInfo().noquote() << QStringLiteral("语音播放：开始播 %1 字节（%2 Hz %3 声道 s16，队列还有 %4 段）")
                             .arg(data_.size()).arg(clip.format.nSamplesPerSec)
                             .arg(int(clip.format.nChannels)).arg(queue_.size());
    // The watchdog deadline is the clip's own play-out time plus a grace period:
    // a healthy driver always beats it, a dead one never reaches WOM_DONE.
    deadlineMs_ = QDateTime::currentMSecsSinceEpoch()
        + qint64(data_.size()) * 1000 / qint64(clip.format.nAvgBytesPerSec) + 2000;
    watchdog_->start(1000);
    return true;
}

void AudioPlayer::onWaveDone(HWAVEOUT hwo)
{
    // The destructor closes this gate before resetting the device, so the
    // WOM_DONE the reset generates is filtered right here; the alive_ comment
    // on the member covers the race this guards (2026-12-12 review, C-2).
    if (!alive_.load(std::memory_order_acquire)) {
        return;
    }
    // A stream that was reset in stop() can still deliver its WOM_DONE after
    // a new clip started on another handle; by handle it is recognised as
    // stale and ignored -- closing `wave_` here would cut the new clip off.
    if (!wave_ || hwo != wave_) {
        return;
    }
    waveOutUnprepareHeader(wave_, &header_, sizeof(header_));
    waveOutClose(wave_);
    wave_ = nullptr;
    data_.clear();
    // Drain until something actually reaches the device. One refused clip used to end
    // the chain right here: the clips behind it stayed queued (and then played over
    // whatever she said next), finished() never fired, and isPlaying() read true for
    // the rest of the process.
    while (!queue_.isEmpty()) {
        if (startClip(queue_.takeFirst())) {
            return;
        }
    }
    emit finished();
}

void AudioPlayer::stop()
{
    watchdog_->stop();
    queue_.clear();
    if (!wave_) {
        return;
    }
    waveOutReset(wave_);  // returns the header immediately so unprepare is safe
    waveOutUnprepareHeader(wave_, &header_, sizeof(header_));
    waveOutClose(wave_);
    wave_ = nullptr;
    data_.clear();
}

void AudioPlayer::checkPlaybackAlive()
{
    if (!wave_ || QDateTime::currentMSecsSinceEpoch() <= deadlineMs_) {
        return;
    }
    qWarning().noquote() << QStringLiteral("语音播放：设备无响应（超过 %1 ms 无完成回调），强制收尾")
                                .arg(QDateTime::currentMSecsSinceEpoch() - deadlineMs_ + 2000);
    stop();
    emit finished();
}
