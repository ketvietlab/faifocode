#pragma once

#include "workspace/SidebarRepositoryList.h"

namespace faifocode {

// Two repositories in folders of the same name (ignoring case) read alike in the sidebar. Each
// gets the nearest part of its path that tells it from the others: "ketjs · work" and
// "ketjs · archive". Other names stay as they are.
void distinguishSidebarRepositoryNames(QVector<SidebarRepository>& repositories);

// Marks a repository of this Mac whose folder is gone, or is on a disk that is not connected.
void markMissingSidebarRepositories(QVector<SidebarRepository>& repositories);

} // namespace faifocode
