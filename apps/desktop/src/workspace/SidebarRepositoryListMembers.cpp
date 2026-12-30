// A team's Members line and what its folds say. The leader stands under the team's name; the
// developers and reviewers are folded under "Members (n)", at the leader's level, and folded
// unless the user unfolded them on this computer. What the app opens to show a conversation is
// open for this session only and never replaces the stored choice.
#include "FaifoSidebarTree.h"
#include "workspace/SidebarFoldRow.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryListDetail.h"

#include <QSettings>
#include <QVBoxLayout>

namespace faifocode {
namespace {

const auto kExpandedMembersName = QStringLiteral("expandedTeamMembers");

bool isLeader(const QVariantMap& member) {
    return member.value(QStringLiteral("teamRole")).toString() == QStringLiteral("leader");
}

QWidget* blockOf(QWidget* folder) {
    return folder->findChild<QWidget*>(QStringLiteral("productTeamMembersBlock"));
}

SidebarFoldRow* foldOf(QWidget* block) {
    return block->findChild<SidebarFoldRow*>(QStringLiteral("productTeamMembersFold"),
                                             Qt::FindDirectChildrenOnly);
}

faifo::SidebarTreeGuide* rowsOf(QWidget* block) {
    return block->findChild<faifo::SidebarTreeGuide*>(QStringLiteral("productTeamMembersRows"),
                                                      Qt::FindDirectChildrenOnly);
}

// The members' own rows, without the conversations their agents started.
QList<faifo::SidebarRow*> memberRows(QWidget* block) {
    return rowsOf(block)->findChildren<faifo::SidebarRow*>(
        QStringLiteral("productConversationButton"), Qt::FindDirectChildrenOnly);
}

} // namespace

void SidebarRepositoryList::loadExpandedMembers() {
    const QStringList stored =
        QSettings()
            .value(sidebar_machine::settingKey(machineId_, kExpandedMembersName))
            .toStringList();
    expandedMembers_ = QSet<QString>(stored.cbegin(), stored.cend());
}

// Every window stores its own choices, so only `keys` change in what is stored now.
void SidebarRepositoryList::storeExpandedMembers(const QStringList& keys) const {
    QSettings settings;
    QStringList values =
        settings.value(sidebar_machine::settingKey(machineId_, kExpandedMembersName))
            .toStringList();
    for (const QString& key : keys) {
        values.removeAll(key);
        if (expandedMembers_.contains(key))
            values.append(key);
    }
    values.sort();
    settings.setValue(sidebar_machine::settingKey(machineId_, kExpandedMembersName), values);
}

bool SidebarRepositoryList::teamFolded(const QString& key) const {
    return collapsedTeams_.contains(key) && !peekedTeams_.contains(key);
}

bool SidebarRepositoryList::membersExpanded(const QString& key) const {
    return expandedMembers_.contains(key) || peekedMembers_.contains(key);
}

void SidebarRepositoryList::toggleMembers(const QString& key) {
    // A filter shows every match; there is nothing to choose until it is cleared.
    if (!filterText_.trimmed().isEmpty())
        return;
    const bool expanded = membersExpanded(key);
    peekedMembers_.remove(key);
    if (expanded)
        expandedMembers_.remove(key);
    else
        expandedMembers_.insert(key);
    storeExpandedMembers({key});
    applyPresentation();
}

void SidebarRepositoryList::peekMember(const QString& key, const QVariantMap& member) {
    peekedTeams_.insert(key);
    if (!isLeader(member))
        peekedMembers_.insert(key);
}

// Opens what hides a member when the user goes to them; not for the conversation that was
// open when the window came up.
void SidebarRepositoryList::followSelection(const QVector<SidebarRepository>& repositories) {
    QString selected;
    const auto find = [&selected](const QVariantMap& conversation) {
        if (conversation.value(QStringLiteral("selected")).toBool())
            selected = conversation.value(QStringLiteral("id")).toString();
    };
    for (const SidebarRepository& repository : repositories) {
        sidebar_list::forEachListed(repository.conversations, find);
        for (const SidebarTeam& team : repository.teams)
            sidebar_list::forEachListed(team.members, find);
    }
    if (selected.isEmpty() || selected == lastSelected_)
        return;
    const bool moved = !lastSelected_.isEmpty();
    lastSelected_ = selected;
    if (!moved)
        return;
    for (const SidebarRepository& repository : repositories)
        for (const SidebarTeam& team : repository.teams)
            for (const QVariant& value : team.members) {
                const QVariantMap member = value.toMap();
                if (sidebar_list::anyListed(member, [&selected](const QVariantMap& listed) {
                        return listed.value(QStringLiteral("id")).toString() == selected;
                    }))
                    peekMember(teamFoldKey(repository.path, team.id), member);
            }
}

void SidebarRepositoryList::addTeamMembers(faifo::SidebarTreeGuide* guide,
                                           const SidebarRepository& repository,
                                           const SidebarTeam& team) {
    const auto addMember = [this, &repository](faifo::SidebarTreeGuide* into,
                                               const QVariantMap& conversation, const int level) {
        auto* row = createRow(into, conversation, level);
        row->setProperty("teamRole", conversation.value(QStringLiteral("teamRole")));
        row->setProperty("teamMember", true);
        row->setProperty("repositoryPath", repository.path);
        into->addPart(row);
        if (QWidget* children =
                createAgentChildren(into, row, conversation, level, repository.path))
            into->addPart(children);
    };
    QVariantList others;
    for (const QVariant& value : team.members) {
        if (isLeader(value.toMap()))
            addMember(guide, value.toMap(), 1);
        else
            others.append(value);
    }
    if (others.isEmpty())
        return;
    auto* block = new QWidget(guide);
    block->setObjectName(QStringLiteral("productTeamMembersBlock"));
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* fold = new SidebarFoldRow(block);
    fold->setObjectName(QStringLiteral("productTeamMembersFold"));
    fold->setLevel(1);
    connect(fold, &QAbstractButton::clicked, this,
            [this, key = teamFoldKey(repository.path, team.id)] { toggleMembers(key); });
    layout->addWidget(fold);
    auto* rows = new faifo::SidebarTreeGuide(2, block);
    rows->setObjectName(QStringLiteral("productTeamMembersRows"));
    layout->addWidget(rows);
    for (const QVariant& value : std::as_const(others))
        addMember(rows, value.toMap(), 2);
    guide->addPart(block);
}

const SidebarTeam* SidebarRepositoryList::teamOfFolder(const QWidget* folder) const {
    const QString path = folder->property("repositoryPath").toString();
    const QString id = folder->property("teamId").toString();
    for (const SidebarRepository& repository : repositories_)
        if (repository.path == path)
            for (const SidebarTeam& team : repository.teams)
                if (team.id == id)
                    return &team;
    return nullptr;
}

void SidebarRepositoryList::presentMembers(QWidget* folder, const SidebarTeam& team) {
    QWidget* block = blockOf(folder);
    if (block == nullptr)
        return;
    const QString key = teamFoldKey(folder->property("repositoryPath").toString(), team.id);
    const bool expanded = !filterText_.trimmed().isEmpty() || membersExpanded(key);
    SidebarStatusSummary summary;
    int count = 0;
    for (const QVariant& value : team.members)
        if (!isLeader(value.toMap())) {
            summary.add(value.toMap());
            ++count;
        }
    auto* fold = foldOf(block);
    fold->present(tr("Members"), count, expanded,
                  expanded ? tr("Hide the members of %1").arg(team.name)
                           : tr("Show the members of %1").arg(team.name));
    fold->setSummary(summary);
    block->show();
    fold->show();
    rowsOf(block)->setVisible(expanded);
}

void SidebarRepositoryList::filterMembers(QWidget* folder) {
    QWidget* block = blockOf(folder);
    if (block == nullptr)
        return;
    int matched = 0;
    for (const auto* row : memberRows(block))
        matched += row->isHidden() ? 0 : 1;
    bool any = false;
    for (const auto* row : rowsOf(block)->findChildren<faifo::SidebarRow*>())
        any = any || !row->isHidden();
    auto* fold = foldOf(block);
    fold->present(fold->text(), matched, true, fold->label());
    block->setVisible(any);
    rowsOf(block)->setVisible(any);
}

} // namespace faifocode
