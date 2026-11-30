#include "schedule.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

namespace {

const QList<QTime> defaultTimes{QTime(9, 0), QTime(13, 0), QTime(16, 30)};
const QList<int> defaultDays{1, 2, 3, 4, 5};

} // namespace

Schedule::Schedule() : Schedule(defaultTimes, defaultDays) {}

Schedule::Schedule(QList<QTime> times, QList<int> days) : m_times(std::move(times)), m_days(std::move(days)) {
    m_times.removeIf([](const QTime &t) { return !t.isValid(); });
    m_days.removeIf([](int d) { return d < 1 || d > 7; });
    if (m_times.isEmpty())
        m_times = defaultTimes;
    if (m_days.isEmpty())
        m_days = defaultDays;
    std::sort(m_times.begin(), m_times.end());
}

Schedule Schedule::load(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
    QList<QTime> times;
    for (const QJsonValue &value : config.value("remindTimes").toArray())
        times << QTime::fromString(value.toString(), "HH:mm");
    QList<int> days;
    for (const QJsonValue &value : config.value("remindDays").toArray())
        days << value.toInt();
    return Schedule(times, days);
}

QDateTime Schedule::next(const QDateTime &moment) const {
    // Remind days repeat weekly, so a week and a day always reaches one.
    for (int offset = 0; offset <= 8; ++offset) {
        const QDate date = moment.date().addDays(offset);
        if (!isRemindDay(date))
            continue;
        for (const QTime &time : m_times) {
            const QDateTime at(date, time);
            if (at > moment)
                return at;
        }
    }
    return {};
}

QDateTime Schedule::firstOn(const QDate &date) const {
    for (int offset = 0; offset <= 7; ++offset)
        if (const QDate day = date.addDays(offset); isRemindDay(day))
            return QDateTime(day, m_times.first());
    return {};
}

QList<Schedule::Option> Schedule::remindOptions(const QDateTime &now) const {
    QList<Option> options;
    auto add = [&](const QString &key, const QDateTime &when) {
        if (!when.isValid())
            return;
        for (const Option &option : options)
            if (option.when == when)
                return;
        options << Option{key, when};
    };
    // Later today, while a time today is still to come.
    if (const QDateTime later = next(now); later.date() == now.date())
        add("later", later);
    // The day's last time, while it's still to come.
    if (isRemindDay(now.date()))
        if (const QDateTime evening(now.date(), m_times.last()); evening > now)
            add("evening", evening);
    add("tomorrow", firstOn(now.date().addDays(1)));
    // Monday, or the week's first remind day after it.
    add("nextweek", firstOn(now.date().addDays(8 - now.date().dayOfWeek())));
    options << Option{"someday", {}};
    return options;
}
