#include "teams/NewTeamForm.h"

#include "agent/ProviderDisplay.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "TeamLanguage.h"
#include "teams/TeamAgentRules.h"
#include "teams/TeamCommands.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamEnterpriseNotice.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamMembersFields.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningWorkflow.h"
#include "teams/TeamReviewSettings.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QShortcut>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

using team_page::px;

constexpr int kCardWidth = 900;
constexpr int kGoalLines = 3;
constexpr int kRowGap = 12;
// With this many developers or fewer, one reviewer keeps up.
constexpr int kDevelopersPerReviewer = 3;

const QString leader = QStringLiteral("leader");
const QString developer = QStringLiteral("developer");
const QString reviewer = QStringLiteral("reviewer");
const QString name = QStringLiteral("name");
const QString goal = QStringLiteral("goal");
const QString turnBudget = QStringLiteral("turn_budget");

// One new team per repository at a time.
QString createKey(const QString& repository) {
    return TeamCommands::key(QStringLiteral("create"), repository);
}

QLabel* note(const char* objectName, const TeamFormText kind, QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setObjectName(QLatin1String(objectName));
    label->setWordWrap(true);
    styleTeamFormText(label, kind);
    label->hide();
    return label;
}

void showNote(QLabel* label, const QString& text) {
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

} // namespace

