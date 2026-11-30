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
        thread("t1", "Priya Shah", "priya@northwind.example", "Q1 roadmap: comments by Thursday?",
               "I've put the draft in the shared folder. Could you add your comments by Thursday so we can lock it "
               "before the offsite?", 12, 3),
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
    setHeld({
        thread("h1", "Lena Fischer", "lena@adatum.example", "Workshop agenda",
               "Here's the agenda for Friday; shout if anything's missing.", 20),
        thread("h2", "GitLab", "gitlab@adatum.example", "Pipeline passed",
               "main: all 214 tests passed in 6 min 12 s.", 35),
        thread("h3", "Noah Berg", "noah@fabrikam.example", "Quick question about the API",
               "Is the export endpoint rate limited? We're seeing 429s past about 50 requests.", 50),
        thread("h4", "Newsletter", "hello@litware.example", "This week in design",
               "Five interfaces we loved this week, and why calm software wins.", 70),
    });
}

void FakeMailbox::setInbox(const QList<MailThread> &threads) {
    m_inbox.clear();
    for (const MailThread &t : threads) {
        m_threads.insert(t.id, t);
        m_inbox << t.id;
    }
}

void FakeMailbox::setHeld(const QList<MailThread> &threads) {
    m_held.clear();
    for (const MailThread &t : threads) {
        m_threads.insert(t.id, t);
        m_held << t.id;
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
        QList<MailThread> threads;
        for (const QString &id : m_inbox)
            threads << m_threads.value(id);
        std::sort(threads.begin(), threads.end(),
                  [](const MailThread &a, const MailThread &b) { return a.received > b.received; });
        emit fetched(threads, int(m_held.size()));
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
        if (!m_inbox.contains(thread))
            m_inbox << thread;
    });
}

int FakeMailbox::releaseHeld() {
    return change([this] {
        m_inbox << m_held;
        m_held.clear();
    });
}

QUrl FakeMailbox::webUrl(const MailThread &thread) const {
    return QUrl("https://mail.google.com/mail/u/0/#all/" + thread.id);
}

QStringList FakeMailbox::inbox() const {
    return m_inbox;
}
