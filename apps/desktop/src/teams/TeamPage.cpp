#include "teams/TeamPage.h"
#include "app/PullRequestsPane.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoEmptyState.h"
#include "FaifoExpandableText.h"
#include "FaifoIcon.h"
#include "FaifoIcons.h"
#include "FaifoStyle.h"
#include "FaifoTokens.h"
#include "TeamLanguage.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamRepositorySettings.h"
#include "teams/TeamReviewSettings.h"
#include "teams/TeamTurnBudget.h"

#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace team_language = remote::team_language;
namespace {

using team_page::px;
using team_page::Text;

constexpr int kQueueBannerDevelopers = 4;
// The mock's page: a column of at most 1120, 42 from the sides, roomy from 860.
constexpr int kColumnWidth = 1120;
constexpr int kRoomyWidth = 860;
constexpr int kSideMargin = 42;
constexpr int kNarrowSideMargin = 20;

QString pausedReason(const QString& reason) {
    if (reason == QStringLiteral("budget"))
        return TeamPage::tr("The team used its automatic turns. Answer its decision or resume.");
    if (reason == QStringLiteral("empty_role"))
        return TeamPage::tr("A role has no member. Add one, then resume.");
    return TeamPage::tr("You paused it. Messages wait until you resume.");
}

} // namespace

TeamPage::~TeamPage() { flushDecisionAnswers(); }

TeamPage::TeamPage(TeamDirectory* teams, const QString& teamId, const QString& repository,
                   QWidget* parent)
    : QWidget(parent), teams_(teams), teamId_(teamId), repository_(repository),
      scroll_(new QScrollArea(this)) {
    decisionSaveTimer_ = new QTimer(this);
    decisionSaveTimer_->setSingleShot(true);
    decisionSaveTimer_->setInterval(250);
    connect(decisionSaveTimer_, &QTimer::timeout, this, &TeamPage::flushDecisionAnswers);
    setObjectName(QStringLiteral("teamPage"));
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    scroll_->setObjectName(QStringLiteral("teamPageScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    // The page fits its width; nothing is reached by scrolling sideways.
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll_, 3);
    pullRequestsTabs_ = new QTabWidget(this);
    pullRequestsTabs_->setObjectName(QStringLiteral("teamPullRequestsTabs"));
    pullRequestsTabs_->setDocumentMode(true);
    pullRequestsTabs_->setTabsClosable(true);
    pullRequestsPane_ = new PullRequestsPane(pullRequestsTabs_);
    pullRequestsTabs_->addTab(pullRequestsPane_, faifo::Icons::icon(u"pull-request"),
                              tr("Pull requests"));
    pullRequestsTabs_->hide();
    outer->addWidget(pullRequestsTabs_, 2);
    connect(pullRequestsTabs_, &QTabWidget::tabCloseRequested, this, [this] {
        pullRequestsTabs_->hide();
        if (auto* button = findChild<faifo::IconButton*>(QStringLiteral("teamPullRequestsButton")))
            button->setFocus();
    });
    // The directory reports every team, often several times while one frame of the daemon is
    // read: the page follows once those are handled, and only a change of its own team.
    connect(teams_, &TeamDirectory::changed, this, [this] {
        if (std::exchange(followPending_, true))
            return;
        QTimer::singleShot(0, this, [this] {
            followPending_ = false;
            followTeam();
        });
    });
    connect(teams_, &TeamDirectory::planningSupportChanged, this,
            [this] { rebuildSections({Section::Planning}); });
    // Sizes follow the zoom and the task table's colours the theme.
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            [this] { rebuild(); });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { rebuild(); });
    // T-23: the daemon's cleanup of worktrees moved on: its rows and summary are read again.
    connect(teams_, &TeamDirectory::storageChanged, this, [this](const QString& teamId) {
        if (teamId == teamId_)
            readStorage();
    });
    // The free space changes without the team: it is read again every minute. The daemon
    // walks a worktree only the first time it lists it, so this reads the volume alone.
    auto* storageTimer = new QTimer(this);
    storageTimer->setInterval(60 * 1000);
    connect(storageTimer, &QTimer::timeout, this, [this] { readStorage(); });
    storageTimer->start();
    rebuild();
    readUpdates();
}

QString TeamPage::commandKey(const QString& what) const { return TeamCommands::key(teamId_, what); }