// Every control is made without a parent and joins the form in reading order, which is the order
// the keyboard follows.
NewTeamForm::NewTeamForm(TeamDirectory* teams, const QString& repository,
                         const QVariantList& models, team_goal::ConversationDirectory conversations,
                         QWidget* parent)
    : QWidget(parent), teams_(teams), repository_(repository), models_(models),
      name_(new faifo::TextField), goal_(new faifo::TextArea),
      goalEditor_(new TeamGoalEditor(goal_, std::move(conversations))) {
    setObjectName(QStringLiteral("newTeamForm"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    // Before anything is filled in: what a team costs, and what to use instead.
    layout->addWidget(teamEnterpriseNotice(this));

    name_->setObjectName(QStringLiteral("teamNameField"));
    name_->setAccessibleName(tr("Name"));
    name_->setPlaceholderText(tr("Checkout"));
    layout->addWidget(addField(name, new TeamField(tr("Name"), name_, true)));
    connect(name_, &QLineEdit::textChanged, this, [this] {
        if (errors_.contains(name) && !name_->text().trimmed().isEmpty())
            setError(name, {});
    });

    // The leader's main input: the whole width, and it grows as it fills.
    goal_->setMinimumLines(kGoalLines);
    auto* goalField = addField(goal, new TeamField(tr("Goal"), goal_, true));
    goalField->setInfo(tr("About the goal"),
                       tr("The leader breaks it into tasks and may ask the conversations it "
                          "mentions for context."));
    layout->addWidget(goalField);
    // ADR 0114: an unknown mention or a goal above the limit shows at once, before Create.
    connect(goalEditor_, &TeamGoalEditor::problemChanged, this, [this](const QString& problem) {
        fields_.value(goal)->setError(problem);
        if (problem.isEmpty())
            errors_.remove(goal);
    });

    layout->addWidget(settings());

    const team_agents::Defaults defaults = team_agents::defaults(models_, fullAccess());
    singleProvider_ = defaults.singleProvider;
    agents_.insert(leader, defaults.leader);
    agents_.insert(developer, defaults.developer);
    agents_.insert(reviewer, defaults.reviewer);
    members_ = new TeamMembersFields;
    layout->addWidget(members_);
    for (const QString& role : {leader, developer, reviewer})
        members_->setAgentText(role, team_agents::label(models_, agents_.value(role)));
    const auto limits = [this] {
        members_->setLimitsSupported(teams_->contextLimitsSupported());
        members_->setHandoverSupported(teams_->handoverLimitSupported());
        members_->setLeaderAfterPlanning(teams_->leaderAfterPlanningSupported());
    };
    limits();
    connect(teams_, &TeamDirectory::contextLimitsSupportChanged, this, limits);
    connect(members_, &TeamMembersFields::agentRequested, this, &NewTeamForm::chooseAgent);
    // Full access decides who may review without Claude.
    connect(permissions_, &QComboBox::currentIndexChanged, this, &NewTeamForm::followDefaults);
    connect(members_, &TeamMembersFields::countChanged, this, [this] {
        advise();
        emit memberCountChanged(memberCount());
    });
    hint_ = note("teamDialogHint", TeamFormText::Caption, this);
    layout->addWidget(hint_);
    error_ = note("teamDialogError", TeamFormText::Error, this);
    layout->addWidget(error_);
    // Spare height stays under the form instead of between its fields.
    layout->addStretch(1);
    const auto space = [layout] { layout->setSpacing(px(kRowGap)); };
    space();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, space);
    advise();
}

TeamField* NewTeamForm::addField(const QString& key, TeamField* field) {
    fields_.insert(key, field);
    return field;
}

// The short fields. What each one leaves to the user before the team exists (merging,
// permissions) stays in view; the rest is behind an info button.
QWidget* NewTeamForm::settings() {
    auto* block = new QWidget;
    block->setObjectName(QStringLiteral("teamSettingsGrid"));
    auto* grid = new TeamFieldGrid(block);

    branch_ = new faifo::TextField;
    branch_->setObjectName(QStringLiteral("teamIntegrationBranchField"));
    branch_->setAccessibleName(tr("Integration branch"));
    auto* branch = addField(QStringLiteral("integration_branch"),
                            new TeamField(tr("Integration branch"), branch_, true));
    branch->setHelp(tr("Reviewed tasks merge here; only you merge it onward."));
    grid->add(branch);

    // A content preference only: neither the OS nor typing into Goal changes UI language.
    namespace team_language = remote::team_language;
    language_ = new faifo::Select;
    language_->setObjectName(QStringLiteral("teamLanguage"));
    language_->setAccessibleName(tr("Language"));
    for (const QString& code : team_language::supported())
        language_->addItem(team_language::nativeName(code), code);
    language_->setCurrentIndex(language_->findData(team_language::automatic));
    auto* language =
        addField(QStringLiteral("language"), new TeamField(tr("Language"), language_, false));
    language->setHelp(tr("For the team page, updates and decisions."));
    language->setInfo(tr("About the language"),
                      tr("Used when the prompt does not say which language to write in. The "
                         "interface stays English."));
    grid->add(language);

    // What the leader and the developers may do without asking, as the composer's Mode
    // lists it. The reviewer is not in it: a review is always read-only.
    permissions_ = new faifo::Select;
    permissions_->setObjectName(QStringLiteral("teamPermissions"));
    permissions_->setAccessibleName(tr("Permissions"));
    permissions_->addItem(tr("Read only"), QStringLiteral("read-only"));
    permissions_->addItem(tr("Workspace"), QStringLiteral("ask"));
    permissions_->addItem(tr("Full access"), QStringLiteral("full"));
    permissions_->setCurrentIndex(1);
    auto* permissions = addField(QStringLiteral("permissions"),
                                 new TeamField(tr("Permissions"), permissions_, false));
    permissions->setObjectName(QStringLiteral("teamPermissionsRow"));
    permissions->setInfo(tr("About permissions"),
                         tr("Change it for one member in its conversation. A Codex reviewer needs "
                            "Full access."));
    connect(permissions_, &QComboBox::currentIndexChanged, this, &NewTeamForm::describePermissions);
    describePermissions();
    grid->add(permissions, 2);

    review_ = new TeamReviewFields(team_review::standardRounds, team_review::board);
    review_->setUnlimitedSupported(teams_->reviewUnlimitedSupported());
    connect(teams_, &TeamDirectory::reviewUnlimitedSupportChanged, this,
            [this] { review_->setUnlimitedSupported(teams_->reviewUnlimitedSupported()); });
    grid->add(review_, 2);

    merges_ = new faifo::SegmentedControl({tr("The leader"), tr("Me")});
    merges_->setObjectName(QStringLiteral("teamMerges"));
    merges_->setAccessibleName(tr("Merges tasks"));
    auto* merges =
        addField(QStringLiteral("merges"), new TeamField(tr("Merges tasks"), merges_, false));
    connect(merges_, &faifo::SegmentedControl::currentChanged, this, &NewTeamForm::describeMerges);
    describeMerges();
    grid->add(merges);

    budget_ = new TeamTurnBudgetInput(tr("Automatic turns"));
    budget_->field()->setObjectName(QStringLiteral("teamTurnBudgetField"));
    auto* budget = addField(turnBudget, new TeamField(tr("Automatic turns"), budget_, false));
    describeBudget();
    budget->setInfo(tr("About automatic turns"),
                    tr("Turns members start on their own before the team asks you to continue. "
                       "New teams start from Settings → Teams."));
    team_budget::readGlobal(teams_, this, [this](const int value) {
        // What the user chose meanwhile wins over the value read.
        if (!budget_->isModified())
            budget_->setBudget(value);
        describeBudget();
    });
    const auto recheck = [this] {
        if (errors_.contains(turnBudget))
            setError(turnBudget, budget_->error());
        describeBudget();
    };
    connect(budget_, &TeamTurnBudgetInput::edited, this, recheck);
    connect(budget_, &TeamTurnBudgetInput::limitChosen, this, recheck);
    grid->add(budget);

    planning_ = new faifo::Checkbox(tr("Plan with the leader first"));
    planning_->setObjectName(QStringLiteral("teamPlanningFirst"));
    planningCheck_ = new TeamCheck(planning_, {});
    connect(teams_, &TeamDirectory::planningSupportChanged, this, &NewTeamForm::describePlanning);
    grid->add(planningCheck_, 2);

    // The two workflows sit under the checkbox they belong to.
    planningWorkflowField_ = new QWidget;
    auto* indent = new QVBoxLayout(planningWorkflowField_);
    indent->setContentsMargins(team_page::px(24), 0, 0, 0);
    planningWorkflow_ = new team_planning::WorkflowCards(planningWorkflowField_);
    planningWorkflow_->setObjectName("teamPlanningWorkflow");
    planningWorkflow_->setAccessibleName(tr("Planning workflow"));
    indent->addWidget(planningWorkflow_);
    grid->add(planningWorkflowField_, 4);
    connect(planning_, &QAbstractButton::toggled, this, &NewTeamForm::describePlanning);
    describePlanning();

    requirements_ = new faifo::Checkbox(tr("The leader also writes the requirements"));
    requirements_->setObjectName(QStringLiteral("teamLeaderWritesRequirements"));
    requirements_->setChecked(true);
    grid->add(new TeamCheck(requirements_,
                            tr("Off: a separate conversation writes the acceptance criteria.")),
              2);
    return block;
}

faifo::TextField* NewTeamForm::budgetField() const { return budget_->field(); }

void NewTeamForm::describeBudget() {
    fields_.value(turnBudget)
        ->setHelp(budget_->noLimit()->isChecked() ? tr("The team never pauses for its turns.")
                                                  : tr("Then the team asks to continue."));
}

int NewTeamForm::memberCount() const { return members_->total(); }

faifo::Select* NewTeamForm::developerCount() const {
    return members_->findChild<faifo::Select*>(QStringLiteral("teamDeveloperCount"));
}

faifo::Button* NewTeamForm::agentButton(const QString& role) const {
    return members_->agentButton(role);
}

void NewTeamForm::setAgent(const QString& role, const TeamAgent& agent) {
    agents_.insert(role, agent);
    chosen_.insert(role);
    members_->setAgentText(role, team_agents::label(models_, agent));
    if (errors_.contains(role))
        setError(role, {});
    advise();
}

void NewTeamForm::setModels(const QVariantList& models) {
    if (models == models_)
        return;
    models_ = models;
    followDefaults();
    emit modelsChanged(models_);
}

bool NewTeamForm::fullAccess() const {
    return permissions_->currentData().toString() == QStringLiteral("full");
}

void NewTeamForm::followDefaults() {
    team_agents::follow(agents_, chosen_, models_, fullAccess());
    singleProvider_ = team_agents::defaults(models_, fullAccess()).singleProvider;
    for (auto it = agents_.cbegin(); it != agents_.cend(); ++it) {
        members_->setAgentText(it.key(), team_agents::label(models_, it.value()));
        if (!it.value().isEmpty() && errors_.contains(it.key()))
            setError(it.key(), {});
    }
    advise();
}

void NewTeamForm::chooseAgent(const QString& role) {
    const QPointer<NewTeamForm> alive(this);
    auto* dialog = TeamAgentChooser::present(
        window(), team_roles::label(role), models_, agents_.value(role),
        role != reviewer ? AgentChoice::member
        : permissions_->currentData().toString() == QStringLiteral("full")
            ? AgentChoice::fullAccessReviewer
            : AgentChoice::reviewer,
        [alive, role](const TeamAgent& agent) {
            if (alive)
                alive->setAgent(role, agent);
        },
        role == leader      ? TeamAgentRole::leader
        : role == developer ? TeamAgentRole::developer
                            : TeamAgentRole::reviewer);
    auto* chooser = dialog->findChild<TeamAgentChooser*>();
    connect(this, &NewTeamForm::modelsChanged, chooser,
            [this, chooser, role](const QVariantList& models) {
                chooser->followModels(models, agents_.value(role));
            });
}

void NewTeamForm::describeMerges() {
    fields_.value(QStringLiteral("merges"))
        ->setHelp(merges_->currentIndex() == 1 ? tr("The team asks you before each merge.")
                                               : tr("After each task passes review."));
}

void NewTeamForm::describePermissions() {
    const QString policy = permissions_->currentData().toString();
    const QString what = policy == QStringLiteral("read-only")
                             ? tr("Inspect files; stays in plan mode.")
                         : policy == QStringLiteral("full") ? tr("Skip permission prompts.")
                                                            : tr("Edit project files; asks before "
                                                                 "commands.");
    fields_.value(QStringLiteral("permissions"))
        ->setHelp(what + QLatin1Char(' ') +
                  tr("For the leader and the developers; a Claude reviewer stays read-only."));
}

// How the plan ends depends on what the engine can do.
void NewTeamForm::describePlanning() {
    planningWorkflowField_->setVisible(planning_->isChecked() && teams_->planningSddSupported());
    planningCheck_->setDescription(
        teams_->planPullRequestSupported() ? tr("Tasks start after you merge the plan.")
        : teams_->planDocumentSupported()  ? tr("The leader drafts a Markdown plan with you.")
        : teams_->planningSupported() ? tr("You agree on the plan before the leader creates tasks.")
                                      : tr("The leader creates no tasks until you end planning."));
}

void NewTeamForm::advise() {
    const int reviewers = members_->reviewers();
    QString advice;
    if (reviewers == 1 && members_->developers() > kDevelopersPerReviewer)
        advice = tr("One reviewer keeps up with two or three developers; with more, reviews "
                    "queue. A second reviewer shortens the queue.");
    else if (reviewers > 1)
        advice = tr("Each task in review goes to one of the reviewers, so %1 tasks are reviewed "
                    "at the same time.")
                     .arg(reviewers);
    else if (singleProvider_)
        advice = tr("Everything runs on one provider. A second provider gives a more "
                    "independent review.");
    else if (reviewers == 1 && !agents_.value(reviewer).isEmpty() &&
             agents_.value(reviewer).provider == agents_.value(developer).provider)
        advice = tr("Developers on another provider than the reviewer get a more independent "
                    "review.");
    showNote(hint_, advice);
}

QJsonObject NewTeamForm::payload() const {
    QJsonObject developers = agents_.value(developer).json();
    developers.insert(QStringLiteral("count"), members_->developers());
    int budget = team_budget::standard;
    (void)budget_->error(&budget);
    QJsonObject result{{QStringLiteral("repository"), repository_},
                       {QStringLiteral("name"), name_->text().trimmed()},
                       {QStringLiteral("merge_policy"), merges_->currentIndex() == 1
                                                            ? QStringLiteral("user")
                                                            : QStringLiteral("leader")},
                       {QStringLiteral("execution_policy"), permissions_->currentData().toString()},
                       // Choosing Full access here is the acknowledgement, as in the composer.
                       {QStringLiteral("risk_acknowledged"),
                        permissions_->currentData().toString() == QStringLiteral("full")},
                       {QStringLiteral("leader_writes_requirements"), requirements_->isChecked()},
                       {QStringLiteral("planning"), planning_->isChecked()},
                       {QStringLiteral("turn_budget"), budget},
                       {QStringLiteral("max_rounds"), review_->rounds()},
                       {QStringLiteral("review_place"), review_->place()},
                       {QStringLiteral("developer_fixes_minor"), review_->developerFixesMinor()},
                       {QStringLiteral("language"), language_->currentData().toString()}};
    if (teams_->planPullRequestSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("pull_request"));
    else if (teams_->planDocumentSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("document"));
    else if (teams_->planningSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("rounds"));
    if (planning_->isChecked())
        teams_->addPlanningWorkflow(result, planningWorkflow_->workflow());
    QJsonObject plan{{QStringLiteral("leader"), agents_.value(leader).json()},
                     {QStringLiteral("developers"), developers}};
    // T-23: two or more reviewers go as "reviewers", all on the reviewer's agent; one stays
    // "reviewer". None goes as an empty "reviewers": the leader reviews.
    const QJsonObject reviewing = agents_.value(reviewer).json();
    if (members_->reviewers() == 1) {
        plan.insert(QStringLiteral("reviewer"), reviewing);
    } else {
        QJsonArray reviewers;
        for (int index = 0; index < members_->reviewers(); ++index)
            reviewers.append(reviewing);
        plan.insert(QStringLiteral("reviewers"), reviewers);
    }
    result.insert(QStringLiteral("plan"), plan);
    const QJsonObject limits = members_->limits();
    for (auto it = limits.begin(); it != limits.end(); ++it)
        result.insert(it.key(), it.value());
    if (const QString text = goal_->text().trimmed(); !text.isEmpty())
        result.insert(goal, text);
    if (const QString branch = branch_->text().trimmed(); !branch.isEmpty())
        result.insert(QStringLiteral("integration_branch"), branch);
    return result;
}

void NewTeamForm::setError(const QString& key, const QString& message) {
    if (message.isEmpty())
        errors_.remove(key);
    else
        errors_.insert(key, message);
    if (key == turnBudget)
        budget_->setProblem(message);
    if (TeamField* field = fields_.value(key))
        field->setError(message);
    else if (key.isEmpty())
        showNote(error_, message);
    else
        members_->setAgentError(key, message);
}

void NewTeamForm::clearErrors() {
    const QStringList keys = errors_.keys();
    for (const QString& key : keys)
        setError(key, {});
}

bool NewTeamForm::validate() {
    clearErrors();
    if (name_->text().trimmed().isEmpty())
        setError(name, tr("Name the team."));
    if (const QString problem = goalEditor_->problem(); !problem.isEmpty())
        setError(goal, problem);
    if (const QString budget = budget_->error(); !budget.isEmpty())
        setError(turnBudget, budget);
    const bool reviewers = members_->reviewers() > 0;
    for (const QString& role : {leader, developer, reviewer})
        if ((role != reviewer || reviewers) && agents_.value(role).isEmpty())
            setError(role, role == reviewer ? tr("The reviewer needs Claude. Set up Claude in "
                                                 "Settings → Agents.")
                                            : tr("Choose an agent."));
    // faifocode#295: the daemon refuses it too; say it on the row before asking.
    const bool fullAccess = this->fullAccess();
    const QString reviewerProvider = agents_.value(reviewer).provider;
    if (reviewers && team_agents::reviewsWithFullAccess(reviewerProvider) && !fullAccess)
        setError(reviewer, tr("%1 can review only with Full access.")
                               .arg(provider_display::name(reviewerProvider)));
    // With no reviewer the leader reviews, so it needs an agent that can.
    const QString leaderProvider = agents_.value(leader).provider;
    if (!reviewers && !leaderProvider.isEmpty() && leaderProvider != QStringLiteral("claude") &&
        (!team_agents::reviewsWithFullAccess(leaderProvider) || !fullAccess))
        setError(leader, tr("With no reviewer the leader reviews: it needs Claude, or "
                            "Codex, Antigravity or Grok Build with Full access."));
    // Goes to the first wrong limit; a field above it takes the focus back.
    const bool limits = members_->checkLimits();
    if (limits && errors_.isEmpty())
        return true;
    revealError();
    return false;
}

void NewTeamForm::revealError() {
    QWidget* control = nullptr;
    QWidget* whole = nullptr;
    for (const QString& key : {name, goal, turnBudget})
        if (!control && errors_.contains(key)) {
            whole = fields_.value(key);
            control = key == goal ? goal_->editor() : fields_.value(key)->control();
        }
    if (!control)
        for (const QString& role : {leader, developer, reviewer}) {
            TeamContextLimitField* limit = members_->limit(role);
            if (!control && errors_.contains(role))
                control = members_->agentButton(role);
            else if (!control && !limit->error().isEmpty())
                control = limit->field();
            // The words are under the row.
            if (control && !whole)
                whole = members_->note(role);
        }
    if (!control && errors_.contains({}))
        whole = error_;
    if (!control && !whole)
        return;
    if (control)
        control->setFocus();
    if (!scroll_)
        return;
    // After the body has fitted the error's own lines, which it does on the next events.
    QTimer::singleShot(0, this,
                       [this, said = QPointer<QWidget>(whole), typed = QPointer<QWidget>(control)] {
                           for (QWidget* target : {said.data(), typed.data()})
                               if (scroll_ && target)
                                   scroll_->ensureWidgetVisible(target, 0, px(12));
                       });
}

void NewTeamForm::showErrors(const QJsonObject& refusal) {
    const QString role = refusal.value(QStringLiteral("role")).toString();
    const QString message = refusal.value(QStringLiteral("error_message")).toString();
    // The team's own name has no role; the daemon names it "The team" (TeamRules validName).
    const bool aboutName = role.isEmpty() && message.contains(QStringLiteral("The team")) &&
                           message.contains(QStringLiteral("name"));
    const bool aboutBudget = message.startsWith(QStringLiteral("Automatic turns"));
    const bool aboutGoal = message.startsWith(QStringLiteral("The goal"));
    setError(agents_.contains(role) ? role
             : aboutName            ? name
             : aboutBudget          ? turnBudget
             : aboutGoal            ? goal
                                    : QString{},
             message);
    revealError();
}

void NewTeamForm::submit(std::function<void(const QJsonObject& team)> created) {
    if (!validate())
        return;
    if (teams_->commands()->isPending(createKey(repository_)))
        return;
    const QPointer<NewTeamForm> alive(this);
    setEnabled(false);
    // Sent once: Create waits for the daemon (TeamCommands).
    teams_->commands()->send(
        createKey(repository_), {}, QStringLiteral("team.create"), payload(),
        [alive, created = std::move(created)](const QJsonObject& result, const QString& error) {
            if (alive)
                alive->setEnabled(true);
            if (!error.isEmpty()) {
                if (!alive)
                    return;
                QJsonObject refusal = result;
                if (!refusal.contains(QStringLiteral("error_message")))
                    refusal.insert(QStringLiteral("error_message"), error);
                alive->showErrors(refusal);
                return;
            }
            // Also when the form was closed meanwhile: the team is there.
            if (created)
                created(result.value(QStringLiteral("team")).toObject());
        });
}

QString NewTeamForm::hint() const { return hint_->isHidden() ? QString{} : hint_->text(); }

faifo::Dialog* NewTeamForm::present(QWidget* anchor, TeamDirectory* teams,
                                    const QString& repository, const QVariantList& models,
                                    std::function<void(const QJsonObject& team)> created,
                                    team_goal::ConversationDirectory conversations) {
    const QString folder = QFileInfo(repository).fileName();
    auto* dialog = new faifo::Dialog(
        folder.isEmpty() ? tr("New team") : tr("New team in %1").arg(folder), anchor);
    dialog->setObjectName(QStringLiteral("newTeamDialog"));
    // The kit's dialog hides when it finishes; this one is made for one team.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* form = new NewTeamForm(teams, repository, models, std::move(conversations));
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    dialog->setBody(scroll);
    dialog->setCardWidth(kCardWidth);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* create = dialog->addButton({}, faifo::ButtonVariant::Primary);
    create->setObjectName(QStringLiteral("teamCreateButton"));
    teams->commands()->bind(create, createKey(repository));
    const auto label = [create](const int count) {
        create->setText(tr("Create with %1 members").arg(count));
    };
    label(form->memberCount());
    QObject::connect(form, &NewTeamForm::memberCountChanged, create, label);
    QObject::connect(
        create, &QAbstractButton::clicked, dialog,
        [open = QPointer(dialog), window = QPointer(anchor), form, created = std::move(created)] {
            form->submit([open, window, created](const QJsonObject& team) {
                if (window && created)
                    created(team);
                if (open)
                    open->accept();
            });
        });
    // Return starts a new line in the goal; Cmd/Ctrl+Return creates the team from anywhere in
    // the form, as the button does.
    for (const QKeySequence& keys :
         {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
        auto* shortcut = new QShortcut(keys, dialog);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(shortcut, &QShortcut::activated, create, [create] {
            if (create->isEnabled())
                create->click();
        });
    }
    dialog->open();
    form->scroll_ = scroll;
    team_dialogs::keepFitted(dialog, scroll, form);
    form->nameField()->setFocus();
    return dialog;
}

} // namespace faifocode
