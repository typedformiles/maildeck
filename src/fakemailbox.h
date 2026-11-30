#pragma once

#include <QHash>
#include <QStringList>
#include <functional>

#include "mailbox.h"

// A mailbox in memory, with made-up mail: the demo before Gmail is connected,
// and the tests. Answers after `delay` milliseconds, as a network would.
class FakeMailbox : public Mailbox {
    Q_OBJECT

public:
    explicit FakeMailbox(int delay = 0, QObject *parent = nullptr);

    // Sample mail received relative to `now`: some in the inbox, some held.
    void fillWithSamples(const QDateTime &now);
    void setInbox(const QList<MailThread> &threads);
    void setHeld(const QList<MailThread> &threads);
    // The next change, or fetch, fails with this error.
    void failNext(const QString &error) { m_failNext = error; }
    // Pretends to be signed out, signing in, and so on, for the screenshots.
    void setAccount(const QString &account) {
        m_account = account;
        emit accountChanged();
    }
    QString account() const override { return m_account; }

    void fetch() override;
    int archive(const QString &thread) override;
    int todo(const QString &thread) override;
    int remind(const QString &thread, const QDateTime &when) override;
    int reply(const QString &thread, const QString &text) override;
    int restore(const QString &thread) override;
    int releaseHeld() override;
    QUrl webUrl(const MailThread &thread) const override;

    // What the tests check.
    QStringList inbox() const;
    QStringList label(const QString &name) const { return m_labels.value(name); }
    QDateTime reminder(const QString &thread) const { return m_reminders.value(thread); }
    QStringList sent() const { return m_sent; }
    int fetches() const { return m_fetches; }

private:
    int change(const std::function<void()> &apply);
    void later(const std::function<void()> &work);
    void takeOutOfInbox(const QString &thread);

    int m_delay;
    int m_next = 0;
    int m_fetches = 0;
    QString m_failNext;
    QString m_account = "ready";
    QHash<QString, MailThread> m_threads;
    QStringList m_inbox, m_held, m_sent;
    QHash<QString, QStringList> m_labels;
    QHash<QString, QDateTime> m_reminders;
};
