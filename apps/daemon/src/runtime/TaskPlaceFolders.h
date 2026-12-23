#pragma once

#include "teams/TeamTaskPlaces.h"

namespace faifocode::daemon::task_places {

// The id of the volume that holds `path`: never its device number, which changes when a disk is
// mounted again. Empty when the system gives none.
[[nodiscard]] QString volumeOf(const QString& path);

// The identity of the folder at `path`, not of what a link there points to.
[[nodiscard]] teams::places::Identity identityOf(const QString& path);

// `path`, or the nearest folder above it that exists.
[[nodiscard]] QString nearestExisting(const QString& path);

// The repository `folder` is in or is, or empty.
[[nodiscard]] QString repositoryAround(const QString& folder);

// Makes `<parent of repository>/.faifocode-tasks/<name>` and its `-logs` sibling, or takes the
// ones that carry `marker`. Makes nothing where they would be inside another repository.
[[nodiscard]] teams::places::Made make(const QString& repository, const QString& name,
                                       const QString& marker = {});

// The marker written into a folder made here; empty when it has none.
[[nodiscard]] QString markerIn(const QString& folder);
inline const QString markerFile = QStringLiteral(".faifocode-task.json");

} // namespace faifocode::daemon::task_places
