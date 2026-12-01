#include "gmail.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTextDocument>
#include <QUrlQuery>
#include <memory>

namespace gmail {

namespace {

QString header(const QJsonObject &message, const QString &name) {
    for (const QJsonValue &value : message.value("payload").toObject().value("headers").toArray()) {
        const QJsonObject h = value.toObject();
        if (h.value("name").toString().compare(name, Qt::CaseInsensitive) == 0)
            return h.value("value").toString();
    }
    return {};
}

bool isAscii(const QString &text) {
    for (const QChar c : text)
        if (c.unicode() > 126 || (c.unicode() < 32 && c != '\t'))
            return false;
    return true;
}

// A header word in UTF-8, as RFC 2047 has it, when plain ASCII won't do.
QByteArray encodeWord(const QString &text) {
    if (isAscii(text))
        return text.toUtf8();
    return "=?UTF-8?B?" + text.toUtf8().toBase64() + "?=";
}

QByteArray encodeAddresses(const QList<Address> &addresses) {
    QByteArrayList parts;
    for (const Address &a : addresses) {
        if (a.name.isEmpty()) {
            parts << a.email.toUtf8();
        } else if (isAscii(a.name)) {
            QString name = a.name;
            name.replace('\\', "\\\\").replace('"', "\\\"");
            parts << "\"" + name.toUtf8() + "\" <" + a.email.toUtf8() + ">";
        } else {
            parts << encodeWord(a.name) + " <" + a.email.toUtf8() + ">";
        }
    }
    return parts.join(", ");
}

QString partHeader(const QJsonObject &part, const QString &name) {
    for (const QJsonValue &value : part.value("headers").toArray()) {
        const QJsonObject h = value.toObject();
        if (h.value("name").toString().compare(name, Qt::CaseInsensitive) == 0)
            return h.value("value").toString();
    }
    return {};
}

// The first part of this MIME type that isn't an attachment, depth first.
QJsonObject findPart(const QJsonObject &part, const QString &mimeType) {
    if (part.value("mimeType").toString().compare(mimeType, Qt::CaseInsensitive) == 0 &&
        part.value("filename").toString().isEmpty() && part.value("body").toObject().contains("data"))
        return part;
    for (const QJsonValue &child : part.value("parts").toArray())
        if (const QJsonObject found = findPart(child.toObject(), mimeType); !found.isEmpty())
            return found;
    return {};
}

// A part's text, in the charset its Content-Type names (UTF-8 otherwise).
QString partText(const QJsonObject &part) {
    const QByteArray data = QByteArray::fromBase64(part.value("body").toObject().value("data").toString().toLatin1(),
                                                   QByteArray::Base64UrlEncoding);
    static const QRegularExpression charsetParam(R"(charset\s*=\s*"?([^";\s]+))",
                                                 QRegularExpression::CaseInsensitiveOption);
    const QString charset = charsetParam.match(partHeader(part, "Content-Type")).captured(1);
    QStringDecoder decoder(charset.isEmpty() ? QStringLiteral("UTF-8") : charset);
    if (!decoder.isValid())
        decoder = QStringDecoder(QStringDecoder::Utf8);
    return decoder.decode(data);
}

// Blank lines at most two in a row, no trailing spaces, nothing at either end.
QString tidy(QString text) {
    text.replace("\r\n", "\n").replace('\r', '\n');
    static const QRegularExpression trailing("[ \t]+\n");
    static const QRegularExpression blanks("\n{3,}");
    text.replace(trailing, "\n").replace(blanks, "\n\n");
    return text.trimmed();
}

bool sameEmail(const QString &a, const QString &b) {
    return a.trimmed().compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

} // namespace

QList<Address> parseAddresses(const QString &header) {
    // Split on commas outside quotes and angle brackets.
    QStringList pieces;
    QString piece;
    bool quoted = false;
    int angle = 0;
    for (int i = 0; i < header.size(); ++i) {
        const QChar c = header[i];
        if (c == '\\' && quoted && i + 1 < header.size()) {
            piece += c;
            piece += header[++i];
            continue;
        }
        if (c == '"')
            quoted = !quoted;
        else if (c == '<' && !quoted)
            ++angle;
        else if (c == '>' && !quoted && angle > 0)
            --angle;
        if (c == ',' && !quoted && angle == 0) {
            pieces << piece;
            piece.clear();
        } else {
            piece += c;
        }
    }
    pieces << piece;

    QList<Address> addresses;
    static const QRegularExpression bracketed("^(.*)<([^<>]+)>\\s*$");
    for (const QString &raw : std::as_const(pieces)) {
        const QString text = raw.trimmed();
        if (text.isEmpty())
            continue;
        Address address;
        if (const auto match = bracketed.match(text); match.hasMatch()) {
            address.email = match.captured(2).trimmed();
            QString name = match.captured(1).trimmed();
            if (name.size() >= 2 && name.startsWith('"') && name.endsWith('"'))
                name = name.mid(1, name.size() - 2).replace("\\\"", "\"").replace("\\\\", "\\");
            address.name = name;
        } else {
            address.email = text;
        }
        if (address.email.contains('@'))
            addresses << address;
    }
    return addresses;
}

QString formatAddress(const Address &address) {
    return address.name.isEmpty() ? address.email : address.name + " <" + address.email + ">";
}

QString decodeEntities(QString text) {
    static const QRegularExpression numeric("&#(x?)([0-9a-fA-F]+);");
    QString out;
    qsizetype last = 0;
    for (auto it = numeric.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        out += text.mid(last, match.capturedStart() - last);
        bool ok = false;
        const uint code = match.captured(2).toUInt(&ok, match.captured(1).isEmpty() ? 10 : 16);
        out += ok ? QString::fromUcs4(reinterpret_cast<const char32_t *>(&code), 1) : match.captured();
        last = match.capturedEnd();
    }
    out += text.mid(last);
    out.replace("&quot;", "\"").replace("&lt;", "<").replace("&gt;", ">").replace("&nbsp;", " ").replace("&amp;", "&");
    return out;
}

bool hasUnread(const QJsonObject &thread) {
    for (const QJsonValue &message : thread.value("messages").toArray()) {
        const QJsonArray labels = message.toObject().value("labelIds").toArray();
        if (labels.contains(QJsonValue("UNREAD")) && !labels.contains(QJsonValue("TRASH")) &&
            !labels.contains(QJsonValue("SPAM")))
            return true;
    }
    return false;
}

MailThread threadFromJson(const QJsonObject &thread) {
    const QJsonArray messages = thread.value("messages").toArray();
    MailThread t;
    t.id = thread.value("id").toString();
    t.messages = std::max<int>(1, int(messages.size()));
    if (messages.isEmpty())
        return t;
    const QJsonObject first = messages.first().toObject(), newest = messages.last().toObject();
    t.subject = header(first, "Subject").trimmed();
    const QList<Address> from = parseAddresses(header(newest, "From"));
    if (!from.isEmpty()) {
        t.sender = from.first().name;
        t.address = from.first().email;
    }
    t.snippet = decodeEntities(newest.value("snippet").toString());
    t.messageId = header(newest, "Message-ID").trimmed();
    t.sentFirst = first.value("labelIds").toArray().contains(QJsonValue("SENT"));
    t.received = QDateTime::fromMSecsSinceEpoch(newest.value("internalDate").toString().toLongLong());
    return t;
}

QString htmlToText(const QString &html) {
    // Images and stylesheets stay out: nothing is fetched to show a message.
    static const QRegularExpression fetched(R"(<(img|link|image|video|audio|source|iframe|object)\b[^>]*>)",
                                            QRegularExpression::CaseInsensitiveOption);
    QString clean = html;
    clean.remove(fetched);
    QTextDocument document;
    document.setHtml(clean);
    QString text = document.toPlainText();
    text.remove(QChar::ObjectReplacementCharacter).replace(QChar::Nbsp, ' ');
    return tidy(text);
}

QString withoutQuote(const QString &text) {
    QStringList lines = tidy(text).split('\n');
    // Outlook puts the earlier message under a rule or "Original Message".
    static const QRegularExpression outlook(R"(^\s*(-{3,}\s*Original Message\s*-{3,}|_{10,})\s*$)",
                                            QRegularExpression::CaseInsensitiveOption);
    for (int i = 1; i < lines.size(); ++i) {
        if (outlook.match(lines[i]).hasMatch()) {
            lines = lines.mid(0, i);
            break;
        }
    }
    // Most others quote it with ">" at the end, under "On … wrote:".
    auto blankOrQuoted = [](const QString &line) {
        const QString t = line.trimmed();
        return t.isEmpty() || t.startsWith('>');
    };
    int end = int(lines.size());
    while (end > 0 && blankOrQuoted(lines[end - 1]))
        --end;
    if (end < lines.size() && end > 0) {
        if (lines[end - 1].trimmed().endsWith("wrote:")) {
            --end;
            // Mail apps wrap a long attribution: "On Tue, … Ann" / "<ann@x> wrote:".
            if (end > 0 && !lines[end].trimmed().startsWith("On ") && lines[end - 1].trimmed().startsWith("On "))
                --end;
        }
        lines = lines.mid(0, end);
    }
    const QString own = tidy(lines.join('\n'));
    return own.isEmpty() ? tidy(text) : own;
}

QList<MailMessage> messagesFromJson(const QJsonObject &thread) {
    QList<MailMessage> messages;
    for (const QJsonValue &value : thread.value("messages").toArray()) {
        const QJsonObject message = value.toObject();
        const QJsonArray labels = message.value("labelIds").toArray();
        if (labels.contains(QJsonValue("TRASH")) || labels.contains(QJsonValue("SPAM")) ||
            labels.contains(QJsonValue("DRAFT")))
            continue;
        MailMessage m;
        const QList<Address> from = parseAddresses(header(message, "From"));
        if (!from.isEmpty()) {
            m.sender = from.first().name.isEmpty() ? from.first().email : from.first().name;
            m.address = from.first().email;
        }
        m.received = QDateTime::fromMSecsSinceEpoch(message.value("internalDate").toString().toLongLong());
        const QJsonObject payload = message.value("payload").toObject();
        if (const QJsonObject plain = findPart(payload, "text/plain"); !plain.isEmpty()) {
            m.body = withoutQuote(partText(plain));
        } else if (const QJsonObject html = findPart(payload, "text/html"); !html.isEmpty()) {
            // Gmail, Outlook and Apple Mail mark where the quoted history starts.
            QString source = partText(html);
            static const QRegularExpression quoteStart(
                R"re(<(div|blockquote)\b[^>]*(class="[^"]*gmail_quote|id="(divRplyFwdMsg|appendonsend)"|type="cite"))re",
                QRegularExpression::CaseInsensitiveOption);
            const auto quote = quoteStart.match(source);
            const QString own = quote.hasMatch() ? htmlToText(source.left(quote.capturedStart())) : QString();
            m.body = own.isEmpty() ? htmlToText(source) : own;
        }
        if (m.body.isEmpty())
            m.body = decodeEntities(message.value("snippet").toString());
        messages << m;
    }
    return messages;
}

ReplyContext replyContext(const QJsonObject &thread, const QString &me) {
    ReplyContext context;
    context.threadId = thread.value("id").toString();
    const QJsonArray messages = thread.value("messages").toArray();
    if (messages.isEmpty())
        return context;
    const QJsonObject newest = messages.last().toObject();
    context.subject = header(newest, "Subject").trimmed();
    context.messageId = header(newest, "Message-ID").trimmed();
    context.references = (header(newest, "References").trimmed() + " " + context.messageId).trimmed();

    const QList<Address> from = parseAddresses(header(newest, "From"));
    const QList<Address> to = parseAddresses(header(newest, "To"));
    const QList<Address> cc = parseAddresses(header(newest, "Cc"));
    const bool mine = !from.isEmpty() && sameEmail(from.first().email, me);
    if (mine) {
        context.to = to;
        context.cc = cc;
        return context;
    }
    const QList<Address> replyTo = parseAddresses(header(newest, "Reply-To"));
    context.to = replyTo.isEmpty() ? from : replyTo;
    auto listed = [&](const QString &email) {
        if (sameEmail(email, me))
            return true;
        for (const Address &a : std::as_const(context.to))
            if (sameEmail(a.email, email))
                return true;
        for (const Address &a : std::as_const(context.cc))
            if (sameEmail(a.email, email))
                return true;
        return false;
    };
    for (const Address &a : to + cc)
        if (!listed(a.email))
            context.cc << a;
    return context;
}

QByteArray buildReply(const ReplyContext &context, const QString &text) {
    QString subject = context.subject;
    static const QRegularExpression already("^\\s*re\\s*:", QRegularExpression::CaseInsensitiveOption);
    if (!already.match(subject).hasMatch())
        subject = "Re: " + subject;

    QString body = text;
    body.replace("\r\n", "\n").replace('\n', "\r\n");
    const QByteArray encoded = body.toUtf8().toBase64();
    QByteArrayList lines;
    for (qsizetype i = 0; i < encoded.size(); i += 76)
        lines << encoded.mid(i, 76);

    QByteArray message;
    message += "To: " + encodeAddresses(context.to) + "\r\n";
    if (!context.cc.isEmpty())
        message += "Cc: " + encodeAddresses(context.cc) + "\r\n";
    message += "Subject: " + encodeWord(subject) + "\r\n";
    if (!context.messageId.isEmpty()) {
        message += "In-Reply-To: " + context.messageId.toUtf8() + "\r\n";
        message += "References: " + context.references.toUtf8() + "\r\n";
    }
    message += "MIME-Version: 1.0\r\n";
    message += "Content-Type: text/plain; charset=\"UTF-8\"\r\n";
    message += "Content-Transfer-Encoding: base64\r\n\r\n";
    message += lines.join("\r\n") + "\r\n";
    return message;
}

QByteArray searchJson(const QList<MailThread> &threads) {
    QJsonArray list;
    for (const MailThread &t : threads) {
        list << QJsonObject{{"id", t.id},
                            {"sender", t.sender},
                            {"address", t.address},
                            {"subject", t.subject},
                            {"snippet", t.snippet},
                            {"received", t.received.toUTC().toString(Qt::ISODate)},
                            {"messages", t.messages},
                            {"messageId", t.messageId},
                            {"sentFirst", t.sentFirst}};
    }
    return QJsonDocument(QJsonObject{{"threads", list}}).toJson(QJsonDocument::Compact);
}

QString remindLabel(const QDateTime &when) {
    return when.isValid() ? "Mail Deck/Remind/" + when.toString("yyyy-MM-dd HHmm") : "Mail Deck/Remind/Someday";
}

QDateTime remindTime(const QString &label) {
    const QString prefix = "Mail Deck/Remind/";
    if (!label.startsWith(prefix))
        return {};
    return QDateTime::fromString(label.mid(prefix.size()), "yyyy-MM-dd HHmm");
}

} // namespace gmail

GmailMailbox::GmailMailbox(GoogleAuth *auth, QNetworkAccessManager *network, QObject *parent, const QUrl &api)
    : Mailbox(parent), m_auth(auth), m_network(network), m_api(api) {
    connect(m_auth, &GoogleAuth::stateChanged, this, &Mailbox::accountChanged);
    connect(m_auth, &GoogleAuth::failed, this, &Mailbox::accountFailed);
}

QString GmailMailbox::account() const {
    switch (m_auth->state()) {
    case GoogleAuth::State::Loading: return "loading";
    case GoogleAuth::State::SignedOut: return "signedOut";
    case GoogleAuth::State::SigningIn: return "signingIn";
    case GoogleAuth::State::SignedIn: return "ready";
    }
    return "loading";
}

void GmailMailbox::call(const QByteArray &method, const QString &path, const QJsonObject &body, Reply done,
                        bool retried) {
    m_auth->withToken([=, this](const QString &token, const QString &error) {
        if (!error.isEmpty()) {
            done({}, error);
            return;
        }
        QNetworkRequest request(m_api.resolved(QUrl(path)));
        request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        const QByteArray data = body.isEmpty() ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact);
        QNetworkReply *reply = m_network->sendCustomRequest(request, method, data);
        connect(reply, &QNetworkReply::finished, this, [=, this] {
            reply->deleteLater();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
            if (status == 401 && !retried) {
                m_auth->invalidate();
                call(method, path, body, done, true);
                return;
            }
            if (reply->error() != QNetworkReply::NoError) {
                const QString message = json.value("error").toObject().value("message").toString();
                done(json, message.isEmpty() ? reply->errorString() : message);
                return;
            }
            done(json, {});
        });
    });
}

void GmailMailbox::withProfile(std::function<void(const QString &)> done) {
    if (!m_email.isEmpty()) {
        done({});
        return;
    }
    call("GET", "profile", {}, [this, done](const QJsonObject &json, const QString &error) {
        m_email = json.value("emailAddress").toString();
        done(error);
    });
}

void GmailMailbox::withLabels(std::function<void(const QString &)> done) {
    if (m_labelsLoaded) {
        done({});
        return;
    }
    call("GET", "labels", {}, [this, done](const QJsonObject &json, const QString &error) {
        if (error.isEmpty()) {
            m_labels.clear();
            for (const QJsonValue &value : json.value("labels").toArray())
                m_labels.insert(value.toObject().value("name").toString(), value.toObject().value("id").toString());
            m_labelsLoaded = true;
        }
        done(error);
    });
}

void GmailMailbox::ensureLabel(const QString &name, std::function<void(const QString &, const QString &)> done) {
    withLabels([=, this](const QString &error) {
        if (!error.isEmpty()) {
            done({}, error);
            return;
        }
        if (m_labels.contains(name)) {
            done(m_labels.value(name), {});
            return;
        }
        // Gmail shows "A/B" under "A" only when "A" exists, so the parents come first.
        const qsizetype slash = name.lastIndexOf('/');
        auto create = [=, this] {
            const QJsonObject label{{"name", name}, {"labelListVisibility", "labelShow"}, {"messageListVisibility", "show"}};
            call("POST", "labels", label, [=, this](const QJsonObject &json, const QString &error) {
                if (error.isEmpty()) {
                    m_labels.insert(name, json.value("id").toString());
                    done(json.value("id").toString(), {});
                    return;
                }
                // Made meanwhile, by another change or in Gmail: look again.
                m_labelsLoaded = false;
                withLabels([=, this](const QString &again) {
                    if (again.isEmpty() && m_labels.contains(name))
                        done(m_labels.value(name), {});
                    else
                        done({}, error);
                });
            });
        };
        if (slash < 0) {
            create();
            return;
        }
        ensureLabel(name.left(slash), [=](const QString &, const QString &parentError) {
            if (!parentError.isEmpty())
                done({}, parentError);
            else
                create();
        });
    });
}

void GmailMailbox::fetch() {
    withProfile([this](const QString &error) {
        if (!error.isEmpty()) {
            emit fetchFailed(error);
            return;
        }
        // A fresh look at the labels, so every reminder label is seen.
        m_labelsLoaded = false;
        withLabels([this](const QString &error) {
            if (!error.isEmpty()) {
                emit fetchFailed(error);
                return;
            }
            QStringList due;
            const QDateTime now = QDateTime::currentDateTime();
            for (auto it = m_labels.cbegin(); it != m_labels.cend(); ++it) {
                const QDateTime when = gmail::remindTime(it.key());
                if (when.isValid() && when <= now)
                    due << it.key();
            }
            returnReminders(due, [this](const QString &error) {
                if (!error.isEmpty())
                    emit fetchFailed(error);
                else
                    listInbox();
            });
        });
    });
}

// Reminders that have come due go back to the inbox, unread, one label at a
// time; each label is then deleted, as nothing else is filed under it.
void GmailMailbox::returnReminders(QStringList due, std::function<void(const QString &)> done) {
    if (due.isEmpty()) {
        done({});
        return;
    }
    const QString name = due.takeFirst();
    const QString id = m_labels.value(name);
    returnPage(id, [=, this](const QString &error) {
        if (!error.isEmpty()) {
            done(error);
            return;
        }
        call("DELETE", "labels/" + id, {}, [=, this](const QJsonObject &, const QString &error) {
            if (!error.isEmpty()) {
                done(error);
                return;
            }
            m_labels.remove(name);
            returnReminders(due, done);
        });
    });
}

// A label's messages back to the inbox, unread, a page at a time.
void GmailMailbox::returnPage(const QString &label, std::function<void(const QString &)> done) {
    call("GET", "messages?maxResults=500&labelIds=" + label, {}, [=, this](const QJsonObject &json, const QString &error) {
        const QJsonArray messages = json.value("messages").toArray();
        if (!error.isEmpty() || messages.isEmpty()) {
            done(error);
            return;
        }
        QJsonArray ids;
        for (const QJsonValue &value : messages)
            ids << value.toObject().value("id");
        call("POST", "messages/batchModify",
             {{"ids", ids}, {"addLabelIds", QJsonArray{"INBOX", "UNREAD"}}, {"removeLabelIds", QJsonArray{label}}},
             [=, this](const QJsonObject &, const QString &error) {
                 if (!error.isEmpty())
                     done(error);
                 else
                     returnPage(label, done);
             });
    });
}

void GmailMailbox::listInbox() {
    // By label, not by search ("in:inbox is:unread"): Gmail's search index
    // lags behind, so a thread read moments ago could still come back.
    call("GET", "threads?maxResults=50&labelIds=INBOX&labelIds=UNREAD", {},
         [this](const QJsonObject &json, const QString &error) {
        if (!error.isEmpty()) {
            emit fetchFailed(error);
            return;
        }
        const QJsonArray listed = json.value("threads").toArray();
        // Every thread's headers, gathered before one answer.
        struct Gathering {
            QList<MailThread> threads;
            int waiting = 0;
            QString error;
        };
        auto gathering = std::make_shared<Gathering>();
        gathering->waiting = int(listed.size());
        if (listed.isEmpty()) {
            emit fetched({});
            return;
        }
        auto one = [this, gathering] {
            if (--gathering->waiting > 0)
                return;
            if (!gathering->error.isEmpty()) {
                emit fetchFailed(gathering->error);
                return;
            }
            std::sort(gathering->threads.begin(), gathering->threads.end(),
                      [](const MailThread &a, const MailThread &b) { return a.received > b.received; });
            emit fetched(gathering->threads);
        };
        for (const QJsonValue &value : listed) {
            const QString id = value.toObject().value("id").toString();
            call("GET", "threads/" + id + "?format=metadata&metadataHeaders=From&metadataHeaders=Subject"
                                       "&metadataHeaders=Message-ID", {},
                 [gathering, one](const QJsonObject &thread, const QString &error) {
                     if (error.isEmpty()) {
                         if (gmail::hasUnread(thread))
                             gathering->threads << gmail::threadFromJson(thread);
                     } else
                         gathering->error = error;
                     one();
                 });
        }
    });
}

void GmailMailbox::fetchMessages(const QString &thread) {
    call("GET", "threads/" + thread + "?format=full", {}, [this, thread](const QJsonObject &json, const QString &error) {
        emit messagesFetched(thread, error.isEmpty() ? gmail::messagesFromJson(json) : QList<MailMessage>{}, error);
    });
}

void GmailMailbox::search(const QString &query, int max,
                          std::function<void(const QList<MailThread> &, const QString &)> done) {
    const QString q = QString::fromLatin1(QUrl::toPercentEncoding(query));
    call("GET", QString("threads?maxResults=%1&q=%2").arg(max).arg(q), {},
         [this, done](const QJsonObject &json, const QString &error) {
             if (!error.isEmpty()) {
                 done({}, error);
                 return;
             }
             const QJsonArray listed = json.value("threads").toArray();
             if (listed.isEmpty()) {
                 done({}, {});
                 return;
             }
             // Each thread's headers, kept in Gmail's order, gathered before one answer.
             struct Gathering {
                 QList<MailThread> threads;
                 int waiting = 0;
                 QString error;
             };
             auto gathering = std::make_shared<Gathering>();
             gathering->threads.resize(listed.size());
             gathering->waiting = int(listed.size());
             for (int i = 0; i < listed.size(); ++i) {
                 const QString id = listed[i].toObject().value("id").toString();
                 call("GET", "threads/" + id + "?format=metadata&metadataHeaders=From&metadataHeaders=Subject"
                                               "&metadataHeaders=Message-ID", {},
                      [gathering, done, i](const QJsonObject &thread, const QString &error) {
                          if (error.isEmpty())
                              gathering->threads[i] = gmail::threadFromJson(thread);
                          else
                              gathering->error = error;
                          if (--gathering->waiting > 0)
                              return;
                          if (!gathering->error.isEmpty())
                              done({}, gathering->error);
                          else
                              done(gathering->threads, {});
                      });
             }
         });
}

int GmailMailbox::change(std::function<void(std::function<void(const QString &)>)> work) {
    const int request = ++m_next;
    work([this, request](const QString &error) { emit finished(request, error); });
    return request;
}

void GmailMailbox::modify(const QString &thread, const QStringList &add, const QStringList &remove,
                          std::function<void(const QString &)> finish) {
    call("POST", "threads/" + thread + "/modify",
         {{"addLabelIds", QJsonArray::fromStringList(add)}, {"removeLabelIds", QJsonArray::fromStringList(remove)}},
         [finish](const QJsonObject &, const QString &error) { finish(error); });
}

int GmailMailbox::archive(const QString &thread) {
    return change([=, this](auto finish) { modify(thread, {}, {"INBOX", "UNREAD"}, finish); });
}

int GmailMailbox::markRead(const QString &thread) {
    return change([=, this](auto finish) { modify(thread, {}, {"UNREAD"}, finish); });
}

int GmailMailbox::todo(const QString &thread) {
    // Left unread, like a reminder, so it reads as new when it comes back.
    return change([=, this](auto finish) {
        ensureLabel(gmail::todoLabel, [=, this](const QString &id, const QString &error) {
            if (!error.isEmpty())
                finish(error);
            else
                modify(thread, {id}, {"INBOX"}, finish);
        });
    });
}

int GmailMailbox::remind(const QString &thread, const QDateTime &when) {
    return change([=, this](auto finish) {
        ensureLabel(gmail::remindLabel(when), [=, this](const QString &id, const QString &error) {
            if (!error.isEmpty())
                finish(error);
            else
                modify(thread, {id}, {"INBOX"}, finish);
        });
    });
}

int GmailMailbox::reply(const QString &thread, const QString &text) {
    return change([=, this](auto finish) {
        withProfile([=, this](const QString &error) {
            if (!error.isEmpty()) {
                finish(error);
                return;
            }
            const QString headers = "&metadataHeaders=From&metadataHeaders=To&metadataHeaders=Cc"
                                    "&metadataHeaders=Reply-To&metadataHeaders=Subject"
                                    "&metadataHeaders=Message-ID&metadataHeaders=References";
            call("GET", "threads/" + thread + "?format=metadata" + headers, {},
                 [=, this](const QJsonObject &json, const QString &error) {
                     if (!error.isEmpty()) {
                         finish(error);
                         return;
                     }
                     const gmail::ReplyContext context = gmail::replyContext(json, m_email);
                     if (context.to.isEmpty()) {
                         finish(tr("Couldn't tell who to reply to"));
                         return;
                     }
                     const QByteArray raw = gmail::buildReply(context, text).toBase64(
                         QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
                     call("POST", "messages/send", {{"raw", QString::fromLatin1(raw)}, {"threadId", thread}},
                          [=, this](const QJsonObject &, const QString &error) {
                              if (!error.isEmpty())
                                  finish(error);
                              else
                                  modify(thread, {}, {"INBOX", "UNREAD"}, finish);
                          });
                 });
        });
    });
}

int GmailMailbox::restore(const QString &thread) {
    return change([=, this](auto finish) {
        withLabels([=, this](const QString &error) {
            if (!error.isEmpty()) {
                finish(error);
                return;
            }
            // Off with whichever of the deck's labels it was given.
            QStringList remove;
            for (auto it = m_labels.cbegin(); it != m_labels.cend(); ++it)
                if (it.key().startsWith(gmail::root + "/"))
                    remove << it.value();
            modify(thread, {"INBOX", "UNREAD"}, remove, finish);
        });
    });
}

QUrl gmail::webUrl(const MailThread &thread, const QString &account) {
    // ?authuser picks the account however many the browser profile holds.
    QUrl url("https://mail.google.com/mail/u/");
    if (!account.isEmpty())
        url.setQuery("authuser=" + QString::fromUtf8(QUrl::toPercentEncoding(account, "@")));
    // Gmail's web app can't load some threads that began with a message from
    // this account by their API id: it turns them into a "thread-a:r-…" link
    // and says "The conversation that you requested could not be loaded".
    // Those open as a search for the newest message's Message-ID instead,
    // which always finds it, as a one-result list. Quoted, or Gmail splits the
    // id at "+".
    QString messageId = thread.messageId.trimmed();
    if (messageId.startsWith('<') && messageId.endsWith('>'))
        messageId = messageId.mid(1, messageId.size() - 2);
    static const QRegularExpression plain(R"(^[^\s<>"]+@[^\s<>"]+$)");
    if (thread.sentFirst && plain.match(messageId).hasMatch()) {
        url.setFragment("search/" + QString::fromUtf8(QUrl::toPercentEncoding("rfc822msgid:\"" + messageId + "\"")),
                        QUrl::StrictMode);
        return url;
    }
    url.setFragment("all/" + thread.id);
    return url;
}

QUrl GmailMailbox::webUrl(const MailThread &thread) const {
    return gmail::webUrl(thread, m_email);
}
