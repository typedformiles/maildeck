#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>

// One conversation in the inbox, as much of it as the deck shows.
struct MailThread {
    QString id;
    QString sender;
    QString address;
    QString subject;
    QString snippet;
    QDateTime received;
    int messages = 1;
    // The newest message's Message-ID header, when it was asked for. Gmail's
    // web app can't open every API thread id, but finds any message by this.
    QString messageId = {};
    // The thread began with a message from this account (Gmail's SENT label).
    bool sentFirst = false;
};

// One message in a thread, as text, for reading in the deck.
struct MailMessage {
    QString sender;
    QString address;
    QDateTime received;
    QString body;
};

// Where the mail lives. Gmail in use, a fake in the tests and the demo. Every
// call answers later, by signal, so nothing waits on the network on the GUI
// thread. A change returns a request number that `finished` reports, with an
// empty error when it worked.
class Mailbox : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Unread threads in the inbox, newest first, after returning any
    // reminders that have come due.
    virtual void fetch() = 0;

    // A thread's messages as text, oldest first, answered by `messagesFetched`.
    // Reading them leaves the thread unread.
    virtual void fetchMessages(const QString &thread) = 0;

    virtual int archive(const QString &thread) = 0;
    // Marks the thread read and leaves it in the inbox.
    virtual int markRead(const QString &thread) = 0;
    // Labels the thread To do and takes it out of the inbox.
    virtual int todo(const QString &thread) = 0;
    // Takes the thread out of the inbox until `when`; an invalid `when` is Someday.
    virtual int remind(const QString &thread, const QDateTime &when) = 0;
    // Replies to everyone in the thread, then archives it.
    virtual int reply(const QString &thread, const QString &text) = 0;
    // Undoes any of the above but a sent reply: back in the inbox, unread,
    // without the deck's labels.
    virtual int restore(const QString &thread) = 0;
    // Where the thread opens in the mailbox's own web app.
    virtual QUrl webUrl(const MailThread &thread) const = 0;

    // Whether the mailbox can be used yet: ready, loading, signedOut, signingIn.
    virtual QString account() const { return "ready"; }
    // Why it can't be used at all (no client file), or empty.
    virtual QString setupProblem() const { return {}; }
    virtual void signIn() {}
    virtual void signOut() {}

signals:
    void accountChanged();
    // Something about the account went wrong, such as a refused sign-in.
    void accountFailed(const QString &error);
    void fetched(const QList<MailThread> &threads);
    void fetchFailed(const QString &error);
    void finished(int request, const QString &error);
    void messagesFetched(const QString &thread, const QList<MailMessage> &messages, const QString &error);
};
