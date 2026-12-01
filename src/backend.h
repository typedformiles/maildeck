#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QEventLoopLocker>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <functional>
#include <memory>

#include "mailbox.h"
#include "schedule.h"

// The unread inbox as a list the window shows, and what the deck does to it.
// Every change shows at once and goes to the mailbox behind it; one that
// fails comes back with the reason. Each can be undone, newest first, while
// the deck is open. A reply waits out its undo time before it is sent.
class Backend : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(bool demo READ demo CONSTANT)
    // Whether Gmail can be used: ready, loading, signedOut or signingIn.
    Q_PROPERTY(QString account READ account NOTIFY accountChanged)
    Q_PROPERTY(QString setupProblem READ setupProblem CONSTANT)
    // The newest change that can still be undone: its kind (archive, read,
    // todo, remind, reply) and, for a reminder, when it comes back.
    Q_PROPERTY(QString lastAction READ lastAction NOTIFY lastActionChanged)
    Q_PROPERTY(QDateTime lastWhen READ lastWhen NOTIFY lastActionChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY lastActionChanged)
    Q_PROPERTY(QVariantList remindOptions READ remindOptions NOTIFY remindOptionsChanged)
    // The thread being read in the deck: its messages, newest first, each
    // {sender, address, received, body}; whether they are still on their
    // way; and why they couldn't be fetched.
    Q_PROPERTY(QString previewThread READ previewThread NOTIFY previewChanged)
    Q_PROPERTY(QVariantList previewMessages READ previewMessages NOTIFY previewChanged)
    Q_PROPERTY(bool previewLoading READ previewLoading NOTIFY previewChanged)
    Q_PROPERTY(QString previewProblem READ previewProblem NOTIFY previewChanged)

public:
    enum Role { IdRole = Qt::UserRole + 1, SenderRole, AddressRole, SubjectRole, SnippetRole, ReceivedRole, MessagesRole };

    // An empty cache path keeps nothing on disk (the demo and the tests).
    explicit Backend(Mailbox *mailbox, const Schedule &schedule = {}, const QString &cachePath = {},
                     bool demo = false, QObject *parent = nullptr);
    ~Backend() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_threads.size()); }
    bool loading() const { return m_loading; }
    QString problem() const { return m_problem; }
    bool demo() const { return m_demo; }
    QString account() const { return m_mailbox->account(); }
    QString setupProblem() const { return m_mailbox->setupProblem(); }
    QString lastAction() const;
    QDateTime lastWhen() const;
    bool canUndo() const { return !m_undo.isEmpty(); }
    QVariantList remindOptions() const { return m_remindOptions; }
    QString previewThread() const { return m_previewThread; }
    QVariantList previewMessages() const { return m_previews.value(m_previewThread); }
    bool previewLoading() const { return m_previewLoading; }
    QString previewProblem() const { return m_previewProblem; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void signIn() { setProblem({}); m_mailbox->signIn(); }
    Q_INVOKABLE void archive(int row);
    Q_INVOKABLE void markRead(int row);
    Q_INVOKABLE void todo(int row);
    // `option` is a key from remindOptions.
    Q_INVOKABLE void remind(int row, const QString &option);
    Q_INVOKABLE void reply(int row, const QString &text);
    Q_INVOKABLE void open(int row);
    // Fetches the thread's messages to read, unless they already were.
    Q_INVOKABLE void preview(int row);
    Q_INVOKABLE void undo();
    // Works the Remind choices out again from the time now.
    Q_INVOKABLE void updateRemindOptions();
    // Sends the replies still waiting out their undo time: the deck is closing.
    Q_INVOKABLE void flush();
    Q_INVOKABLE int rowOf(const QString &thread) const;
    Q_INVOKABLE QString idAt(int row) const;

    // For the tests: the clock, how long a reply can be undone, and opening a link.
    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }
    void setReplyDelay(int milliseconds) { m_replyDelay = milliseconds; }
    void setOpener(std::function<void(const QUrl &)> opener) { m_opener = std::move(opener); }

signals:
    void countChanged();
    void loadingChanged();
    void problemChanged();
    void lastActionChanged();
    void remindOptionsChanged();
    void previewChanged();
    void accountChanged();
    // A thread went to the browser, so the deck can step aside.
    void opened();

private:
    struct Change {
        int serial = 0;
        QString kind;
        MailThread thread;
        int row = 0;
        QDateTime when;
        QString text;
        std::shared_ptr<QTimer> sendTimer;
    };

    void act(int row, const QString &kind, const QDateTime &when = {}, const QString &text = {});
    void send(int serial);
    void track(int request, const QString &thread);
    void onFinished(int request, const QString &error);
    void onFetched(const QList<MailThread> &threads);
    void onMessagesFetched(const QString &thread, const QList<MailMessage> &messages, const QString &error);
    void putBack(const MailThread &thread, int row);
    void dropChange(int serial);
    void setProblem(const QString &problem);
    void setLoading(bool loading);
    void updateLocker();
    void loadCache();
    void saveCache() const;

    Mailbox *m_mailbox;
    Schedule m_schedule;
    QString m_cachePath;
    bool m_demo;
    QList<MailThread> m_threads;
    bool m_loading = false;
    QString m_problem;
    QList<Change> m_undo;
    int m_serial = 0;
    // Requests still on their way, and the threads they are about, which a
    // fetch that crosses them mustn't put back in the list.
    QHash<int, QString> m_requests;
    QVariantList m_remindOptions;
    QString m_previewThread;
    bool m_previewLoading = false;
    QString m_previewProblem;
    // Messages already fetched, by thread, while the deck runs.
    QHash<QString, QVariantList> m_previews;
    int m_replyDelay = 5000;
    std::function<QDateTime()> m_clock = [] { return QDateTime::currentDateTime(); };
    std::function<void(const QUrl &)> m_opener;
    // Keeps the app running, windowless, until every change has reached the mailbox.
    std::unique_ptr<QEventLoopLocker> m_locker;
};
