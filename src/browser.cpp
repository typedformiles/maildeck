#include "browser.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QUrlQuery>

namespace browser {

QString chromeProfileFor(const QString &email, const QString &localStatePath) {
    if (email.isEmpty())
        return {};
    QFile file(localStatePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject profiles =
        QJsonDocument::fromJson(file.readAll()).object().value("profile").toObject().value("info_cache").toObject();
    for (auto it = profiles.begin(); it != profiles.end(); ++it) {
        if (it.value().toObject().value("user_name").toString().compare(email, Qt::CaseInsensitive) == 0)
            return it.key();
    }
    return {};
}

void open(const QUrl &url) {
    // Each launch is started detached and at once. QDesktopServices on Wayland
    // first asks the compositor for an activation token and only launches once
    // it arrives, by which time the deck has closed and the app has quit.
    const QString email = QUrlQuery(url).queryItemValue("authuser");
    const QString profile = chromeProfileFor(email, QDir::homePath() + "/.config/google-chrome/Local State");
    if (!profile.isEmpty() &&
        QProcess::startDetached("omarchy-launch-browser", {"--profile-directory=" + profile, url.toString(QUrl::FullyEncoded)}))
        return;
    if (!QProcess::startDetached("xdg-open", {url.toString(QUrl::FullyEncoded)}))
        QDesktopServices::openUrl(url);
}

} // namespace browser