void TeamPage::send(const QString& what, const QString& source, const QString& type,
                    QJsonObject payload) {
    payload.insert(QStringLiteral("team_id"), teamId_);
    // A refusal shows in the key's status label, the one bound when the answer comes.
    teams_->commands()->send(commandKey(what), source, type, payload);
}

void TeamPage::readUpdates() {
    readFor_ = teams_->team(teamId_).value_or(QJsonObject{});
    // Measuring walks the worktrees: with the team, only when its done tasks changed.
    if (const QString done = TeamPage::doneTasks(teams_->team(teamId_).value_or(QJsonObject{}));
        done != storageTasks_) {
        storageTasks_ = done;
        readStorage();
    }
    if (readPending_ || !teams_->team(teamId_))
        return;
    readPending_ = true;
    const QPointer<TeamPage> alive(this);
    // Once per burst of changes; team.get also notices a merge made outside the app.
    QTimer::singleShot(0, this, [this, alive] {
        if (!alive)
            return;
        teams_->request(QStringLiteral("team.get"), {{QStringLiteral("team_id"), teamId_}},
                        [alive](const QJsonObject& result, const QString& error) {
                            if (!alive)
                                return;
                            alive->readPending_ = false;
                            // The team this answer stored is read: it asks for no other read.
                            alive->readFor_ =
                                alive->teams_->team(alive->teamId_).value_or(QJsonObject{});
                            if (!error.isEmpty())
                                return;
                            QJsonArray updates = result.value(QStringLiteral("updates")).toArray();
                            const bool more =
                                result.value(QStringLiteral("updates_has_more")).toBool();
                            if (updates == alive->updates_ && more == alive->newestHaveMore_)
                                return;
                            alive->updates_ = updates;
                            alive->newestHaveMore_ = more;
                            alive->rebuildSections({Section::Updates});
                        });
    });
}

void TeamPage::readOlderUpdates() {
    if (olderPending_)
        return;
    qint64 oldest = 0;
    for (const QJsonArray* page : {&updates_, &olderUpdates_})
        for (const auto& value : *page) {
            const qint64 id = value.toObject().value(QStringLiteral("id")).toInteger();
            oldest = oldest == 0 ? id : qMin(oldest, id);
        }
    if (oldest <= 0)
        return;
    olderPending_ = true;
    const QPointer<TeamPage> alive(this);
    teams_->request(QStringLiteral("team.updates.list"),
                    {{QStringLiteral("team_id"), teamId_},
                     {QStringLiteral("before_id"), oldest},
                     {QStringLiteral("limit"), 50}},
                    [alive](const QJsonObject& result, const QString& error) {
                        if (!alive)
                            return;
                        alive->olderPending_ = false;
                        if (!error.isEmpty())
                            return;
                        for (const auto& value : result.value(QStringLiteral("updates")).toArray())
                            alive->olderUpdates_.append(value);
                        alive->olderHaveMore_ = result.value(QStringLiteral("has_more")).toBool();
                        alive->rebuildSections({Section::Updates});
                    });
}

QString TeamPage::memberName(const QJsonObject& team, const QString& sessionId) {
    const QJsonObject member = TeamDirectory::member(team, sessionId);
    if (member.isEmpty())
        return sessionId.isEmpty() ? tr("Unassigned") : sessionId;
    const QString number = member.value(QStringLiteral("number")).toString();
    const QString name = member.value(QStringLiteral("name")).toString();
    return number.isEmpty() ? name : QStringLiteral("%1 · #%2").arg(name, number);
}

bool TeamPage::roomy() const { return width() - 2 * px(kSideMargin) >= px(kRoomyWidth); }

int TeamPage::columnWidth() const {
    return qMin(width() - 2 * px(roomy() ? kSideMargin : kNarrowSideMargin), px(kColumnWidth));
}

bool TeamPage::compact() const { return columnWidth() < px(520); }

// The task filter sits beside the Tasks title as segments while both fit on the line.
bool TeamPage::filterFits() const { return segmentedWidth_ + px(220) <= columnWidth(); }

void TeamPage::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (roomy() != roomy_ || compact() != compact_ ||
        (segmentedWidth_ > 0 && filterFits() != segmented_))
        rebuild();
}

