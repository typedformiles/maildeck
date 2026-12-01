#include "fakemailbox.h"

#include <QTimer>
#include <algorithm>

FakeMailbox::FakeMailbox(int delay, QObject *parent) : Mailbox(parent), m_delay(delay) {}

void FakeMailbox::fillWithSamples(const QDateTime &now) {
    auto thread = [&](const char *id, const char *sender, const char *address, const char *subject,
                      const char *snippet, int minutesAgo, int messages = 1) {
        return MailThread{id, sender, address, subject, snippet, now.addSecs(-60 * minutesAgo), messages};
    };
    // Made-up people and companies only: this is what screenshots show.
    setInbox({
        thread("t1", "Priya Shah", "priya@northwind.example", "My resignation",
               "Please accept this as my notice. After every AI demo going, I need a break.", 12),
        thread("t2", "Marco Rossi", "marco@fabrikam.example", "Lunch next week?",
               "Are you free Tuesday or Wednesday? There's a new place near the station I've been wanting to try.", 48),
        thread("t3", "Dana Kim", "dana.kim@contoso.example", "Contract redlines attached",
               "Legal came back with a few changes to section 4. Nothing major, but they'd like your sign-off.", 95, 2),
        thread("t4", "Figma", "no-reply@figma.example", "Your weekly digest",
               "12 comments on 3 files you follow, and 2 new files shared with you.", 180),
        thread("t5", "Sam Okafor", "sam@northwind.example", "Re: Pricing page copy",
               "Good catch on the annual plan wording. I've updated it; one more look and we're done?", 300, 4),
        thread("t6", "Billing", "billing@tailspin.example", "Your November invoice is ready",
               "Invoice INV-2026-1184 for your subscription is now available to download.", 1500),
    });
    m_bodies.insert("t1", "Hi,\n\nPlease accept this as my notice.\n\nYou'll know me from such emails as \"Q1 roadmap: "
                          "comments by Thursday?\" and \"Quick sync before the offsite?\". Since then I've been in every AI "
                          "demo going: summarised in Slack, chased in CRMs, drafted for, replied to and triaged by "
                          "assistants I've never met. Last week I was in fourteen product launches, three of them at "
                          "once.\n\nI'm overworked and I need a break. I'm going somewhere without Wi-Fi to read a "
                          "paper book and lock nothing by Thursday.\n\nDana has kindly agreed to send the example "
                          "emails while I'm gone.\n\nThanks for everything,\nPriya\n\nP.S. Please don't circle back.");
    m_bodies.insert("t2", "Are you free Tuesday or Wednesday? There's a new place near the station I've been wanting "
                          "to try. They do a good lunch menu and it's never too busy before 12:30.\n\nMarco");
}

void FakeMailbox::setInbox(const QList<MailThread> &threads) {
    m_inbox.clear();
    for (const MailThread &t : threads) {
        m_threads.insert(t.id, t);
        m_inbox << t.id;
    }
}

void FakeMailbox::later(const std::function<void()> &work) {
    QTimer::singleShot(m_delay, this, work);
}

void FakeMailbox::fetch() {
    ++m_fetches;
    const QString failure = std::exchange(m_failNext, QString());
    later([this, failure] {
        if (!failure.isEmpty()) {
            emit fetchFailed(failure);
            return;
        }
        // Reminders that have come due are back in the inbox, as with Gmail.
        for (auto it = m_reminders.begin(); it != m_reminders.end();) {
            if (it.value().isValid() && it.value() <= QDateTime::currentDateTime()) {
                if (!m_inbox.contains(it.key()))
                    m_inbox << it.key();
                it = m_reminders.erase(it);
            } else {
                ++it;
            }
        }
        QList<MailThread> threads;
        for (const QString &id : m_inbox)
            if (!m_read.contains(id))
                threads << m_threads.value(id);
        std::sort(threads.begin(), threads.end(),
                  [](const MailThread &a, const MailThread &b) { return a.received > b.received; });
        emit fetched(threads);
    });
}

void FakeMailbox::fetchMessages(const QString &thread) {
    const QString failure = std::exchange(m_failNext, QString());
    later([this, thread, failure] {
        const MailThread t = m_threads.value(thread);
        QList<MailMessage> messages;
        if (failure.isEmpty())
            messages << MailMessage{t.sender, t.address, t.received, m_bodies.value(thread, t.snippet)};
        emit messagesFetched(thread, messages, failure);
    });
}

int FakeMailbox::change(const std::function<void()> &apply) {
    const int request = ++m_next;
    const QString failure = std::exchange(m_failNext, QString());
    later([this, request, failure, apply] {
        if (failure.isEmpty())
            apply();
        emit finished(request, failure);
    });
    return request;
}

void FakeMailbox::takeOutOfInbox(const QString &thread) {
    m_inbox.removeAll(thread);
}

int FakeMailbox::archive(const QString &thread) {
    return change([this, thread] { takeOutOfInbox(thread); });
}

int FakeMailbox::markRead(const QString &thread) {
    return change([this, thread] { m_read << thread; });
}

int FakeMailbox::todo(const QString &thread) {
    return change([this, thread] {
        takeOutOfInbox(thread);
        m_labels["To do"] << thread;
    });
}

int FakeMailbox::remind(const QString &thread, const QDateTime &when) {
    return change([this, thread, when] {
        takeOutOfInbox(thread);
        m_labels["Remind"] << thread;
        m_reminders.insert(thread, when);
    });
}

int FakeMailbox::reply(const QString &thread, const QString &text) {
    return change([this, thread, text] {
        m_sent << thread + ": " + text;
        takeOutOfInbox(thread);
    });
}

int FakeMailbox::restore(const QString &thread) {
    return change([this, thread] {
        for (QStringList &threads : m_labels)
            threads.removeAll(thread);
        m_reminders.remove(thread);
        m_read.remove(thread);
        if (!m_inbox.contains(thread))
            m_inbox << thread;
    });
}

QUrl FakeMailbox::webUrl(const MailThread &thread) const {
    return QUrl("https://mail.google.com/mail/u/0/#all/" + thread.id);
}

QStringList FakeMailbox::inbox() const {
    return m_inbox;
}
