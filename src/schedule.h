#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QTime>

// When batches land: the same times on each batch day. The Apps Script that
// releases Held keeps the same schedule; ~/.config/maildeck/config.json
// changes it here.
class Schedule {
public:
    Schedule();
    Schedule(QList<QTime> times, QList<int> days);

    // config.json's "batches" (["09:00", …]) and "days" (1 is Monday), each
    // falling back to the default when missing or unreadable.
    static Schedule load(const QString &path);

    QList<QTime> times() const { return m_times; }
    QList<int> days() const { return m_days; }

    // The first batch strictly after `moment`.
    QDateTime next(const QDateTime &moment) const;
    // The first batch on the first batch day on or after `date`.
    QDateTime firstOn(const QDate &date) const;

    struct Option {
        QString key;     // next, evening, tomorrow, nextweek, someday
        QDateTime when;  // invalid for someday
    };
    // The Remind choices from `now`, each a batch, without two at the same time.
    QList<Option> remindOptions(const QDateTime &now) const;

private:
    bool isBatchDay(const QDate &date) const { return m_days.contains(date.dayOfWeek()); }

    QList<QTime> m_times;
    QList<int> m_days;
};
