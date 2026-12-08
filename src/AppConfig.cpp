#include "AppConfig.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStringList>
#include <QVariant>

#include "FluConfigStore.h"
#include "FluConfigUtils.h"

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

// The API key lives outside the JSON document (AGENTS.md: token/key 保持独立存储), in a raw
// single-line file beside it. Its path is derived from the same anchor init() uses, not from
// FluConfigUtils::configFilePath(), so a key can be written even before the store exists.
QString modelKeyPath()
{
    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config"));
    return QDir(dir).filePath(QStringLiteral("model.key"));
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

QPoint windowPos()
{
    const QStringList parts =
        store()->value(QLatin1String(kWindowPos)).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.size() != 2) {
        return QPoint();
    }
    bool okX = false;
    bool okY = false;
    const int x = parts.at(0).trimmed().toInt(&okX);
    const int y = parts.at(1).trimmed().toInt(&okY);
    return (okX && okY) ? QPoint(x, y) : QPoint();
}

void setWindowPos(const QPoint& pos)
{
    write(kWindowPos, QStringLiteral("%1,%2").arg(pos.x()).arg(pos.y()));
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

}
