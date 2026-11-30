// maildeck: unread Gmail as an overlay on a key, triaged on the spot.

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QNetworkAccessManager>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cstdio>

#include "backend.h"
#include "fakemailbox.h"
#include "gmail.h"
#include "keyring.h"
#include "schedule.h"
#include "theme.h"
#include "translator.h"

namespace {

const QString gmailScope = "https://www.googleapis.com/auth/gmail.modify";

int usage(FILE *to, int code) {
    std::fputs("Usage: maildeck [open] [--stay]   open the deck (a second launch closes it)\n"
               "       maildeck search <query> [--max N]   print matching threads as JSON\n"
               "\n"
               "  --stay   keep the deck open when it loses focus\n"
               "  --demo   use made-up mail instead of Gmail\n",
               to);
    return code;
}

// `maildeck search <query> [--max N]`: Gmail's matches for a search, as JSON
// on stdout, for Osearchy to list. No window, and read-only; it uses the
// deck's own sign-in. Exits 0 with {"threads": [...]}, 1 with {"error": ...}
// when something failed, and 2 when Mail Deck isn't signed in yet.
int searchCommand(int argc, char *argv[]) {
    int max = 8;
    QStringList words;
    for (int i = 2; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "--json")
            continue;  // JSON is the only output; accepted for clarity
        if (arg == "--max" && i + 1 < argc) {
            max = std::clamp(QByteArray(argv[++i]).toInt(), 1, 25);
            continue;
        }
        words << QString::fromLocal8Bit(arg);
    }
    const QString query = words.join(' ').trimmed();
    if (query.isEmpty())
        return usage(stderr, 1);

    QCoreApplication app(argc, argv);
    app.setApplicationName("maildeck");
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/maildeck";
    QNetworkAccessManager network;
    Keyring keyring;
    GoogleAuth auth(config + "/client_secret.json", gmailScope, &keyring, &network);
    GmailMailbox gmailbox(&auth, &network);

    bool done = false, searching = false;
    auto finish = [&](int code, const QByteArray &json) {
        if (std::exchange(done, true))
            return;
        std::fwrite(json.constData(), 1, size_t(json.size()), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        app.exit(code);
    };
    auto error = [](const QString &message) {
        return QJsonDocument(QJsonObject{{"error", message}}).toJson(QJsonDocument::Compact);
    };
    auto go = [&] {
        if (auth.state() == GoogleAuth::State::SignedOut) {
            finish(2, error(!auth.problem().isEmpty()
                                ? auth.problem()
                                : QStringLiteral("Mail Deck isn't signed in to Gmail yet: open it and choose Connect Gmail")));
        } else if (auth.state() == GoogleAuth::State::SignedIn && !std::exchange(searching, true)) {
            gmailbox.search(query, max, [&](const QList<MailThread> &threads, const QString &problem) {
                if (!problem.isEmpty())
                    finish(1, error(problem));
                else
                    finish(0, gmail::searchJson(threads));
            });
        }
    };
    QObject::connect(&auth, &GoogleAuth::stateChanged, &app, go);
    QObject::connect(&auth, &GoogleAuth::failed, &app, [&](const QString &message) { finish(1, error(message)); });
    QTimer::singleShot(0, &app, [&] {
        auth.start();
        go();
    });
    QTimer::singleShot(20000, &app, [&] { finish(1, error(QStringLiteral("Gmail didn't answer within 20 seconds"))); });
    return app.exec();
}

} // namespace

int main(int argc, char *argv[]) {
    if (argc > 1 && QByteArray(argv[1]) == "search")
        return searchCommand(argc, argv);

    bool stay = false, demo = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "--stay")
            stay = true;
        else if (arg == "--demo")
            demo = true;
        else if (arg == "open")
            continue;
        else if (arg == "--help" || arg == "-h")
            return usage(stdout, 0);
        else
            return usage(stderr, 1);
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("maildeck");
    app.setApplicationVersion("0.1.0");

    // The deck is an overlay on a key: pressing the key again while it is
    // open closes it, rather than stacking a second one on top.
    const QString socketPath = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/maildeck.sock";
    const bool look = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");
    QLocalServer server;
    if (!look) {
        QLocalSocket running;
        running.connectToServer(socketPath);
        if (running.waitForConnected(200)) {
            running.write("close");
            running.waitForBytesWritten(200);
            return 0;
        }
        QLocalServer::removeServer(socketPath);
        server.listen(socketPath);
    }

    // Matches the window to maildeck.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("maildeck");
    app.setWindowIcon(QIcon::fromTheme("maildeck", QIcon(":/maildeck.svg")));

    QQuickStyle::setStyle("Material");
    // As see-through as the theme's terminals, which needs a surface with an
    // alpha channel from the start.
    QQuickWindow::setDefaultAlphaBuffer(true);

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/maildeck";
    const Schedule schedule = Schedule::load(config + "/config.json");

    // Gmail, unless asked for the made-up mail (which the screenshot harness
    // always uses, so a look never shows real mail).
    demo = demo || look;
    QNetworkAccessManager network;
    Keyring keyring;
    GoogleAuth auth(config + "/client_secret.json", gmailScope, &keyring, &network);
    GmailMailbox gmailbox(&auth, &network);
    FakeMailbox fake(look ? 0 : 400);
    fake.fillWithSamples(QDateTime::currentDateTime());
    // The look harness can show the sign-in screens too.
    if (look && qEnvironmentVariableIsSet("MAILDECK_LOOK_ACCOUNT"))
        fake.setAccount(qEnvironmentVariable("MAILDECK_LOOK_ACCOUNT"));
    Mailbox *mailbox = demo ? static_cast<Mailbox *>(&fake) : &gmailbox;
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/maildeck/inbox.json";
    Backend backend(mailbox, schedule, demo ? QString() : cache, demo);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    // The look harness's window is never focused, so it mustn't close on that.
    engine.rootContext()->setContextProperty("stay", stay || look);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());

    // A second press closes the deck. Closing hides the window, and the app
    // stays running, windowless, only until every change has reached Gmail;
    // a press meanwhile opens a fresh deck rather than reaching this one.
    QObject::connect(&server, &QLocalServer::newConnection, window, &QWindow::close);
    QObject::connect(window, &QWindow::visibleChanged, &server, [&server, window] {
        if (!window->isVisible())
            server.close();
    });
    if (demo)
        backend.refresh();
    else
        auth.start();

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (look) {
        const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [window, shot] {
            if (window)
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
