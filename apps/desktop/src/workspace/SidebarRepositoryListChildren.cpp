// The conversations agents started, under the conversation whose agent started them (ADR 0143):
// a line, "Running agents (n)" or "Agents (n)", that folds them, then their rows along a guide one
// level deeper. The rows and the guide are the kit's sidebar tree (#402).
#include "FaifoSidebarTree.h"
#include "workspace/SidebarFoldRow.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryListDetail.h"

#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

const auto kChildrenKey = QStringLiteral("agentChildren");
const auto kFoldsName = QStringLiteral("agentChildrenFolds");
// Folds kept: the oldest choices are forgotten past this.
constexpr qsizetype kKeptFolds = 300;
// The deepest level the data nests to: children of a conversation of no team are at 1,
// theirs at 2. A team member's children are one level under the member.
constexpr int kDeepestLevel = 2;

QString sessionOf(const QVariantMap& conversation) {
    return conversation.value(QStringLiteral("sessionId")).toString();
}

QString ownerOf(const QVariantMap& conversation) {
    return conversation.value(QStringLiteral("spawnedBy"))
        .toMap()
        .value(QStringLiteral("session_id"))
        .toString();
}

void flatten(const QVariantList& conversations, QVariantList& into) {
    for (const QVariant& value : conversations) {
        QVariantMap conversation = value.toMap();
        const QVariantList children = conversation.take(kChildrenKey).toList();
        into.append(conversation);
        flatten(children, into);
    }
}

// Builds the tree of one repository's conversations of no team and its team members.
class Nesting {
  public:
    explicit Nesting(const QVariantList& conversations) : conversations_(conversations) {}

    void index(const QSet<QString>& sessions) {
        for (qsizetype position = 0; position < conversations_.size(); ++position) {
            const QVariantMap conversation = conversations_.at(position).toMap();
            const QString owner = ownerOf(conversation);
            if (owner.isEmpty() || owner == sessionOf(conversation) || !sessions.contains(owner))
                continue;
            children_[owner].append(position);
            nested_.insert(position);
        }
    }

    // The conversations listed at the top, each with its children.
    QVariantList roots() {
        QVariantList roots;
        for (qsizetype position = 0; position < conversations_.size(); ++position)
            if (!nested_.contains(position) && !placed_.contains(position)) {
                placed_.insert(position);
                roots.append(withChildren(conversations_.at(position).toMap(), 0));
            }
        // Owners that are each other's children reach no root: they are listed at the top.
        for (qsizetype position = 0; position < conversations_.size(); ++position)
            if (!placed_.contains(position)) {
                placed_.insert(position);
                roots.append(withChildren(conversations_.at(position).toMap(), 0));
            }
        return roots;
    }

    QVariantMap withChildren(QVariantMap owner, const int level) {
        QVariantList children;
        for (const qsizetype position : children_.value(sessionOf(owner))) {
            if (placed_.contains(position))
                continue;
            placed_.insert(position);
            const QVariantMap child = conversations_.at(position).toMap();
            if (level + 1 < kDeepestLevel) {
                children.append(withChildren(child, level + 1));
            } else {
                children.append(child);
                appendDescendants(child, children);
            }
        }
        if (!children.isEmpty())
            owner.insert(kChildrenKey, children);
        return owner;
    }

  private:
    void appendDescendants(const QVariantMap& owner, QVariantList& into) {
        for (const qsizetype position : children_.value(sessionOf(owner))) {
            if (placed_.contains(position))
                continue;
            placed_.insert(position);
            const QVariantMap child = conversations_.at(position).toMap();
            into.append(child);
            appendDescendants(child, into);
        }
    }

    const QVariantList& conversations_;
    QHash<QString, QList<qsizetype>> children_;
    QSet<qsizetype> nested_;
    QSet<qsizetype> placed_;
};

void storeFolds(const QHash<QString, bool>& folds, const QStringList& order,
                const QString& machineId) {
    QStringList values;
    for (const QString& id : order)
        values << (folds.value(id) ? QStringLiteral("1:") : QStringLiteral("0:")) + id;
    QSettings().setValue(sidebar_machine::settingKey(machineId, kFoldsName), values);
}

int liveChildren(const QVariantMap& owner) {
    if (owner.contains(QStringLiteral("liveChildren")))
        return owner.value(QStringLiteral("liveChildren")).toInt();
    int live = 0;
    sidebar_list::forEachListed(sidebar_list::agentChildrenOf(owner),
                                [&live](const QVariantMap& child) {
                                    live += child.value(QStringLiteral("running")).toBool();
                                });
    return live;
}

