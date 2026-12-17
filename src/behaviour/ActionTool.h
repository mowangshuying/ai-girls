#pragma once

// The tools the chat model can call, as literal blocks inside its plain-text
// reply (docs/ai-girls-design.md §13.2-D, user decisions 2026-12-10: display must be
// visible; where added by user request -- the pet knowing where SHE sits
// on the desktop is self-knowledge, §13-whitelist territory, not world-reading).
//
//   {{display:动作名}}      perform one of the pet's own actions (one per reply)
//   {{where}}        report where the pet sits on the desktop (no argument)
//   {{walk:方向,像素[,步态]}}     walk a real distance (user request 2026-12-12):
//                    the direction and pixels the call names -- 左/右/上/下 all
//                    walk or run with the walking gaits (no floating, user
//                    decision 2026-12-12). Self-motion is §13.1-whitelisted --
//                    moving her own window.
//   {{remember:内容}}    remember a thing that happened (user request
//                    2026-12-15, the long-term memory layer): the text goes
//                    into the memory ledger, the receipt comes back as a
//                    system note, nothing else happens -- no request of its
//                    own, like where.
//   {{profile:内容}}    remember a stable trait ABOUT the user (same request,
//                    the 人物档案 half of the memory layer): same path, its
//                    own ledger kind, injected first on every request.
//   {{fetch:网址}}      fetch the page at 网址 (user ruling 2026-12-17, the
//                    positioning extension to 桌宠 + 助手, docs §13.1/§13.2-D):
//                    the ONE network capability. fetch-only -- no search; the
//                    URL is the whole argument after the colon (commas are
//                    ordinary URL characters and are NOT split on), validated
//                    by behaviour/WebRules.h at fetch time, receipt back as a
//                    quiet system note like walk's report.
//
// The protocol is deliberately NOT a generic agent loop (§13.3/§13.4): no
// schema, no registry. Exactly six names are hard-coded here -- a seventh is
// a §13 conversation, not a registry entry. (Three since the 2026-12-12 loop
// decision; remember/profile joined 2026-12-15 by user request, the long-term
// memory layer -- both are pure ledger writes on the pet's own files; fetch
// joined 2026-12-17 by user ruling, the positioning extension.)
// where's result travels back as a system note appended to the history
// (PetConversation::appendSystemNote), so the model sees it on its NEXT turn;
// display and walk have no result at all -- the performance and the walk
// themselves are on screen; fetch's receipt is a quiet system note (the model
// reads the page, the user sees the chip).
//
// This file is the pure half of that contract (parsing + display filtering);
// the catalogue lookup, the geometry and the network fetch live in their
// owners (Pet, PetConversation).
//
// Qt6::Core only, like every header in src/behaviour/, so tests/tst_chat.cpp
// can pin the rules without a window, a model endpoint or an asset pack.

#include <QString>
#include <QVector>

