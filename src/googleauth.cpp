#include "googleauth.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrlQuery>

namespace {

QString randomToken(int length) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    QString token;
    for (int i = 0; i < length; ++i)
        token += QChar(alphabet[QRandomGenerator::system()->bounded(int(sizeof alphabet) - 1)]);
    return token;
}

const char page[] = "<!doctype html><meta charset=utf-8><title>Mail Deck</title>"
                    "<body style=\"font:16px monospace;margin:4em;background:#111;color:#eee\">"
                    "<h1>%1</h1><p>%2</p>";

} // namespace

GoogleAuth::GoogleAuth(const QString &clientFile, const QString &scope, TokenStore *store,
                       QNetworkAccessManager *network, QObject *parent, GoogleEndpoints endpoints)
    : QObject(parent), m_endpoints(std::move(endpoints)), m_scope(scope), m_store(store), m_network(network),
      m_opener([](const QUrl &url) { QDesktopServices::openUrl(url); }) {
    QFile file(clientFile);
    if (!file.open(QIODevice::ReadOnly)) {
        m_problem = tr("No Google client file at %1").arg(clientFile);
        return;
    }
    // Google's download keeps a Desktop app client under "installed".
    const QJsonObject client = QJsonDocument::fromJson(file.readAll()).object().value("installed").toObject();
    m_clientId = client.value("client_id").toString();
    m_clientSecret = client.value("client_secret").toString();
    if (m_clientId.isEmpty())
        m_problem = tr("%1 isn't a Desktop app client from Google Cloud").arg(clientFile);
    connect(&m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = m_server.nextPendingConnection())
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { answerBrowser(socket); });
    });
}

void GoogleAuth::setState(State state) {
    if (state != m_state) {
        m_state = state;
        emit stateChanged();
    }
}

void GoogleAuth::start() {
    if (!m_problem.isEmpty()) {
        setState(State::SignedOut);
        return;
    }
    m_store->load(m_clientId, [this](const QString &secret) {
        m_refreshToken = secret;
        setState(secret.isEmpty() ? State::SignedOut : State::SignedIn);
    });
}

void GoogleAuth::signIn() {
    if (!m_problem.isEmpty())
        return;
    m_server.close();
    // Google sends the browser back to this machine only, on a port of our choosing.
    if (!m_server.listen(QHostAddress::LocalHost)) {
        emit failed(tr("Couldn't listen for Google's answer: %1").arg(m_server.errorString()));
        return;
    }
    m_verifier = randomToken(64);
    m_stateToken = randomToken(24);
    const QByteArray challenge =
        QCryptographicHash::hash(m_verifier.toLatin1(), QCryptographicHash::Sha256)
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    QUrl url = m_endpoints.authorize;
    QUrlQuery query;
    query.addQueryItem("client_id", m_clientId);
    query.addQueryItem("redirect_uri", QString("http://127.0.0.1:%1").arg(m_server.serverPort()));
    query.addQueryItem("response_type", "code");
    query.addQueryItem("scope", m_scope);
    query.addQueryItem("code_challenge", QString::fromLatin1(challenge));
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("state", m_stateToken);
    // Offline access with consent shown again is what returns a refresh token every time.
    query.addQueryItem("access_type", "offline");
    query.addQueryItem("prompt", "consent");
    url.setQuery(query);
    m_lastAuthorizeUrl = url;
    setState(State::SigningIn);
    m_opener(url);
}

void GoogleAuth::signOut() {
    m_store->clear(m_clientId);
    m_refreshToken.clear();
    m_accessToken.clear();
    m_expires = {};
    setState(State::SignedOut);
}