int allChildren(const QVariantMap& owner) {
    int count = 0;
    sidebar_list::forEachListed(sidebar_list::agentChildrenOf(owner),
                                [&count](const QVariantMap&) { ++count; });
    return count;
}

SidebarFoldRow* foldOf(QWidget* block) {
    return block->findChild<SidebarFoldRow*>(QStringLiteral("productAgentChildrenFold"),
                                             Qt::FindDirectChildrenOnly);
}

faifo::SidebarTreeGuide* rowsOf(QWidget* block) {
    return block->findChild<faifo::SidebarTreeGuide*>(QStringLiteral("productAgentChildrenRows"),
                                                      Qt::FindDirectChildrenOnly);
}

QWidget* ownerRowOf(QWidget* block) {
    return qobject_cast<QWidget*>(block->property("ownerRow").value<QObject*>());
}

} // namespace

namespace sidebar_list {

QVariantList agentChildrenOf(const QVariantMap& conversation) {
    return conversation.value(kChildrenKey).toList();
}

void forEachListed(const QVariantList& conversations,
                   const std::function<void(const QVariantMap&)>& visit) {
    for (const QVariant& value : conversations) {
        const QVariantMap conversation = value.toMap();
        visit(conversation);
        forEachListed(agentChildrenOf(conversation), visit);
    }
}

bool anyListed(const QVariantMap& conversation,
               const std::function<bool(const QVariantMap&)>& test) {
    if (test(conversation))
        return true;
    const QVariantList children = agentChildrenOf(conversation);
    return std::any_of(children.cbegin(), children.cend(),
                       [&test](const QVariant& child) { return anyListed(child.toMap(), test); });
}

} // namespace sidebar_list

void nestSidebarAgentChildren(QVector<SidebarRepository>& repositories) {
    // Nested input is listed flat again: children of no team and of members alike.
    for (SidebarRepository& repository : repositories) {
        QVariantList conversations;
        flatten(repository.conversations, conversations);
        for (SidebarTeam& team : repository.teams)
            for (QVariant& value : team.members) {
                QVariantMap member = value.toMap();
                flatten(member.take(kChildrenKey).toList(), conversations);
                value = member;
            }
        repository.conversations = conversations;
    }
    sortSidebarRepositories(repositories);
    for (SidebarRepository& repository : repositories) {
        QSet<QString> sessions;
        const auto listSession = [&sessions](const QVariant& value) {
            if (const QString session = sessionOf(value.toMap()); !session.isEmpty())
                sessions.insert(session);
        };
        std::for_each(repository.conversations.cbegin(), repository.conversations.cend(),
                      listSession);
        for (const SidebarTeam& team : std::as_const(repository.teams))
            std::for_each(team.members.cbegin(), team.members.cend(), listSession);
        const QVariantList flat = repository.conversations;
        Nesting nesting(flat);
        nesting.index(sessions);
        // Members first: a child of a member is listed under that member, one level down.
        for (SidebarTeam& team : repository.teams)
            for (QVariant& member : team.members)
                member = nesting.withChildren(member.toMap(), 1);
        repository.conversations = nesting.roots();
    }
}

QWidget* SidebarRepositoryList::createAgentChildren(QWidget* parent, faifo::SidebarRow* ownerRow,
                                                    const QVariantMap& owner, const int ownerLevel,
                                                    const QString& repositoryPath) {
    const QVariantList children = sidebar_list::agentChildrenOf(owner);
    if (children.isEmpty())
        return nullptr;
    const QString ownerId = owner.value(QStringLiteral("id")).toString();
    const int level = ownerLevel + 1;
    auto* block = new QWidget(parent);
    block->setObjectName(QStringLiteral("productAgentChildren"));
    block->setProperty("ownerId", ownerId);
    block->setProperty("ownerRow", QVariant::fromValue<QObject*>(ownerRow));
    ownerRow->setProperty("agentChildrenBlock", QVariant::fromValue<QObject*>(block));
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* fold = new SidebarFoldRow(block);
    fold->setObjectName(QStringLiteral("productAgentChildrenFold"));
    fold->setLevel(level);
    connect(fold, &QAbstractButton::clicked, this,
            [this, ownerId] { toggleAgentChildren(ownerId); });
    layout->addWidget(fold);

    auto* rows = new faifo::SidebarTreeGuide(level, block);
    rows->setObjectName(QStringLiteral("productAgentChildrenRows"));
    layout->addWidget(rows);
    for (const QVariant& value : children) {
        const QVariantMap child = value.toMap();
        auto* row = createRow(rows, child, level);
        row->setProperty("repositoryPath", repositoryPath);
        row->setProperty("agentChild", true);
        rows->addPart(row);
        if (QWidget* nested = createAgentChildren(rows, row, child, level, repositoryPath))
            rows->addPart(nested);
    }
    agentBlocks_.append(block);
    return block;
}

