// The tree's own check of its geometry, as the mock's Sidebar.layoutProblems: the section and the
// conversations of no team start at their repository's name, a team's members at the team's name
// with their marks under the team's mark,
// and every conversation is one line of the kit's height that fits the sidebar. The conversations
// an agent started start at the text of their label, a level under their owner's title.
#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "workspace/SidebarFoldRow.h"
#include "workspace/SidebarRepositoryList.h"

#include <cmath>

namespace faifocode {
namespace {

QString where(const QWidget* part) {
    const QString name = part->accessibleName();
    return name.isEmpty() ? part->objectName() : name;
}

int leftIn(const QWidget* list, const QWidget* part, const QRect& rect) {
    return part->mapTo(list, rect.topLeft()).x();
}

} // namespace

QStringList SidebarRepositoryList::layoutProblems() const {
    QStringList problems;
    int rows = 0;
    const auto check = [&problems](const bool holds, const QString& problem) {
        if (!holds)
            problems << problem;
    };
    for (QWidget* group : groups_) {
        if (!group->isVisible())
            continue;
        auto* header = group->findChild<faifo::SidebarRepositoryHeader*>(
            QStringLiteral("productRepositoryGroupButton"), Qt::FindDirectChildrenOnly);
        if (header == nullptr)
            continue;
        const int heading = leftIn(this, header, header->nameRect());
        for (auto* section : group->findChildren<faifo::SidebarSectionLabel*>()) {
            if (!section->isVisible() || section->level() != 0)
                continue;
            const int edge = leftIn(this, section, section->textRect());
            check(std::abs(edge - heading) <= 1,
                  QStringLiteral("%1: section text at %2, heading at %3")
                      .arg(where(section))
                      .arg(edge)
                      .arg(heading));
        }
        for (auto* branch : group->findChildren<faifo::SidebarTeamBranch*>()) {
            if (!branch->isVisible())
                continue;
            // A team heads its members: their titles start at its name.
            const int name = leftIn(this, branch, branch->nameRect());
            const int mark = leftIn(this, branch, branch->markRect());
            for (auto* member : branch->parentWidget()->findChildren<faifo::SidebarRow*>()) {
                // An agent's conversations under a member are a level deeper.
                if (!member->isVisible() || member->level() != branch->level())
                    continue;
                const int title = leftIn(this, member, member->titleRect());
                check(std::abs(title - name) <= 1, QStringLiteral("%1: title at %2, team %3 at %4")
                                                       .arg(where(member))
                                                       .arg(title)
                                                       .arg(branch->name())
                                                       .arg(name));
                const int memberMark = leftIn(this, member, member->markRect());
                check(std::abs(memberMark - mark) <= 1,
                      QStringLiteral("%1: member mark at %2, team mark at %3")
                          .arg(where(member))
                          .arg(memberMark)
                          .arg(mark));
            }
        }
        // "Members (n)" reads under its team's name.
        for (auto* folder : group->findChildren<QWidget*>(QStringLiteral("productTeamFolder"))) {
            auto* branch = folder->findChild<faifo::SidebarTeamBranch*>(
                QStringLiteral("productTeamFolderHeader"), Qt::FindDirectChildrenOnly);
            auto* fold =
                folder->findChild<SidebarFoldRow*>(QStringLiteral("productTeamMembersFold"));
            if (branch == nullptr || fold == nullptr || !fold->isVisible())
                continue;
            const int name = leftIn(this, branch, branch->nameRect());
            const int edge = leftIn(this, fold, fold->textRect());
            check(std::abs(edge - name) <= 1, QStringLiteral("%1: members at %2, team at %3")
                                                  .arg(branch->name())
                                                  .arg(edge)
                                                  .arg(name));
        }
        for (auto* block : group->findChildren<QWidget*>(QStringLiteral("productAgentChildren"))) {
            auto* label = block->findChild<SidebarFoldRow*>(
                QStringLiteral("productAgentChildrenFold"), Qt::FindDirectChildrenOnly);
            auto* guide = block->findChild<faifo::SidebarTreeGuide*>(
                QStringLiteral("productAgentChildrenRows"), Qt::FindDirectChildrenOnly);
            if (label == nullptr || guide == nullptr || !label->isVisible())
                continue;
            const int text = leftIn(this, label, label->textRect());
            for (auto* child : guide->findChildren<faifo::SidebarRow*>(
                     QStringLiteral("productConversationButton"), Qt::FindDirectChildrenOnly)) {
                if (!child->isVisible())
                    continue;
                const int title = leftIn(this, child, child->titleRect());
                check(std::abs(title - text) <= 1,
                      QStringLiteral("%1: title at %2, its agents' label at %3")
                          .arg(where(child))
                          .arg(title)
                          .arg(text));
            }
        }
        for (auto* row : group->findChildren<faifo::SidebarRow*>()) {
            if (!row->isVisible())
                continue;
            ++rows;
            if (row->level() == 0) {
                const int edge = leftIn(this, row, row->titleRect());
                check(std::abs(edge - heading) <= 1,
                      QStringLiteral("%1: title at %2, heading at %3")
                          .arg(where(row))
                          .arg(edge)
                          .arg(heading));
            }
            // The recipe is in design pixels; the row scales it by the zoom.
            const int height = qRound(faifo::Appearance::scale(
                row->recipe().height, faifo::Appearance::instance().zoom()));
            check(row->height() == height, QStringLiteral("%1: %2 px high, one line is %3")
                                               .arg(where(row))
                                               .arg(row->height())
                                               .arg(height));
            check(row->titleRect().left() < row->titleRect().right() &&
                      row->mapTo(this, QPoint(row->width(), 0)).x() <= width(),
                  QStringLiteral("%1: does not fit the sidebar").arg(where(row)));
        }
    }
    if (rows == 0)
        problems << QStringLiteral("no conversation rows to check");
    return problems;
}

} // namespace faifocode
