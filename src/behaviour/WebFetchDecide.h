#pragma once

// WebFetchDecide.h - the terminal-failure folding order for the fetch tool,
// ported from lite-harness src/WebFetchDecide.h (user ruling 2026-12-17).
// WebFetcher.cpp links Qt6::Network and cannot enter the QtCore-only test
// target; this header keeps the three load-bearing decisions it makes pure so
// tests/tst_webrules.cpp can pin them:
//   * the terminal failure PRIORITY ORDER (overflow > timeout > no HTTP
//     response > non-2xx > 200 with transport error) -- the order decides
//     which sentence the model reads when several flags are set at once;
//   * the redirect-following predicate;
//   * the mid-download overflow boundary.
// The wording single source stays in WebRules.h (tst_webrules pins the
// strings; this header pins which case folds into which string).

#include <QString>
#include <QUrl>

#include "WebRules.h"

namespace webfetchdecide {

// Whether this hop is a redirect (finishReply's first terminal branch).
// 3xx with a Location follows; a Location on a non-3xx and a 3xx without one
// are not redirects.
inline bool shouldFollowRedirect(const QUrl &location, int status)
{
    return !location.isEmpty() && status >= 300 && status < 400;
}

// Body overflow, judged on bytes actually accumulated (onReadyRead, every
// tick) -- never on Content-Length: chunked responses send no length, and a
// server that lies about one is exactly the case the cap exists for.
// Boundary: exactly at the cap does not trip.
inline bool bodyOverflow(qint64 accumulatedBytes)
{
    return accumulatedBytes > webrules::kWebMaxBytes;
}

// Terminal failure folding: a non-empty return is the string delivered to the
// model; an empty return means the success path (kind dispatch, extraction).
// The priority order is load-bearing and must not be reordered:
//   overflow before timeout (an abort landing back in finishReply can have
//     both flags set; the user should read "size problem", not "timeout");
//   timeout before HTTP status (a 5xx half-body that burned the whole time
//     budget should not read as a server error);
//   no HTTP response (DNS/connect/TLS) before non-2xx;
//   a 200 that the transport disagreed with still folds to a network failure.
inline QString terminalFailure(bool overflow, bool timedOut, int status,
                               const QString &errorText, bool transportError,
                               qint64 bodySize, const QString &originText)
{
    if (overflow)
        return webrules::sizeGateText(webrules::SizeGate::TooLarge, bodySize);
    if (timedOut)
        return webrules::timeoutText();
    if (status <= 0)
        return webrules::networkFailureText(errorText); // no HTTP response: DNS/connect/TLS
    if (status < 200 || status >= 300)
        return webrules::httpStatusText(status, originText);
    if (transportError)
        return webrules::networkFailureText(errorText); // headers said 200, transport disagreed
    return QString();
}

} // namespace webfetchdecide
