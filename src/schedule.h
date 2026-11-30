#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QTime>

// When reminders can come back: the same times on each working day.
// ~/.config/maildeck/config.json changes them.
class Schedule {
public:
    Schedule();
    Schedule(QList<QTime> times, QList<int> days);

    // config.json's "remindTimes" (["09:00", …]) and "remindDays" (1 is Monday), each
    // falling back to the default when missing or unreadable.
    static Schedule load(const QString &path);

    QList<QTime> times() const { return m_times; }
    QList<int> days() const { return m_days; }

    // The first remind time strictly after `moment`.
    QDateTime next(const QDateTime &moment) const;
    // The first remind time on the first remind day on or after `date`.
    QDateTime firstOn(const QDate &date) const;

    struct Option {
        QString key;     // later, evening, tomorrow, nextweek, someday
        QDateTime when;  // invalid for someday
    };
    // The Remind choices from `now`, each a remind time, without two at the same time.
    QList<Option> remindOptions(const QDateTime &now) const;

private:
    bool isRemindDay(const QDate &date) const { return m_days.contains(date.dayOfWeek()); }

    QList<QTime> m_times;
    QList<int> m_days;
};
