#include "keyring.h"

#include <QProcess>

namespace {

QStringList attributes(const QString &account) {
    return {"service", "maildeck", "account", account};
}

} // namespace

void Keyring::load(const QString &account, std::function<void(const QString &)> done) {
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        const QString secret = code == 0 && status == QProcess::NormalExit
                                   ? QString::fromUtf8(process->readAllStandardOutput()).trimmed()
                                   : QString();
        process->deleteLater();
        done(secret);
    });
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done({});
        }
    });
    process->start("secret-tool", QStringList{"lookup"} + attributes(account));
}

void Keyring::save(const QString &account, const QString &secret, std::function<void(bool)> done) {
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        done(code == 0 && status == QProcess::NormalExit);
    });
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done(false);
        }
    });
    // The secret goes on stdin, never the command line, where other users could see it.
    process->start("secret-tool", QStringList{"store", "--label=Mail Deck (Gmail)"} + attributes(account));
    process->write(secret.toUtf8());
    process->closeWriteChannel();
}

void Keyring::clear(const QString &account) {
    QProcess::startDetached("secret-tool", QStringList{"clear"} + attributes(account));
}
