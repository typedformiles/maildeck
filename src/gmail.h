#pragma once

#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QUrl>
#include <functional>

#include "googleauth.h"
#include "mailbox.h"

// What turns Gmail's JSON into the deck's threads and the deck's replies into
// mail. Free functions, so the tests reach them without a network.
namespace gmail {

struct Address {
    QString name;
    QString email;
};

// "Ann <ann@x.com>, \"Lee, Bo\" <bo@y.com>, cy@z.com", commas inside quotes kept.
QList<Address> parseAddresses(const QString &header);
QString formatAddress(const Address &address);
// Gmail's snippets come HTML-escaped (&#39;, &amp;).
QString decodeEntities(QString text);
// Whether a thread from threads.get has a message still to read. Gmail gives a
// thread every label any of its messages has, so a thread whose only unread
// message is in the bin or spam is listed as unread, yet reads as read.
bool hasUnread(const QJsonObject &thread);
// A thread from threads.get with format=metadata.
MailThread threadFromJson(const QJsonObject &thread);
// A thread from threads.get with format=full: each message's text, oldest
// first, without the quoted history replies carry. Plain text when the
// message has it, otherwise its HTML as text; no images or attachments.
QList<MailMessage> messagesFromJson(const QJsonObject &thread);
// HTML mail as plain text.
QString htmlToText(const QString &html);
// A reply's own words: the quoted earlier messages below them taken off.
QString withoutQuote(const QString &text);

// What a reply needs from the thread: the newest message's headers.
struct ReplyContext {
    QString threadId;
    QString subject;
    QString messageId;
    QString references;
    QList<Address> to;
    QList<Address> cc;
};
// Reply to all: the newest message not from `me` answers to its sender (or
// Reply-To), copying everyone else on it; if `me` wrote the newest, the
// reply goes to the same people again.
ReplyContext replyContext(const QJsonObject &thread, const QString &me);
// An RFC 2822 message, UTF-8 throughout. No From: Gmail fills in the
// account's own address and name, as it does for mail sent from its web app.
QByteArray buildReply(const ReplyContext &context, const QString &text);

// What `maildeck search --json` prints: the matching threads, newest first as
// Gmail ranks them, for other tools (Osearchy) to list. sentFirst marks a
// thread Gmail's web app may not open by its id (see webUrl).
QByteArray searchJson(const QList<MailThread> &threads);

// Where a thread opens in Gmail's web app, in `account` when it's known.
QUrl webUrl(const MailThread &thread, const QString &account);

// The label a reminder is filed under, and the time read back from one:
// invalid for Someday and for any other label.
QString remindLabel(const QDateTime &when);
QDateTime remindTime(const QString &label);

inline const QString root = "Mail Deck";
inline const QString todoLabel = "Mail Deck/To do";

} // namespace gmail

// The mailbox in use: the signed-in Gmail account, through the Gmail API.
class GmailMailbox : public Mailbox {
    Q_OBJECT

public:
    GmailMailbox(GoogleAuth *auth, QNetworkAccessManager *network, QObject *parent = nullptr,
                 const QUrl &api = QUrl("https://gmail.googleapis.com/gmail/v1/users/me/"));

    void fetch() override;
    void fetchMessages(const QString &thread) override;
    int archive(const QString &thread) override;
    int markRead(const QString &thread) override;
    int todo(const QString &thread) override;
    int remind(const QString &thread, const QDateTime &when) override;
    int reply(const QString &thread, const QString &text) override;
    int restore(const QString &thread) override;
    QUrl webUrl(const MailThread &thread) const override;

    // Threads matching a Gmail search ("from:ann budget"), at most `max`, in
    // the order Gmail lists them. Read-only: nothing in the mailbox changes.
    void search(const QString &query, int max,
                std::function<void(const QList<MailThread> &threads, const QString &error)> done);

    QString account() const override;
    QString setupProblem() const override { return m_auth->problem(); }
    void signIn() override { m_auth->signIn(); }
    void signOut() override { m_auth->signOut(); }

private:
    using Reply = std::function<void(const QJsonObject &json, const QString &error)>;

    // One API call with a current token, retried once if the token was refused.
    void call(const QByteArray &method, const QString &path, const QJsonObject &body, Reply done,
              bool retried = false);
    int change(std::function<void(std::function<void(const QString &error)> finish)> work);
    void withLabels(std::function<void(const QString &error)> done);
    void ensureLabel(const QString &name, std::function<void(const QString &id, const QString &error)> done);
    void withProfile(std::function<void(const QString &error)> done);
    void modify(const QString &thread, const QStringList &add, const QStringList &remove,
                std::function<void(const QString &)> finish);
    void listInbox();
    void returnReminders(QStringList due, std::function<void(const QString &)> done);
    void returnPage(const QString &label, std::function<void(const QString &)> done);

    GoogleAuth *m_auth;
    QNetworkAccessManager *m_network;
    QUrl m_api;
    int m_next = 0;
    QHash<QString, QString> m_labels;  // name → id
    bool m_labelsLoaded = false;
    QString m_email;
};
