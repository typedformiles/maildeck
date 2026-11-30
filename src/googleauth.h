#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QUrl>
#include <functional>

#include "keyring.h"

class QNetworkAccessManager;

// Google's sign-in addresses; the tests point them at a local server.
struct GoogleEndpoints {
    QUrl authorize{"https://accounts.google.com/o/oauth2/v2/auth"};
    QUrl token{"https://oauth2.googleapis.com/token"};
};

// Signs in to Google the way a desktop app should: the browser asks you, and
// answers on a port on this machine (OAuth 2 with PKCE). The refresh token is
// kept in the keyring; access tokens only in memory.
class GoogleAuth : public QObject {
    Q_OBJECT

public:
    enum class State { Loading, SignedOut, SigningIn, SignedIn };

    // `clientFile` is the Desktop app client downloaded from Google Cloud.
    GoogleAuth(const QString &clientFile, const QString &scope, TokenStore *store, QNetworkAccessManager *network,
               QObject *parent = nullptr, GoogleEndpoints endpoints = {});

    State state() const { return m_state; }
    // Why the client file can't be used, or empty when it can.
    QString problem() const { return m_problem; }

    // Looks in the keyring for an earlier sign-in.
    void start();
    // Opens the browser at Google's consent page and waits for its answer.
    void signIn();
    // Forgets the sign-in, here and in the keyring.
    void signOut();

    // Calls back with a current access token, refreshing it first if needed,
    // or with an error.
    void withToken(std::function<void(const QString &token, const QString &error)> callback);
    // The token was refused: the next call fetches a new one.
    void invalidate() { m_expires = {}; }

    void setOpener(std::function<void(const QUrl &)> opener) { m_opener = std::move(opener); }
    // The URL the browser is sent to, for the tests.
    QUrl lastAuthorizeUrl() const { return m_lastAuthorizeUrl; }

signals:
    void stateChanged();
    void failed(const QString &error);

private:
    void setState(State state);
    void refresh();
    void finishRefresh(const QString &error);
    void answerBrowser(QTcpSocket *socket);
    void exchange(const QString &code, const QString &redirect);
    void requestToken(const QList<QPair<QString, QString>> &form,
                      std::function<void(const QJsonObject &reply, const QString &error)> done);

    GoogleEndpoints m_endpoints;
    QString m_scope;
    QString m_clientId, m_clientSecret;
    QString m_problem;
    TokenStore *m_store;
    QNetworkAccessManager *m_network;
    State m_state = State::Loading;

    QString m_refreshToken, m_accessToken;
    QDateTime m_expires;
    bool m_refreshing = false;
    QList<std::function<void(const QString &, const QString &)>> m_waiting;

    QTcpServer m_server;
    QString m_verifier, m_stateToken;
    QUrl m_lastAuthorizeUrl;
    std::function<void(const QUrl &)> m_opener;
};
