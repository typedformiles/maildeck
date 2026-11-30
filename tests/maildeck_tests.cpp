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
#include <QSignalSpy>
#include <QtTest>

#include "backend.h"
#include "fakemailbox.h"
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

} // namespace

class MailDeckTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    // Wednesday 2 December 2026, 10:00 local time.
    static QDateTime wednesday(int hour = 10, int minute = 0) {
        return QDateTime(QDate(2026, 12, 2), QTime(hour, minute));
    }

    void scheduleFindsTheNextBatch() {
        const Schedule schedule;
        QCOMPARE(schedule.next(wednesday(10)), wednesday(13));
        // Strictly after: a batch at this very minute is the one that just landed.
        QCOMPARE(schedule.next(wednesday(13)), wednesday(16, 30));
        // After Friday's last batch comes Monday's first.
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
        QCOMPARE(keys(midweek), (QStringList{"next", "evening", "tomorrow", "nextweek", "someday"}));
        QCOMPARE(midweek[0].when, wednesday(13));
        QCOMPARE(midweek[1].when, wednesday(16, 30));
        QCOMPARE(midweek[2].when, QDateTime(QDate(2026, 12, 3), QTime(9, 0)));
        QCOMPARE(midweek[3].when, QDateTime(QDate(2026, 12, 7), QTime(9, 0)));
        QVERIFY(!midweek[4].when.isValid());

        // Before the last batch, "next" is the evening one, so it isn't offered twice.
        QCOMPARE(keys(schedule.remindOptions(wednesday(16))), (QStringList{"next", "tomorrow", "nextweek", "someday"}));
        // Friday night: Monday morning is next, tomorrow and next week at once.
        QCOMPARE(keys(schedule.remindOptions(QDateTime(QDate(2026, 12, 4), QTime(20, 0)))),
                 (QStringList{"next", "someday"}));
    }

    void scheduleReadsTheConfig() {
        QTemporaryDir dir;
        QVERIFY(write(dir.filePath("config.json"), R"({"batches": ["14:00", "08:15", "nonsense"], "days": [1, 3]})"));
        const Schedule schedule = Schedule::load(dir.filePath("config.json"));
        QCOMPARE(schedule.times(), (QList<QTime>{QTime(8, 15), QTime(14, 0)}));
        QCOMPARE(schedule.days(), (QList<int>{1, 3}));
        QCOMPARE(Schedule::load(dir.filePath("missing.json")).times().size(), 3);
    }

    void doneArchivesAndUndoBringsItBack() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.count(), 6);
        const QString first = backend.idAt(0);

        backend.done(0);
        // Gone from the deck at once, from the inbox once the mailbox answers.
        QCOMPARE(backend.count(), 5);
        QCOMPARE(backend.lastAction(), QString("done"));
        QTRY_VERIFY(!mailbox.inbox().contains(first));

        backend.undo();
        QCOMPARE(backend.count(), 6);
        QCOMPARE(backend.idAt(0), first);
        QVERIFY(!backend.canUndo());
        QTRY_VERIFY(mailbox.inbox().contains(first));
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
        backend.done(0);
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
        backend.done(0);
        emit mailbox.fetched(stale, 0);
        QCOMPARE(backend.rowOf(first), -1);
    }

    void releasingHeldMailShowsIt() {
        FakeMailbox mailbox;
        mailbox.fillWithSamples(wednesday());
        Backend backend(&mailbox);
        backend.refresh();
        QTRY_COMPARE(backend.heldCount(), 4);
        backend.releaseHeld();
        QTRY_COMPARE(backend.count(), 10);
        QCOMPARE(backend.heldCount(), 0);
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
        QCOMPARE(backend.heldCount(), 4);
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
        QTRY_VERIFY(status->property("text").toString().startsWith("6 unread  ·  4 waiting  ·  next batch "));
        auto *list = item(window->contentItem(), "list");

        // Down, then E archives the second thread; Z brings it back.
        const QString second = backend.idAt(1);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(list->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_E);
        QCOMPARE(backend.count(), 5);
        QCOMPARE(backend.rowOf(second), -1);
        auto *toast = item(window->contentItem(), "toast");
        QTRY_VERIFY(toast->isVisible());
        QTest::keyClick(window, Qt::Key_Z);
        QCOMPARE(backend.rowOf(second), 1);

        // S shows when it can come back; 1 picks the next batch.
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

        // Clearing the inbox says when more is coming, and offers what's held.
        while (backend.count() > 0)
            QTest::keyClick(window, Qt::Key_E);
        auto *release = item(window->contentItem(), "releaseButton");
        QTRY_VERIFY(release->isVisible());
        QTest::keyClick(window, Qt::Key_B);
        QTRY_COMPARE(backend.count(), 4);

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(MailDeckTests)
#include "maildeck_tests.moc"
