#include "workspace/SidebarRepositoryList.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "SidebarRepository.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"
#include "workspace/SidebarChrome.h"
#include "workspace/SidebarPinMark.h"
#include "workspace/SidebarRepositoryListDetail.h"
#include "workspace/SidebarRepositoryOrder.h"

#include "workspace/SidebarFilterText.h"
#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSizePolicy>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

using sidebar_list::previewedConversationIds;
using sidebar_list::runningAgentSender;

constexpr int kShowMoreHeight = 28;
const auto kCollapsedName = QStringLiteral("collapsedRepositories");

int compareNames(const QString& left, const QString& right) {
    return QString::localeAwareCompare(left.toCaseFolded(), right.toCaseFolded());
}

qint64 turnStartedAt(const QVariant& conversation) {
    return conversation.toMap().value(QStringLiteral("lastTurnStartedAt")).toLongLong();
}

int conversationCount(const SidebarRepository& repository) {
    int count = 0;
    const auto add = [&count](const QVariantMap&) { ++count; };
    sidebar_list::forEachListed(repository.conversations, add);
    for (const SidebarTeam& team : repository.teams)
        sidebar_list::forEachListed(team.members, add);
    return count;
}

// T-58: the place of each movable repository in the dragged order. Repositories the order does
// not have yet join its end, by name.
void placeRepositories(QVector<SidebarRepository>& repositories, const QString& machineId) {
    if (sidebar_order::paths(machineId).isEmpty()) {
        for (SidebarRepository& repository : repositories)
            repository.place = -1;
        return;
    }
    QVector<const SidebarRepository*> movable;
    for (const SidebarRepository& repository : std::as_const(repositories))
        if (repository.pinnable)
            movable.append(&repository);
    std::stable_sort(movable.begin(), movable.end(), [](const auto* left, const auto* right) {
        if (const int names = compareNames(left->name, right->name); names != 0)
            return names < 0;
        return left->path < right->path;
    });
    QStringList keys;
    for (const SidebarRepository* repository : std::as_const(movable))
        keys.append(SidebarRepositoryPins::key(repository->path, machineId));
    const QStringList order = sidebar_order::includeNew(keys, machineId);
    for (SidebarRepository& repository : repositories)
        repository.place = repository.pinnable
                               ? static_cast<int>(order.indexOf(
                                     SidebarRepositoryPins::key(repository.path, machineId)))
                               : -1;
}

faifo::SidebarTreeGuide* heldOf(QWidget* group) {
    return group->findChild<faifo::SidebarTreeGuide*>(QStringLiteral("productRepositoryHeld"),
                                                      Qt::FindDirectChildrenOnly);
}

} // namespace

void sortSidebarRepositories(QVector<SidebarRepository>& repositories) {
    // A repository merges its worktrees' conversations, so each worktree's own recency order is
    // not enough: the conversation whose turn started last leads the whole group.
    for (SidebarRepository& repository : repositories) {
        std::sort(repository.conversations.begin(), repository.conversations.end(),
                  [](const QVariant& left, const QVariant& right) {
                      if (turnStartedAt(left) != turnStartedAt(right))
                          return turnStartedAt(left) > turnStartedAt(right);
                      const QVariantMap leftMap = left.toMap();
                      const QVariantMap rightMap = right.toMap();
                      if (const int titles =
                              compareNames(leftMap.value(QStringLiteral("title")).toString(),
                                           rightMap.value(QStringLiteral("title")).toString());
                          titles != 0)
                          return titles < 0;
                      return leftMap.value(QStringLiteral("id")).toString() <
                             rightMap.value(QStringLiteral("id")).toString();
                  });
    }
    // Activity can reorder conversations within a group, never the repository groups.
    std::stable_sort(repositories.begin(), repositories.end(),
                     [](const SidebarRepository& left, const SidebarRepository& right) {
                         const bool leftPinned = left.pinOrder >= 0;
                         if (leftPinned != (right.pinOrder >= 0))
                             return leftPinned;
                         if (leftPinned && left.pinOrder != right.pinOrder)
                             return left.pinOrder < right.pinOrder;
                         if (!leftPinned && left.place != right.place) {
                             // Placed ones first; a repository with no place follows them.
                             if (left.place < 0 || right.place < 0)
                                 return right.place < 0;
                             return left.place < right.place;
                         }
                         if (const int names = compareNames(left.name, right.name); names != 0)
                             return names < 0;
                         return left.path < right.path;
                     });
}

