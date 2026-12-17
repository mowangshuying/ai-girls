#include "AppConfig.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStringList>
#include <QVariant>

#include <algorithm>

#include "FluConfigStore.h"
#include "FluConfigUtils.h"

#include "behaviour/Affinity.h"
#include "behaviour/ChatHistory.h"
#include "behaviour/Memory.h"

namespace {

// The pet's keys, namespaced so they cannot collide with the "config/" group FluentUI
// writes into the same document. main() reads the scale before any window exists, so the
// key names have to be shared rather than duplicated per translation unit.
const char kDisplayScale[] = "pet/displayScale";
const char kWindowPos[] = "pet/windowPos";
const char kTopmost[] = "pet/topmost";
const char kClickThrough[] = "pet/clickThrough";
const char kLanguage[] = "pet/language";
const char kModelUrl[] = "pet/modelUrl";
const char kModelName[] = "pet/modelName";
const char kModelContextLen[] = "pet/modelContextLen";
const char kAffinity[] = "pet/affinity";
const char kAffinityEnabled[] = "pet/affinityEnabled";
const char kAffinityDays[] = "pet/affinityDays";
const char kVoiceName[] = "pet/voiceName";
const char kVoiceContextLen[] = "pet/voiceContextLen";
const char kVoiceTtsModel[] = "pet/voiceTtsModel";
const char kVoiceTtsVoice[] = "pet/voiceTtsVoice";
const char kVoiceSpeak[] = "pet/voiceSpeak";

// The API key lives outside the JSON document (AGENTS.md: token/key 保持独立存储), in a raw
// single-line file beside it. Its path is derived from the same anchor init() uses, not from
// FluConfigUtils::configFilePath(), so a key can be written even before the store exists.
QString modelKeyPath()
{
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config"));
    return QDir(dir).filePath(QStringLiteral("model.key"));
}

// The chat history transcript (user decision 2026-12-14). Anchored the same way
// as model.key -- derived from the executable location, not from
// FluConfigUtils::configFilePath() -- so the path is valid regardless of whether
// the settings store has been configured yet.
QString chatHistoryPath()
{
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config"));
    return QDir(dir).filePath(QStringLiteral("chat-history.json"));
}

// The long-term memory ledger (user request 2026-12-15). Same anchor as the
// other two self-owned files.
QString memoryPath()
{
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config"));
    return QDir(dir).filePath(QStringLiteral("memory.json"));
}

// The one and only QSettings instance for this file, handed out by FluConfigUtils.
// Re-queried on every call because configure() may rebuild the backend and invalidate
// a cached pointer.
QSettings* store()
{
    return FluConfigUtils::getUtils()->getSettings();
}

void write(const char* key, const QVariant& value)
{
    QSettings* settings = store();
    settings->setValue(QLatin1String(key), value);
    // The pet writes at low frequency (drag end, toggle, language switch) and can be
    // killed by the tray, so each write is flushed instead of waiting for teardown.
    settings->sync();
}

// "settled,touch": two day numbers in one JSON member. False when the entry is
// missing or not of that shape, in which case both outputs are left alone.
bool readDayPair(int* settledDay, int* touchDay)
{
    const QVariant value = store()->value(QLatin1String(kAffinityDays));
    if (!value.isValid()) {
        return false;
    }
    const QStringList parts = value.toString().split(QLatin1Char(','));
    if (parts.size() != 2) {
        return false;
    }
    bool okSettled = false;
    bool okTouch = false;
    const int settled = parts.at(0).trimmed().toInt(&okSettled);
    const int touch = parts.at(1).trimmed().toInt(&okTouch);
    if (!okSettled || !okTouch) {
        return false;
    }
    *settledDay = settled;
    *touchDay = touch;
    return true;
}

}

