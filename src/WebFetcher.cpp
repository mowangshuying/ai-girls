#include "WebFetcher.h"

#include "behaviour/WebFetchDecide.h"
#include "behaviour/WebRules.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace webfetch {

Request *Request::fetch(const QString &url, int maxChars, QObject *parent,
                        std::function<void(const Result &)> done)
{
    Request *request = new Request(parent);
    request->m_callback = std::move(done);
    request->start(url, maxChars);
    return request;
}

Request::Request(QObject *parent)
    : QObject(parent)
{
}

void Request::start(const QString &url, int maxChars)
{
    m_maxChars = maxChars;

    // Validated before a socket is opened. Both clauses come from webrules so
    // the string the model reads is the same one the unit tests pin.
    QString target;
    QString problem = webrules::checkedUrl(url, &target);
    if (problem.isEmpty())
        problem = webrules::hostGuardTextFor(target);
    if (!problem.isEmpty()) {
        // Delivered on the next tick, never inline: whoever called fetch() is
        // typically still storing the returned pointer, so a synchronous
        // callback would be routed into a slot that is not connected yet.
        QTimer::singleShot(0, this, [this, problem] { deliver(false, problem); });
        return;
    }

    m_originText = target;
    m_origin = QUrl(target, QUrl::StrictMode);

    // One manager per request, parented to this object: a cancelled fetch then
    // cannot leave a live socket owned by something long-lived, reading into
    // buffers nobody waits for.
    m_manager = new QNetworkAccessManager(this);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this]() {
        m_timedOut = true;
        if (m_reply)
            m_reply->abort();   // abort lands in finishReply(), which folds it into the timeout text
    });
    // Total budget for the whole fetch including every hop. Idle-only timeouts
    // do not survive a server that trickles bytes forever without finishing.
    m_timer->start(webrules::kWebTimeoutMs);

    sendHop(m_origin);
}

void Request::sendHop(const QUrl &target)
{
    QNetworkRequest request(target);
    // GitHub's API refuses a request with no User-Agent, and a plain HTTP
    // server is free to do the same - the failure would otherwise look like a
    // dead site. AIG_APP_VERSION is the same single source --version prints.
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("ai-girls/" AIG_APP_VERSION));
    // Manual is the security-relevant choice, not a style one. See WebFetcher.h.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);

    m_body.clear();
    m_overflow = false;

    m_reply = m_manager->get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, &Request::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &Request::finishReply);
}

void Request::onReadyRead()
{
    if (!m_reply)
        return;

    m_body += m_reply->readAll();

    // Judged against bytes actually accumulated, never against Content-Length:
    // chunked responses send no length, and a server that lies about one is
    // exactly the case the cap exists for. Aborting here still lands in
    // finishReply(), where the overflow flag decides which text the model gets.
    if (webfetchdecide::bodyOverflow(m_body.size())) {
        m_overflow = true;
        m_reply->abort();
    }
}

void Request::followRedirect(const QUrl &from, const QUrl &location)
{
    // Relative Location headers ("/docs/latest") are legal and common.
    // resolved() returns the argument untouched when it is already absolute.
    const QUrl target = from.resolved(location);
    const QString targetText = target.toString(QUrl::FullyEncoded);

    // Budget first: a chain that loops between two perfectly valid hosts
    // should read as "too many redirects", not as a complaint about whichever
    // host happened to be next.
    if (!webrules::withinRedirectBudget(m_hops + 1)) {
        deliver(false, webrules::tooManyRedirectsText(m_originText));
        return;
    }

    // The hop gets the full first-hop gauntlet again - scheme, userinfo, host,
    // private address. This is the whole reason redirects are not left to Qt.
    QString normalized;
    QString problem = webrules::checkedUrl(targetText, &normalized);
    if (problem.isEmpty())
        problem = webrules::hostGuardTextFor(normalized);
    if (!problem.isEmpty()) {
        deliver(false, problem);
        return;
    }
    if (!webrules::allowsSchemeDowngrade(from.toString(), normalized)) {
        deliver(false, webrules::downgradeText(from.toString(), normalized));
        return;
    }

    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    ++m_hops;
    sendHop(QUrl(normalized, QUrl::StrictMode));   // timer intentionally not restarted
}

