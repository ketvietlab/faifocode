#pragma once

#include "Schedule.h"
#include "storage/ScheduleRecord.h"

#include <optional>

namespace faifocode::daemon {

// The stored row as a protocol schedule, including busy and missed policy.
[[nodiscard]] std::optional<::faifocode::schedule::Schedule>
scheduleFromRecord(const ScheduleRecord& record, ::faifocode::schedule::Failure* failure = nullptr);

} // namespace faifocode::daemon
