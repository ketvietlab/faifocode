// ADR 0114 and #464: a team is a branch of its repository's tree, before the repository's other
// conversations. Its chevron folds it, its name opens the team page, and while a decision waits it
// shows the needs-input mark and a semibold name. A conversation dragged onto a team of its own
// repository joins as a developer.
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoSidebarTree.h"
#include "teams/TeamMenus.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarStatusMarks.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QSettings>
#include <QVBoxLayout>

#include <optional>

namespace faifocode {
namespace {

// T-89: a full team keeps its + in place, disabled, and the tooltip says why.
void applyAddRefusal(faifo::SidebarTeamBranch* branch, const QString& refusal) {
    auto* add = branch->addAction();
    add->setEnabled(refusal.isEmpty());
    add->setToolTip(refusal.isEmpty()
                        ? QCoreApplication::translate("SidebarRepositoryList", "Add member")
                        : refusal);
}

// In design pixels. "done" shows while every team line keeps this much for its name beside it:
// one choice for the whole list, so the lines never differ.
constexpr int kNameRoomBesideWord = 104;
// On a narrower sidebar a line with a count lets its name shrink to this, never cutting the
// number or the mark.
constexpr int kNameFloorBesideCount = 72;

const auto kCollapsedTeamsSetting = QStringLiteral("sidebar/collapsedTeams");

struct DraggedConversation {
    QString sessionId;
    QString repository;
};

std::optional<DraggedConversation> dragged(const QMimeData* data) {
    if (data == nullptr || !data->hasFormat(SidebarRepositoryList::kConversationMimeType))
        return std::nullopt;
    const QJsonObject json =
        QJsonDocument::fromJson(data->data(SidebarRepositoryList::kConversationMimeType)).object();
    return DraggedConversation{json.value(QStringLiteral("session_id")).toString(),
                               json.value(QStringLiteral("repository")).toString()};
}

faifo::SidebarTeamBranch* branchOf(QWidget* folder) {
    return folder->findChild<faifo::SidebarTeamBranch*>(QStringLiteral("productTeamFolderHeader"),
                                                        Qt::FindDirectChildrenOnly);
}

faifo::SidebarTreeGuide* membersOf(QWidget* folder) {
    return folder->findChild<faifo::SidebarTreeGuide*>(QStringLiteral("productTeamMembers"),
                                                       Qt::FindDirectChildrenOnly);
}

void storeCollapsedTeams(const QSet<QString>& keys) {
    QStringList values(keys.cbegin(), keys.cend());
    values.sort();
    QSettings().setValue(kCollapsedTeamsSetting, values);
}

void setDropping(QWidget* folder, const bool dropping) {
    folder->setProperty("dropping", dropping);
    if (auto* branch = branchOf(folder))
        branch->setSelected(dropping || folder->property("multiSelected").toBool());
}

} // namespace

QString SidebarRepositoryList::teamFoldKey(const QString& repositoryPath, const QString& teamId) {
    // A path holds no line break, so the pair reads back unambiguously.
    return repositoryPath + QLatin1Char('\n') + teamId;
}

void SidebarRepositoryList::loadCollapsedTeams() {
    if (collapsedTeamsLoaded_)
        return;
    collapsedTeamsLoaded_ = true;
    const QStringList stored = QSettings().value(kCollapsedTeamsSetting).toStringList();
    collapsedTeams_ = QSet<QString>(stored.cbegin(), stored.cend());
    loadExpandedMembers();
}

void SidebarRepositoryList::setTeamFolded(const QString& repositoryPath, const QString& teamId,
                                          const bool folded) {
    loadCollapsedTeams();
    const QString key = teamFoldKey(repositoryPath, teamId);
    if (collapsedTeams_.contains(key) == folded)
        return;
    if (folded)
        collapsedTeams_.insert(key);
    else
        collapsedTeams_.remove(key);
    storeCollapsedTeams(collapsedTeams_);
}

void SidebarRepositoryList::forgetMissingTeams(const QVector<SidebarRepository>& repositories) {
    loadCollapsedTeams();
    // Only a complete list says a team is gone: not while it loads, fails or is out of reach.
    if (!teamsListed_)
        return;
    QHash<QString, QSet<QString>> listed;
    for (const SidebarRepository& repository : repositories) {
        QSet<QString>& teams = listed[repository.path];
        for (const SidebarTeam& team : repository.teams)
            teams.insert(team.id);
    }
    const auto gone = [&listed](const QString& key) {
        const auto split = key.indexOf(QLatin1Char('\n'));
        // A fold stored by id alone, before folds named their repository, cannot be placed.
        if (split < 0)
            return true;
        const auto repository = listed.constFind(key.left(split));
        return repository != listed.cend() && !repository->contains(key.mid(split + 1));
    };
    if (collapsedTeams_.removeIf(gone) > 0)
        storeCollapsedTeams(collapsedTeams_);
    QStringList dropped;
    for (const QString& key : std::as_const(expandedMembers_))
        if (gone(key))
            dropped.append(key);
    if (dropped.isEmpty())
        return;
    expandedMembers_.removeIf(gone);
    storeExpandedMembers(dropped);
}

QWidget* SidebarRepositoryList::createTeamFolder(QWidget* group,
                                                 const SidebarRepository& repository,
                                                 const SidebarTeam& team) {
    loadCollapsedTeams();
    // The folder takes the drops; the branch and its members' guide are what it shows.
    auto* folder = new QWidget(group);
    folder->setObjectName(QStringLiteral("productTeamFolder"));
    folder->setProperty("teamId", team.id);
    folder->setProperty("repositoryPath", repository.path);
    folder->setAccessibleName(tr("Team %1").arg(team.name));
    folder->setAcceptDrops(true);
    folder->installEventFilter(this);
    auto* layout = new QVBoxLayout(folder);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* branch = new faifo::SidebarTeamBranch(team.name, folder);
    branch->setObjectName(QStringLiteral("productTeamFolderHeader"));
    branch->setLevel(1);
    branch->nameButton()->setObjectName(QStringLiteral("productTeamFolderName"));
    branch->nameButton()->setToolTip(tr("Open the team page of %1").arg(team.name));
    branch->nameButton()->setContextMenuPolicy(Qt::CustomContextMenu);
    branch->foldButton()->setObjectName(QStringLiteral("productTeamFolderFold"));
    // T-89: the branch shows its + whenever the row is hot, so it adds a member, or says why the
    // team takes no one more; hiding it once did not last past the first hover.
    branch->addAction()->setObjectName(QStringLiteral("productTeamFolderAdd"));
    applyAddRefusal(branch, team.addRefusal);
    connect(branch, &faifo::SidebarTeamBranch::addTriggered, this,
            [this, id = team.id] { emit teamAddMemberRequested(id); });
    connect(branch, &faifo::SidebarTeamBranch::activated, this, [this, id = team.id] {
        if (selectionClick(QStringLiteral("t:") + id)) {
            presentSelection();
            return;
        }
        emit teamRequested(id);
    });
    // A click, not toggled: presenting the stored fold must not store it again.
    connect(branch->foldButton(), &QAbstractButton::clicked, this,
            [this, path = repository.path, id = team.id] {
                const QString key = teamFoldKey(path, id);
                const bool folded = teamFolded(key);
                peekedTeams_.remove(key);
                setTeamFolded(path, id, !folded);
                applyPresentation();
            });
    branch->nameButton()->installEventFilter(this);
    connect(branch->nameButton(), &QWidget::customContextMenuRequested, this, [this, id = team.id] {
        if (!selectionMenu(QStringLiteral("t:") + id))
            emit teamMenuRequested(id);
    });
    auto* menu = branch->menuAction();
    menu->setObjectName(QStringLiteral("productTeamFolderMenu"));
    menu->setLabel(tr("Team actions"));
    menu->setToolTip(tr("Team actions"));
    connect(branch, &faifo::SidebarTeamBranch::menuTriggered, this,
            [this, id = team.id] { emit teamMenuRequested(id); });
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(0);
    // Its width is what the count and the mark leave: the name is what gives way.
    branch->setSizePolicy(QSizePolicy::Ignored, branch->sizePolicy().verticalPolicy());
    header->addWidget(branch, 1);
    auto* tasks = new SidebarTaskCount(folder);
    tasks->setObjectName(QStringLiteral("productTeamTasks"));
    header->addWidget(tasks, 0, Qt::AlignVCenter);
    auto* status = new SidebarStatusMarks(folder, true);
    status->setObjectName(QStringLiteral("productTeamStatus"));
    header->addWidget(status, 0, Qt::AlignVCenter);
    layout->addLayout(header);

    auto* members = new faifo::SidebarTreeGuide(1, folder);
    members->setObjectName(QStringLiteral("productTeamMembers"));
    layout->addWidget(members);
    addTeamMembers(members, repository, team);
    folders_.append(folder);
    return folder;
}

void SidebarRepositoryList::updateTeamFolders(const QVector<SidebarRepository>& repositories) {
    for (QWidget* folder : std::as_const(folders_)) {
        const QString id = folder->property("teamId").toString();
        for (const SidebarRepository& repository : repositories)
            for (const SidebarTeam& team : repository.teams) {
                if (team.id != id)
                    continue;
                folder->setProperty("full", team.full);
                if (auto* branch = branchOf(folder)) {
                    applyAddRefusal(branch, team.addRefusal);
                    branch->setMemberCount(static_cast<int>(team.members.size()));
                }
            }
    }
}

// A folded team says its heaviest state with one mark: the app's, or the kit's decision mark
// when what waits for the user is a decision.
void SidebarRepositoryList::presentTeamHeader(QWidget* folder, const SidebarTeam& team,
                                              const bool folded) {
    using Status = faifo::ConversationStatus;
    auto* branch = branchOf(folder);
    auto* mark = static_cast<SidebarStatusMarks*>(folder->findChild<QWidget*>(
        QStringLiteral("productTeamStatus"), Qt::FindDirectChildrenOnly));
    const QString open = tr("Open the team page of %1").arg(team.name);
    auto* tasks = static_cast<SidebarTaskCount*>(folder->findChild<QWidget*>(
        QStringLiteral("productTeamTasks"), Qt::FindDirectChildrenOnly));
    // After the mark is chosen: whether one follows decides the room after the number.
    const auto presentTasks = [&team, tasks, mark] {
        tasks->setCount(team.tasksDone, team.tasksTotal, mark->isHidden());
    };
    if (!folded) {
        branch->setDecisionCount(team.openDecisions);
        mark->setMarks(team.activity.isEmpty()
                           ? QVector<SidebarStatusMarks::Mark>{}
                           : QVector<SidebarStatusMarks::Mark>{{Status::Working}},
                       team.activity);
        branch->nameButton()->setToolTip(open);
        branch->nameButton()->setAccessibleDescription({});
        presentTasks();
        return;
    }
    SidebarStatusSummary summary;
    for (const QVariant& value : team.members)
        summary.add(value.toMap());
    std::optional<Status> worst = summary.worst();
    if (worst != Status::Error && team.openDecisions > 0)
        worst = Status::NeedsInput;
    else if (worst != Status::Error && worst != Status::NeedsInput && !team.activity.isEmpty())
        worst = Status::Working;

    QStringList words = summary.attentionWords();
    if (!team.activity.isEmpty())
        words << team.activity;
    if (team.openDecisions > 0)
        words << (team.openDecisions == 1 ? tr("1 decision open")
                                          : tr("%1 decisions open").arg(team.openDecisions));
    const QString said = words.isEmpty() ? summary.words() : words.join(QStringLiteral(", "));

    const bool decisionMark = team.openDecisions > 0 && worst != Status::Error;
    branch->setDecisionCount(decisionMark ? team.openDecisions : 0);
    mark->setMarks(decisionMark || !worst ? QVector<SidebarStatusMarks::Mark>{}
                                          : QVector<SidebarStatusMarks::Mark>{{*worst}},
                   said);
    branch->nameButton()->setToolTip(said.isEmpty() ? open : open + QLatin1Char('\n') + said);
    branch->nameButton()->setAccessibleDescription(said);
    presentTasks();
}

void SidebarRepositoryList::presentTaskCounts() {
    const auto folders = findChildren<QWidget*>(QStringLiteral("productTeamFolder"));
    const auto countOf = [](const QWidget* folder) {
        return static_cast<SidebarTaskCount*>(folder->findChild<QWidget*>(
            QStringLiteral("productTeamTasks"), Qt::FindDirectChildrenOnly));
    };
    const auto& appearance = faifo::Appearance::instance();
    int needed = 0;
    for (QWidget* folder : folders) {
        const auto* mark = folder->findChild<QWidget*>(QStringLiteral("productTeamStatus"),
                                                       Qt::FindDirectChildrenOnly);
        auto* branch = branchOf(folder);
        const int word = countOf(folder)->wordWidth();
        const int natural = branch->minimumSizeHint().width();
        branch->setMinimumWidth(
            word > 0 ? std::min(natural, qRound(appearance.scaled(kNameFloorBesideCount)))
                     : natural);
        if (word > 0)
            needed = std::max(needed, folder->mapTo(this, QPoint()).x() +
                                          qRound(appearance.scaled(kNameRoomBesideWord)) + word +
                                          (mark->isHidden() ? 0 : mark->minimumWidth()));
    }
    for (QWidget* folder : folders)
        countOf(folder)->setCompact(width() < needed);
}

void SidebarRepositoryList::presentTeamFolders(QWidget* group) {
    const bool filtering = !filterText_.trimmed().isEmpty();
    for (QWidget* folder : group->findChildren<QWidget*>(QStringLiteral("productTeamFolder"),
                                                         Qt::FindDirectChildrenOnly)) {
        folder->show();
        const bool folded = teamFolded(teamFoldKey(folder->property("repositoryPath").toString(),
                                                   folder->property("teamId").toString()));
        auto* branch = branchOf(folder);
        branch->setExpanded(!folded);
        auto* members = membersOf(folder);
        for (auto* row : members->findChildren<faifo::SidebarRow*>())
            row->show();
        if (const SidebarTeam* team = teamOfFolder(folder)) {
            presentMembers(folder, *team);
            presentTeamHeader(folder, *team, folded && !filtering);
        }
        members->setVisible(!folded && !members->findChildren<faifo::SidebarRow*>().isEmpty());
    }
}

bool SidebarRepositoryList::acceptsDrop(const QString& teamId, const QString& repositoryPath,
                                        const QString& sessionId) const {
    if (teamId.isEmpty() || sessionId.isEmpty())
        return false;
    bool found = false;
    for (const SidebarRepository& repository : repositories_)
        for (const SidebarTeam& team : repository.teams) {
            for (const QVariant& member : team.members)
                if (member.toMap().value(QStringLiteral("sessionId")).toString() == sessionId)
                    return false; // one team per conversation
            if (team.id == teamId)
                found = repository.path == repositoryPath && !team.full;
        }
    return found;
}

bool SidebarRepositoryList::handleDrag(QObject* watched, QEvent* event) {
    if (auto* row = qobject_cast<faifo::SidebarRow*>(watched)) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                pressedRow_ = row;
                pressPosition_ = mouse->globalPosition().toPoint();
            }
            return false;
        }
        if (event->type() != QEvent::MouseMove || pressedRow_ != row)
            return false;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const QString sessionId = row->property("sessionId").toString();
        // A member leaves from its menu; only a conversation on no team is dragged.
        if (!(mouse->buttons() & Qt::LeftButton) || sessionId.isEmpty() ||
            row->property("teamMember").toBool() ||
            (mouse->globalPosition().toPoint() - pressPosition_).manhattanLength() <
                QApplication::startDragDistance())
            return false;
        pressedRow_.clear();
        auto* data = new QMimeData;
        data->setData(kConversationMimeType,
                      QJsonDocument(QJsonObject{{QStringLiteral("session_id"), sessionId},
                                                {QStringLiteral("repository"),
                                                 row->property("repositoryPath").toString()}})
                          .toJson(QJsonDocument::Compact));
        auto* drag = new QDrag(row);
        drag->setMimeData(data);
        drag->setPixmap(row->grab());
        row->setDown(false);
        drag->exec(Qt::MoveAction);
        return true;
    }
    auto* folder = qobject_cast<QWidget*>(watched);
    if (folder == nullptr || folder->objectName() != QStringLiteral("productTeamFolder"))
        return false;
    const QString teamId = folder->property("teamId").toString();
    const QString repository = folder->property("repositoryPath").toString();
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* drop = static_cast<QDragMoveEvent*>(event);
        const auto conversation = dragged(drop->mimeData());
        const bool accepts = conversation && conversation->repository == repository &&
                             acceptsDrop(teamId, repository, conversation->sessionId);
        setDropping(folder, accepts);
        if (accepts)
            drop->acceptProposedAction();
        else
            drop->ignore();
        return true;
    }
    case QEvent::DragLeave:
        setDropping(folder, false);
        return true;
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event);
        setDropping(folder, false);
        const auto conversation = dragged(drop->mimeData());
        if (!conversation || conversation->repository != repository ||
            !acceptsDrop(teamId, repository, conversation->sessionId)) {
            drop->ignore();
            return true;
        }
        drop->acceptProposedAction();
        // Shows the one who joins, once the team lists them.
        const QString key = teamFoldKey(repository, teamId);
        peekedTeams_.insert(key);
        peekedMembers_.insert(key);
        applyPresentation();
        emit teamJoinRequested(teamId, conversation->sessionId);
        return true;
    }
    default:
        return false;
    }
}

void SidebarRepositoryList::onRepositoryAction(const QString& path, QWidget* anchor) {
    if (!teamsAvailable_ && !teamsReconnecting_) {
        emit newConversationRequested(path);
        return;
    }
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("productRepositoryAddMenu"));
    menu.setToolTipsVisible(true);
    const auto actions = addRepositoryAddMenuActions(
        menu, teamsAvailable_           ? QString{}
              : teamsRefusal_.isEmpty() ? tr("Waiting for FaifoEngine to reconnect.")
                                        : teamsRefusal_);
    QAction* chosen = menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
    if (chosen == actions.conversation)
        emit newConversationRequested(path);
    else if (chosen == actions.team && teamsAvailable_)
        afterMenuCloses(this, [this, path] {
            if (teamsAvailable_)
                emit newTeamRequested(path);
        });
}

} // namespace faifocode