void Request::finishReply()
{
    if (!m_reply)
        return;
    // No timer stop here. The single-shot timer covers the whole fetch
    // including every hop; stopping it on a redirect hop would send every
    // later hop out with no budget at all - a second hop that connects and
    // then stalls would hang the tool forever (deliver()/cancel() stop it on
    // the terminal paths, so nothing leaks).

    QNetworkReply *reply = m_reply;
    const QUrl hop = reply->url();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QUrl location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    const QNetworkReply::NetworkError error = reply->error();
    const QString errorText = reply->errorString();
    const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    const bool overflow = m_overflow;
    const bool timedOut = m_timedOut;

    if (webfetchdecide::shouldFollowRedirect(location, status)) {
        followRedirect(hop, location);   // owns the teardown of this reply
        return;
    }

    // Everything the terminal path needs is already copied above; nothing
    // touches `reply` after this point, so the deleteLater cannot race a late
    // attribute read.
    reply->disconnect(this);
    reply->deleteLater();
    m_reply = nullptr;

    const QString failure = webfetchdecide::terminalFailure(
        overflow, timedOut, status, errorText,
        error != QNetworkReply::NoError, m_body.size(), m_originText);

    if (!failure.isEmpty()) {
        deliver(false, failure);
        return;
    }

    const webrules::ContentKind kind =
        webrules::dispatchKind(contentType, m_body.left(webrules::kWebSniffBytes));
    if (!webrules::isReadableKind(kind)) {
        // Not written to disk, not handed over as bytes: a screenshot or a
        // PDF arriving in a text field is noise the model would only guess
        // about.
        deliver(false, webrules::unsupportedText(webrules::kindLabel(kind)));
        return;
    }

    const QString decoded = webrules::decodeBody(m_body);
    const bool isHtml = (kind == webrules::ContentKind::Html);
    const QString title = isHtml ? webrules::pageTitle(decoded) : QString();
    // Plain text keeps its own line structure; the only thing dropped is CR,
    // which carries no information once the body is a QString.
    const QString extracted = isHtml ? webrules::htmlToText(decoded)
                                     : webrules::stripCarriageReturns(decoded);

    // An empty extraction is its own failure, not a success with an empty
    // body: "fetched successfully, here is nothing" invites the model to
    // conclude the page was blank.
    if (extracted.trimmed().isEmpty()) {
        deliver(false, webrules::emptyBodyText());
        return;
    }

    deliver(true, webrules::successReceipt(m_originText, status, contentType, title, kind,
                                           extracted, m_maxChars));
}

void Request::deliver(bool ok, const QString &text)
{
    if (m_delivered)
        return;
    m_delivered = true;

    if (m_timer)
        m_timer->stop();
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }

    Result result;
    result.ok = ok;
    result.text = text;

    // Moved out before the callback runs: whoever re-enters (a caller that
    // immediately sends the next turn) must not find a second live handler to
    // fire.
    auto callback = std::move(m_callback);
    m_callback = nullptr;
    if (callback)
        callback(result);

    deleteLater();
}

void Request::cancel()
{
    if (m_delivered)
        return;

    // Latched before abort(): the teardown below still reaches finishReply(),
    // and an unlatched cancel would deliver a user's "stop" as if it were an
    // answer.
    m_delivered = true;

    if (m_timer)
        m_timer->stop();
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    // No callback by contract. PetConversation owns the tool-result pairing
    // for a stopped turn and the walk/display zero-emit discipline applies:
    // a stopped turn ends the whole chain.
    m_callback = nullptr;

    deleteLater();
}

} // namespace webfetch