// The focused widget's own name, or its nearest named ancestor's and the part's place in it: a
// kit control keeps the focus on a part without a name. A decision's and a member's row carry
// their id.
TeamPage::FocusPlace TeamPage::focusPlace() const {
    QWidget* focused = content_ ? window()->focusWidget() : nullptr;
    if (!focused || !content_->isAncestorOf(focused))
        return {};
    QWidget* const part = focused;
    while (focused != content_ && focused->objectName().isEmpty())
        focused = focused->parentWidget();
    if (focused == content_)
        return {};
    FocusPlace place{.name = focused->objectName()};
    if (part != focused)
        place.part = static_cast<int>(focused->findChildren<QWidget*>().indexOf(part));
    const QWidget* scope = content_;
    for (QWidget* above = focused->parentWidget(); above != content_; above = above->parentWidget())
        if (above->objectName().contains(QLatin1Char('_'))) {
            place.row = above->objectName();
            scope = above;
            break;
        }
    place.index = static_cast<int>(scope->findChildren<QWidget*>(place.name).indexOf(focused));
    return place;
}

void TeamPage::restoreFocus(const FocusPlace& place) {
    if (place.index < 0)
        return;
    const QWidget* scope =
        place.row.isEmpty() ? content_ : content_->findChild<QWidget*>(place.row);
    const QList<QWidget*> same =
        scope ? scope->findChildren<QWidget*>(place.name) : QList<QWidget*>{};
    if (same.isEmpty()) {
        // What had the focus is gone, such as the decision just answered: the page keeps it,
        // where the arrows scroll and Tab goes on into the sections.
        scroll_->setFocus(Qt::OtherFocusReason);
        return;
    }
    QWidget* target = same.at(qMin(place.index, static_cast<int>(same.size()) - 1));
    // The same part of the rebuilt widget, when it still takes the keyboard there: a banner
    // does not act on a key, its button does.
    if (place.part >= 0) {
        const QList<QWidget*> parts = target->findChildren<QWidget*>();
        if (place.part < parts.size() && parts.at(place.part)->focusPolicy() != Qt::NoFocus)
            target = parts.at(place.part);
    }
    (target->isVisible() && target->isEnabled() ? target : scroll_)->setFocus(Qt::OtherFocusReason);
}

// A word the input method is still composing in a written answer lives only in its field: a
// rebuild would drop it, so it waits until the word is committed.
bool TeamPage::composingDraft() const {
    const auto* editor = content_ ? qobject_cast<QTextEdit*>(window()->focusWidget()) : nullptr;
    if (!editor || !content_->isAncestorOf(editor) || !editor->parentWidget() ||
        editor->parentWidget()->objectName() != QStringLiteral("teamDecisionOtherText"))
        return false;
    const QTextLayout* layout = editor->textCursor().block().layout();
    return layout && !layout->preeditAreaText().isEmpty();
}

QString TeamPage::teamLanguage() const {
    const auto team = teams_->team(teamId_);
    return team ? team->value(QStringLiteral("language")).toString() : QString{};
}

void TeamPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    team_language::setAmbient(teamLanguage(), this);
}

void TeamPage::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    team_language::clearAmbient(this);
}

void TeamPage::rebuild() {
    if (composingDraft()) {
        if (!rebuildDeferred_) {
            rebuildDeferred_ = true;
            QTimer::singleShot(200, this, [this] {
                rebuildDeferred_ = false;
                rebuild();
            });
        }
        return;
    }
    // T-56: the page speaks its team's language, and so do the menus and dialogs it opens.
    const QString language = teamLanguage();
    const team_language::Scope speaking(language);
    if (isVisible())
        team_language::setAmbient(language, this);
    const int position = scroll_->verticalScrollBar()->value();
    const FocusPlace focus = focusPlace();
    const QString currentTask =
        tasks_ && tasks_->currentRow() >= 0 && tasks_->item(tasks_->currentRow(), 0)
            ? tasks_->item(tasks_->currentRow(), 0)->text()
            : QString{};
    roomy_ = roomy();
    compact_ = compact();
    segmented_ = true;
    segmentedWidth_ = 0;
    tasks_ = nullptr;
    taskRows_ = nullptr;
    taskHint_ = nullptr;
    content_ = new QWidget;
    content_->setObjectName(QStringLiteral("teamPageContent"));
    auto* centred = new QHBoxLayout(content_);
    const int side = px(roomy_ ? kSideMargin : kNarrowSideMargin);
    centred->setContentsMargins(side, px(roomy_ ? 38 : 20), side, px(40));
    // A widget narrower than its cell is centred in it.
    column_ = new QWidget(content_);
    column_->setObjectName(QStringLiteral("teamPageColumn"));
    column_->setMaximumWidth(px(kColumnWidth));
    centred->addWidget(column_);
    layout_ = new QVBoxLayout(column_);
    layout_->setContentsMargins(0, 0, 0, 0);
    layout_->setSpacing(px(14));
    const auto team = teams_->team(teamId_);
    shown_ = team.value_or(QJsonObject{});
    sections_.fill(nullptr);
    if (!team)
        buildEmpty();
    else
        for (int section = 0; section < kSections; ++section)
            buildSection(static_cast<Section>(section), *team, section);
    layout_->addStretch();
    scroll_->setWidget(content_); // deletes the previous content
    // An update keeps the reader where it was.
    content_->adjustSize();
    scroll_->verticalScrollBar()->setValue(position);
    // And the keyboard where it was: the control that had the focus and the current task.
    if (tasks_ && !currentTask.isEmpty())
        for (int row = 0; row < tasks_->rowCount(); ++row)
            if (tasks_->item(row, 0)->text() == currentTask) {
                tasks_->setCurrentCell(row, 0);
                break;
            }
    // A written answer just opened takes the keyboard from Other, which is gone.
    if (draftFocus_) {
        draftFocus_->setFocus(Qt::OtherFocusReason);
        draftFocus_.clear();
    } else {
        restoreFocus(focus);
    }
}

