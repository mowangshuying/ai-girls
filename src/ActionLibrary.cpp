#include "ActionLibrary.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace {

int readInt(const QJsonObject& object, const QString& key, int fallback = 0)
{
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toInt(fallback) : fallback;
}

// "move-crab-walk", "move-crab-walk.webp" and a relative sheet path all address
// the same action.
QString normaliseKey(QString key)
{
    key = key.trimmed();
    key.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = key.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0) {
        key = key.mid(slash + 1);
    }
    static const QLatin1String kExtension(".webp");
    if (key.endsWith(kExtension, Qt::CaseInsensitive)) {
        key.chop(int(kExtension.size()));
    }
    return key;
}

} // namespace

bool PetAction::hasConsistentGeometry() const
{
    if (frames <= 0 || columns <= 0 || rows <= 0 || fps <= 0) {
        return false;
    }
    if (frameWidth <= 0 || frameHeight <= 0 || sheetWidth <= 0 || sheetHeight <= 0) {
        return false;
    }
    // The declared grid must be able to hold every frame and must not exceed the
    // sheet the file actually has; otherwise source rects would be silently wrong.
    if (columns * rows < frames) {
        return false;
    }
    if (columns * frameWidth > sheetWidth || rows * frameHeight > sheetHeight) {
        return false;
    }
    return true;
}

bool ActionLibrary::load(const QString& resourceDir, const QString& pack, QString* error)
{
    packDir_ = QDir(resourceDir).filePath(QStringLiteral("pets/") + pack);
    const QString manifestPath = QDir(packDir_).filePath(QStringLiteral("manifest.json"));

    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取动作清单：%1").arg(manifestPath);
        }
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("动作清单不是合法的 JSON：%1（%2）").arg(manifestPath, parseError.errorString());
        }
        return false;
    }

    const QJsonObject root = document.object();
    const int schema = readInt(root, QStringLiteral("schema"), 1);
    if (schema != 1) {
        if (error) {
            *error = QStringLiteral("不支持的动作清单 schema：%1").arg(schema);
        }
        return false;
    }

    const QJsonArray entries = root.value(QStringLiteral("actions")).toArray();
    if (entries.isEmpty()) {
        if (error) {
            *error = QStringLiteral("动作清单里没有 actions 条目：%1").arg(manifestPath);
        }
        return false;
    }

    actions_.clear();
    lookup_.clear();
    actions_.reserve(entries.size());

    int skipped = 0;
    for (const QJsonValue& entry : entries) {
        if (!entry.isObject()) {
            ++skipped;
            continue;
        }
        const QJsonObject object = entry.toObject();

        PetAction action;
        action.id = object.value(QStringLiteral("id")).toString();
        action.file = object.value(QStringLiteral("file")).toString();
        action.category = object.value(QStringLiteral("category")).toString();
        action.frames = readInt(object, QStringLiteral("frames"));
        action.columns = readInt(object, QStringLiteral("columns"));
        action.rows = readInt(object, QStringLiteral("rows"));
        action.fps = readInt(object, QStringLiteral("fps"), 12);
        action.frameWidth = readInt(object, QStringLiteral("frameWidth"));
        action.frameHeight = readInt(object, QStringLiteral("frameHeight"));
        action.sheetWidth = readInt(object, QStringLiteral("sheetWidth"));
        action.sheetHeight = readInt(object, QStringLiteral("sheetHeight"));
        action.sheetPath = QDir(packDir_).filePath(action.file);

        if (action.file.isEmpty() || action.id.isEmpty() || !action.hasConsistentGeometry()) {
            ++skipped;
            continue;
        }

        const int index = actions_.size();
        actions_.append(action);
        lookup_.insert(normaliseKey(action.file), index);
        lookup_.insert(action.id, index);
    }

    if (actions_.isEmpty()) {
        if (error) {
            *error = QStringLiteral("动作清单中没有任何几何信息可用的动作（跳过 %1 条）。").arg(skipped);
        }
        return false;
    }
    return true;
}

const PetAction* ActionLibrary::find(const QString& key) const
{
    const QString normalised = normaliseKey(key);
    if (normalised.isEmpty()) {
        return nullptr;
    }
    const auto it = lookup_.constFind(normalised);
    return it == lookup_.constEnd() ? nullptr : &actions_.at(it.value());
}
