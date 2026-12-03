#pragma once

#include <QHash>
#include <QString>
#include <QVector>

// One entry of res/pets/<pack>/manifest.json.
//
// The manifest is the single source of truth for sprite geometry, so nothing in
// the application hard-codes frame counts or grid sizes: a re-fetch of the asset
// pack changes playback behaviour by itself.
struct PetAction {
    QString id; // CJK action name, e.g. the crab walk entry
    QString file; // english slug filename, e.g. move-crab-walk.webp
    QString category; // CJK category, e.g. movement
    int frames = 0;
    int columns = 0;
    int rows = 0;
    int fps = 12;
    int frameWidth = 0;
    int frameHeight = 0;
    int sheetWidth = 0;
    int sheetHeight = 0;
    QString sheetPath; // absolute path of the webp sheet inside the pack
    QString sha256; // lower-case hex from the manifest; empty when not declared

    // Rejects entries whose declared grid cannot describe the sheet: a bad entry
    // would otherwise produce silently wrong source rects during playback.
    bool hasConsistentGeometry() const;
};

// Loads the action list of one asset pack. This class only reads metadata; the
// WebP sheets themselves stay on disk until SpriteSheet asks for one, because a
// single decoded sheet is roughly 105 MB of RGBA.
class ActionLibrary {
public:
    // Parses <resourceDir>/pets/<pack>/manifest.json.
    bool load(const QString& resourceDir, const QString& pack, QString* error = nullptr);

    const QVector<PetAction>& actions() const { return actions_; }

    // Accepts the english slug ("move-crab-walk"), a filename with extension or a
    // relative path, or the CJK action id. Returns nullptr when unknown.
    const PetAction* find(const QString& key) const;

    // Slugs whose sheet file was absent at load time. Only a cheap existence
    // check: the entries stay in actions() so the menu still lists them, and a
    // missing file fails its decode with a clear message instead.
    const QStringList& missingFiles() const { return missingFiles_; }

    // Lower-case hex sha256 of one file, empty on read failure. Used by the
    // decode-time integrity warning and by the --verify-assets self-check.
    static QString fileSha256(const QString& path);

private:
    QVector<PetAction> actions_;
    QHash<QString, int> lookup_; // normalised slug and CJK id -> index in actions_
    QString packDir_;
    QStringList missingFiles_;
};
