#pragma once

#include <QString>
#include <QUrl>

// Opening a thread in Gmail, in the Chrome profile signed in to that account.
// Gmail's authuser only picks between accounts inside one profile, so a link
// opened in another profile lands on a sign-in page instead of the mail.
namespace browser {

// The Chrome profile folder ("Profile 1") whose signed-in account is `email`,
// read from Chrome's Local State, or empty when none is.
QString chromeProfileFor(const QString &email, const QString &localStatePath);

// Opens `url` with the desktop's browser, in the profile matching its
// authuser when Chrome has one, and returns immediately.
void open(const QUrl &url);

} // namespace browser
