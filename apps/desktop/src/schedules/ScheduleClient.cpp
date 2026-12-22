#include "schedules/ScheduleClient.h"

#include "schedules/ScheduleRules.h"

#include "Schedule.h"

#include <QDateTime>
#include <QJsonArray>
#include <QPointer>
#include <QTimeZone>

#include <algorithm>

namespace faifocode {

ScheduleClient::ScheduleClient(QObject* parent) : QObject(parent) {}

void ScheduleClient::setTransport(Transport transport) { transport_ = std::move(transport); }

void ScheduleClient::setAvailable(const bool available) {
    if (available_ == available)
        return;
    if (!available) {
        setUnavailable({}, false);
        return;
    }
    available_ = true;
    unavailableReason_.clear();
    listError_.clear();
    // What ran while the connection was away is in none of the pages kept from before.
    runs_.clear();
    latestRun_.clear();
    refresh();
}

void ScheduleClient::setUnavailable(const QString& reason, const bool keepList) {
    available_ = false;
    unavailableReason_ = reason;
    listError_.clear();
    ++listRequest_;
    if (!keepList) {
        schedules_.clear();
        runs_.clear();
        latestRun_.clear();
    }
    emit changed();
}

QString ScheduleClient::unavailableReason() const {
    return unavailableReason_.isEmpty()
               ? QStringLiteral("Schedules need a FaifoEngine that supports them.")
               : unavailableReason_;
}

void ScheduleClient::setMachine(const QString& name, const QString& timeZone) {
    if (machineName_ == name && machineTimeZone_ == timeZone)
        return;
    machineName_ = name;
    machineTimeZone_ = timeZone;
    emit changed();
}

bool ScheduleClient::namesTimeZones() const {
    return !machineName_.isEmpty() && machineTimeZone_.toUtf8() != QTimeZone::systemTimeZoneId();
}

void ScheduleClient::refresh() {
    if (!available_ || !transport_)
        return;
    const QPointer<ScheduleClient> alive(this);
    const int request = ++listRequest_;
    transport_(QStringLiteral("schedule.list"), {},
               [alive, request](const QJsonObject& result, const QString& error) {
                   if (!alive || !alive->available_ || request != alive->listRequest_)
                       return;
                   if (!error.isEmpty()) {
                       alive->listError_ = scheduleFailureText(result, error);
                       emit alive->changed();
                       return;
                   }
                   alive->listError_.clear();
                   QHash<QString, schedule::Schedule> next;
                   for (const QJsonValue value :
                        result.value(QStringLiteral("schedules")).toArray()) {
                       schedule::Failure failure;
                       const std::optional<schedule::Schedule> schedule =
                           schedule::scheduleFromJson(value.toObject(), &failure);
                       if (schedule)
                           next.insert(schedule->id, *schedule);
                   }
                   alive->schedules_ = next;
                   emit alive->changed();
               });
}

void ScheduleClient::store(const QJsonObject& document) {
    schedule::Failure failure;
    const std::optional<schedule::Schedule> schedule =
        schedule::scheduleFromJson(document, &failure);
    if (!schedule)
        return;
    if (const auto it = schedules_.constFind(schedule->id);
        it != schedules_.cend() && schedule::toJson(*it) == schedule::toJson(*schedule))
        return;
    schedules_.insert(schedule->id, *schedule);
    emit changed();
}

void ScheduleClient::prependRun(const QJsonObject& document) {
    schedule::Failure failure;
    const std::optional<schedule::Run> run = schedule::runFromJson(document, &failure);
    if (!run)
        return;
    latestRun_.insert(run->scheduleId, *run);
    if (const auto it = runs_.find(run->scheduleId); it != runs_.end() && it->loaded) {
        const auto same =
            std::find_if(it->items.cbegin(), it->items.cend(),
                         [&](const schedule::Run& item) { return item.id == run->id; });
        if (same == it->items.cend()) {
            it->items.prepend(*run);
            while (it->items.size() > schedule::maximumRetainedRuns)
                it->items.removeLast();
            emit runsChanged(run->scheduleId);
        }
    }
    emit changed();
}

void ScheduleClient::applyEvent(const QString& type, const QJsonObject& payload) {
    if (!available_)
        return;
    if (type == QLatin1String("schedule.changed")) {
        const QString change = payload.value(QStringLiteral("change")).toString();
        const QJsonObject schedule = payload.value(QStringLiteral("schedule")).toObject();
        const QString id = schedule.value(QStringLiteral("id")).toString();
        if (change == QLatin1String("deleted")) {
            if (schedules_.remove(id) > 0) {
                runs_.remove(id);
                latestRun_.remove(id);
                emit changed();
            }
            return;
        }
        if (change == QLatin1String("created") || change == QLatin1String("updated"))
            store(schedule);
        return;
    }
    if (type == QLatin1String("schedule.run"))
        prependRun(payload.value(QStringLiteral("run")).toObject());
}

void ScheduleClient::absorb(const QString& type, const QJsonObject& payload,
                            const QJsonObject& result) {
    // An event that overtook this answer is newer, even within the same millisecond: an older
    // daemon answers without the next run.
    const QJsonObject answer = result.value(QStringLiteral("schedule")).toObject();
    const auto updated = [](const QString& at) {
        return QDateTime::fromString(at, Qt::ISODateWithMs);
    };
    const auto known = schedules_.constFind(answer.value(QStringLiteral("id")).toString());
    if (!answer.isEmpty() && (known == schedules_.cend() ||
                              updated(known->updatedAt) <
                                  updated(answer.value(QStringLiteral("updated_at")).toString())))
        store(answer);
    if (type == QLatin1String("schedule.delete")) {
        const QString id = result.value(QStringLiteral("id"))
                               .toString(payload.value(QStringLiteral("id")).toString());
        if (schedules_.remove(id) > 0) {
            runs_.remove(id);
            latestRun_.remove(id);
            emit changed();
        }
    }
    if (type == QLatin1String("schedule.runs")) {
        const QString id = payload.value(QStringLiteral("id")).toString();
        RunPage& page = runs_[id];
        QList<schedule::Run> received;
        for (const QJsonValue value : result.value(QStringLiteral("runs")).toArray()) {
            schedule::Failure failure;
            if (const std::optional<schedule::Run> run =
                    schedule::runFromJson(value.toObject(), &failure))
                received.append(*run);
        }
        if (payload.contains(QStringLiteral("before_id")))
            page.items.append(received);
        else
            page.items = received;
        page.loaded = true;
        page.hasMore = result.value(QStringLiteral("has_more")).toBool();
        if (!page.items.isEmpty())
            latestRun_.insert(id, page.items.constFirst());
        emit runsChanged(id);
        emit changed();
    }
    if (type == QLatin1String("schedule.runNow") && result.contains(QStringLiteral("run")))
        prependRun(result.value(QStringLiteral("run")).toObject());
}

void ScheduleClient::request(const QString& type, const QJsonObject& payload, Reply reply) {
    if (!available_ || !transport_) {
        if (reply)
            reply({}, unavailableReason());
        return;
    }
    const QPointer<ScheduleClient> alive(this);
    transport_(type, payload,
               [alive, type, payload, reply = std::move(reply)](const QJsonObject& result,
                                                                const QString& error) {
                   if (alive && error.isEmpty())
                       alive->absorb(type, payload, result);
                   if (reply)
                       reply(result, error);
               });
}

void ScheduleClient::loadRuns(const QString& id, const bool more) {
    QJsonObject payload{{QStringLiteral("id"), id}, {QStringLiteral("limit"), runsPageSize}};
    if (more) {
        const RunPage page = runs_.value(id);
        if (!page.loaded || !page.hasMore || page.items.isEmpty())
            return;
        payload.insert(QStringLiteral("before_id"), page.items.constLast().id);
    }
    request(QStringLiteral("schedule.runs"), payload);
}

QList<schedule::Schedule> ScheduleClient::schedules() const {
    QList<schedule::Schedule> list = schedules_.values();
    std::sort(list.begin(), list.end(),
              [](const schedule::Schedule& left, const schedule::Schedule& right) {
                  if (left.name != right.name)
                      return left.name.localeAwareCompare(right.name) < 0;
                  return left.id < right.id;
              });
    return list;
}

std::optional<schedule::Schedule> ScheduleClient::schedule(const QString& id) const {
    const auto it = schedules_.constFind(id);
    if (it == schedules_.cend())
        return std::nullopt;
    return *it;
}

QList<schedule::Run> ScheduleClient::runs(const QString& id) const { return runs_.value(id).items; }

bool ScheduleClient::runsLoaded(const QString& id) const { return runs_.value(id).loaded; }

bool ScheduleClient::runsHaveMore(const QString& id) const { return runs_.value(id).hasMore; }

schedule::Run ScheduleClient::latestRun(const QString& id) const { return latestRun_.value(id); }

std::optional<schedule::Run> ScheduleClient::run(const QString& runId) const {
    if (runId.isEmpty())
        return std::nullopt;
    for (auto page = runs_.cbegin(); page != runs_.cend(); ++page) {
        for (const schedule::Run& item : page->items)
            if (item.id == runId)
                return item;
    }
    for (auto it = latestRun_.cbegin(); it != latestRun_.cend(); ++it)
        if (it->id == runId)
            return *it;
    return std::nullopt;
}

} // namespace faifocode