void GoogleAuth::answerBrowser(QTcpSocket *socket) {
    const QByteArray request = socket->readAll();
    const QByteArray target = request.split(' ').value(1);
    const QUrlQuery query(QUrl::fromEncoded(target).query());
    auto reply = [socket](const QString &title, const QString &text) {
        const QByteArray body = QString(page).arg(title.toHtmlEscaped(), text.toHtmlEscaped()).toUtf8();
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    };
    // Browsers also ask for a favicon; only the redirect carries a state.
    if (!query.hasQueryItem("state")) {
        reply(QString(), QString());
        return;
    }
    if (query.queryItemValue("state") != m_stateToken) {
        reply(tr("Something went wrong"), tr("This answer wasn't for Mail Deck's sign-in. Try again from the deck."));
        return;
    }
    const QString redirect = QString("http://127.0.0.1:%1").arg(m_server.serverPort());
    m_server.close();
    if (query.hasQueryItem("error")) {
        reply(tr("Not connected"), tr("Google said: %1. You can close this tab.").arg(query.queryItemValue("error")));
        setState(State::SignedOut);
        emit failed(tr("Google didn't connect: %1").arg(query.queryItemValue("error")));
        return;
    }
    reply(tr("Mail Deck is connected"), tr("You can close this tab and go back to the deck."));
    exchange(query.queryItemValue("code", QUrl::FullyDecoded), redirect);
}

void GoogleAuth::exchange(const QString &code, const QString &redirect) {
    requestToken({{"code", code},
                  {"client_id", m_clientId},
                  {"client_secret", m_clientSecret},
                  {"redirect_uri", redirect},
                  {"grant_type", "authorization_code"},
                  {"code_verifier", m_verifier}},
                 [this](const QJsonObject &reply, const QString &error) {
                     if (!error.isEmpty() || reply.value("refresh_token").toString().isEmpty()) {
                         setState(State::SignedOut);
                         emit failed(tr("Couldn't finish signing in: %1")
                                         .arg(error.isEmpty() ? tr("Google sent no refresh token") : error));
                         return;
                     }
                     m_refreshToken = reply.value("refresh_token").toString();
                     m_accessToken = reply.value("access_token").toString();
                     m_expires = QDateTime::currentDateTimeUtc().addSecs(reply.value("expires_in").toInt(3600));
                     m_store->save(m_clientId, m_refreshToken, [this](bool ok) {
                         if (!ok)
                             emit failed(tr("Signed in, but the keyring didn't keep it: you'll be asked again next time"));
                     });
                     setState(State::SignedIn);
                 });
}

void GoogleAuth::withToken(std::function<void(const QString &, const QString &)> callback) {
    if (m_refreshToken.isEmpty()) {
        callback({}, tr("Not signed in"));
        return;
    }
    if (!m_accessToken.isEmpty() && m_expires.isValid()
        && QDateTime::currentDateTimeUtc().secsTo(m_expires) > 60) {
        callback(m_accessToken, {});
        return;
    }
    m_waiting << callback;
    refresh();
}

void GoogleAuth::refresh() {
    if (m_refreshing)
        return;
    m_refreshing = true;
    requestToken({{"refresh_token", m_refreshToken},
                  {"client_id", m_clientId},
                  {"client_secret", m_clientSecret},
                  {"grant_type", "refresh_token"}},
                 [this](const QJsonObject &reply, const QString &error) {
                     m_refreshing = false;
                     if (error.isEmpty()) {
                         m_accessToken = reply.value("access_token").toString();
                         m_expires = QDateTime::currentDateTimeUtc().addSecs(reply.value("expires_in").toInt(3600));
                     } else if (reply.value("error").toString() == "invalid_grant") {
                         // Revoked, or expired: the only way back is to sign in again.
                         signOut();
                     }
                     finishRefresh(error);
                 });
}

void GoogleAuth::finishRefresh(const QString &error) {
    const auto waiting = std::exchange(m_waiting, {});
    for (const auto &callback : waiting)
        callback(error.isEmpty() ? m_accessToken : QString(), error);
}

void GoogleAuth::requestToken(const QList<QPair<QString, QString>> &form,
                              std::function<void(const QJsonObject &, const QString &)> done) {
    // Encoded by hand: QUrlQuery leaves "+" alone, which a form body reads as a space.
    QByteArrayList pairs;
    for (const auto &[key, value] : form)
        pairs << key.toLatin1() + '=' + QUrl::toPercentEncoding(value);
    QNetworkRequest request(m_endpoints.token);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    QNetworkReply *reply = m_network->post(request, pairs.join('&'));
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        const QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError) {
            done(json, {});
            return;
        }
        const QString reason = json.value("error_description").toString(json.value("error").toString());
        done(json, reason.isEmpty() ? reply->errorString() : reason);
    });
}