SidebarRepositoryList::SidebarRepositoryList(QWidget* parent, const QString& machineId)
    : QWidget(parent), layout_(new QVBoxLayout(this)), machineId_(machineId) {
    chrome_geometry::margins(layout_, 0, 0, 0, 0);
    chrome_geometry::spacing(layout_, 0);
    QStringList collapsed =
        QSettings().value(sidebar_machine::settingKey(machineId_, kCollapsedName)).toStringList();
    // Only this computer's paths are looked up on this computer.
    if (machineId_ == sidebar_machine::kThisComputer)
        collapsed = followJunctions(collapsed);
    collapsedPaths_ = QSet<QString>(collapsed.cbegin(), collapsed.cend());
    pins_.setMachine(machineId_);
    pins_.load();
    setAcceptDrops(true);
    filterEmpty_ = new QLabel(sidebar_filter::text(sidebar_filter::empty), this);
    filterEmpty_->setObjectName(QStringLiteral("sidebarFilterEmpty"));
    filterEmpty_->setWordWrap(true);
    layout_->addWidget(filterEmpty_);
    filterEmpty_->hide();
    // The parts follow the kit's zoom; the list's own height follows them.
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { applyPresentation(); });
}

void SidebarRepositoryList::setRepositories(const QVector<SidebarRepository>& projected) {
    QVector<SidebarRepository> repositories = projected;
    // T-92: the pins are this list's; a repository that cannot be pinned never sorts as one.
    for (SidebarRepository& repository : repositories)
        repository.pinOrder = repository.pinnable ? pins_.order(repository.path) : -1;
    placeRepositories(repositories, machineId_);
    // Sorted, with each agent's conversations under the conversation that started them.
    nestSidebarAgentChildren(repositories);
    bool seenChanged = false;
    QHash<QString, QVariantMap> agentOwners;
    for (const SidebarRepository& repository : repositories) {
        QVariantList listed = repository.conversations;
        for (const SidebarTeam& team : repository.teams)
            listed += team.members;
        sidebar_list::forEachListed(listed, [&](const QVariantMap& conversation) {
            const QString id = conversation.value(QStringLiteral("id")).toString();
            // A conversation once opened keeps its row: dropping it when another is selected
            // moved every row under it, and the switch passes through states with none selected.
            if (conversation.value(QStringLiteral("selected")).toBool() && !id.isEmpty())
                revealedIds_.insert(id);
            // Daemon-backed `seen` is authoritative across relaunch; drop stale local marks
            // when a background turn completes and the conversation becomes unread again.
            if (conversation.value(QStringLiteral("seen")).toBool() ||
                sidebarConversationViewed(conversation)) {
                if (!id.isEmpty() && !seenConversationIds_.contains(id)) {
                    seenConversationIds_.insert(id);
                    seenChanged = true;
                }
            } else if (seenConversationIds_.remove(id)) {
                seenChanged = true;
            }
            if (!sidebar_list::agentChildrenOf(conversation).isEmpty())
                agentOwners.insert(id, conversation);
        });
    }
    agentOwners_ = agentOwners;
    followSelection(repositories);
    forgetMissingTeams(repositories);
    // Streaming status updates often repeat the same projection; keep the rows stable.
    if (built_ && repositories == repositories_) {
        if (seenChanged) {
            updateRows(repositories_);
            applyPresentation();
        }
        return;
    }
    repositories_ = repositories;
    // Selecting a conversation only changes state; rebuilding would flash the sidebar. Only the
    // groups whose shown structure changed are built again.
    presentGroups(repositories);
    presentSelection();
    continueReveal();
}

void SidebarRepositoryList::updateRows(const QVector<SidebarRepository>& repositories) {
    for (qsizetype group = 0; group < repositories.size() && group < headers_.size(); ++group) {
        const SidebarRepository& repository = repositories.at(group);
        auto* header = headers_.at(group);
        header->setSelected(repository.active);
        header->setProperty("activeRepository", repository.active);
        header->setConversationCount(conversationCount(repository));
    }
    for (qsizetype group = 0; group < repositories.size() && group < groupRows_.size(); ++group) {
        const SidebarRepository& repository = repositories.at(group);
        const QHash<QString, faifo::SidebarRow*>& rows = groupRows_.at(group);
        const auto update = [this, &rows](const QVariantList& listed) {
            sidebar_list::forEachListed(listed, [this, &rows](const QVariantMap& conversation) {
                if (auto* row = rows.value(conversation.value(QStringLiteral("id")).toString()))
                    updateRow(row, conversation);
            });
        };
        for (const SidebarTeam& team : repository.teams)
            update(team.members);
        update(repository.conversations);
    }
    updateTeamFolders(repositories);
}