bool SidebarRepositoryList::agentChildrenExpanded(const QString& ownerId) const {
    if (const auto chosen = agentFolds_.constFind(ownerId); chosen != agentFolds_.cend())
        return *chosen;
    // Open while one runs; folded once all are terminal.
    return liveChildren(agentOwners_.value(ownerId)) > 0;
}

void SidebarRepositoryList::toggleAgentChildren(const QString& ownerId) {
    const bool expanded = !agentChildrenExpanded(ownerId);
    agentFolds_.insert(ownerId, expanded);
    agentFoldOrder_.removeAll(ownerId);
    agentFoldOrder_.append(ownerId);
    while (agentFoldOrder_.size() > kKeptFolds)
        agentFolds_.remove(agentFoldOrder_.takeFirst());
    storeFolds(agentFolds_, agentFoldOrder_, machineId_);
    applyPresentation();
}

void SidebarRepositoryList::presentAgentChildren() {
    if (!agentFoldsLoaded_) {
        agentFoldsLoaded_ = true;
        for (const QString& value : QSettings()
                                        .value(sidebar_machine::settingKey(machineId_, kFoldsName))
                                        .toStringList()) {
            const QString id = value.mid(2);
            if (value.size() < 3 || value.at(1) != QLatin1Char(':') || id.isEmpty())
                continue;
            agentFolds_.insert(id, value.at(0) == QLatin1Char('1'));
            agentFoldOrder_.removeAll(id);
            agentFoldOrder_.append(id);
        }
    }
    agentBlocks_.removeIf([](const QPointer<QWidget>& block) { return block.isNull(); });
    for (const QPointer<QWidget>& block : std::as_const(agentBlocks_)) {
        const QString ownerId = block->property("ownerId").toString();
        const QVariantMap owner = agentOwners_.value(ownerId);
        const int live = liveChildren(owner);
        const bool expanded = agentChildrenExpanded(ownerId);
        auto* fold = foldOf(block);
        const QString number = owner.value(QStringLiteral("number")).toString();
        fold->present(live > 0 ? tr("Running agents") : tr("Agents"),
                      live > 0 ? live : allChildren(owner), expanded,
                      expanded ? tr("Hide the agents of #%1").arg(number)
                               : tr("Show the agents of #%1").arg(number));
        SidebarStatusSummary summary;
        sidebar_list::forEachListed(sidebar_list::agentChildrenOf(owner),
                                    [&summary](const QVariantMap& child) { summary.add(child); });
        fold->setSummary(summary);
        QWidget* ownerRow = ownerRowOf(block);
        block->setVisible(ownerRow != nullptr && !ownerRow->isHidden());
        fold->show();
        auto* rows = rowsOf(block);
        for (auto* row : rows->findChildren<faifo::SidebarRow*>())
            row->show();
        rows->setVisible(expanded);
    }
}

void SidebarRepositoryList::filterAgentChildren(QWidget* group, const QString& query,
                                                const bool repositoryMatch) {
    QVector<QWidget*> blocks;
    for (const QPointer<QWidget>& block : std::as_const(agentBlocks_))
        if (!block.isNull() && group->isAncestorOf(block))
            blocks.append(block);
    for (QWidget* block : std::as_const(blocks))
        for (auto* row : rowsOf(block)->findChildren<faifo::SidebarRow*>())
            row->setVisible(repositoryMatch || row->text().contains(query, Qt::CaseInsensitive));
    // Deepest first: a nested owner is shown before the block that holds it is counted.
    for (auto it = blocks.crbegin(); it != blocks.crend(); ++it) {
        QWidget* block = *it;
        auto* rows = rowsOf(block);
        int matched = 0;
        for (auto* row : rows->findChildren<faifo::SidebarRow*>(
                 QStringLiteral("productConversationButton"), Qt::FindDirectChildrenOnly))
            matched += row->isHidden() ? 0 : 1;
        bool any = matched > 0;
        for (auto* row : rows->findChildren<faifo::SidebarRow*>())
            any = any || !row->isHidden();
        block->setVisible(any);
        rows->setVisible(any);
        auto* fold = foldOf(block);
        fold->present(fold->text(), matched, true, fold->label());
        fold->setSummary({});
        if (QWidget* owner = ownerRowOf(block); any && owner != nullptr)
            owner->show();
    }
}

} // namespace faifocode
