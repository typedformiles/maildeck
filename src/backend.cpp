#include "backend.h"

#include "browser.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

Backend::Backend(Mailbox *mailbox, const Schedule &schedule, const QString &cachePath, bool demo, QObject *parent)
    : QAbstractListModel(parent), m_mailbox(mailbox), m_schedule(schedule), m_cachePath(cachePath), m_demo(demo),
      m_opener(browser::open) {
    connect(m_mailbox, &Mailbox::fetched, this, &Backend::onFetched);
    connect(m_mailbox, &Mailbox::fetchFailed, this, [this](const QString &error) {
        setLoading(false);
        setProblem(tr("Couldn't check Gmail: %1").arg(error));
    });
    connect(m_mailbox, &Mailbox::finished, this, &Backend::onFinished);
    connect(m_mailbox, &Mailbox::messagesFetched, this, &Backend::onMessagesFetched);
    connect(m_mailbox, &Mailbox::accountFailed, this, &Backend::setProblem);
    connect(m_mailbox, &Mailbox::accountChanged, this, [this] {
        emit accountChanged();
        if (account() == "ready")
            refresh();
    });
    loadCache();
    updateRemindOptions();
}

Backend::~Backend() {
    m_mailbox->disconnect(this);
}

int Backend::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant Backend::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= count())
        return {};
    const MailThread &t = m_threads.at(index.row());
    switch (role) {
    case IdRole: return t.id;
    case SenderRole: return t.sender.isEmpty() ? t.address : t.sender;
    case AddressRole: return t.address;
    case SubjectRole: return t.subject;
    case SnippetRole: return t.snippet;
    case ReceivedRole: return t.received;
    case MessagesRole: return t.messages;
    }
    return {};
}

QHash<int, QByteArray> Backend::roleNames() const {
    return {{IdRole, "threadId"}, {SenderRole, "sender"},     {AddressRole, "address"},  {SubjectRole, "subject"},
            {SnippetRole, "snippet"}, {ReceivedRole, "received"}, {MessagesRole, "messages"}};
}

QString Backend::lastAction() const {
    return m_undo.isEmpty() ? QString() : m_undo.last().kind;
}

QDateTime Backend::lastWhen() const {
    return m_undo.isEmpty() ? QDateTime() : m_undo.last().when;
}

int Backend::rowOf(const QString &thread) const {
    for (int row = 0; row < count(); ++row)
        if (m_threads.at(row).id == thread)
            return row;
    return -1;
}

QString Backend::idAt(int row) const {
    return row >= 0 && row < count() ? m_threads.at(row).id : QString();
}

void Backend::refresh() {
    // Nothing to ask until Gmail is signed in; the account change asks then.
    if (account() != "ready")
        return;
    setLoading(true);
    updateRemindOptions();
    m_mailbox->fetch();
}

void Backend::archive(int row) {
    act(row, "archive");
}

void Backend::markRead(int row) {
    act(row, "read");
}

void Backend::todo(int row) {
    act(row, "todo");
}

void Backend::remind(int row, const QString &option) {
    updateRemindOptions();
    for (const QVariant &value : std::as_const(m_remindOptions)) {
        const QVariantMap choice = value.toMap();
        if (choice.value("key").toString() == option) {
            act(row, "remind", choice.value("when").toDateTime());
            return;
        }
    }
}

void Backend::reply(int row, const QString &text) {
    if (!text.trimmed().isEmpty())
        act(row, "reply", {}, text.trimmed());
}

void Backend::open(int row) {
    if (row < 0 || row >= count())
        return;
    m_opener(m_mailbox->webUrl(m_threads.at(row)));
    emit opened();
}

void Backend::preview(int row) {
    if (row < 0 || row >= count())
        return;
    m_previewThread = m_threads.at(row).id;
    m_previewProblem.clear();
    m_previewLoading = !m_previews.contains(m_previewThread);
    if (m_previewLoading)
        m_mailbox->fetchMessages(m_previewThread);
    emit previewChanged();
}

void Backend::onMessagesFetched(const QString &thread, const QList<MailMessage> &messages, const QString &error) {
    if (error.isEmpty()) {
        QVariantList list;
        for (const MailMessage &m : messages)
            list.prepend(QVariantMap{{"sender", m.sender.isEmpty() ? m.address : m.sender},
                                     {"address", m.address},
                                     {"received", m.received},
                                     {"body", m.body}});
        m_previews.insert(thread, list);
    }
    if (thread != m_previewThread)
        return;
    m_previewLoading = false;
    m_previewProblem = error;
    emit previewChanged();
}

void Backend::act(int row, const QString &kind, const QDateTime &when, const QString &text) {
    if (row < 0 || row >= count())
        return;
    Change change{++m_serial, kind, m_threads.at(row), row, when, text, nullptr};
    beginRemoveRows({}, row, row);
    m_threads.removeAt(row);
    endRemoveRows();
    emit countChanged();

    const QString id = change.thread.id;
    if (kind == "reply") {
        // Sent once the undo time has passed, or straight away if the deck closes.
        change.sendTimer = std::make_shared<QTimer>();
        change.sendTimer->setSingleShot(true);
        const int serial = change.serial;
        connect(change.sendTimer.get(), &QTimer::timeout, this, [this, serial] { send(serial); });
        change.sendTimer->start(m_replyDelay);
    } else if (kind == "archive") {
        track(m_mailbox->archive(id), id);
    } else if (kind == "read") {
        track(m_mailbox->markRead(id), id);
    } else if (kind == "todo") {
        track(m_mailbox->todo(id), id);
    } else if (kind == "remind") {
        track(m_mailbox->remind(id, when), id);
    }
    m_undo << change;
    updateLocker();
    emit lastActionChanged();
}

