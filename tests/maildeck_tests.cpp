#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QtTest>

#include "backend.h"
#include "browser.h"
#include "fakemailbox.h"
#include "gmail.h"
#include "googleauth.h"
#include "keyring.h"
#include "schedule.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}


// A web server on this machine that stands in for Google: it answers every
// request with `handler` and keeps what it was asked.
struct FakeGoogle {
    struct Request {
        QByteArray method, path, body, authorization;
    };
    QTcpServer server;
    QList<Request> requests;
    std::function<QPair<int, QByteArray>(const Request &)> handler;

    FakeGoogle() {
        server.listen(QHostAddress::LocalHost);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const QByteArray head = buffer->left(end);
                    qsizetype length = 0;
                    for (const QByteArray &line : head.split('\n'))
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                    if (buffer->size() < end + 4 + length)
                        return;
                    Request request;
                    const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
                    request.method = first.value(0);
                    request.path = first.value(1);
                    request.body = buffer->mid(end + 4, length);
                    for (const QByteArray &line : head.split('\n'))
                        if (line.toLower().startsWith("authorization:"))
                            request.authorization = line.mid(14).trimmed();
                    requests << request;
                    buffer->clear();
                    const auto [status, body] = handler(request);
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\n"
                                  "Connection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    QUrl url(const QString &path = "/") const {
        return QUrl(QString("http://127.0.0.1:%1%2").arg(server.serverPort()).arg(path));
    }
    QList<Request> matching(const QByteArray &method, const QByteArray &prefix) const {
        QList<Request> found;
        for (const Request &r : requests)
            if (r.method == method && r.path.startsWith(prefix))
                found << r;
        return found;
    }
};

QJsonObject message(const QString &from, const QString &to, const QString &subject, qint64 when,
                    const QString &snippet = {}, const QString &cc = {}, const QString &id = {}) {
    QJsonArray headers{QJsonObject{{"name", "From"}, {"value", from}}, QJsonObject{{"name", "To"}, {"value", to}},
                       QJsonObject{{"name", "Subject"}, {"value", subject}}};
    if (!cc.isEmpty())
        headers << QJsonObject{{"name", "Cc"}, {"value", cc}};
    if (!id.isEmpty())
        headers << QJsonObject{{"name", "Message-ID"}, {"value", id}};
    return {{"snippet", snippet}, {"internalDate", QString::number(when)}, {"payload", QJsonObject{{"headers", headers}}}};
}