// A section's title, what it counts, and at the right what acts on the whole section.
void TeamPage::addSection(const QString& title, const QString& count, const char* name,
                          QWidget* trailing) {
    auto* row = new QWidget(column_);
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, px(14), 0, 0);
    line->setSpacing(px(10));
    auto* label = new Text(title, row, Text::Fit::Elide);
    label->setObjectName(QLatin1String(name));
    label->setType(17, QFont::Medium);
    label->setAccessibleName(title);
    line->addWidget(label);
    auto* counted = new Text(count, row, Text::Fit::Elide);
    counted->setTone(QStringLiteral("text-secondary"));
    counted->setVisible(!count.isEmpty());
    line->addWidget(counted, 1);
    if (!count.isEmpty())
        row->setAccessibleName(QStringLiteral("%1, %2").arg(title, count));
    else
        line->addStretch(1);
    if (trailing) {
        trailing->setParent(row);
        line->addWidget(trailing);
    }
    layout_->addWidget(row);
}

void TeamPage::setConversationDirectory(team_goal::ConversationDirectory directory) {
    conversations_ = std::move(directory);
    rebuild();
}

void TeamPage::setPullRequests(const WorkspacePullRequests& snapshot) {
    hasOpenPullRequests_ = snapshot.hasOpen();
    if (auto* button = findChild<faifo::IconButton*>(QStringLiteral("teamPullRequestsButton")))
        setPullRequestButtonDot(button, hasOpenPullRequests_);
    pullRequestsPane_->setSnapshot(snapshot);
}

void TeamPage::openPullRequests() {
    pullRequestsTabs_->setCurrentWidget(pullRequestsPane_);
    pullRequestsTabs_->show();
}

bool TeamPage::pullRequestsVisible() const { return !pullRequestsTabs_->isHidden(); }

