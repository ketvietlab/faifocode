#pragma once

#include "schedule/ScheduleRunner.h"

namespace faifocode::daemon {

class LocalJournal;

// ScheduleStore over the journal tables from ADR 0126. The runner never opens SQLite itself.
class JournalScheduleStore final : public schedule::ScheduleStore {
  public:
    explicit JournalScheduleStore(LocalJournal* journal);

    [[nodiscard]] QList<::faifocode::schedule::Schedule> schedules() const override;
    [[nodiscard]] std::optional<::faifocode::schedule::Schedule>
    schedule(const QString& id) const override;
    bool save(const ::faifocode::schedule::Schedule& schedule) override;
    ::faifocode::schedule::Run insertRun(::faifocode::schedule::Run run) override;
    bool saveRun(const ::faifocode::schedule::Run& run) override;
    [[nodiscard]] std::optional<::faifocode::schedule::Run> run(const QString& id) const override;
    [[nodiscard]] std::optional<::faifocode::schedule::Run>
    queuedRun(const QString& scheduleId) const override;
    [[nodiscard]] QList<::faifocode::schedule::Run> unfinishedRuns() const override;

  private:
    LocalJournal* journal_;
};

} // namespace faifocode::daemon