QByteArray json(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

class MailDeckTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    // Wednesday 2 December 2026, 10:00 local time.
    static QDateTime wednesday(int hour = 10, int minute = 0) {
        return QDateTime(QDate(2026, 12, 2), QTime(hour, minute));
    }

    void scheduleFindsTheNextRemindTime() {
        const Schedule schedule;
        QCOMPARE(schedule.next(wednesday(10)), wednesday(13));
        // Strictly after: a reminder for this very minute would come back at once.
        QCOMPARE(schedule.next(wednesday(13)), wednesday(16, 30));
        // After Friday's last time comes Monday's first.
        QCOMPARE(schedule.next(QDateTime(QDate(2026, 12, 4), QTime(17, 0))), QDateTime(QDate(2026, 12, 7), QTime(9, 0)));
    }

    void scheduleOffersRemindChoices() {
        const Schedule schedule;
        auto keys = [](const QList<Schedule::Option> &options) {
            QStringList keys;
            for (const auto &option : options)
                keys << option.key;
            return keys;
        };
        const auto midweek = schedule.remindOptions(wednesday(10));
        QCOMPARE(keys(midweek), (QStringList{"later", "evening", "tomorrow", "nextweek", "someday"}));
        QCOMPARE(midweek[0].when, wednesday(13));
        QCOMPARE(midweek[1].when, wednesday(16, 30));
        QCOMPARE(midweek[2].when, QDateTime(QDate(2026, 12, 3), QTime(9, 0)));
        QCOMPARE(midweek[3].when, QDateTime(QDate(2026, 12, 7), QTime(9, 0)));
        QVERIFY(!midweek[4].when.isValid());

        // Before the last time, "later" is the evening one, so it isn't offered twice.
        QCOMPARE(keys(schedule.remindOptions(wednesday(16))), (QStringList{"later", "tomorrow", "nextweek", "someday"}));
        // Friday night: nothing is left today, and Monday morning is tomorrow
        // and next week at once.
        QCOMPARE(keys(schedule.remindOptions(QDateTime(QDate(2026, 12, 4), QTime(20, 0)))),
                 (QStringList{"tomorrow", "someday"}));
    }

    void scheduleReadsTheConfig() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("config.json"), R"({"remindTimes": ["14:00", "08:15", "nonsense"], "remindDays": [1, 3]})"));
        const Schedule schedule = Schedule::load(dir.filePath("config.json"));
        QCOMPARE(schedule.times(), (QList<QTime>{QTime(8, 15), QTime(14, 0)}));
        QCOMPARE(schedule.days(), (QList<int>{1, 3}));
        QCOMPARE(Schedule::load(dir.filePath("missing.json")).times().size(), 3);
    }

    void archiveAndUndoBringsItBack() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        backend.archive(0);
        // Gone from the deck at once, from the inbox once the mailbox answers.
        QCOMPARE(backend.count(), 5);
        QCOMPARE(backend.lastAction(), QString("archive"));
        QTRY_VERIFY(!mailbox.inbox().contains(first));

        backend.undo();
        QCOMPARE(backend.count(), 6);
        QCOMPARE(backend.idAt(0), first);
        QVERIFY(!backend.canUndo());
        QTRY_VERIFY(mailbox.inbox().contains(first));
    }

    void markReadKeepsItInTheInbox() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        backend.markRead(0);
        QCOMPARE(backend.count(), 5);
        QCOMPARE(backend.lastAction(), QString("read"));
        QTRY_VERIFY(mailbox.isRead(first));
        QVERIFY(mailbox.inbox().contains(first));
        // Read, so no longer listed, but still in the inbox.
        backend.refresh();
        QTRY_VERIFY(!backend.loading());
        QCOMPARE(backend.rowOf(first), -1);

        backend.undo();
        QCOMPARE(backend.idAt(0), first);
        QTRY_VERIFY(!mailbox.isRead(first));
    }

    void aThreadCanBeReadBeforeDeciding() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        QSignalSpy fetched(&mailbox, &Mailbox::messagesFetched);

        backend.preview(0);
        QCOMPARE(backend.previewThread(), backend.idAt(0));
        QVERIFY(backend.previewLoading());
        QTRY_VERIFY(!backend.previewLoading());
        QCOMPARE(backend.previewMessages().size(), 1);
        QVERIFY(backend.previewMessages().first().toMap().value("body").toString().contains("hiring plan"));
        // Reading leaves it unread.
        QVERIFY(!mailbox.isRead(backend.idAt(0)));

        // Fetched once while the deck runs.
        backend.preview(0);
        QVERIFY(!backend.previewLoading());
        QCOMPARE(fetched.count(), 1);

        mailbox.failNext("offline");
        backend.preview(1);
        QTRY_COMPARE(backend.previewProblem(), QString("offline"));
        QVERIFY(backend.previewMessages().isEmpty());
    }

    void todoAndRemindLabelTheThread() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.setClock([] { return wednesday(10); });
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0), second = backend.idAt(1);

        backend.todo(0);
        QTRY_COMPARE(mailbox.label("To do"), QStringList{first});
        backend.remind(0, "evening");
        QCOMPARE(backend.lastWhen(), wednesday(16, 30));
        QTRY_COMPARE(mailbox.reminder(second), wednesday(16, 30));
        QVERIFY(!mailbox.inbox().contains(second));

        // Undoing a reminder takes its label off again.
        backend.undo();
        QTRY_VERIFY(mailbox.label("Remind").isEmpty());
        QVERIFY(mailbox.inbox().contains(second));
    }

    void aReplyWaitsOutItsUndoTime() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.setReplyDelay(200);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        backend.reply(0, "  Sounds good  ");
        QCOMPARE(backend.count(), 5);
        // Undone in time: never sent.
        backend.undo();
        QCOMPARE(backend.count(), 6);
        QTest::qWait(300);
        QVERIFY(mailbox.sent().isEmpty());

        backend.reply(0, "Sounds good");
        QTRY_COMPARE(mailbox.sent(), QStringList{first + ": Sounds good"});
        // Sent mail can't be taken back.
        QVERIFY(!backend.canUndo());

        // Closing the deck sends what is still waiting, straight away.
        backend.setReplyDelay(60000);
        backend.reply(0, "On it");
        backend.flush();
        QTRY_COMPARE(mailbox.sent().size(), 2);
        backend.reply(0, "   ");
        QCOMPARE(backend.count(), 4);
    }

    void aFailedChangeComesBackWithTheReason() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        mailbox.failNext("offline");
        backend.archive(0);
        QCOMPARE(backend.count(), 5);
        QTRY_COMPARE(backend.count(), 6);
        QCOMPARE(backend.idAt(0), first);
        QVERIFY(backend.problem().contains("offline"));
        QVERIFY(!backend.canUndo());

        mailbox.failNext("no network");
        backend.refresh();
        QTRY_VERIFY(backend.problem().contains("no network"));
        QVERIFY(!backend.loading());
    }

    void aFetchDoesNotBringBackAThreadBeingChanged() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        // A list fetched before the archive reached Gmail still has the thread.
        const QList<MailThread> stale{MailThread{first, "A", "a@example.com", "S", "", wednesday(), 1}};
        backend.archive(0);
        emit mailbox.fetched(stale);
        QCOMPARE(backend.rowOf(first), -1);
    }

    void dueRemindersComeBackWhenTheDeckOpens() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        mailbox.remind("t1", QDateTime::currentDateTime().addSecs(-60));
        mailbox.remind("t2", QDateTime::currentDateTime().addDays(1));
        mailbox.remind("t3", {});
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 4);
        QVERIFY(backend.rowOf("t1") >= 0);
        QCOMPARE(backend.rowOf("t2"), -1);
        QCOMPARE(backend.rowOf("t3"), -1);
    }

    void theLastListIsCachedForTheNextOpening() {
        QTemporaryDir dir;
        const QString cache = dir.filePath("cache/inbox.json");
        {
            FakeMailbox mailbox;
            mailbox.fillWithSamples(wednesday());
            Backend backend(&mailbox, {}, cache);
            backend.refresh();
            QTRY_COMPARE(backend.count(), 6);
        }
        // Only the owner can look in the folder: it holds work mail.
        QCOMPARE(QFile::permissions(dir.filePath("cache")) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        FakeMailbox empty;
        Backend backend(&empty, {}, cache);
        QCOMPARE(backend.count(), 6);
        QCOMPARE(backend.data(backend.index(0), Backend::SubjectRole).toString(),
                 QString("Q1 roadmap: comments by Thursday?"));
    }

    void openingAThreadStepsAside() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        QUrl opened;
        backend.setOpener([&](const QUrl &url) { opened = url; });
        QSignalSpy spy(&backend, &Backend::opened);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        backend.open(0);
        QCOMPARE(opened, QUrl("https://mail.google.com/mail/u/0/#all/" + backend.idAt(0)));
        QCOMPARE(spy.count(), 1);
    }

    void addressesParseWithQuotesAndCommas() {
        const auto list = gmail::parseAddresses(R"("Lee, Bo" <bo@y.example>, Ann Ng <ann@x.example>, cy@z.example, junk)");
        QCOMPARE(list.size(), 3);
        QCOMPARE(list[0].name, QString("Lee, Bo"));
        QCOMPARE(list[0].email, QString("bo@y.example"));
        QCOMPARE(list[1].name, QString("Ann Ng"));
        QCOMPARE(list[2].email, QString("cy@z.example"));
        QVERIFY(list[2].name.isEmpty());
    }

    void snippetsLoseTheirEscapes() {
        QCOMPARE(gmail::decodeEntities("It&#39;s &quot;fine&quot; &amp; done &#x1F600;"),
                 QString("It's \"fine\" & done ") + QString::fromUcs4(U"\U0001F600"));
    }

    void aThreadShowsItsNewestMessage() {
        const QJsonObject thread{{"id", "abc"},
                                 {"messages", QJsonArray{message("Ann <ann@x.example>", "me@w.example", "Plans", 1000),
                                                         message("\"Bo Lee\" <bo@y.example>", "me@w.example", "Re: Plans",
                                                                 1764500000000, "See you &amp; Ann there")}}};
        const MailThread t = gmail::threadFromJson(thread);
        QCOMPARE(t.id, QString("abc"));
        QCOMPARE(t.subject, QString("Plans"));
        QCOMPARE(t.sender, QString("Bo Lee"));
        QCOMPARE(t.address, QString("bo@y.example"));
        QCOMPARE(t.snippet, QString("See you & Ann there"));
        QCOMPARE(t.messages, 2);
        QCOMPARE(t.received, QDateTime::fromMSecsSinceEpoch(1764500000000));
    }

    void aThreadReadsAsPlainText() {
        auto data = [](const QByteArray &text) {
            return QJsonObject{{"data", QString::fromLatin1(text.toBase64(QByteArray::Base64UrlEncoding))}};
        };
        auto headers = [](const QString &from) {
            return QJsonArray{QJsonObject{{"name", "From"}, {"value", from}}};
        };
        // Plain text wins over HTML, and the quoted history goes.
        QJsonObject plainAndHtml{{"mimeType", "multipart/alternative"},
                                 {"parts", QJsonArray{QJsonObject{{"mimeType", "text/plain"},
                                                                  {"headers", QJsonArray{QJsonObject{{"name", "Content-Type"}, {"value", "text/plain; charset=\"UTF-8\""}}}},
                                                                  {"body", data("Sounds good. Café at 1?\r\n\r\nOn Tue, 1 Dec 2026 at 09:00, Ann <ann@x.example> wrote:\r\n> Lunch?\r\n> \r\n")}},
                                                      QJsonObject{{"mimeType", "text/html"}, {"body", data("<p>ignored</p>")}}}}};
        plainAndHtml["headers"] = headers("Bo <bo@x.example>");
        // HTML only: text, without images or Gmail's quote.
        QJsonObject htmlOnly{{"mimeType", "text/html"},
                             {"headers", headers("Ann <ann@x.example>")},
                             {"body", data("<html><head><style>p{color:red}</style></head><body><p>Hi &amp; welcome</p>"
                                           "<img src=\"https://track.example/p.gif\"><p>Second line</p>"
                                           "<div class=\"gmail_quote\">On Mon wrote: old stuff</div></body></html>")}};
        // An attachment named text/plain is not the message.
        QJsonObject withAttachment{{"mimeType", "multipart/mixed"},
                                   {"headers", headers("Cy <cy@x.example>")},
                                   {"parts", QJsonArray{QJsonObject{{"mimeType", "text/plain"}, {"filename", "notes.txt"}, {"body", data("attached")}},
                                                        QJsonObject{{"mimeType", "text/html"}, {"body", data("<b>Body</b>")}}}}};
        const QJsonObject thread{{"id", "t1"}, {"messages", QJsonArray{
            QJsonObject{{"internalDate", "1000"}, {"payload", htmlOnly}},
            QJsonObject{{"internalDate", "2000"}, {"payload", plainAndHtml}},
            QJsonObject{{"internalDate", "2500"}, {"labelIds", QJsonArray{"TRASH"}}, {"payload", plainAndHtml}},
            QJsonObject{{"internalDate", "3000"}, {"payload", withAttachment}}}}};

        const QList<MailMessage> messages = gmail::messagesFromJson(thread);
        QCOMPARE(messages.size(), 3);
        QCOMPARE(messages[0].sender, QString("Ann"));
        QCOMPARE(messages[0].body, QString("Hi & welcome\nSecond line"));
        QCOMPARE(messages[1].sender, QString("Bo"));
        QCOMPARE(messages[1].body, QString("Sounds good. Café at 1?"));
        QCOMPARE(messages[1].received, QDateTime::fromMSecsSinceEpoch(2000));
        QCOMPARE(messages[2].body, QString("Body"));
    }

    void quotedHistoryIsLeftOut() {
        QCOMPARE(gmail::withoutQuote("Yes.\n\nOn Tue, 1 Dec 2026, Ann\n<ann@x.example> wrote:\n> Ok?\n>\n> > Older"),
                 QString("Yes."));
        QCOMPARE(gmail::withoutQuote("Fine by me\n\n________________________________\nFrom: Ann\nSent: Tuesday"),
                 QString("Fine by me"));
        QCOMPARE(gmail::withoutQuote("See below\n-----Original Message-----\nFrom: Ann"), QString("See below"));
        // A message that is all quote keeps it, rather than reading as empty.
        QCOMPARE(gmail::withoutQuote("> just this"), QString("> just this"));
        // Quotes inside a message, with words after them, stay.
        QCOMPARE(gmail::withoutQuote("You said:\n> a\nI agree"), QString("You said:\n> a\nI agree"));
    }

    void aReplyGoesToEveryoneButMe() {
        const QJsonObject thread{{"id", "t9"},
                                 {"messages", QJsonArray{message("Ann <ann@x.example>", "Me <ME@w.example>, bo@y.example",
                                                                 "Budget", 1, {}, "cy@z.example, ann@x.example",
                                                                 "<m1@x.example>")}}};
        const auto context = gmail::replyContext(thread, "me@w.example");
        QCOMPARE(context.to.size(), 1);
        QCOMPARE(context.to[0].email, QString("ann@x.example"));
        QStringList cc;
        for (const auto &a : context.cc)
            cc << a.email;
        QCOMPARE(cc, (QStringList{"bo@y.example", "cy@z.example"}));
        QCOMPARE(context.references, QString("<m1@x.example>"));

        // When I wrote last, the reply goes to the same people again.
        const QJsonObject mine{{"id", "t9"},
                               {"messages", QJsonArray{message("me@w.example", "ann@x.example", "Budget", 1)}}};
        QCOMPARE(gmail::replyContext(mine, "me@w.example").to[0].email, QString("ann@x.example"));
    }

    void aReplyIsWellFormedMail() {
        gmail::ReplyContext context;
        context.subject = "Café plans";
        context.messageId = "<m2@x.example>";
        context.references = "<m1@x.example> <m2@x.example>";
        context.to = {{"Zoë", "zoe@x.example"}};
        context.cc = {{"Bo \"B\" Lee", "bo@y.example"}};
        const QByteArray raw = gmail::buildReply(context, "Thursday works.\nSee you then");
        QVERIFY(raw.contains("To: =?UTF-8?B?" + QString("Zoë").toUtf8().toBase64() + "?= <zoe@x.example>\r\n"));
        QVERIFY(raw.contains("Cc: \"Bo \\\"B\\\" Lee\" <bo@y.example>\r\n"));
        QVERIFY(raw.contains("Subject: =?UTF-8?B?" + QString("Re: Café plans").toUtf8().toBase64() + "?=\r\n"));
        QVERIFY(raw.contains("In-Reply-To: <m2@x.example>\r\n"));
        QVERIFY(raw.contains("References: <m1@x.example> <m2@x.example>\r\n"));
        QVERIFY(!raw.contains("From:"));
        const QByteArray body = raw.mid(raw.indexOf("\r\n\r\n") + 4);
        QCOMPARE(QByteArray::fromBase64(body), QByteArray("Thursday works.\r\nSee you then"));
        // An existing "Re:" isn't doubled.
        context.subject = "RE: Budget";
        QVERIFY(gmail::buildReply(context, "ok").contains("Subject: RE: Budget\r\n"));
    }

    void reminderLabelsCarryTheirTime() {
        QCOMPARE(gmail::remindLabel(wednesday(16, 30)), QString("Mail Deck/Remind/2026-12-02 1630"));
        QCOMPARE(gmail::remindLabel({}), QString("Mail Deck/Remind/Someday"));
    }

    void signingInKeepsTheRefreshTokenInTheStore() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("client.json"), R"({"installed": {"client_id": "id-1", "client_secret": "s3"}})"));
        FakeGoogle google;
        google.handler = [](const FakeGoogle::Request &r) -> QPair<int, QByteArray> {
            const QUrlQuery form(QString::fromUtf8(r.body));
            if (form.queryItemValue("grant_type") == "authorization_code" && form.queryItemValue("code") == "c0de"
                && !form.queryItemValue("code_verifier").isEmpty())
                return {200, R"({"access_token": "a1", "refresh_token": "r1/+x", "expires_in": 3600})"};
            if (form.queryItemValue("grant_type") == "refresh_token")
                return {200, R"({"access_token": "a2", "expires_in": 3600})"};
            return {400, R"({"error": "invalid_request"})"};
        };
        QNetworkAccessManager network;
        MemoryStore store;
        GoogleAuth auth(dir.filePath("client.json"), "scope-x", &store, &network, nullptr,
                        {google.url("/auth"), google.url("/token")});
        QVERIFY(auth.problem().isEmpty());
        auth.start();
        QCOMPARE(auth.state(), GoogleAuth::State::SignedOut);

        QUrl opened;
        auth.setOpener([&](const QUrl &url) { opened = url; });
        auth.signIn();
        QCOMPARE(auth.state(), GoogleAuth::State::SigningIn);
        const QUrlQuery asked(opened.query());
        QCOMPARE(asked.queryItemValue("client_id"), QString("id-1"));
        QCOMPARE(asked.queryItemValue("code_challenge_method"), QString("S256"));
        QCOMPARE(asked.queryItemValue("access_type"), QString("offline"));

        // The browser comes back to the deck with the wrong state, then the right one.
        const QUrl redirect(asked.queryItemValue("redirect_uri", QUrl::FullyDecoded));
        QUrl wrong = redirect;
        wrong.setQuery("state=nope&code=c0de");
        QNetworkReply *first = network.get(QNetworkRequest(wrong));
        QTRY_VERIFY(first->isFinished());
        QCOMPARE(auth.state(), GoogleAuth::State::SigningIn);
        QUrl right = redirect;
        right.setQuery("state=" + asked.queryItemValue("state") + "&code=c0de");
        QNetworkReply *second = network.get(QNetworkRequest(right));
        QTRY_VERIFY(second->isFinished());
        QVERIFY(second->readAll().contains("Mail Deck is connected"));
        QTRY_COMPARE(auth.state(), GoogleAuth::State::SignedIn);

        QString kept;
        store.load("id-1", [&](const QString &secret) { kept = secret; });
        QCOMPARE(kept, QString("r1/+x"));
        QString token;
        auth.withToken([&](const QString &t, const QString &) { token = t; });
        QCOMPARE(token, QString("a1"));

        // A refused token is refreshed with the stored refresh token, sent intact.
        auth.invalidate();
        auth.withToken([&](const QString &t, const QString &) { token = t; });
        QTRY_COMPARE(token, QString("a2"));
        const QUrlQuery refresh(QString::fromUtf8(google.requests.last().body));
        QCOMPARE(refresh.queryItemValue("refresh_token", QUrl::FullyDecoded), QString("r1/+x"));
    }

    void aMissingClientFileSaysWhere() {
        QNetworkAccessManager network;
        MemoryStore store;
        GoogleAuth auth("/nowhere/client.json", "s", &store, &network);
        QVERIFY(auth.problem().contains("/nowhere/client.json"));
    }

    // Most threads open by id. One that began with a message from this
    // account opens as a search for its newest message instead.
    void gmailWebLinksOpenEveryThread() {
        MailThread t;
        t.id = "1a090498ebfe2fcb";
        t.messageId = "<CAB+x.y@mail.gmail.com>";
        QCOMPARE(gmail::webUrl(t, "me@w.example").toString(QUrl::FullyEncoded),
                 QString("https://mail.google.com/mail/u/?authuser=me@w.example#all/1a090498ebfe2fcb"));
        t.sentFirst = true;
        QCOMPARE(gmail::webUrl(t, "me@w.example").toString(QUrl::FullyEncoded),
                 QString("https://mail.google.com/mail/u/?authuser=me@w.example"
                         "#search/rfc822msgid%3A%22CAB%2Bx.y%40mail.gmail.com%22"));
        // Without a usable Message-ID, the thread link is all there is.
        t.messageId = "";
        QVERIFY(gmail::webUrl(t, "me@w.example").toString().endsWith("#all/1a090498ebfe2fcb"));
        t.messageId = "<has space@x>";
        QVERIFY(gmail::webUrl(t, "me@w.example").toString().endsWith("#all/1a090498ebfe2fcb"));
        QCOMPARE(gmail::webUrl(t, "").toString(QUrl::FullyEncoded),
                 QString("https://mail.google.com/mail/u/#all/1a090498ebfe2fcb"));

        // threads.get marks a thread you started by its first message's labels.
        const auto thread = [](const QString &firstLabel) {
            return QJsonObject{{"id", "x"},
                               {"messages", QJsonArray{QJsonObject{{"labelIds", QJsonArray{firstLabel}}},
                                                       QJsonObject{{"labelIds", QJsonArray{"INBOX"}}}}}};
        };
        QVERIFY(gmail::threadFromJson(thread("SENT")).sentFirst);
        QVERIFY(!gmail::threadFromJson(thread("INBOX")).sentFirst);
    }

    // Gmail opens in the Chrome profile signed in to the account, matched
    // without regard to case, and nowhere in particular when none is.
    void browserFindsTheChromeProfileForAnAccount() {
        QTemporaryDir dir;
        const QString state = dir.filePath("Local State");
        QFile file(state);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"profile":{"info_cache":{
            "Default":{"user_name":"me@home.example"},
            "Profile 1":{"user_name":"Me@Work.example"}}}})");
        file.close();
        QCOMPARE(browser::chromeProfileFor("me@work.example", state), QString("Profile 1"));
        QCOMPARE(browser::chromeProfileFor("me@home.example", state), QString("Default"));
        QCOMPARE(browser::chromeProfileFor("other@x.example", state), QString());
        QCOMPARE(browser::chromeProfileFor("", state), QString());
        QCOMPARE(browser::chromeProfileFor("me@home.example", dir.filePath("missing")), QString());
    }

    void gmailSearchesThroughTheApi() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("client.json"), R"({"installed": {"client_id": "id-1", "client_secret": "s3"}})"));
        FakeGoogle google;
        google.handler = [&](const FakeGoogle::Request &r) -> QPair<int, QByteArray> {
            const QString path = QString::fromUtf8(r.path);
            if (path == "/token")
                return {200, R"({"access_token": "fresh", "expires_in": 3600})"};
            if (path.contains("/threads?") && path.contains("nothing"))
                return {200, "{}"};
            if (path.contains("/threads?"))
                // Gmail's own order: the older thread first, which the search keeps.
                return {200, json({{"threads", QJsonArray{QJsonObject{{"id", "old"}}, QJsonObject{{"id", "new"}}}}})};
            if (path.contains("/threads/old?") || path.contains("/threads/new?")) {
                const QString id = path.contains("/old?") ? "old" : "new";
                return {200, json({{"id", id},
                                   {"messages", QJsonArray{message("\"Harley, Q\" <q@x.example>", "me@w.example",
                                                                   "Budget " + id, id == "old" ? 1000 : 2000,
                                                                   "Tom &amp; Jerry&#39;s", {}, "<" + id + "@mail.x.example>")}}})};
            }
            return {404, R"({"error": {"message": "no such thing"}})"};
        };
        QNetworkAccessManager network;
        MemoryStore store;
        store.save("id-1", "r1", [](bool) {});
        GoogleAuth auth(dir.filePath("client.json"), "s", &store, &network, nullptr, {google.url("/auth"), google.url("/token")});
        GmailMailbox gmailbox(&auth, &network, nullptr, google.url("/gmail/v1/users/me/"));
        auth.start();

        QList<MailThread> found;
        QString problem = "unanswered";
        gmailbox.search("from:harley budget", 5, [&](const QList<MailThread> &threads, const QString &error) {
            found = threads;
            problem = error;
        });
        QTRY_VERIFY(problem != "unanswered");
        QVERIFY(problem.isEmpty());
        QVERIFY(!google.matching("GET", "/gmail/v1/users/me/threads?maxResults=5&q=from%3Aharley%20budget").isEmpty());
        QCOMPARE(found.size(), 2);
        QCOMPARE(found[0].id, QString("old"));
        QCOMPARE(found[1].subject, QString("Budget new"));

        const QJsonArray out = QJsonDocument::fromJson(gmail::searchJson(found)).object().value("threads").toArray();
        QCOMPARE(out.size(), 2);
        const QJsonObject first = out[0].toObject();
        QCOMPARE(first.value("id").toString(), QString("old"));
        QCOMPARE(first.value("sender").toString(), QString("Harley, Q"));
        QCOMPARE(first.value("address").toString(), QString("q@x.example"));
        QCOMPARE(first.value("snippet").toString(), QString("Tom & Jerry's"));
        QCOMPARE(first.value("received").toString(), QString("1970-01-01T00:00:01Z"));
        QCOMPARE(first.value("messageId").toString(), QString("<old@mail.x.example>"));
        QCOMPARE(first.value("sentFirst").toBool(), false);
        QVERIFY(google.matching("GET", "/gmail/v1/users/me/threads/old").last().path.contains("metadataHeaders=Message-ID"));

        // No matches is an empty answer, not an error.
        problem = "unanswered";
        gmailbox.search("nothing", 5, [&](const QList<MailThread> &threads, const QString &error) {
            found = threads;
            problem = error;
        });
        QTRY_VERIFY(problem != "unanswered");
        QVERIFY(problem.isEmpty());
        QVERIFY(found.isEmpty());
    }

    void gmailTriagesThroughTheApi() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("client.json"), R"({"installed": {"client_id": "id-1", "client_secret": "s3"}})"));
        FakeGoogle google;
        int labelSerial = 0;
        // One reminder due long ago, one far ahead, and Someday.
        QHash<QString, QString> labels{{"Mail Deck/Remind/2020-01-06 0900", "L_due"},
                                       {"Mail Deck/Remind/2099-01-05 0900", "L_later"},
                                       {"Mail Deck/Remind/Someday", "L_someday"}};
        bool returned = false;
        bool expireOnce = true;
        google.handler = [&](const FakeGoogle::Request &r) -> QPair<int, QByteArray> {
            const QString path = QString::fromUtf8(r.path);
            if (path == "/token")
                return {200, R"({"access_token": "fresh", "expires_in": 3600})"};
            if (path.endsWith("/profile")) {
                // The first call finds the access token expired.
                if (std::exchange(expireOnce, false))
                    return {401, R"({"error": {"message": "expired"}})"};
                return {200, R"({"emailAddress": "me@w.example"})"};
            }
            if (path.contains("/threads?"))
                return {200, json({{"threads", QJsonArray{QJsonObject{{"id", "t1"}}, QJsonObject{{"id", "t2"}},
                                                          QJsonObject{{"id", "t3"}}}}})};
            if (path.contains("/threads/t1?") || path.contains("/threads/t2?")) {
                const QString id = path.contains("t1") ? "t1" : "t2";
                QJsonObject one = message("Ann <ann@x.example>", "me@w.example", "Hello " + id,
                                          id == "t1" ? 2000 : 1000, "hi", {}, "<" + id + "@x>");
                one["labelIds"] = QJsonArray{"INBOX", "UNREAD"};
                return {200, json({{"id", id}, {"messages", QJsonArray{one}}})};
            }
            // Listed as unread, but its only unread message is in the bin.
            if (path.contains("/threads/t3?")) {
                QJsonObject read = message("Bo <bo@x.example>", "me@w.example", "Read", 3000, "hi", {}, "<t3a@x>");
                read["labelIds"] = QJsonArray{"INBOX"};
                QJsonObject binned = message("Bo <bo@x.example>", "me@w.example", "Read", 4000, "hi", {}, "<t3b@x>");
                binned["labelIds"] = QJsonArray{"TRASH", "UNREAD"};
                return {200, json({{"id", "t3"}, {"messages", QJsonArray{read, binned}}})};
            }
            if (path.endsWith("/labels") && r.method == "GET") {
                QJsonArray list;
                for (auto it = labels.cbegin(); it != labels.cend(); ++it)
                    list << QJsonObject{{"name", it.key()}, {"id", it.value()}};
                return {200, json({{"labels", list}})};
            }
            if (path.endsWith("/labels") && r.method == "POST") {
                const QString name = QJsonDocument::fromJson(r.body).object().value("name").toString();
                const QString id = QString("L%1").arg(++labelSerial);
                labels.insert(name, id);
                return {200, json({{"id", id}, {"name", name}})};
            }
            if (r.method == "DELETE" && path.contains("/labels/")) {
                labels.remove(labels.key(path.section('/', -1)));
                return {204, ""};
            }
            if (path.contains("/threads/gone/"))
                return {404, R"({"error": {"message": "Requested entity was not found."}})"};
            if (path.contains("/modify") || path.endsWith("/messages/send") || path.endsWith("/batchModify"))
                return {200, "{}"};
            // The due reminder's messages, until they've been moved.
            if (path.contains("/messages?") && path.contains("labelIds=L_due"))
                return {200, std::exchange(returned, true) ? QByteArray("{}")
                                                           : QByteArray(R"({"messages": [{"id": "m1"}, {"id": "m2"}]})")};
            return {404, R"({"error": {"message": "no such thing"}})"};
        };
        QNetworkAccessManager network;
        MemoryStore store;
        bool saved = false;
        store.save("id-1", "r1", [&](bool ok) { saved = ok; });
        QVERIFY(saved);
        GoogleAuth auth(dir.filePath("client.json"), "s", &store, &network, nullptr, {google.url("/auth"), google.url("/token")});
        GmailMailbox gmailbox(&auth, &network, nullptr, google.url("/gmail/v1/users/me/"));
        auth.start();
        QCOMPARE(gmailbox.account(), QString("ready"));

        QSignalSpy fetched(&gmailbox, &Mailbox::fetched);
        QSignalSpy finished(&gmailbox, &Mailbox::finished);
        gmailbox.fetch();
        QTRY_COMPARE(fetched.count(), 1);
        const auto threads = fetched.first().at(0).value<QList<MailThread>>();
        QCOMPARE(threads.size(), 2);
        QCOMPARE(threads[0].id, QString("t1"));
        QCOMPARE(threads[0].subject, QString("Hello t1"));
        // The due reminder went back to the inbox, unread, and its label went;
        // the others stayed where they are.
        const QJsonObject back = QJsonDocument::fromJson(
            google.matching("POST", "/gmail/v1/users/me/messages/batchModify").last().body).object();
        QCOMPARE(back.value("ids").toArray(), (QJsonArray{"m1", "m2"}));
        QCOMPARE(back.value("addLabelIds").toArray(), (QJsonArray{"INBOX", "UNREAD"}));
        QCOMPARE(back.value("removeLabelIds").toArray(), QJsonArray{"L_due"});
        QCOMPARE(google.matching("DELETE", "/gmail/v1/users/me/labels/").size(), 1);
        QVERIFY(!labels.contains("Mail Deck/Remind/2020-01-06 0900"));
        QVERIFY(labels.contains("Mail Deck/Remind/2099-01-05 0900"));
        QVERIFY(labels.contains("Mail Deck/Remind/Someday"));
        // Asked for unread mail in the inbox, with the token refreshed once refused.
        QVERIFY(!google.matching("GET", "/gmail/v1/users/me/threads?maxResults=50&labelIds=INBOX&labelIds=UNREAD").isEmpty());
        QCOMPARE(google.matching("GET", "/gmail/v1/users/me/threads/t1").last().authorization, QByteArray("Bearer fresh"));

        auto body = [&](const QByteArray &method, const QByteArray &path) {
            return QJsonDocument::fromJson(google.matching(method, path).last().body).object();
        };
        const int archived = gmailbox.archive("t1");
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.last().at(0).toInt(), archived);
        QVERIFY(finished.last().at(1).toString().isEmpty());
        QCOMPARE(body("POST", "/gmail/v1/users/me/threads/t1/modify").value("removeLabelIds").toArray(),
                 (QJsonArray{"INBOX", "UNREAD"}));

        // Mark as read takes off UNREAD and nothing else.
        gmailbox.markRead("t1");
        QTRY_COMPARE(finished.count(), 2);
        QVERIFY(finished.last().at(1).toString().isEmpty());
        QCOMPARE(body("POST", "/gmail/v1/users/me/threads/t1/modify").value("removeLabelIds").toArray(), QJsonArray{"UNREAD"});
        QVERIFY(body("POST", "/gmail/v1/users/me/threads/t1/modify").value("addLabelIds").toArray().isEmpty());

        // To do makes its label, under a parent, the first time.
        gmailbox.todo("t2");
        QTRY_COMPARE(finished.count(), 3);
        QCOMPARE(labels.value("Mail Deck"), QString("L1"));
        QCOMPARE(labels.value("Mail Deck/To do"), QString("L2"));
        QCOMPARE(body("POST", "/gmail/v1/users/me/threads/t2/modify").value("addLabelIds").toArray(), QJsonArray{"L2"});
        QCOMPARE(body("POST", "/gmail/v1/users/me/threads/t2/modify").value("removeLabelIds").toArray(), QJsonArray{"INBOX"});

        gmailbox.remind("t2", wednesday(13));
        QTRY_COMPARE(finished.count(), 4);
        QVERIFY(labels.contains("Mail Deck/Remind/2026-12-02 1300"));

        // Undo takes off the deck's labels.
        gmailbox.restore("t2");
        QTRY_COMPARE(finished.count(), 5);
        const QJsonObject restored = body("POST", "/gmail/v1/users/me/threads/t2/modify");
        QCOMPARE(restored.value("addLabelIds").toArray(), (QJsonArray{"INBOX", "UNREAD"}));
        QVERIFY(restored.value("removeLabelIds").toArray().contains("L2"));
        QVERIFY(restored.value("removeLabelIds").toArray().contains("L_later"));

        gmailbox.reply("t1", "Thanks!");
        QTRY_COMPARE(finished.count(), 6);
        QVERIFY(finished.last().at(1).toString().isEmpty());
        const QJsonObject sent = body("POST", "/gmail/v1/users/me/messages/send");
        QCOMPARE(sent.value("threadId").toString(), QString("t1"));
        const QByteArray raw = QByteArray::fromBase64(sent.value("raw").toString().toLatin1(), QByteArray::Base64UrlEncoding);
        QVERIFY(raw.contains("To: \"Ann\" <ann@x.example>\r\n"));
        QVERIFY(raw.contains("In-Reply-To: <t1@x>\r\n"));

        MailThread opened;
        opened.id = "t1";
        QCOMPARE(gmailbox.webUrl(opened).toString(QUrl::FullyEncoded),
                 QString("https://mail.google.com/mail/u/?authuser=me@w.example#all/t1"));

        // An error from Gmail comes back as the change's error.
        gmailbox.archive("gone");
        QTRY_COMPARE(finished.count(), 7);
        QCOMPARE(finished.last().at(1).toString(), QString("Requested entity was not found."));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowTriagesFromTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeMailbox mailbox;
        mailbox.fillWithSamples(QDateTime::currentDateTime());
        Backend backend(&mailbox, {}, {}, true);
        backend.setReplyDelay(60000);
        backend.setOpener([](const QUrl &) {});

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("stay", true);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        auto *status = item(window->contentItem(), "status");
        QTRY_COMPARE(status->property("text").toString(), QString("6 unread"));
        auto *list = item(window->contentItem(), "list");

        // Down, then A archives the second thread; Z brings it back.
        const QString second = backend.idAt(1);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(list->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(backend.count(), 5);
        QCOMPARE(backend.rowOf(second), -1);
        auto *toast = item(window->contentItem(), "toast");
        QTRY_VERIFY(toast->isVisible());
        QTest::keyClick(window, Qt::Key_Z);
        QCOMPARE(backend.rowOf(second), 1);

        // Space reads it in place of the list, Space again goes back.
        auto *reader = item(window->contentItem(), "reader");
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(reader->isVisible());
        QVERIFY(!list->isVisible());
        QTRY_COMPARE(backend.previewMessages().size(), 1);
        QVERIFY(backend.previewMessages().first().toMap().value("body").toString().contains("lunch menu"));
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!reader->isVisible());
        QVERIFY(list->isVisible());

        // R, even while reading, marks it read, leaving it in the inbox, and
        // puts the list back; Z again.
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(reader->isVisible());
        QTest::keyClick(window, Qt::Key_R);
        QVERIFY(!reader->isVisible());
        QCOMPARE(backend.rowOf(second), -1);
        QTRY_VERIFY(mailbox.isRead(second));
        QVERIFY(mailbox.inbox().contains(second));
        QTest::keyClick(window, Qt::Key_Z);
        QCOMPARE(backend.rowOf(second), 1);
        QTRY_VERIFY(!mailbox.isRead(second));

        // S shows when it can come back; 1 picks the soonest.
        auto *remind = item(window->contentItem(), "remindPanel");
        QTest::keyClick(window, Qt::Key_S);
        QVERIFY(remind->isVisible());
        QTest::keyClick(window, Qt::Key_1);
        QVERIFY(!remind->isVisible());
        QTRY_COMPARE(mailbox.label("Remind"), QStringList{second});

        // Enter starts a reply; typing doesn't trigger shortcuts; Enter sends.
        const QString next = backend.idAt(1);
        QTest::keyClick(window, Qt::Key_Return);
        auto *field = item(window->contentItem(), "replyField");
        QTRY_VERIFY(field->hasActiveFocus());
        for (const char c : QByteArray("Sure, Tuesday"))
            QTest::keyClick(window, c);
        QCOMPARE(backend.count(), 5);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.rowOf(next), -1);
        backend.flush();
        QTRY_COMPARE(mailbox.sent(), QStringList{next + ": Sure, Tuesday"});

        // Escape leaves a reply without sending it.
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(field->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!item(window->contentItem(), "replyBar")->isVisible());
        QVERIFY(!field->hasActiveFocus());

        auto *help = item(window->contentItem(), "help");
        QTest::keyClick(window, '?');
        QVERIFY(help->isVisible());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!help->isVisible());

        // Clearing the inbox says so.
        while (backend.count() > 0)
            QTest::keyClick(window, Qt::Key_A);
        QTRY_COMPARE(status->property("text").toString(), QString("0 unread"));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(MailDeckTests)
#include "maildeck_tests.moc"