void TeamPage::buildHeading(const QJsonObject& team) {
    auto* row = new QWidget(column_);
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(px(16));
    auto* titles = new QVBoxLayout;
    titles->setSpacing(px(8));
    auto* eyebrow =
        new Text(team.value(QStringLiteral("paused")).toBool() ? tr("TEAM · PAUSED") : tr("TEAM"),
                 row, Text::Fit::Elide);
    eyebrow->setObjectName(QStringLiteral("teamPageEyebrow"));
    eyebrow->setTone(QStringLiteral("accent-text"));
    eyebrow->setType(12, QFont::Medium);
    eyebrow->setLetterSpacing(1.6);
    titles->addWidget(eyebrow);
    const QString name = team.value(QStringLiteral("name")).toString();
    auto* title = new Text(name, row);
    title->setObjectName(QStringLiteral("teamPageName"));
    title->setType(roomy_ ? 30 : 24, QFont::DemiBold);
    title->setAccessibleName(name);
    titles->addWidget(title);
    line->addLayout(titles, 1);
    auto* add = new faifo::Button(tr("Add member"), faifo::ButtonVariant::Secondary, row);
    add->setObjectName(QStringLiteral("teamPageAddMember"));
    add->setIcon(faifo::Icons::icon(u"plus"));
    const QString full = team_roles::fullReason(team);
    add->setEnabled(full.isEmpty());
    add->setToolTip(full);
    connect(add, &QAbstractButton::clicked, this, [this] { emit addMemberRequested(teamId_); });
    line->addWidget(add, 0, Qt::AlignTop);
    auto* pullRequests = makePullRequestsButton(row);
    setPullRequestButtonDot(pullRequests, hasOpenPullRequests_);
    connect(pullRequests, &QAbstractButton::clicked, this, [this] {
        openPullRequests();
        emit pullRequestsRequested();
    });
    line->addWidget(pullRequests, 0, Qt::AlignTop);
    auto* more = new faifo::IconButton(faifo::Icons::icon(u"more"), tr("Team actions"), row);
    more->setObjectName(QStringLiteral("teamPageMenu"));
    connect(more, &QAbstractButton::clicked, this,
            [this, more] { showMenu(more, *teams_->team(teamId_)); });
    line->addWidget(more, 0, Qt::AlignTop);
    layout_->addWidget(row);
    if (const QString goal = team.value(QStringLiteral("goal")).toString(); !goal.isEmpty()) {
        auto* purpose = team_goal::foldedGoal(
            goal, conversations_ ? conversations_() : QVariantList{}, column_);
        purpose->setExpanded(goalExpanded_);
        connect(purpose, &faifo::ExpandableText::expandedChanged, this,
                [this](const bool expanded) { goalExpanded_ = expanded; });
        connect(purpose, &faifo::ExpandableText::mentionActivated, this,
                &TeamPage::mentionRequested);
        // The goal whole, under the heading at the column's width (ADR 0114).
        layout_->addWidget(purpose);
    }

    // Where the team works, who merges, and how far it is.
    const QJsonArray tasks = team.value(QStringLiteral("tasks")).toArray();
    const int done = static_cast<int>(std::count_if(tasks.begin(), tasks.end(), [](auto value) {
        return value.toObject().value(QStringLiteral("state")).toString() == QStringLiteral("done");
    }));
    const QString branch = team.value(QStringLiteral("integration_branch")).toString();
    auto* facts = new QWidget(column_);
    facts->setObjectName(QStringLiteral("teamPageFacts"));
    auto* flow = new team_page::Flow(facts, px(18), px(6));
    QStringList spoken;
    const auto fact = [&](const QString& icon, const QString& value, const char* objectName,
                          const bool mono = false) {
        auto* chip = new QWidget(facts);
        auto* pair = new QHBoxLayout(chip);
        pair->setContentsMargins(0, 0, 0, 0);
        pair->setSpacing(px(6));
        if (!icon.isEmpty()) {
            auto* glyph = new faifo::Icon(icon, 13, chip);
            glyph->setColor(
                faifo::Tokens::color(u"text-muted", faifo::Appearance::instance().theme()));
            pair->addWidget(glyph);
        }
        auto* label = new Text(value, chip, Text::Fit::ElideMiddle);
        label->setObjectName(QLatin1String(objectName));
        label->setTone(QStringLiteral("text-secondary"));
        label->setType(mono ? 12 : 13, mono ? QFont::Medium : QFont::Normal, mono);
        pair->addWidget(label);
        flow->addWidget(chip);
        spoken.append(value);
    };
    const QString repository = team.value(QStringLiteral("repository")).toString();
    fact(QStringLiteral("folder"), QFileInfo(repository).fileName(), "teamPageRepository");
    // T-90: the folder's name is short; the whole path is one hover away.
    // The label manages its own tooltip while it elides, so the chip holds the path.
    if (auto* label = facts->findChild<QWidget*>(QStringLiteral("teamPageRepository")))
        label->parentWidget()->setToolTip(repository);
    fact(QStringLiteral("branch"), branch.isEmpty() ? tr("The current branch") : branch,
         "teamPageBranch", !branch.isEmpty());
    fact(QStringLiteral("pull-request"),
         team.value(QStringLiteral("merge_policy")).toString() == QStringLiteral("user")
             ? tr("You merge tasks")
             : tr("The leader merges tasks"),
         "teamPageMerges");
    fact(QStringLiteral("eye"), team_review::summary(team), "teamPageReview");
    fact(QStringLiteral("clock"), team_budget::usage(team), "teamPageTurns");
    if (!tasks.isEmpty())
        fact({}, tr("%1 of %2 tasks done").arg(done).arg(tasks.size()), "teamPageProgress");
    facts->setAccessibleName(spoken.join(QStringLiteral(", ")));
    layout_->addWidget(facts);
}