namespace appConfig {

void init()
{
    // Absolute, anchored at the executable: FluConfigUtils resolves a relative directory
    // against the current working directory, not the program directory.
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config"));
    if (!QDir().mkpath(dir)) {
        qWarning().noquote() << QStringLiteral("无法创建配置目录，设置将不会被保存：%1").arg(dir);
    }
    // The extension is forced by the format, so the name is passed without one.
    FluConfigUtils::configure(dir, QStringLiteral("config"), FluConfigFormat::Json);
    qInfo().noquote() << QStringLiteral("配置文件：%1").arg(FluConfigUtils::configFilePath());
}

QString filePath()
{
    return FluConfigUtils::configFilePath();
}

qreal displayScale(qreal fallback)
{
    const QVariant value = store()->value(QLatin1String(kDisplayScale));
    bool ok = false;
    const qreal scale = value.toReal(&ok);
    return (value.isValid() && ok && scale > 0.0) ? scale : fallback;
}

void setDisplayScale(qreal scale)
{
    write(kDisplayScale, scale);
}

bool topmost(bool fallback)
{
    const QVariant value = store()->value(QLatin1String(kTopmost));
    return value.isValid() ? value.toBool() : fallback;
}

void setTopmost(bool value)
{
    write(kTopmost, value);
}

bool clickThrough(bool fallback)
{
    const QVariant value = store()->value(QLatin1String(kClickThrough));
    return value.isValid() ? value.toBool() : fallback;
}

void setClickThrough(bool value)
{
    write(kClickThrough, value);
}

bool windowPos(QPoint* pos)
{
    const QStringList parts =
        store()->value(QLatin1String(kWindowPos)).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.size() != 2 || !pos) {
        return false;
    }
    bool okX = false;
    bool okY = false;
    const int x = parts.at(0).trimmed().toInt(&okX);
    const int y = parts.at(1).trimmed().toInt(&okY);
    if (!okX || !okY) {
        return false;
    }
    *pos = QPoint(x, y);
    return true;
}

void setWindowPos(const QPoint& pos)
{
    write(kWindowPos, QStringLiteral("%1,%2").arg(pos.x()).arg(pos.y()));
}

void saveWindowState(const QPoint& pos, qreal scale, bool topmost, bool clickThrough)
{
    // D-12 (2026-12-17): the four window keys are one logical write. Four setters
    // meant four sync() -- four full-file rewrites (lock, temp file, rename) per
    // drag end, per wheel notch, per toggle. Still flushed at once and in full:
    // the pet can be killed from the tray at any moment, so "later" is not an
    // option -- "once" is.
    QSettings* settings = store();
    settings->setValue(QLatin1String(kWindowPos), QStringLiteral("%1,%2").arg(pos.x()).arg(pos.y()));
    settings->setValue(QLatin1String(kDisplayScale), scale);
    settings->setValue(QLatin1String(kTopmost), topmost);
    settings->setValue(QLatin1String(kClickThrough), clickThrough);
    settings->sync();
}

QString language(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kLanguage)).toString();
    return value.isEmpty() ? fallback : value;
}

void setLanguage(const QString& language)
{
    write(kLanguage, language);
}

QString modelUrl(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kModelUrl)).toString().trimmed();
    return value.isEmpty() ? fallback : value;
}

void setModelUrl(const QString& url)
{
    write(kModelUrl, url.trimmed());
}

QString modelName(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kModelName)).toString().trimmed();
    return value.isEmpty() ? fallback : value;
}

void setModelName(const QString& name)
{
    // Trimmed on the way in, like the URL. An empty value is still written: the
    // settings page treats "cleared" as a real edit, and reads() then falls back.
    write(kModelName, name.trimmed());
}

int modelContextLen(int fallback)
{
    const QVariant value = store()->value(QLatin1String(kModelContextLen));
    bool ok = false;
    const int length = value.toInt(&ok);
    return (value.isValid() && ok && length > 0) ? length : fallback;
}

void setModelContextLen(int value)
{
    write(kModelContextLen, value);
}

int affinity(int fallback)
{
    const QVariant value = store()->value(QLatin1String(kAffinity));
    bool ok = false;
    const int score = value.toInt(&ok);
    if (!value.isValid() || !ok) {
        return fallback;
    }
    // Clamped on read: a hand-edited 250 (or a negative) is not a score anyone designed.
    return std::clamp(score, affinity::kMin, affinity::kMax);
}

void setAffinity(int value)
{
    write(kAffinity, std::clamp(value, affinity::kMin, affinity::kMax));
}

