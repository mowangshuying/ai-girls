// Theme slice of the command-line layer: the self-check probes. Every probe
// returns the process exit code and prints through the shared --out channel;
// the report strings are byte-for-byte the ones that used to live inline in
// main(), so the probe baselines stay valid. None of these change a normal
// launch: main() only calls them behind their parser.isSet() guards.

#pragma once

#include <QString>

class ActionLibrary;
class Pet;
class SpriteSheet;

namespace cli {

int runVerifyAssets(ActionLibrary& library, const QString& outPath);
int runGaitMetrics(ActionLibrary& library, qreal displayScale, qreal decodeScale, const QString& outPath);
int runScheduleTrace(ActionLibrary& library, const QString& baseAction, int beats, int affinityArg,
                     quint32 seed, int hourArg, const QString& outPath);
int runListActions(ActionLibrary& library, const QString& outPath);
int runDumpFrame(SpriteSheet& sheet, int dumpFrame, const QString& outPath);
int runTrayIcon(const SpriteSheet& sheet, const QString& pngPath, const QString& outPath);
int runMenuShot(Pet& window, const QString& pngPath, const QString& outPath);
int runMenuTree(Pet& window, const QString& outPath);
int runWindowMinSize(Pet& window, const QString& outPath);
int runHeadMenu(Pet& window, const QString& pngPath, const QString& outPath);
int runChatBubble(Pet& window, const QString& pngPath, const QString& outPath);
int runWalkTool(Pet& window, const QString& specText, const QString& outPath);

} // namespace cli