void TeamPage::showMenu(QWidget* anchor, const QJsonObject& team) {
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("teamPageActions"));
    auto* create = menu.addAction(faifo::Icons::icon(u"users"), tr("New team…"));
    const bool userMerges =
        team.value(QStringLiteral("merge_policy")).toString() == QStringLiteral("user");
    auto* merges =
        menu.addAction(userMerges ? tr("Let the leader merge tasks") : tr("Merge tasks myself"));
    const bool paused = team.value(QStringLiteral("paused")).toBool();
    auto* pause =
        menu.addAction(paused ? tr("Resume automatic turns") : tr("Pause automatic turns"));
    auto* budget = menu.addAction(faifo::Icons::icon(u"clock"), tr("Automatic turns…"));
    budget->setObjectName(QStringLiteral("teamPageTurnBudget"));
    auto* review = menu.addAction(faifo::Icons::icon(u"eye"), tr("Review…"));
    review->setObjectName(QStringLiteral("teamPageReview"));
    // T-90: where the team works; started tasks keep theirs.
    auto* repository = menu.addAction(faifo::Icons::icon(u"folder"), tr("Repository…"));
    repository->setObjectName(QStringLiteral("teamPageRepositorySettings"));
    // T-3: every member, or the ones left checked, moves to another provider.
    auto* provider = menu.addAction(faifo::Icons::icon(u"sparkles"), tr("Change provider…"));
    provider->setObjectName(QStringLiteral("teamPageChangeProvider"));
    // T-23: another reviewer, at any team size, up to the most a team has.
    const int reviewers = TeamDirectory::count(team, QStringLiteral("reviewer"));
    auto* reviewer =
        menu.addAction(faifo::Icons::icon(u"plus"), reviewers == 1   ? tr("Add a second reviewer…")
                                                    : reviewers == 2 ? tr("Add a third reviewer…")
                                                                     : tr("Add a reviewer…"));
    reviewer->setObjectName(QStringLiteral("teamPageAddReviewer"));
    reviewer->setEnabled(reviewers < team_roles::maximumReviewers);
    // Content preference only; the interface always stays English.
    QMenu* languages = menu.addMenu(tr("Content language"));
    languages->setObjectName(QStringLiteral("teamPageLanguage"));
    const QString language =
        team_language::orEnglish(team.value(QStringLiteral("language")).toString());
    for (const QString& code : team_language::supported()) {
        QAction* choice = languages->addAction(team_language::nativeName(code));
        choice->setObjectName(QStringLiteral("teamPageLanguage_") + code);
        choice->setData(code);
        choice->setCheckable(true);
        choice->setChecked(code == language);
    }
    menu.addSeparator();
    auto* remove = menu.addAction(faifo::Icons::icon(u"trash"), tr("Delete team…"));
    remove->setProperty(faifo::Style::kDangerProperty, true);
    merges->setObjectName(QStringLiteral("teamPageMergePolicy"));
    pause->setObjectName(QStringLiteral("teamPagePause"));
    remove->setObjectName(QStringLiteral("teamPageDelete"));
    // A change still on its way to the daemon is not offered again (TeamCommands).
    TeamCommands* commands = teams_->commands();
    commands->bind(merges, commandKey(QStringLiteral("merge_policy")));
    commands->bind(pause, commandKey(QStringLiteral("paused")));
    commands->bind(budget, commandKey(QStringLiteral("turn_budget")));
    commands->bind(review, commandKey(QStringLiteral("review")));
    commands->bind(repository, commandKey(QStringLiteral("repository")));
    commands->bind(provider, commandKey(QStringLiteral("provider")));
    commands->bind(remove, commandKey(QStringLiteral("delete")));
    commands->bind(languages->menuAction(), commandKey(QStringLiteral("language")));
    QAction* chosen = menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
    if (chosen == create)
        afterMenuCloses(this,
                        [this, repository = team.value(QStringLiteral("repository")).toString()] {
                            emit newTeamRequested(repository);
                        });
    else if (chosen == merges)
        send(QStringLiteral("merge_policy"), {}, QStringLiteral("team.update"),
             {{QStringLiteral("merge_policy"),
               userMerges ? QStringLiteral("leader") : QStringLiteral("user")}});
    else if (chosen == pause)
        send(QStringLiteral("paused"), QStringLiteral("menu"), QStringLiteral("team.update"),
             {{QStringLiteral("paused"), !paused}});
    else if (chosen == budget)
        afterMenuCloses(this, [this, team] { TeamTurnBudgetForm::present(this, teams_, team); });
    else if (chosen == review)
        afterMenuCloses(this, [this, team] { (void)teamReviewSettings(this, teams_, team); });
    else if (chosen == repository)
        afterMenuCloses(this, [this, team] { (void)teamRepositorySettings(this, teams_, team); });
    else if (chosen == provider)
        afterMenuCloses(this, [this] { emit changeProviderRequested(teamId_); });
    else if (chosen == reviewer)
        afterMenuCloses(this, [this] { emit addReviewerRequested(teamId_); });
    else if (chosen == remove)
        afterMenuCloses(this, [this, id = teamId_] { emit deleteRequested(id); });
    else if (chosen && chosen->parent() == languages && chosen->data().toString() != language)
        send(QStringLiteral("language"), {}, QStringLiteral("team.update"),
             {{QStringLiteral("language"), chosen->data().toString()}});
}