void SidebarRepositoryList::markConversationSeen(const QString& conversationId) {
    if (conversationId.isEmpty() || seenConversationIds_.contains(conversationId))
        return;
    seenConversationIds_.insert(conversationId);
    if (built_) {
        updateRows(repositories_);
        applyPresentation();
    }
    emit iconPresentationChanged();
}

void SidebarRepositoryList::applyZoom(const int zoomPercent) {
    chrome_geometry::apply(this, zoomPercent);
    applyPresentation();
}

void SidebarRepositoryList::applyPresentation() {
    const auto px = [this](int n) {
        return InterfaceZoomMetrics::geometry(n, chrome_geometry::zoomPercent(this));
    };
    for (qsizetype index = 0; index < groups_.size() && index < repositories_.size(); ++index) {
        QWidget* group = groups_.at(index);
        group->show();
        const SidebarRepository& repository = repositories_.at(index);
        const bool collapsed =
            (!repository.conversations.isEmpty() || !repository.teams.isEmpty()) &&
            collapsedPaths_.contains(repository.path);
        const bool showAll = showAllPaths_.contains(repository.path);
        const QSet<QString> preview =
            previewedConversationIds(repository.conversations, showAll, revealedIds_);
        headers_.at(index)->setExpanded(!collapsed);
        auto* held = heldOf(group);
        held->setVisible(!collapsed &&
                         (!repository.conversations.isEmpty() || !repository.teams.isEmpty()));
        // A team's members are laid out by their folder.
        for (auto* row : held->findChildren<faifo::SidebarRow*>(
                 QStringLiteral("productConversationButton"), Qt::FindDirectChildrenOnly))
            row->setVisible(preview.contains(row->property("conversationId").toString()));
        if (auto* section = held->findChild<faifo::SidebarSectionLabel*>(
                QStringLiteral("productConversationsSection"), Qt::FindDirectChildrenOnly)) {
            section->setCount(static_cast<int>(repository.conversations.size()));
            section->setVisible(!repository.conversations.isEmpty());
        }
        if (auto* showMore =
                held->findChild<QPushButton*>(QStringLiteral("productShowMoreConversations"))) {
            const auto hidden = repository.conversations.size() - preview.size();
            showMore->setText(tr("Show %1 more").arg(hidden));
            showMore->setVisible(!showAll && hidden > 0);
            // Under the titles of the rows it adds.
            const int text =
                qRound(faifo::sidebarTreeColumns(0, faifo::Appearance::instance().zoom()).text);
            if (auto* button = dynamic_cast<sidebar_chrome::TextButton*>(showMore))
                button->setIndent(text);
            showMore->setFixedHeight(px(kShowMoreHeight));
        }
        presentTeamFolders(held);
    }
    presentAgentChildren();
    applyFilter();
    const auto refreshLayout = [](QWidget* widget) {
        if (widget != nullptr && widget->layout() != nullptr) {
            widget->layout()->invalidate();
            widget->layout()->activate();
        }
    };
    // Refresh from the leaves up: hiding rows/Show more invalidates a guide's hint,
    // but its ancestors do not receive that LayoutRequest until the next event turn.
    // Measuring sooner retains the hidden content's height and spreads the surplus.
    // Agents' conversations nest deepest; a nested block was created after the one holding it.
    for (auto it = agentBlocks_.crbegin(); it != agentBlocks_.crend(); ++it) {
        if (it->isNull())
            continue;
        refreshLayout((*it)->findChild<faifo::SidebarTreeGuide*>(
            QStringLiteral("productAgentChildrenRows"), Qt::FindDirectChildrenOnly));
        refreshLayout(*it);
    }
    for (QWidget* folder : std::as_const(folders_)) {
        if (auto* block = folder->findChild<QWidget*>(QStringLiteral("productTeamMembersBlock"))) {
            refreshLayout(block->findChild<faifo::SidebarTreeGuide*>(
                QStringLiteral("productTeamMembersRows"), Qt::FindDirectChildrenOnly));
            refreshLayout(block);
        }
        refreshLayout(folder->findChild<faifo::SidebarTreeGuide*>(
            QStringLiteral("productTeamMembers"), Qt::FindDirectChildrenOnly));
        refreshLayout(folder);
    }
    for (QWidget* group : std::as_const(groups_)) {
        refreshLayout(heldOf(group));
        refreshLayout(group);
    }
    layout_->invalidate();
    layout_->activate();
    setFixedHeight(layout_->hasHeightForWidth() ? layout_->totalHeightForWidth(width())
                                                : layout_->sizeHint().height());
}

