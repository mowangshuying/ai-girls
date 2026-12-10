#pragma once

// The one tool the chat model can call: `display` -- perform one of the pet's
// own actions (docs/ai娘设计.md §13.2-D, user decision 2026-12-10: the model
// reaches the pet's existing playOverride surface, and ONLY that surface).
//
// The protocol is deliberately NOT a tool loop (§13.3/§13.4): no schema, no
// registry, no result round-trip, no second request. The model writes a literal
// `{{display:动作名}}` block inside its plain-text reply; the caller parses the
// FINISHED text exactly once; whatever the action catalogue cannot resolve is
// simply not executed -- the prose still shows, nothing else changes. This file
// is the pure half of that contract (parsing + display filtering); the
// catalogue lookup lives in Pet, the ActionLibrary owner.
//
// Qt6::Core only, like every header in src/behaviour/, so tests/tst_chat.cpp
// can pin the rules without a window, a model endpoint or an asset pack.

#include <QString>

namespace action_tool {

// The tool name exactly as the model writes it inside the braces. One fixed
// name on purpose: adding a second tool is a §13 conversation, not a registry
// entry.
constexpr char kToolName[] = "display";

struct Parsed {
    QString action;      // trimmed argument of the first non-empty call; empty = none
    QString displayText; // the reply with every display call block removed
};

// Parse one FINISHED reply.
//
// - `{{display:X}}` -- ASCII or full-width colon, any casing of the tool name --
//   is a call. The first non-empty trimmed X is returned as `action`.
// - A block opened but never closed is NOT a call and parsing stops there: the
//   reply was cut short mid-call, and guessing past the cut would execute half
//   a sentence (fail-closed, like everything else that borders the model).
// - `{{anything-else}}` is not ours; it stays in the text untouched.
// - An empty argument strips from the text but resolves to nothing.
// - When a removed block is squeezed between two spaces, exactly one of them
//   goes with it, so prose never grows double spaces.
inline Parsed parse(const QString &reply)
{
    Parsed out;
    out.displayText = reply;
    if (reply.isEmpty()) {
        return out;
    }

    const QString open = QStringLiteral("{{");
    const QString close = QStringLiteral("}}");
    const QString colonAscii = QStringLiteral(":");
    const QString colonFull = QStringLiteral("：");
    const QString toolName = QString::fromLatin1(kToolName);

    int from = 0;
    bool resolved = false;
    for (;;) {
        const int head = out.displayText.indexOf(open, from, Qt::CaseInsensitive);
        if (head < 0) {
            break;
        }
        const int bodyAt = head + open.size();
        if (out.displayText.mid(bodyAt, toolName.size()).compare(toolName, Qt::CaseInsensitive) != 0) {
            from = bodyAt; // someone else's braces; keep scanning behind them
            continue;
        }
        const int afterName = bodyAt + toolName.size();
        const QString sep = out.displayText.mid(afterName, 1);
        if (sep != colonAscii && sep != colonFull) {
            from = afterName; // a bare `{{display` prefix is prose, not a call
            continue;
        }
        const int tail = out.displayText.indexOf(close, afterName + 1);
        if (tail < 0) {
            break; // cut short mid-call: keep the tail verbatim, stop parsing
        }

        const QString arg = out.displayText.mid(afterName + 1, tail - afterName - 1).trimmed();
        int removeFrom = head;
        const int removeTo = tail + close.size(); // exclusive
        if (removeFrom > 0 && out.displayText.at(removeFrom - 1).isSpace()
            && removeTo < out.displayText.size() && out.displayText.at(removeTo).isSpace()) {
            --removeFrom; // swallow one of the two squeezed spaces, not both
        }
        out.displayText.remove(removeFrom, removeTo - removeFrom);
        from = removeFrom;
        if (!resolved && !arg.isEmpty()) {
            out.action = arg;
            resolved = true;
        }
    }
    return out;
}

// The view-side half: what the user reads of a reply that may contain calls.
inline QString displayText(const QString &reply)
{
    return parse(reply).displayText;
}

} // namespace action_tool