namespace action_tool {

// The tool names exactly as the model writes them inside the braces. Fixed
// names on purpose.
constexpr char kDisplayName[] = "display";
constexpr char kWhereName[] = "where";
constexpr char kWalkName[] = "walk";
constexpr char kRememberName[] = "remember"; // long-term memory, event kind
constexpr char kProfileName[] = "profile";   // long-term memory, user-profile kind
constexpr char kFetchName[] = "fetch";       // web page fetch, user ruling 2026-12-17

// The walk call's argument, validated. Every direction walks or runs with the
// pack's Translate gaits (2026-12-12 user decision: no floating -- vertical
// trips use the same tiers). Anything else -- diagonals (no single token names
// one), zero, negative or non-numeric distance, a missing token -- does not
// resolve, exactly like an empty display argument.
struct WalkSpec {
    int dx = 0;          // -1 left, +1 right, 0 when moving vertically
    int dy = 0;          // -1 up, +1 down, 0 when moving horizontally
    int distancePx = 0;
    bool run = false;    // the optional third token named the fast tier
};

// Grammar: "direction,pixels[,gait]" -- 左/右/上/下 (English left/right/up/down
// accepted, any casing), a separator (ASCII or full-width comma), then a
// positive integer, then an optional speed tier: 跑/run arms the fast row,
// 走/walk (or no third token at all) arms the slow stroll -- the tier works on
// every direction. Both tokens
// trimmed. Three tolerances a Chinese-trained model needs (all still
// fail-closed: anything beyond them does not resolve):
//   - a leading 向/朝/往 on the direction (向右, 朝左, 往上);
//   - full-width digits Ｕ+FF10..FF19 in the distance, normalised to ASCII;
//   - a trailing px / 像素 unit on the distance (150px, 150像素).
// `out` may be null when only the verdict is needed.
inline bool walkSpec(const QString &argument, WalkSpec *out)
{
    QString trimmed = argument.trimmed();
    for (QChar &ch : trimmed) {
        const ushort u = ch.unicode();
        if (u >= 0xFF10 && u <= 0xFF19) {
            ch = QChar(u - 0xFF10 + ushort(u'0'));
        }
    }
    int sep = trimmed.indexOf(QLatin1Char(','));
    const int sepFull = trimmed.indexOf(QChar(0xFF0C)); // full-width ，
    if (sep < 0 || (sepFull >= 0 && sepFull < sep)) {
        sep = sepFull;
    }
    if (sep < 0) {
        return false;
    }
    WalkSpec spec;
    QString dirToken = trimmed.left(sep).trimmed();
    QString distToken = trimmed.mid(sep + 1).trimmed();
    // The optional third token picks the speed tier (user decision 2026-12-12:
    // the model may choose the gait): split the tail on the next separator of
    // either width before the unit tolerance below. Unknown gait words are
    // fail-closed like every other malformed token -- the persona documents
    // exactly the two that exist.
    bool run = false;
    int sep2 = distToken.indexOf(QLatin1Char(','));
    const int sep2Full = distToken.indexOf(QChar(0xFF0C)); // full-width ，
    if (sep2 < 0 || (sep2Full >= 0 && sep2Full < sep2)) {
        sep2 = sep2Full;
    }
    if (sep2 >= 0) {
        const QString gaitToken = distToken.mid(sep2 + 1).trimmed();
        distToken = distToken.left(sep2).trimmed();
        // \u8DD1 = run (fast tier), \u8D70 = walk (slow stroll): numeric code
        // points, so this header stays ASCII under any source charset.
        if (gaitToken.compare(QStringLiteral("\u8DD1")) == 0
            || gaitToken.compare(QLatin1String("run"), Qt::CaseInsensitive) == 0) {
            run = true;
        } else if (gaitToken.compare(QStringLiteral("\u8D70")) == 0
            || gaitToken.compare(QLatin1String("walk"), Qt::CaseInsensitive) == 0) {
            run = false;
        } else {
            return false;
        }
    }
    // \u5411 向 / \u671D 朝 / \u5F80 往: a preposition in front of the bare
    // direction is prose the model added, not a different axis.
    if (!dirToken.isEmpty()
        && (dirToken.at(0) == QChar(0x5411) || dirToken.at(0) == QChar(0x671D)
            || dirToken.at(0) == QChar(0x5F80))) {
        dirToken.remove(0, 1);
    }
    // \u50CF\u7D20 = 像素: the unit written into the call is redundant.
    if (distToken.endsWith(QLatin1String("px"), Qt::CaseInsensitive)
        || distToken.endsWith(QStringLiteral("\u50CF\u7D20"))) {
        distToken.chop(2);
        distToken = distToken.trimmed();
    }
    // \u5DE6 左 / \u53F3 右 / \u4E0A 上 / \u4E0B 下: numeric code points, so this
    // header stays ASCII and compares the same characters under any source
    // charset. Up is -y because screen y grows downward.
    if (dirToken.compare(QStringLiteral("\u5DE6")) == 0
        || dirToken.compare(QLatin1String("left"), Qt::CaseInsensitive) == 0) {
        spec.dx = -1;
    } else if (dirToken.compare(QStringLiteral("\u53F3")) == 0
        || dirToken.compare(QLatin1String("right"), Qt::CaseInsensitive) == 0) {
        spec.dx = 1;
    } else if (dirToken.compare(QStringLiteral("\u4E0A")) == 0
        || dirToken.compare(QLatin1String("up"), Qt::CaseInsensitive) == 0) {
        spec.dy = -1;
    } else if (dirToken.compare(QStringLiteral("\u4E0B")) == 0
        || dirToken.compare(QLatin1String("down"), Qt::CaseInsensitive) == 0) {
        spec.dy = 1;
    } else {
        return false;
    }
    bool ok = false;
    const int px = distToken.toInt(&ok);
    if (!ok || px <= 0) {
        return false;
    }
    spec.distancePx = px;
    spec.run = run;
    if (out) {
        *out = spec;
    }
    return true;
}

struct Call {
    QString tool;      // the recognised name, lower-cased
    QString argument;  // trimmed; empty for argument-less calls
};

struct Parsed {
    QVector<Call> calls; // well-formed, resolving calls in order of appearance
    QString displayText; // the reply with every call block removed
};

// Parse one FINISHED reply.
//
// - `{{display:X}}`, `{{walk:方向,像素}}` and `{{where}}` -- ASCII or
//   full-width colon, any casing of the tool names -- are calls. display
//   resolves only with a non-empty argument; walk resolves only when its
//   argument parses into a direction and a positive pixel distance (see
//   walkSpec); where resolves whenever well-formed and its argument (if any)
//   is ignored. A stripped but unresolved block dispatches nothing.
// - A block opened but never closed is NOT a call and parsing stops there: the
//   reply was cut short mid-call, and guessing past the cut would execute half
//   a sentence (fail-closed, like everything else that borders the model).
// - `{{anything-else}}` is not ours; it stays in the text untouched.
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
    const QString displayName = QString::fromLatin1(kDisplayName);
    const QString getPositionName = QString::fromLatin1(kWhereName);
    const QString walkName = QString::fromLatin1(kWalkName);
    const QString rememberName = QString::fromLatin1(kRememberName);
    const QString profileName = QString::fromLatin1(kProfileName);
    const QString fetchName = QString::fromLatin1(kFetchName);