void Backend::send(int serial) {
    for (int i = 0; i < m_undo.size(); ++i) {
        if (m_undo[i].serial != serial)
            continue;
        const Change change = m_undo.takeAt(i);
        // Sent mail can't be taken back, so the reply leaves the undo list.
        track(m_mailbox->reply(change.thread.id, change.text), change.thread.id);
        emit lastActionChanged();
        return;
    }
}

void Backend::flush() {
    QList<int> waiting;
    for (const Change &change : std::as_const(m_undo))
        if (change.sendTimer && change.sendTimer->isActive())
            waiting << change.serial;
    for (int serial : waiting)
        send(serial);
}

void Backend::undo() {
    if (m_undo.isEmpty())
        return;
    const Change change = m_undo.takeLast();
    if (change.sendTimer)
        change.sendTimer->stop();
    else
        track(m_mailbox->restore(change.thread.id), change.thread.id);
    putBack(change.thread, change.row);
    updateLocker();
    emit lastActionChanged();
}

void Backend::track(int request, const QString &thread) {
    m_requests.insert(request, thread);
    updateLocker();
}

void Backend::onFinished(int request, const QString &error) {
    if (!m_requests.contains(request))
        return;
    const QString thread = m_requests.take(request);
    updateLocker();
    if (error.isEmpty())
        return;
    // The change didn't happen, so the thread is still in the inbox: show it again.
    setProblem(tr("Couldn't update Gmail: %1").arg(error));
    for (int i = m_undo.size() - 1; i >= 0; --i) {
        if (m_undo[i].thread.id == thread) {
            const Change change = m_undo.takeAt(i);
            putBack(change.thread, change.row);
            emit lastActionChanged();
            return;
        }
    }
}

void Backend::onFetched(const QList<MailThread> &threads) {
    setLoading(false);
    setProblem({});
    // A thread the deck has just changed may still be in a list fetched before
    // the change arrived; it stays out until Gmail has caught up.
    QSet<QString> changing(m_requests.cbegin(), m_requests.cend());
    for (const Change &change : std::as_const(m_undo))
        changing << change.thread.id;
    QList<MailThread> shown;
    for (const MailThread &t : threads)
        if (!changing.contains(t.id))
            shown << t;

    beginResetModel();
    m_threads = shown;
    endResetModel();
    emit countChanged();
    saveCache();
}

void Backend::putBack(const MailThread &thread, int row) {
    if (rowOf(thread.id) >= 0)
        return;
    row = std::clamp(row, 0, count());
    beginInsertRows({}, row, row);
    m_threads.insert(row, thread);
    endInsertRows();
    emit countChanged();
}

void Backend::setProblem(const QString &problem) {
    if (problem != m_problem) {
        m_problem = problem;
        emit problemChanged();
    }
}

void Backend::setLoading(bool loading) {
    if (loading != m_loading) {
        m_loading = loading;
        emit loadingChanged();
    }
}

void Backend::updateRemindOptions() {
    QVariantList options;
    for (const Schedule::Option &option : m_schedule.remindOptions(m_clock()))
        options << QVariantMap{{"key", option.key}, {"when", option.when}};
    if (options != m_remindOptions) {
        m_remindOptions = options;
        emit remindOptionsChanged();
    }
}

void Backend::updateLocker() {
    bool waiting = !m_requests.isEmpty();
    for (const Change &change : std::as_const(m_undo))
        waiting = waiting || (change.sendTimer && change.sendTimer->isActive());
    if (waiting && !m_locker)
        m_locker = std::make_unique<QEventLoopLocker>();
    else if (!waiting)
        m_locker.reset();
}

// The last list fetched, so the deck shows something the moment it opens and
// refreshes behind it. Only the cache's owner can read it: it is work mail.
void Backend::loadCache() {
    if (m_cachePath.isEmpty())
        return;
    QFile file(m_cachePath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject cache = QJsonDocument::fromJson(file.readAll()).object();
    for (const QJsonValue &value : cache.value("threads").toArray()) {
        const QJsonObject o = value.toObject();
        m_threads << MailThread{o.value("id").toString(),
                                o.value("sender").toString(),
                                o.value("address").toString(),
                                o.value("subject").toString(),
                                o.value("snippet").toString(),
                                QDateTime::fromString(o.value("received").toString(), Qt::ISODate),
                                o.value("messages").toInt(1),
                                o.value("messageId").toString(),
                                o.value("sentFirst").toBool()};
    }
}

void Backend::saveCache() const {
    if (m_cachePath.isEmpty())
        return;
    const QString folder = QFileInfo(m_cachePath).absolutePath();
    QDir().mkpath(folder);
    QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QJsonArray threads;
    for (const MailThread &t : m_threads)
        threads << QJsonObject{{"id", t.id},           {"sender", t.sender},
                               {"address", t.address}, {"subject", t.subject},
                               {"snippet", t.snippet}, {"received", t.received.toString(Qt::ISODate)},
                               {"messages", t.messages}, {"messageId", t.messageId},
                               {"sentFirst", t.sentFirst}};
    QSaveFile file(m_cachePath);
    file.setDirectWriteFallback(false);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{"threads", threads}}).toJson(QJsonDocument::Compact));
        file.commit();
    }
}
