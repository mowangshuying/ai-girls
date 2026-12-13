#include "AudioRecorder.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>
#include <QTimer>

namespace {

// 16 kHz mono s16le: the smallest format every speech endpoint accepts, and a
// quarter of a typical headset capture, which matters because the whole blob
// goes into one request body as base64.
QAudioFormat captureFormat()
{
    QAudioFormat format;
    format.setSampleRate(16000);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    return format;
}

// A mic left recording by accident must stop by itself: 30 s is far beyond any
// spoken sentence and caps the request body (~1 MB of PCM before base64).
constexpr int kCapSeconds = 30;

// Canonical 44-byte WAV header, written field by field little-endian.
void appendWavHeader(QByteArray &wav, int sampleRate, const QByteArray &pcm)
{
    const quint32 dataSize = quint32(pcm.size());
    const quint32 rate = quint32(sampleRate);
    auto u32 = [&wav](quint32 v) {
        const char b[4] = {char(v & 0xFF), char((v >> 8) & 0xFF), char((v >> 16) & 0xFF),
                           char((v >> 24) & 0xFF)};
        wav.append(b, 4);
    };
    auto u16 = [&wav](quint16 v) {
        const char b[2] = {char(v & 0xFF), char((v >> 8) & 0xFF)};
        wav.append(b, 2);
    };
    wav.append("RIFF");
    u32(36 + dataSize);
    wav.append("WAVE");
    wav.append("fmt ");
    u32(16);
    u16(1);        // PCM
    u16(1);        // mono
    u32(rate);
    u32(rate * 2); // byte rate: rate * channels * bytesPerSample
    u16(2);        // block align
    u16(16);       // bits per sample
    wav.append("data");
    u32(dataSize);
    wav.append(pcm);
}

} // namespace

AudioRecorder::AudioRecorder(QObject *parent)
    : QObject(parent)
{
    capTimer_ = new QTimer(this);
    capTimer_->setSingleShot(true);
    connect(capTimer_, &QTimer::timeout, this, &AudioRecorder::onCapTimeout);
    // B-4: a device that disappears mid-capture (USB mic unplug, driver reset)
    // fires no readyRead and no signal in Qt6 -- the only trace is error()
    // leaving NoError. A one-second poll delivers the captured audio early
    // instead of waiting out the 30 s cap with a dead device (2026-12-12
    // defect review).
    errorTimer_ = new QTimer(this);
    errorTimer_->setInterval(1000);
    connect(errorTimer_, &QTimer::timeout, this, [this] {
        if (source_ && source_->error() != QtAudio::Error::NoError) {
            stop();  // captured() follows into sendRecorded(), on this same stack
        }
    });
}

bool AudioRecorder::start()
{
    if (source_) {
        return true;
    }
    const QAudioDevice device = QMediaDevices::defaultAudioInput();
    if (device.isNull()) {
        return false;
    }
    const QAudioFormat format = captureFormat();
    if (!device.isFormatSupported(format)) {
        return false;
    }
    source_ = new QAudioSource(device, format, this);
    pcm_.clear();
    sink_ = source_->start();
    if (!sink_) {
        source_->deleteLater();
        source_ = nullptr;
        return false;
    }
    // The device is captured, not read back from sink_: closeDevice() nulls that
    // member, and a readyRead already posted when it runs would dereference a null
    // pointer. The connection belongs to the device and dies with it, so the
    // captured pointer can never outlive what it reads.
    QIODevice *stream = sink_;
    connect(sink_, &QIODevice::readyRead, this, [this, stream] {
        pcm_.append(stream->readAll());
    });
    // A device that disappears mid-capture (USB mic unplug, driver reset) puts
    // the QAudioSource into ErrorState and nothing else will fire -- deliver
    // what was captured early instead of waiting out the cap with a dead
    // device. stop() hands the captured PCM to sendRecorded() as usual.
    capTimer_->start(kCapSeconds * 1000);
    errorTimer_->start();
    return true;
}

QByteArray AudioRecorder::closeDevice()
{
    capTimer_->stop();
    errorTimer_->stop();
    if (sink_) {
        sink_->close();
    }
    if (source_) {
        source_->stop();
        source_->deleteLater();
    }
    source_ = nullptr;
    sink_ = nullptr;
    QByteArray taken;
    taken.swap(pcm_);
    return taken;
}

void AudioRecorder::stop()
{
    if (!source_) {
        return;
    }
    const QByteArray pcm = closeDevice();
    if (!pcm.isEmpty()) {
        QByteArray wav;
        appendWavHeader(wav, 16000, pcm);
        emit captured(wav);
    }
}

void AudioRecorder::cancel()
{
    if (!source_) {
        return;
    }
    closeDevice();
}

void AudioRecorder::onCapTimeout()
{
    // The same path as a manual stop: whatever was said in 30 s goes out.
    stop();
}
