#include "app/SidebarSelection.h"

#include "workspace/SidebarRepositoryList.h"

namespace faifocode {
namespace {

const auto kSelected = QStringLiteral("selected");
const auto kViewed = QStringLiteral("viewed");
const auto kId = QStringLiteral("id");

QString selectedIn(const QVariantList& conversations) {
    for (const QVariant& value : conversations) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(kSelected).toBool())
            return conversation.value(kId).toString();
    }
    return {};
}

// A map is changed only where it disagrees, so unchanged rows stay equal to what they were.
void select(QVariantList& conversations, const SidebarSelection* selection) {
    for (QVariant& value : conversations) {
        QVariantMap conversation = value.toMap();
        const QString id = conversation.value(kId).toString();
        const bool selected =
            selection != nullptr && !id.isEmpty() && id == selection->conversationId;
        if (conversation.value(kSelected).toBool() != selected)
            conversation.insert(kSelected, selected);
        if (selection == nullptr && conversation.value(kViewed).toBool())
            conversation.insert(kViewed, false);
        value = conversation;
    }
}

} // namespace

SidebarSelection selectionOf(const QList<SidebarRepository>& repositories) {
    SidebarSelection selection;
    for (const SidebarRepository& repository : repositories) {
        if (repository.active && selection.repositoryPath.isEmpty())
            selection.repositoryPath = repository.path;
        if (selection.conversationId.isEmpty())
            selection.conversationId = selectedIn(repository.conversations);
        for (const SidebarTeam& team : repository.teams) {
            if (selection.conversationId.isEmpty())
                selection.conversationId = selectedIn(team.members);
        }
    }
    return selection;
}

QList<SidebarRepository> withSelection(QList<SidebarRepository> repositories,
                                       const SidebarSelection* selection) {
    for (SidebarRepository& repository : repositories) {
        repository.active = selection != nullptr && repository.path == selection->repositoryPath;
        select(repository.conversations, selection);
        for (SidebarTeam& team : repository.teams)
            select(team.members, selection);
    }
    return repositories;
}

} // namespace faifocode