bool affinityEnabled(bool fallback)
{
    const QVariant value = store()->value(QLatin1String(kAffinityEnabled));
    return value.isValid() ? value.toBool() : fallback;
}

void setAffinityEnabled(bool value)
{
    write(kAffinityEnabled, value);
}

int affinitySettledDay(int fallback)
{
    int settledDay = fallback;
    int touchDay = fallback;
    return readDayPair(&settledDay, &touchDay) ? settledDay : fallback;
}

int affinityTouchDay(int fallback)
{
    int settledDay = fallback;
    int touchDay = fallback;
    return readDayPair(&settledDay, &touchDay) ? touchDay : fallback;
}

void setAffinityDays(int settledDay, int touchDay)
{
    write(kAffinityDays, QStringLiteral("%1,%2").arg(settledDay).arg(touchDay));
}

QString modelKey()
{
    QFile file(modelKeyPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();  // No file yet (or unreadable): "never configured", not an error.
    }
    return QString::fromUtf8(file.readAll()).trimmed();
}

void setModelKey(const QString& key)
{
    const QString trimmed = key.trimmed();
    QFile file(modelKeyPath());
    if (trimmed.isEmpty()) {
        file.remove();  // Clearing the key deletes the secret rather than storing an empty one.
        return;
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        // Log the path only. The key contents must never reach a log line.
        qWarning().noquote() << QStringLiteral("无法写入密钥文件：%1").arg(modelKeyPath());
        return;
    }
    file.write(trimmed.toUtf8());
}

QVector<chathistory::Msg> loadChatHistory()
{
    QFile file(chatHistoryPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};  // No file yet (first launch) or unreadable: an empty history, not an error.
    }
    // The parse is fail-soft inside ChatHistory.h: a mangled or truncated file
    // yields an empty history (or the valid prefix of one), never an error.
    return chathistory::loadFromJson(file.readAll());
}

void saveChatHistory(const QVector<chathistory::Msg>& history)
{
    QFile file(chatHistoryPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        // Log the path only. The words of the conversation must never reach a log line.
        qWarning().noquote() << QStringLiteral("无法写入聊天记录文件：%1").arg(chatHistoryPath());
        return;
    }
    file.write(chathistory::persistToJson(history));
}

QVector<memory::Item> loadMemory()
{
    QFile file(memoryPath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};  // No file yet (first launch) or unreadable: an empty ledger, not an error.
    }
    // Fail-soft inside Memory.h: a mangled file yields an empty ledger, never an error.
    return memory::loadFromJson(file.readAll());
}

void saveMemory(const QVector<memory::Item>& items)
{
    QFile file(memoryPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        // Log the path only. The remembered words must never reach a log line.
        qWarning().noquote() << QStringLiteral("无法写入记忆文件：%1").arg(memoryPath());
        return;
    }
    file.write(memory::persistToJson(items));
}

QString voiceName(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kVoiceName)).toString().trimmed();
    return value.isEmpty() ? fallback : value;
}

void setVoiceName(const QString& name)
{
    write(kVoiceName, name.trimmed());
}

int voiceContextLen(int fallback)
{
    const QVariant value = store()->value(QLatin1String(kVoiceContextLen));
    bool ok = false;
    const int len = value.toInt(&ok);
    return (value.isValid() && ok && len > 0) ? len : fallback;
}

void setVoiceContextLen(int value)
{
    write(kVoiceContextLen, value);
}

QString voiceTtsModel(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kVoiceTtsModel)).toString().trimmed();
    return value.isEmpty() ? fallback : value;
}

void setVoiceTtsModel(const QString& name)
{
    write(kVoiceTtsModel, name.trimmed());
}

QString voiceTtsVoice(const QString& fallback)
{
    const QString value = store()->value(QLatin1String(kVoiceTtsVoice)).toString().trimmed();
    return value.isEmpty() ? fallback : value;
}

void setVoiceTtsVoice(const QString& voice)
{
    write(kVoiceTtsVoice, voice.trimmed());
}

bool voiceSpeak(bool fallback)
{
    const QVariant value = store()->value(QLatin1String(kVoiceSpeak));
    return value.isValid() ? value.toBool() : fallback;
}

void setVoiceSpeak(bool value)
{
    write(kVoiceSpeak, value);
}

}
