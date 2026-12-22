#pragma once

#include "Schedule.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode {

// The desktop's only schedule client. The window, and later the new-conversation and
// new-team flows, talk to schedule.* through this cache. schedule.changed and
// schedule.run update it without another list.
class ScheduleClient final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& result, const QString& error)>;
    using Transport =
        std::function<void(const QString& type, const QJsonObject& payload, Reply reply)>;

    // Newest-first pages small enough that Show more is real. The daemon keeps at most 50.
    static constexpr int runsPageSize = 20;

    explicit ScheduleClient(QObject* parent = nullptr);

    void setTransport(Transport transport);
    void setAvailable(bool available);
    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    // Not available, and why. `keepList` leaves the last list readable while the connection is
    // away (ADR 0119 "Connection states"); nothing in it can be changed until it is back.
    void setUnavailable(const QString& reason, bool keepList);
    [[nodiscard]] QString unavailableReason() const;

    // The Linux machine whose schedules these are (ADR 0144) and its IANA time zone, empty when
    // its daemon does not say. Unset, they are this computer's.
    void setMachine(const QString& name, const QString& timeZone);
    [[nodiscard]] QString machineName() const { return machineName_; }
    [[nodiscard]] QString machineTimeZone() const { return machineTimeZone_; }
    // Whether a time needs its zone beside it: the machine's zone is not known to be this
    // computer's.
    [[nodiscard]] bool namesTimeZones() const;

    void refresh();
    void applyEvent(const QString& type, const QJsonObject& payload);
    void request(const QString& type, const QJsonObject& payload, Reply reply = {});
    // `more` asks for the next older page. The first call replaces the page.
    void loadRuns(const QString& id, bool more);

    [[nodiscard]] QList<schedule::Schedule> schedules() const;
    [[nodiscard]] std::optional<schedule::Schedule> schedule(const QString& id) const;
    [[nodiscard]] QString listError() const { return listError_; }

    [[nodiscard]] QList<schedule::Run> runs(const QString& id) const;
    [[nodiscard]] bool runsLoaded(const QString& id) const;
    [[nodiscard]] bool runsHaveMore(const QString& id) const;
    [[nodiscard]] schedule::Run latestRun(const QString& id) const;
    // The run a transcript marker names, from a loaded page or the latest event.
    [[nodiscard]] std::optional<schedule::Run> run(const QString& runId) const;

  signals:
    void changed();
    void runsChanged(const QString& id);

  private:
    struct RunPage {
        QList<schedule::Run> items;
        bool loaded{false};
        bool hasMore{false};
    };

    void store(const QJsonObject& schedule);
    void absorb(const QString& type, const QJsonObject& payload, const QJsonObject& result);
    void prependRun(const QJsonObject& run);

    Transport transport_;
    bool available_{false};
    QString unavailableReason_;
    QString machineName_;
    QString machineTimeZone_;
    int listRequest_{0};
    QString listError_;
    QHash<QString, schedule::Schedule> schedules_;
    QHash<QString, RunPage> runs_;
    QHash<QString, schedule::Run> latestRun_;
};

} // namespace faifocode