void SidebarRepositoryList::onRepositoryHeaderClicked(const QString& path) {
    const SidebarRepository* repository = nullptr;
    for (const SidebarRepository& candidate : repositories_) {
        if (candidate.path == path) {
            repository = &candidate;
            break;
        }
    }
    if (repository == nullptr ||
        (repository->conversations.isEmpty() && repository->teams.isEmpty())) {
        applyPresentation();
        emit repositoryRequested(path, machineId_);
        return;
    }
    if (collapsedPaths_.contains(path)) {
        collapsedPaths_.remove(path);
    } else {
        collapsedPaths_.insert(path);
        showAllPaths_.remove(path);
    }
    persistCollapsedRepositories();
    applyPresentation();
}

void SidebarRepositoryList::setRepositoryPinned(const QString& path, const bool pinned) {
    if (pinned)
        pins_.pin(path);
    else
        pins_.unpin(path);
    // The order and the pin marks are structure: rebuild from what was last shown.
    if (built_)
        setRepositories(repositories_);
}

void SidebarRepositoryList::setRepositoryRemovalPending(const QString& path, const bool pending) {
    if (pending)
        pendingRemovals_.insert(path);
    else
        pendingRemovals_.remove(path);
}

QSet<QString> SidebarRepositoryList::listedTeams(const QString& path) const {
    QSet<QString> ids;
    for (const auto& repository : repositories_)
        if (repository.path == path)
            for (const auto& team : repository.teams)
                ids.insert(team.id);
    return ids;
}

QMenu* SidebarRepositoryList::createRepositoryMenu(const QString& path, QWidget* parent) {
    const auto found = std::find_if(
        repositories_.cbegin(), repositories_.cend(),
        [&path](const SidebarRepository& repository) { return repository.path == path; });
    if (found == repositories_.cend() ||
        (!found->pinnable && !(found->removable && repositoryRemovalAvailable_)))
        return nullptr;
    auto* menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("productRepositoryMenu"));
    if (found->pinnable) {
        const bool pinned = pins_.isPinned(path);
        QAction* pin = menu->addAction(pinned ? tr("Unpin") : tr("Pin to top"));
        pin->setObjectName(QStringLiteral("productRepositoryPinAction"));
        connect(pin, &QAction::triggered, this,
                [this, path, pinned] { setRepositoryPinned(path, !pinned); });
        addMoveActions(menu, path);
        QAction* waiting =
            menu->addAction(faifo::Icons::icon(u"view-list"), tr("Show in Attention"));
        waiting->setObjectName(QStringLiteral("productRepositoryAttentionAction"));
        connect(waiting, &QAction::triggered, this,
                [this, path] { emit attentionRequested(path, machineId_); });
    }
    if (repositoryRemovalAvailable_) {
        menu->addSeparator();
        const bool pending = pendingRemovals_.contains(path);
        auto* remove =
            menu->addAction(faifo::Icons::icon(u"trash"), pending ? tr("Removing from workspace…")
                                                                  : tr("Remove from workspace…"));
        remove->setEnabled(!pending);
        remove->setObjectName(QStringLiteral("productRepositoryRemoveAction"));
        remove->setProperty(faifo::Style::kDangerProperty, true);
        connect(remove, &QAction::triggered, this,
                [this, path] { emit repositoryRemovalRequested(path, machineId_); });
    }
    return menu;
}

void SidebarRepositoryList::presentPinMark(faifo::SidebarRepositoryHeader* header,
                                           const bool pinned) const {
    if (!pinned)
        return;
    auto* mark = new SidebarPinMark(header);
    mark->setObjectName(QStringLiteral("productRepositoryPinMark"));
    mark->setToolTip(tr("Pinned to top"));
    mark->setAccessibleName(tr("Pinned"));
    mark->place();
    header->installEventFilter(mark);
    mark->show();
}

void SidebarRepositoryList::persistCollapsedRepositories() const {
    QStringList values(collapsedPaths_.cbegin(), collapsedPaths_.cend());
    values.sort();
    QSettings().setValue(sidebar_machine::settingKey(machineId_, kCollapsedName), values);
}

void SidebarRepositoryList::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && !selection_.isEmpty()) {
        clearSelection();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool SidebarRepositoryList::eventFilter(QObject* watched, QEvent* event) {
    // The selection reads the modifiers of the click that activates a row or team.
    if (event->type() == QEvent::MouseButtonRelease)
        clickModifiers_ = static_cast<QMouseEvent*>(event)->modifiers();
    if (handleHeaderDrag(watched, event) || handleDrag(watched, event))
        return true;
    if (event->type() == QEvent::MouseButtonDblClick) {
        const QString conversationId = watched->property("conversationId").toString();
        if (!conversationId.isEmpty()) {
            emit conversationRenameRequested(watched->property("worktreePath").toString(),
                                             conversationId, machineId_);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace faifocode
