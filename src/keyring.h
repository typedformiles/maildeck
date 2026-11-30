#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <functional>

// Where the Gmail sign-in is kept between openings. Answers by callback, so
// nothing waits on D-Bus on the GUI thread.
class TokenStore : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // An empty answer means nothing is stored.
    virtual void load(const QString &account, std::function<void(const QString &secret)> done) = 0;
    virtual void save(const QString &account, const QString &secret, std::function<void(bool ok)> done) = 0;
    virtual void clear(const QString &account) = 0;
};

// The desktop's keyring (GNOME Keyring on Omarchy), through libsecret's secret-tool.
class Keyring : public TokenStore {
    Q_OBJECT

public:
    using TokenStore::TokenStore;
    void load(const QString &account, std::function<void(const QString &)> done) override;
    void save(const QString &account, const QString &secret, std::function<void(bool)> done) override;
    void clear(const QString &account) override;
};

// In memory, for the tests.
class MemoryStore : public TokenStore {
    Q_OBJECT

public:
    using TokenStore::TokenStore;
    void load(const QString &account, std::function<void(const QString &)> done) override {
        done(m_secrets.value(account));
    }
    void save(const QString &account, const QString &secret, std::function<void(bool)> done) override {
        m_secrets.insert(account, secret);
        done(true);
    }
    void clear(const QString &account) override { m_secrets.remove(account); }

private:
    QHash<QString, QString> m_secrets;
};
