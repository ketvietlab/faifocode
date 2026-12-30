#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "FaifoTokens.h"
#include "workspace/SidebarFilterText.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryListDetail.h"
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
namespace faifocode {
void SidebarRepositoryList::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (filterEmpty_ && event->size().width() != event->oldSize().width())
        applyPresentation();
}
void SidebarRepositoryList::setFilterText(const QString& text) {
    if (filterText_ == text)
        return;
    filterText_ = text;
    // The normal tree only builds its preview rows. Materialize matching history through the
    // existing per-group diff, rather than building every hidden conversation while typing.
    presentGroups(repositories_);
}
QSet<QString>
SidebarRepositoryList::listedConversationIds(const SidebarRepository& repository) const {
    const QString query = filterText_.trimmed();
    if (query.isEmpty())
        return sidebar_list::previewedConversationIds(
            repository.conversations, showAllPaths_.contains(repository.path), revealedIds_);
    const bool repositoryMatch = repository.name.contains(query, Qt::CaseInsensitive) ||
                                 repository.path.contains(query, Qt::CaseInsensitive);
    QSet<QString> ids;
    for (const QVariant& value : repository.conversations) {
        const auto conversation = value.toMap();
        // An owner is built for a match among the conversations its agents started.
        if (repositoryMatch ||
            sidebar_list::anyListed(conversation, [&query](const QVariantMap& listed) {
                return listed.value(QStringLiteral("title"))
                    .toString()
                    .contains(query, Qt::CaseInsensitive);
            }))
            ids.insert(conversation.value(QStringLiteral("id")).toString());
    }
    return ids;
}
bool SidebarRepositoryList::hasFilterMatches() const { return filterMatches_; }
void SidebarRepositoryList::setEmptyNoticeShown(const bool shown) {
    if (emptyNoticeShown_ == shown)
        return;
    emptyNoticeShown_ = shown;
    if (!filterText_.trimmed().isEmpty())
        applyPresentation();
}
// Filtering only changes the shown tree. The full model, pins, selection and saved folds stay
// intact, and both local and selected-machine projections take this same path on every refresh.
void SidebarRepositoryList::applyFilter() {
    const auto& appearance = faifo::Appearance::instance();
    auto palette = filterEmpty_->palette();
    palette.setColor(QPalette::WindowText, faifo::Tokens::color(u"text-muted", appearance.theme()));
    filterEmpty_->setPalette(palette);
    filterEmpty_->setMargin(qRound(appearance.scaled(8)));
    auto font = filterEmpty_->font();
    font.setPixelSize(qRound(appearance.scaled(12)));
    filterEmpty_->setFont(font);
    const QString query = filterText_.trimmed();
    filterEmpty_->hide();
    filterMatches_ = true;
    if (query.isEmpty())
        return;
    bool any = false;
    for (qsizetype i = 0; i < groups_.size(); ++i) {
        const auto& repository = repositories_.at(i);
        auto* group = groups_.at(i);
        const bool repositoryMatch = repository.name.contains(query, Qt::CaseInsensitive) ||
                                     repository.path.contains(query, Qt::CaseInsensitive);
        auto* held = group->findChild<faifo::SidebarTreeGuide*>(
            QStringLiteral("productRepositoryHeld"), Qt::FindDirectChildrenOnly);
        const auto direct = held->findChildren<faifo::SidebarRow*>(
            QStringLiteral("productConversationButton"), Qt::FindDirectChildrenOnly);
        for (auto* row : direct)
            row->setVisible(repositoryMatch || row->text().contains(query, Qt::CaseInsensitive));
        const auto folders = held->findChildren<QWidget*>(QStringLiteral("productTeamFolder"),
                                                          Qt::FindDirectChildrenOnly);
        for (auto* folder : folders)
            for (auto* row : folder->findChildren<faifo::SidebarRow*>())
                row->setVisible(repositoryMatch ||
                                row->text().contains(query, Qt::CaseInsensitive));
        // Shows the owners of matching children, so the counts below take them.
        filterAgentChildren(group, query, repositoryMatch);
        int conversations = 0;
        for (auto* row : direct)
            conversations += row->isHidden() ? 0 : 1;
        if (auto* section = held->findChild<faifo::SidebarSectionLabel*>(
                QStringLiteral("productConversationsSection"), Qt::FindDirectChildrenOnly)) {
            section->setCount(conversations);
            section->setVisible(conversations > 0);
        }
        bool hasContent = conversations > 0;
        for (auto* folder : folders) {
            filterMembers(folder);
            int members = 0;
            for (auto* row : folder->findChildren<faifo::SidebarRow*>())
                members += row->isHidden() ? 0 : 1;
            const bool match = repositoryMatch || members > 0;
            folder->setVisible(match);
            hasContent = hasContent || match;
            auto* branch = folder->findChild<faifo::SidebarTeamBranch*>(
                QStringLiteral("productTeamFolderHeader"), Qt::FindDirectChildrenOnly);
            branch->setExpanded(true);
            // The guide is the container of the team's conversation rows.
            auto* guide = folder->findChild<faifo::SidebarTreeGuide*>(
                QStringLiteral("productTeamMembers"), Qt::FindDirectChildrenOnly);
            guide->setVisible(members > 0);
        }
        if (auto* more =
                held->findChild<QPushButton*>(QStringLiteral("productShowMoreConversations")))
            more->hide();
        const bool match = repositoryMatch || hasContent;
        group->setVisible(match);
        headers_.at(i)->setExpanded(hasContent);
        held->setVisible(hasContent);
        any = any || match;
    }
    filterMatches_ = any;
    filterEmpty_->setVisible(!any && emptyNoticeShown_);
}
} // namespace faifocode