void TeamPage::startPlanning() {
    const auto team = teams_->team(teamId_);
    if (!team || team->value("planning").toBool() || team->value("planning_round").isObject() ||
        !teams_->isAvailable() || !teams_->planningSupported())
        return;
    const auto revision = team->value("revision").toInteger(-1);
    if (revision < 0)
        return;
    // Reuse the fence if the reply was lost, but never apply an old click to a new revision.
    if (planningStartFence_.value("expected_team_revision").toInteger(-1) != revision)
        planningStartFence_ = {{"expected_team_revision", revision},
                               {"request_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                               {"team_id", teamId_}};
    const QPointer<TeamPage> alive(this);
    teams_->commands()->send(commandKey(QStringLiteral("planning-start")), QStringLiteral("banner"),
                             QStringLiteral("team.planning.start"), planningStartFence_,
                             [alive](const QJsonObject&, const QString& error) {
                                 if (alive && !error.isEmpty())
                                     alive->readUpdates();
                             });
}

void TeamPage::buildPlanningEntry(const QJsonObject& team) {
    if (team.value("planning").toBool() || team.value("planning_round").isObject() ||
        team.value("repository").toString().isEmpty() ||
        team.value("integration_branch").toString().isEmpty())
        return;
    // TeamPage is backed by the authenticated local owner path. Agent roles use a
    // separate daemon entry point; no UI control supplies its own actor.
    if (!teams_->isAvailable() || !teams_->planningSupported())
        return;
    auto* banner =
        new faifo::Banner(faifo::BannerTone::Info, tr("Planning"),
                          tr("Open a new plan revision without changing running work."), column_);
    banner->setObjectName(QStringLiteral("teamPlanningEntry"));
    auto* start = banner->setAction(tr("Reopen Planning"));
    start->setObjectName(QStringLiteral("teamPlanningStart"));
    const auto key = commandKey(QStringLiteral("planning-start"));
    teams_->commands()->bind(start, key, QStringLiteral("banner"));
    connect(start, &QAbstractButton::clicked, this, &TeamPage::startPlanning);
    auto* status = new Text({}, column_);
    status->setObjectName(QStringLiteral("teamPlanningStartStatus"));
    status->setVisible(false);
    teams_->commands()->bindStatus(status, key);
    layout_->addWidget(banner);
    layout_->addWidget(status);
}

void TeamPage::buildPlanning(const QJsonObject& team) {
    if (team.value("planning_document_mode").toBool()) {
        buildPullRequestPlanning(team);
        return;
    }
    if (!teams_->isAvailable() &&
        (team.value("planning").toBool() || team.value("planning_round").isObject() ||
         team.value("last_merged_plan").isObject() || teams_->planningSupported())) {
        auto* offline = new faifo::Banner(
            faifo::BannerTone::Warning, tr("Planning is offline"),
            tr("Showing last known information. Reconnect to FaifoEngine to use Planning actions."),
            column_);
        offline->setObjectName(QStringLiteral("teamPlanningOffline"));
        layout_->addWidget(offline);
    }
    if (team.value(QStringLiteral("planning")).toBool() &&
        !team.value(QStringLiteral("planning_round")).isObject()) {
        auto* banner = new faifo::Banner(
            faifo::BannerTone::Info, tr("Planning with the leader"),
            tr("Agree on the plan in the leader's conversation. The leader creates tasks once "
               "you end planning."),
            column_);
        banner->setObjectName(QStringLiteral("teamPlanningBanner"));
        layout_->addWidget(banner);
        if (teams_->isAvailable()) {
            QAbstractButton* end = banner->setAction(tr("End planning"));
            end->setObjectName(QStringLiteral("teamPlanningEnd"));
            teams_->commands()->bind(end, commandKey(QStringLiteral("planning")),
                                     QStringLiteral("banner"));
            connect(end, &QAbstractButton::clicked, this, [this] {
                if (teams_->isAvailable())
                    send(QStringLiteral("planning"), QStringLiteral("banner"),
                         QStringLiteral("team.update"), {{QStringLiteral("planning"), false}});
            });
        }
    }
    if (teams_->isAvailable()) {
        const auto progress = TeamDirectory::planningProgress(team);
        if (!progress.text.isEmpty()) {
            auto* banner = new faifo::Banner(faifo::BannerTone::Info, progress.text, {}, column_);
            banner->setObjectName(QStringLiteral("teamPlanningProgress"));
            layout_->addWidget(banner);
        }
    }
    buildPlanningEntry(team);
    const auto activeRound = team.value("planning_round").toObject();
    const auto lastMerged = team.value("last_merged_plan").toObject();
    if (!activeRound.isEmpty())
        buildPlanningRound(team, activeRound);
    else if (!lastMerged.isEmpty())
        buildPlanningRound(team, lastMerged);
}

void TeamPage::buildBanners(const QJsonObject& team) {
    if (team.value(QStringLiteral("paused")).toBool()) {
        auto* banner = new faifo::Banner(
            faifo::BannerTone::Warning, tr("Automatic turns are paused"),
            pausedReason(team.value(QStringLiteral("paused_reason")).toString()), column_);
        banner->setObjectName(QStringLiteral("teamPausedBanner"));
        QAbstractButton* resume = banner->setAction(tr("Resume"));
        resume->setObjectName(QStringLiteral("teamPausedResume"));
        teams_->commands()->bind(resume, commandKey(QStringLiteral("paused")),
                                 QStringLiteral("banner"));
        connect(resume, &QAbstractButton::clicked, this, [this] {
            send(QStringLiteral("paused"), QStringLiteral("banner"), QStringLiteral("team.update"),
                 {{QStringLiteral("paused"), false}});
        });
        layout_->addWidget(banner);
    }
    if (!team.value(QStringLiteral("paused")).toBool() &&
        team.value(QStringLiteral("quiesced")).toBool()) {
        const bool completed = team.value(QStringLiteral("quiesced_reason")).toString() ==
                               QStringLiteral("tasks_done");
        auto* banner = new faifo::Banner(
            faifo::BannerTone::Info, tr("Team is idle"),
            completed ? tr("All tasks are done.")
                      : tr("The remaining tasks are waiting for an external event."),
            column_);
        banner->setObjectName(QStringLiteral("teamQuiescedBanner"));
        layout_->addWidget(banner);
    }
    const int developers = TeamDirectory::count(team, QStringLiteral("developer"));
    // T-23: a second reviewer takes the queue away, so the banner offers one until it is there.
    // A team without a reviewer chose to have its leader review.
    if (developers >= kQueueBannerDevelopers &&
        TeamDirectory::count(team, QStringLiteral("reviewer")) == 1) {
        auto* banner = new faifo::Banner(
            faifo::BannerTone::Info, tr("The reviewer is the queue"),
            tr("%1 developers share one reviewer, so finished tasks wait their turn. A second "
               "reviewer reviews another task at the same time; a second team, from the team's "
               "menu, gives the next developers their own.")
                .arg(developers),
            column_);
        banner->setObjectName(QStringLiteral("teamQueueBanner"));
        QAbstractButton* second = banner->setAction(tr("Add a second reviewer"));
        second->setObjectName(QStringLiteral("teamQueueAddReviewer"));
        connect(second, &QAbstractButton::clicked, this,
                [this] { emit addReviewerRequested(teamId_); });
        layout_->addWidget(banner);
    }
    buildDiskBanner();
}

void TeamPage::buildEmpty() {
    auto* empty = new faifo::EmptyState(
        QStringLiteral("users"), tr("No team here yet"),
        tr("A team is a leader, developers and a reviewer working toward one goal, each in its "
           "own worktree. The leader plans the tasks; the team asks you only when it needs a "
           "decision."),
        column_);
    empty->setObjectName(QStringLiteral("teamPageEmpty"));
    connect(empty->setAction(tr("New team…"), QStringLiteral("users")), &QAbstractButton::clicked,
            this, [this] { emit newTeamRequested(repository_); });
    layout_->addWidget(empty);
}

} // namespace faifocode