    int from = 0;
    for (;;) {
        const int head = out.displayText.indexOf(open, from, Qt::CaseInsensitive);
        if (head < 0) {
            break;
        }
        const int bodyAt = head + open.size();

        // recognise one of the fixed tool names, any casing
        QString matched;
        int afterName = -1;
        if (out.displayText.mid(bodyAt, displayName.size()).compare(displayName, Qt::CaseInsensitive) == 0) {
            matched = displayName;
            afterName = bodyAt + displayName.size();
        } else if (out.displayText.mid(bodyAt, getPositionName.size()).compare(getPositionName, Qt::CaseInsensitive) == 0) {
            matched = getPositionName;
            afterName = bodyAt + getPositionName.size();
        } else if (out.displayText.mid(bodyAt, walkName.size()).compare(walkName, Qt::CaseInsensitive) == 0) {
            matched = walkName;
            afterName = bodyAt + walkName.size();
        } else if (out.displayText.mid(bodyAt, rememberName.size()).compare(rememberName, Qt::CaseInsensitive) == 0) {
            matched = rememberName;
            afterName = bodyAt + rememberName.size();
        } else if (out.displayText.mid(bodyAt, profileName.size()).compare(profileName, Qt::CaseInsensitive) == 0) {
            matched = profileName;
            afterName = bodyAt + profileName.size();
        } else if (out.displayText.mid(bodyAt, fetchName.size()).compare(fetchName, Qt::CaseInsensitive) == 0) {
            matched = fetchName;
            afterName = bodyAt + fetchName.size();
        }
        if (afterName < 0) {
            from = bodyAt; // someone else's braces; keep scanning behind them
            continue;
        }

        QString arg;
        int tail = -1;
        const QString sep = out.displayText.mid(afterName, 1);
        if (sep == colonAscii || sep == colonFull) {
            tail = out.displayText.indexOf(close, afterName + 1);
            if (tail < 0) {
                break; // cut short mid-call: keep the tail verbatim, stop parsing
            }
            arg = out.displayText.mid(afterName + 1, tail - afterName - 1).trimmed();
        } else if (out.displayText.mid(afterName, close.size()) == close) {
            tail = afterName; // argument-less call: {{where}}
        } else {
            from = afterName; // a bare tool-name prefix is prose, not a call
            continue;
        }

        Call call;
        call.tool = matched.toLower();
        const bool isGetPosition = call.tool == QString::fromLatin1(kWhereName);
        const bool isWalk = call.tool == QString::fromLatin1(kWalkName);
        // where takes no argument: whatever the model typed after the
        // colon is dropped, so the parsed call stays a clean no-arg record.
        call.argument = isGetPosition ? QString() : arg;
        const bool resolves = isGetPosition
            || (isWalk ? walkSpec(arg, nullptr) : !arg.isEmpty());

        int removeFrom = head;
        const int removeTo = tail + close.size(); // exclusive
        if (removeFrom > 0 && out.displayText.at(removeFrom - 1).isSpace()
            && removeTo < out.displayText.size() && out.displayText.at(removeTo).isSpace()) {
            --removeFrom; // swallow one of the two squeezed spaces, not both
        }
        out.displayText.remove(removeFrom, removeTo - removeFrom);
        from = removeFrom;
        if (resolves) {
            out.calls.append(call);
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
