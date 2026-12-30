#pragma once

#include <QList>
#include <QString>

namespace faifocode {

struct SidebarRepository;

// The row that is open in a workbench: its repository and its conversation.
struct SidebarSelection final {
    QString repositoryPath;
    QString conversationId;

    friend bool operator==(const SidebarSelection&, const SidebarSelection&) = default;
};

// The open row as the rows themselves say it.
[[nodiscard]] SidebarSelection selectionOf(const QList<SidebarRepository>& repositories);
// The rows with that row open, and no other; with no selection, none is open.
[[nodiscard]] QList<SidebarRepository> withSelection(QList<SidebarRepository> repositories,
                                                     const SidebarSelection* selection);

} // namespace faifocode
