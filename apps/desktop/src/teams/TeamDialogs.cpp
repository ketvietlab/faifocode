#include "teams/TeamDialogs.h"

#include "agent/ProviderDisplay.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "TeamLanguage.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDeveloperRows.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamEnterpriseNotice.h"
#include "teams/TeamMenus.h"
#include "teams/TeamReviewSettings.h"
#include "teams/TeamTurnBudget.h"

#include <QButtonGroup>
#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QShortcut>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

// The keys of the dialogs' commands (TeamCommands): one new team per repository and one
// added developer per team at a time.
QString createKey(const QString& repository) {
    return TeamCommands::key(QStringLiteral("create"), repository);
}
QString addKey(const QJsonObject& team) {
    return TeamCommands::key(team.value(QStringLiteral("id")).toString(),
                             QStringLiteral("members/add"));
}

QString tr(const char* text) { return QCoreApplication::translate("TeamDialogs", text); }

constexpr int kDefaultDevelopers = 2;

// The segments of a count: "1" to "10" developers, "0" to "3" reviewers.
QStringList counts(const int from, const int to) {
    QStringList labels;
    for (int value = from; value <= to; ++value)
        labels.append(QString::number(value));
    return labels;
}
constexpr int kQueueHintDevelopers = 3;
const QString leader = QStringLiteral("leader");
const QString developer = QStringLiteral("developer");
const QString reviewer = QStringLiteral("reviewer");

QLabel* note(QWidget* parent, const char* name) {
    auto* label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setWordWrap(true);
    label->setVisible(false);
    return label;
}

void showNote(QLabel* label, const QString& text) {
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

// An agent's label as wide as its button allows; the whole label stays in the tooltip. A
// faifo::Button is as wide as its text, so a long model name used to push the form past the card.
class FittedLabel final : public QObject {
  public:
    FittedLabel(faifo::Button* button, QString text) : QObject(button), button_(button) {
        button->setMinimumWidth(80);
        button->setSizePolicy(QSizePolicy::Ignored, button->sizePolicy().verticalPolicy());
        button->installEventFilter(this);
        setText(std::move(text));
    }

    void setText(QString text) {
        text_ = std::move(text);
        button_->setToolTip(text_);
        fit();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == button_ &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Show))
            fit();
        return false;
    }

  private:
    void fit() {
        const QFontMetrics metrics(button_->font());
        // What the button adds around its text, measured on the text it shows now.
        const int chrome = button_->sizeHint().width() - metrics.horizontalAdvance(button_->text());
        const int room = button_->width() - chrome;
        const QString shown = !button_->isVisible() || metrics.horizontalAdvance(text_) <= room
                                  ? text_
                                  : metrics.elidedText(text_, Qt::ElideRight, qMax(0, room));
        if (shown != button_->text())
            button_->setText(shown);
    }

    faifo::Button* button_;
    QString text_;
};

void setAgentLabel(faifo::Button* button, const QString& text) {
    for (QObject* child : button->children()) {
        if (auto* fitted = dynamic_cast<FittedLabel*>(child)) {
            fitted->setText(text);
            return;
        }
    }
    new FittedLabel(button, text);
}

} // namespace

// The body scrolls and the buttons stay: the card fits a 1024 x 640 window at 125 %.
QScrollArea* team_dialogs::scrolling(QWidget* form, QWidget* anchor) {
    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("teamDialogScroll"));
    scroll->setWidget(form);
    // setWidget turns the fill on: the form would paint the window colour over the card.
    form->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const int window = anchor->window()->height();
    scroll->setMaximumHeight(qMax(240, window - 260));
    scroll->setMinimumHeight(qMin(form->sizeHint().height(), qMax(240, window - 260)));
    return scroll;
}

NewTeamForm::NewTeamForm(TeamDirectory* teams, const QString& repository,
                         const QVariantList& models, team_goal::ConversationDirectory conversations,
                         QWidget* parent)
    : QWidget(parent), teams_(teams), repository_(repository), models_(models),
      name_(new faifo::TextField(this)), goal_(new faifo::TextArea(this)),
      goalEditor_(new TeamGoalEditor(goal_, std::move(conversations))),
      branch_(new faifo::TextField(this)), leaderMerges_(new faifo::Radio(tr("The leader"), this)),
      userMerges_(new faifo::Radio(tr("Me"), this)), permissions_(new faifo::Select(this)),
      developers_(new faifo::Select(this)),
      reviewers_(new faifo::SegmentedControl(counts(0, team_roles::maximumReviewers), this)),
      requirements_(new faifo::Checkbox(tr("The leader also writes the requirements"), this)),
      planning_(new faifo::Checkbox(tr("Plan with the leader first: no tasks until I end planning"),
                                    this)),
      hint_(note(this, "teamDialogHint")), error_(note(this, "teamDialogError")) {
    setObjectName(QStringLiteral("newTeamForm"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(teamEnterpriseNotice(this));
    columns_ = new QBoxLayout(QBoxLayout::LeftToRight);
    columns_->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(columns_);
    auto* context = new QWidget(this);
    context->setObjectName(QStringLiteral("teamContextColumn"));
    auto* contextLayout = new QVBoxLayout(context);
    contextLayout->setContentsMargins(0, 0, 0, 0);
    contextLayout->setAlignment(Qt::AlignTop);
    auto* settings = new QWidget(this);
    settings->setObjectName(QStringLiteral("teamSettingsColumn"));
    auto* settingsLayout = new QVBoxLayout(settings);
    settingsLayout->setContentsMargins(0, 0, 0, 0);
    settingsLayout->setAlignment(Qt::AlignTop);
    columns_->addWidget(context, 1, Qt::AlignTop);
    columns_->addWidget(settings, 1, Qt::AlignTop);
    name_->setObjectName(QStringLiteral("teamNameField"));
    name_->setPlaceholderText(tr("Checkout"));
    branch_->setObjectName(QStringLiteral("teamIntegrationBranchField"));
    branch_->setPlaceholderText(tr("The branch reviewed tasks merge into"));
    rows_.insert(QStringLiteral("name"), new faifo::FieldRow(tr("Name"), name_, {}, this));
    contextLayout->addWidget(rows_.value(QStringLiteral("name")));
    rows_.insert(QStringLiteral("goal"),
                 new faifo::FieldRow(tr("Goal"), goal_,
                                     tr("The leader breaks it into tasks and may ask the "
                                        "conversations it mentions for context."),
                                     this));
    rows_.value(QStringLiteral("goal"))->setStacked(true);
    contextLayout->addWidget(rows_.value(QStringLiteral("goal")));
    // ADR 0114: an unknown mention or a goal above the limit shows at once, before Create.
    connect(goalEditor_, &TeamGoalEditor::problemChanged, this, [this](const QString& problem) {
        rows_.value(QStringLiteral("goal"))->setError(problem);
        if (problem.isEmpty())
            errors_.remove(QStringLiteral("goal"));
    });
    settingsLayout->addWidget(new faifo::FieldRow(tr("Integration branch"), branch_, {}, this));

    // A content preference only: neither the OS nor typing into Goal changes UI language.
    namespace team_language = remote::team_language;
    language_ = new faifo::Select(this);
    language_->setObjectName(QStringLiteral("teamLanguage"));
    for (const QString& code : team_language::supported())
        language_->addItem(team_language::nativeName(code), code);
    language_->setCurrentIndex(language_->findData(team_language::automatic));
    settingsLayout->addWidget(new faifo::FieldRow(
        tr("Content language"), language_,
        tr("Content fallback. The prompt takes priority. The interface stays English."), this));

    auto* merges = new QWidget(this);
    auto* mergeRow = new QHBoxLayout(merges);
    mergeRow->setContentsMargins(0, 0, 0, 0);
    leaderMerges_->setObjectName(QStringLiteral("teamLeaderMerges"));
    userMerges_->setObjectName(QStringLiteral("teamUserMerges"));
    auto* group = new QButtonGroup(this);
    group->addButton(leaderMerges_);
    group->addButton(userMerges_);
    leaderMerges_->setChecked(true);
    mergeRow->addWidget(leaderMerges_);
    mergeRow->addWidget(userMerges_);
    mergeRow->addStretch();
    mergeRow_ = mergeRow;
    settingsLayout->addWidget(new faifo::FieldRow(tr("Merges tasks"), merges, {}, this));
    review_ = new TeamReviewFields(team_review::standardRounds, team_review::board, true, {}, this);
    settingsLayout->addWidget(review_);

    budget_ = team_budget::field(tr("Automatic turns"), this);
    budget_->setObjectName(QStringLiteral("teamTurnBudgetField"));
    rows_.insert(QStringLiteral("turn_budget"),
                 new faifo::FieldRow(tr("Automatic turns"), budget_,
                                     tr("Turns members start on their own before the team asks you "
                                        "to continue. New teams start from Settings → Teams."),
                                     this));
    settingsLayout->addWidget(rows_.value(QStringLiteral("turn_budget")));
    team_budget::readGlobal(teams_, budget_, [field = QPointer<faifo::TextField>(budget_)](int v) {
        // What the user typed meanwhile wins over the value read.
        if (field && !field->isModified())
            field->setText(QString::number(v));
    });
    connect(budget_, &QLineEdit::textEdited, this, [this] {
        if (errors_.contains(QStringLiteral("turn_budget"))) {
            const QString message = team_budget::error(budget_->text());
            rows_.value(QStringLiteral("turn_budget"))->setError(message);
            budget_->setInvalid(!message.isEmpty());
        }
    });

    // What the leader and the developers may do without asking, as the composer's Mode
    // lists it. The reviewer is not in it: a review is always read-only.
    permissions_->setObjectName(QStringLiteral("teamPermissions"));
    permissions_->addItem(tr("Read only"), QStringLiteral("read-only"));
    permissions_->addItem(tr("Workspace"), QStringLiteral("ask"));
    permissions_->addItem(tr("Full access"), QStringLiteral("full"));
    permissions_->setCurrentIndex(1);
    permissionsRow_ = new faifo::FieldRow(tr("Permissions"), permissions_, {}, this);
    permissionsRow_->setObjectName(QStringLiteral("teamPermissionsRow"));
    connect(permissions_, &QComboBox::currentIndexChanged, this, &NewTeamForm::describePermissions);
    describePermissions();
    settingsLayout->addWidget(permissionsRow_);

    const team_agents::Defaults defaults = team_agents::defaults(models_);
    agents_.insert(leader, defaults.leader);
    agents_.insert(developer, defaults.developer);
    agents_.insert(reviewer, defaults.reviewer);
    developers_->setObjectName(QStringLiteral("teamDeveloperCount"));
    developers_->setAccessibleName(tr("Developers"));
    // The index is the count less one.
    developers_->addItems(counts(1, team_roles::maximumDevelopers));
    developers_->setCurrentIndex(kDefaultDevelopers - 1);
    reviewers_->setObjectName(QStringLiteral("teamReviewerCount"));
    reviewers_->setAccessibleName(tr("Reviewers"));
    // The index is the count: 0 leaves the reviews to the leader.
    reviewers_->setCurrentIndex(1);
    reviewers_->setToolTip(tr("With no reviewer, the leader reviews each task itself."));
    for (const QString& role : {leader, developer, reviewer}) {
        auto* button = new faifo::Button({}, faifo::ButtonVariant::Secondary, this);
        setAgentLabel(button, team_agents::label(models_, agents_.value(role)));
        button->setObjectName(QStringLiteral("teamAgent_") + role);
        button->setAccessibleName(tr("Agent of the %1").arg(team_roles::label(role).toLower()));
        connect(button, &QAbstractButton::clicked, this, [this, role] { chooseAgent(role); });
        agentButtons_.insert(role, button);
        auto* control = new QWidget(this);
        auto* row = new QHBoxLayout(control);
        row->setContentsMargins(0, 0, 0, 0);
        if (role == developer) {
            developerRow_ = row;
            row->addWidget(developers_);
        } else if (role == reviewer) {
            reviewerRow_ = row;
            row->addWidget(reviewers_);
        } else {
            auto* fixed = new QLabel(QStringLiteral("1"), control);
            fixed->setObjectName(QStringLiteral("teamFixedCount_") + role);
            fixed->setToolTip(tr("A team has one %1.").arg(team_roles::label(role).toLower()));
            row->addWidget(fixed);
        }
        row->addWidget(button, 1);
        const QString label = role == developer  ? tr("Developers")
                              : role == reviewer ? tr("Reviewers")
                                                 : team_roles::label(role);
        auto* field = new faifo::FieldRow(label, control, {}, this);
        rows_.insert(role, field);
        contextLayout->addWidget(field);
    }
    requirements_->setObjectName(QStringLiteral("teamLeaderWritesRequirements"));
    requirements_->setChecked(true);
    requirements_->setWordWrap(true);
    contextLayout->addWidget(requirements_);
    planning_->setObjectName(QStringLiteral("teamPlanningFirst"));
    planning_->setWordWrap(true);
    const auto updatePlanningCopy = [this] {
        if (teams_->planPullRequestSupported())
            planning_->setText(tr("Plan with the leader first: tasks wait for the plan's pull "
                                  "request to merge"));
        else if (teams_->planDocumentSupported())
            planning_->setText(tr("Ask the leader to draft a Markdown plan"));
        else
            planning_->setText(
                teams_->planningSupported()
                    ? tr("Plan with the leader first")
                    : tr("Plan with the leader first (legacy: end Planning manually)"));
    };
    connect(teams_, &TeamDirectory::planningSupportChanged, this, updatePlanningCopy);
    updatePlanningCopy();
    contextLayout->addWidget(planning_);
    if (defaults.singleProvider)
        showNote(hint_, tr("Everything runs on one provider. A second provider gives a more "
                           "independent review."));
    contextLayout->addWidget(hint_);
    layout->addWidget(error_);
    layout->setAlignment(Qt::AlignTop);
    for (faifo::FieldRow* row : findChildren<faifo::FieldRow*>()) {
        row->setStacked(true);
        // A column may be taller than its fields: keep the label, field and help together.
        row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
        row->layout()->setAlignment(Qt::AlignTop);
        row->installEventFilter(this);
    }
    // Follow the visual reading order through both columns, including compound controls.
    const QList<QWidget*> tabOrder{
        name_,
        goal_->editor(),
        agentButtons_.value(leader),
        developers_,
        agentButtons_.value(developer),
        reviewers_,
        agentButtons_.value(reviewer),
        requirements_,
        planning_,
        branch_,
        language_,
        leaderMerges_,
        userMerges_,
        review_->findChild<faifo::Select*>(QStringLiteral("teamReviewRounds")),
        review_->findChild<faifo::Radio*>(QStringLiteral("teamReviewPlaceBoard")),
        review_->findChild<faifo::Radio*>(QStringLiteral("teamReviewPlacePullRequest")),
        review_->findChild<faifo::Checkbox*>(QStringLiteral("teamReviewDeveloperFixesMinor")),
        budget_,
        permissions_};
    for (qsizetype index = 1; index < tabOrder.size(); ++index)
        QWidget::setTabOrder(tabOrder.at(index - 1), tabOrder.at(index));
    connect(developers_, &QComboBox::currentIndexChanged, this,
            [this] { emit memberCountChanged(memberCount()); });
    connect(reviewers_, &faifo::SegmentedControl::currentChanged, this, [this] {
        // No reviewer, no reviewer's agent to choose.
        agentButtons_.value(QStringLiteral("reviewer"))->setEnabled(reviewers_->currentIndex() > 0);
        emit memberCountChanged(memberCount());
    });
    connect(name_, &QLineEdit::textChanged, this, [this] {
        if (!errors_.value(QStringLiteral("name")).isEmpty() &&
            !name_->text().trimmed().isEmpty()) {
            errors_.remove(QStringLiteral("name"));
            rows_.value(QStringLiteral("name"))->setError({});
        }
    });
}

int NewTeamForm::memberCount() const {
    return 1 + developers_->currentIndex() + 1 + reviewers_->currentIndex();
}

void NewTeamForm::setAgent(const QString& role, const TeamAgent& agent) {
    agents_.insert(role, agent);
    setAgentLabel(agentButtons_.value(role), team_agents::label(models_, agent));
    if (errors_.remove(role) > 0)
        rows_.value(role)->setError({});
}

void NewTeamForm::chooseAgent(const QString& role) {
    const QPointer<NewTeamForm> alive(this);
    TeamAgentChooser::present(window(), team_roles::label(role), models_, agents_.value(role),
                              role != reviewer ? AgentChoice::member
                              : permissions_->currentData().toString() == QStringLiteral("full")
                                  ? AgentChoice::fullAccessReviewer
                                  : AgentChoice::reviewer,
                              [alive, role](const TeamAgent& agent) {
                                  if (alive)
                                      alive->setAgent(role, agent);
                              });
}

void NewTeamForm::describePermissions() {
    const QString policy = permissions_->currentData().toString();
    const QString what = policy == QStringLiteral("read-only")
                             ? tr("Inspect files; stays in plan mode.")
                         : policy == QStringLiteral("full") ? tr("Skip permission prompts.")
                                                            : tr("Edit project files; asks before "
                                                                 "commands.");
    permissionsRow_->setHelp(
        tr("%1 The leader and the developers start with this; change it for one member in its "
           "conversation. A Claude reviewer stays read-only; a Codex reviewer needs Full access.")
            .arg(what));
}

QJsonObject NewTeamForm::payload() const {
    QJsonObject developers = agents_.value(developer).json();
    developers.insert(QStringLiteral("count"), developers_->currentIndex() + 1);
    QJsonObject result{{QStringLiteral("repository"), repository_},
                       {QStringLiteral("name"), name_->text().trimmed()},
                       {QStringLiteral("merge_policy"), userMerges_->isChecked()
                                                            ? QStringLiteral("user")
                                                            : QStringLiteral("leader")},
                       {QStringLiteral("execution_policy"), permissions_->currentData().toString()},
                       // Choosing Full access here is the acknowledgement, as in the composer.
                       {QStringLiteral("risk_acknowledged"),
                        permissions_->currentData().toString() == QStringLiteral("full")},
                       {QStringLiteral("leader_writes_requirements"), requirements_->isChecked()},
                       {QStringLiteral("planning"), planning_->isChecked()},
                       {QStringLiteral("turn_budget"), budget_->text().trimmed().toInt()},
                       {QStringLiteral("max_rounds"), review_->rounds()},
                       {QStringLiteral("review_place"), review_->place()},
                       {QStringLiteral("developer_fixes_minor"), review_->developerFixesMinor()},
                       {QStringLiteral("language"), language_->currentData().toString()},
                       {QStringLiteral("plan"),
                        QJsonObject{{QStringLiteral("leader"), agents_.value(leader).json()},
                                    {QStringLiteral("developers"), developers}}}};
    if (teams_->planPullRequestSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("pull_request"));
    else if (teams_->planDocumentSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("document"));
    else if (teams_->planningSupported())
        result.insert(QStringLiteral("planning_mode"), QStringLiteral("rounds"));
    // T-23: two or more reviewers go as "reviewers", all on the reviewer's agent; one stays
    // "reviewer". None goes as an empty "reviewers": the leader reviews.
    QJsonObject plan = result.value(QStringLiteral("plan")).toObject();
    if (reviewers_->currentIndex() > 1) {
        const QJsonObject agent = agents_.value(reviewer).json();
        QJsonArray reviewers;
        for (int index = 0; index < reviewers_->currentIndex(); ++index)
            reviewers.append(agent);
        plan.insert(QStringLiteral("reviewers"), reviewers);
    } else if (reviewers_->currentIndex() == 0) {
        plan.insert(QStringLiteral("reviewers"), QJsonArray{});
    } else {
        plan.insert(QStringLiteral("reviewer"), agents_.value(reviewer).json());
    }
    result.insert(QStringLiteral("plan"), plan);
    if (const QString goal = goal_->text().trimmed(); !goal.isEmpty())
        result.insert(QStringLiteral("goal"), goal);
    if (const QString branch = branch_->text().trimmed(); !branch.isEmpty())
        result.insert(QStringLiteral("integration_branch"), branch);
    return result;
}

void NewTeamForm::clearErrors() {
    for (auto it = errors_.cbegin(); it != errors_.cend(); ++it)
        if (auto* row = rows_.value(it.key()))
            row->setError({});
    errors_.clear();
    showNote(error_, {});
}

bool NewTeamForm::validate() {
    clearErrors();
    if (name_->text().trimmed().isEmpty())
        errors_.insert(QStringLiteral("name"), tr("Name the team."));
    if (const QString goal = goalEditor_->problem(); !goal.isEmpty())
        errors_.insert(QStringLiteral("goal"), goal);
    if (const QString budget = team_budget::error(budget_->text()); !budget.isEmpty())
        errors_.insert(QStringLiteral("turn_budget"), budget);
    budget_->setInvalid(errors_.contains(QStringLiteral("turn_budget")));
    const bool reviewers = reviewers_->currentIndex() > 0;
    for (const QString& role : {leader, developer, reviewer})
        if ((role != reviewer || reviewers) && agents_.value(role).isEmpty())
            errors_.insert(role, role == reviewer
                                     ? tr("The reviewer needs Claude. Set up Claude in "
                                          "Settings → Agents.")
                                     : tr("Choose an agent."));
    // faifocode#295: the daemon refuses it too; say it on the row before asking.
    const bool fullAccess = permissions_->currentData().toString() == QStringLiteral("full");
    const QString reviewerProvider = agents_.value(reviewer).provider;
    if (reviewers && team_agents::reviewsWithFullAccess(reviewerProvider) && !fullAccess)
        errors_.insert(reviewer, tr("%1 can review only with Full access.")
                                     .arg(provider_display::name(reviewerProvider)));
    // With no reviewer the leader reviews, so it needs an agent that can.
    const QString leaderProvider = agents_.value(leader).provider;
    if (!reviewers && !leaderProvider.isEmpty() && leaderProvider != QStringLiteral("claude") &&
        (!team_agents::reviewsWithFullAccess(leaderProvider) || !fullAccess))
        errors_.insert(leader, tr("With no reviewer the leader reviews: it needs Claude, or "
                                  "Codex, Cursor or Antigravity with Full access."));
    for (auto it = errors_.cbegin(); it != errors_.cend(); ++it)
        rows_.value(it.key())->setError(it.value());
    if (!errors_.value(QStringLiteral("name")).isEmpty())
        name_->setFocus();
    else if (!errors_.value(QStringLiteral("goal")).isEmpty())
        goal_->editor()->setFocus();
    return errors_.isEmpty();
}

void NewTeamForm::showErrors(const QJsonObject& refusal) {
    const QString role = refusal.value(QStringLiteral("role")).toString();
    const QString message = refusal.value(QStringLiteral("error_message")).toString();
    // The team's own name has no role; the daemon names it "The team" (TeamRules validName).
    const bool aboutName = role.isEmpty() && message.contains(QStringLiteral("The team")) &&
                           message.contains(QStringLiteral("name"));
    const bool aboutBudget = message.startsWith(QStringLiteral("Automatic turns"));
    const bool aboutGoal = message.startsWith(QStringLiteral("The goal"));
    const QString where = rows_.contains(role) ? role
                          : aboutName          ? QStringLiteral("name")
                          : aboutBudget        ? QStringLiteral("turn_budget")
                          : aboutGoal          ? QStringLiteral("goal")
                                               : QString{};
    errors_.insert(where, message);
    if (where.isEmpty())
        showNote(error_, message);
    else
        rows_.value(where)->setError(message);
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
            if (!alive)
                return;
            alive->setEnabled(true);
            if (!error.isEmpty()) {
                QJsonObject refusal = result;
                if (!refusal.contains(QStringLiteral("error_message")))
                    refusal.insert(QStringLiteral("error_message"), error);
                alive->showErrors(refusal);
                return;
            }
            if (created)
                created(result.value(QStringLiteral("team")).toObject());
        });
}

// The intent and settings sit side by side with room; narrow cards stack the columns.
// Labels stay above controls, and compound controls stack when their column needs it.
// Re-evaluate on window, viewport and zoom changes; content never widens the card.
void NewTeamForm::follow(QWidget* viewport) {
    viewport_ = viewport;
    installEventFilter(this);
    viewport->installEventFilter(this);
    viewport->window()->installEventFilter(this);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &NewTeamForm::fit, Qt::QueuedConnection);
    fit();
}

void NewTeamForm::setCompact(const bool compact) {
    const auto direction = compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    mergeRow_->setDirection(direction);
    developerRow_->setDirection(direction);
    reviewerRow_->setDirection(direction);
    for (faifo::FieldRow* row : findChildren<faifo::FieldRow*>())
        row->setStacked(true);
}

void NewTeamForm::fit() {
    if (!viewport_ || fitting_)
        return;
    fitting_ = true;
    const auto& appearance = faifo::Appearance::instance();
    const bool twoColumns = viewport_->width() >= qRound(appearance.scaled(760));
    columns_->setDirection(twoColumns ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    columns_->setStretch(0, twoColumns ? 1 : 0);
    columns_->setStretch(1, twoColumns ? 1 : 0);
    columns_->setAlignment(twoColumns ? Qt::Alignment{} : Qt::AlignTop);
    columns_->setSpacing(qRound(appearance.scaled(24)));
    const int columnWidth =
        twoColumns ? (viewport_->width() - columns_->spacing()) / 2 : viewport_->width();
    setCompact(columnWidth < qRound(appearance.scaled(420)));
    // The scroll body may shrink with the host window; the kit's header/footer stay outside.
    if (auto* scroll = qobject_cast<QScrollArea*>(viewport_->parentWidget())) {
        const int room = qMax(0, viewport_->window()->height() - qRound(appearance.scaled(240)));
        scroll->setMaximumHeight(room);
        const int wanted = layout()->totalHeightForWidth(viewport_->width());
        scroll->setMinimumHeight(qMin(qMax(0, wanted), room));
    }
    fitting_ = false;
}

bool NewTeamForm::eventFilter(QObject* watched, QEvent* event) {
    if (auto* row = qobject_cast<faifo::FieldRow*>(watched);
        row && event->type() == QEvent::Resize) {
        // The kit pins wrapped help to its measured height. Release the old measurement
        // before its resize handler measures a new column width, so help can shrink too.
        for (QLabel* label : row->findChildren<QLabel*>(Qt::FindDirectChildrenOnly))
            if (label->wordWrap())
                label->setMinimumHeight(0);
    }
    if (viewport_ && (((watched == viewport_ || watched == viewport_->window()) &&
                       event->type() == QEvent::Resize) ||
                      (watched == this && event->type() == QEvent::LayoutRequest)))
        fit();
    return QWidget::eventFilter(watched, event);
}

QString NewTeamForm::hint() const { return hint_->isHidden() ? QString{} : hint_->text(); }

faifo::Dialog* NewTeamForm::present(QWidget* anchor, TeamDirectory* teams,
                                    const QString& repository, const QVariantList& models,
                                    std::function<void(const QJsonObject& team)> created,
                                    team_goal::ConversationDirectory conversations) {
    auto* dialog = new faifo::Dialog(tr("New team"), anchor);
    dialog->setObjectName(QStringLiteral("newTeamDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* form = new NewTeamForm(teams, repository, models, std::move(conversations));
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    dialog->setBody(scroll);
    dialog->setCardWidth(960);
    form->follow(scroll->viewport());
    auto* cancel = dialog->addButton(tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* create = dialog->addButton({}, faifo::ButtonVariant::Primary);
    create->setObjectName(QStringLiteral("teamCreateButton"));
    teams->commands()->bind(create, createKey(repository));
    const auto label = [create](const int count) {
        create->setText(tr("Create with %1 members").arg(count));
    };
    label(form->memberCount());
    QObject::connect(form, &NewTeamForm::memberCountChanged, create, label);
    QObject::connect(create, &QAbstractButton::clicked, dialog,
                     [dialog, form, created = std::move(created)] {
                         form->submit([dialog, created](const QJsonObject& team) {
                             if (created)
                                 created(team);
                             dialog->accept();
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
    form->nameField()->setFocus();
    return dialog;
}

AddMemberForm::AddMemberForm(TeamDirectory* teams, const QJsonObject& team,
                             const QVariantList& models, const QString& role, QWidget* parent)
    : QWidget(parent), teams_(teams), team_(team), models_(models),
      developerChoice_(new faifo::Choice(tr("Developer"), {}, faifo::ToggleKind::Radio, this)),
      reviewerChoice_(new faifo::Choice(tr("Reviewer"), {}, faifo::ToggleKind::Radio, this)),
      name_(new faifo::TextField(this)), lane_(new faifo::TextField(this)),
      agentButton_(new faifo::Button({}, faifo::ButtonVariant::Secondary, this)),
      count_(new faifo::Select(this)), rows_(new TeamDeveloperRows(team, this)),
      hint_(note(this, "teamDialogHint")), error_(note(this, "teamDialogError")) {
    setObjectName(QStringLiteral("addMemberForm"));
    const team_agents::Defaults defaults = team_agents::defaults(models);
    agents_.insert(developer, defaults.developer);
    agents_.insert(reviewer, defaults.reviewer);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    // The mock's order: Role, the developer's Lane, Agent, Name.
    developerChoice_->setObjectName(QStringLiteral("addMemberDeveloper"));
    reviewerChoice_->setObjectName(QStringLiteral("addMemberReviewer"));
    auto* roles = new QButtonGroup(this);
    roles->addButton(developerChoice_);
    roles->addButton(reviewerChoice_);
    auto* choices = new QWidget(this);
    auto* row = new QHBoxLayout(choices);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    row->addWidget(developerChoice_, 1);
    row->addWidget(reviewerChoice_, 1);
    roleRow_ = new faifo::FieldRow(tr("Role"), choices, {}, this);
    layout->addWidget(roleRow_);
    connect(developerChoice_, &QAbstractButton::toggled, this, [this](const bool on) {
        if (on)
            setRole(developer);
    });
    connect(reviewerChoice_, &QAbstractButton::toggled, this, [this](const bool on) {
        if (on)
            setRole(reviewer);
    });

    // T-4: several developers at once, on one agent; past one, a row each names them.
    count_->setObjectName(QStringLiteral("addMemberDeveloperCount"));
    const int room = team_roles::maximumDevelopers - TeamDirectory::count(team_, developer);
    for (int value = 1; value <= qMax(1, room); ++value)
        count_->addItem(value == 1 ? tr("1 developer") : tr("%1 developers").arg(value), value);
    countRow_ = new faifo::FieldRow(tr("Number of developers"), count_, {}, this);
    layout->addWidget(countRow_);
    connect(count_, &QComboBox::currentIndexChanged, this,
            [this] { setDeveloperCount(count_->currentData().toInt()); });

    lane_->setObjectName(QStringLiteral("developerLaneField"));
    lane_->setPlaceholderText(tr("Web, API, …"));
    laneRow_ = new faifo::FieldRow(tr("Lane"), lane_,
                                   tr("A short name for this developer's part of the work."), this);
    layout->addWidget(laneRow_);
    agentRow_ = new faifo::FieldRow(tr("Agent"), agentButton_, {}, this);
    layout->addWidget(agentRow_);
    connect(agentButton_, &QAbstractButton::clicked, this, [this] {
        const QPointer<AddMemberForm> alive(this);
        TeamAgentChooser::present(window(), team_roles::label(role_), models_, agents_.value(role_),
                                  role_ != reviewer  ? AgentChoice::member
                                  : fullAccessTeam() ? AgentChoice::fullAccessReviewer
                                                     : AgentChoice::reviewer,
                                  [alive](const TeamAgent& agent) {
                                      if (alive)
                                          alive->setAgent(agent);
                                  });
    });
    name_->setObjectName(QStringLiteral("developerNameField"));
    nameRow_ = new faifo::FieldRow(
        tr("Name"), name_,
        tr("How the conversation shows in the team's folder. Its role is a tag beside it."), this);
    layout->addWidget(nameRow_);
    rowsRow_ = new faifo::FieldRow(
        tr("Developers"), rows_, tr("A name and a lane for each. Edit them before you add."), this);
    rowsRow_->setObjectName(QStringLiteral("addMemberDeveloperRows"));
    layout->addWidget(rowsRow_);
    layout->addWidget(hint_);
    layout->addWidget(error_);
    layout->addStretch();

    reviewerChoice_->setEnabled(canAdd(reviewer));
    developerChoice_->setEnabled(canAdd(developer));
    // Reviewer when asked for or when the developer side is full, while there is room.
    const QString start =
        canAdd(reviewer) && (role == reviewer || !canAdd(developer)) ? reviewer : developer;
    role_ = start;
    (start == reviewer ? reviewerChoice_ : developerChoice_)->setChecked(true);
    describe();
}

bool AddMemberForm::canAdd(const QString& role) const {
    return role == reviewer
               ? TeamDirectory::count(team_, reviewer) < team_roles::maximumReviewers
               : TeamDirectory::count(team_, developer) < team_roles::maximumDevelopers;
}

bool AddMemberForm::isFull() const { return !canAdd(role_); }

bool AddMemberForm::fullAccessTeam() const {
    return team_.value(QStringLiteral("execution_policy")).toString() == QStringLiteral("full");
}

void AddMemberForm::setRole(const QString& role) {
    if (role == role_)
        return;
    role_ = role;
    describe();
    emit roleChanged(role_);
}

void AddMemberForm::describe() {
    const bool reviewing = role_ == reviewer;
    const int reviewerCount = TeamDirectory::count(team_, reviewer);
    roleRow_->setHelp(reviewerCount == 0 ? tr("A reviewer takes the reviews over from the leader.")
                      : canAdd(reviewer)
                          ? tr("Another reviewer shortens the queue: each task in "
                               "review goes to one of them.")
                          : tr("The team has three reviewers, the most a team has."));
    const bool several = !reviewing && developerCount() > 1;
    countRow_->setVisible(!reviewing && canAdd(developer));
    countRow_->setHelp(tr("They share the agent below; each gets its own conversation."));
    laneRow_->setVisible(!reviewing && !several);
    nameRow_->setVisible(!several);
    rowsRow_->setVisible(several);
    agentButton_->setObjectName(reviewing ? QStringLiteral("teamAgent_reviewer")
                                          : QStringLiteral("teamAgent_developer"));
    setAgentLabel(agentButton_, team_agents::label(models_, agents_.value(role_)));
    agentRow_->setHelp(
        reviewing ? (fullAccessTeam()
                         ? tr("A reviewer runs on Claude, which keeps a review "
                              "read-only, or on Codex, Cursor or Antigravity, which review with "
                              "Full access; FaifoCode checks the branch after each "
                              "review.")
                         : tr("A reviewer runs on Claude, which keeps a review "
                              "read-only. Codex, Cursor and Antigravity can review only with "
                              "Full access."))
                  : tr("The new conversation's provider, model and effort."));
    agentRow_->setError({});
    nameRow_->setError({});
    rowsRow_->setError({});
    name_->setPlaceholderText(
        reviewing ? tr("Reviewer %1").arg(TeamDirectory::count(team_, reviewer) + 1) : QString{});
    showNote(error_, {});
    const int developers = TeamDirectory::count(team_, developer);
    if (isFull())
        showNote(hint_, reviewing ? tr("The team has three reviewers, the most a team has.")
                                  : tr("A team has at most ten developers."));
    else if (!reviewing && developers + developerCount() >= kQueueHintDevelopers &&
             TeamDirectory::count(team_, reviewer) <= 1)
        showNote(hint_, tr("With %1 developers the single reviewer becomes the queue: tasks "
                           "wait their turn for review. A second reviewer shortens it.")
                            .arg(developers + developerCount()));
    else
        showNote(hint_, {});
}

int AddMemberForm::developerCount() const { return qMax(1, count_->currentData().toInt()); }

void AddMemberForm::setDeveloperCount(const int count) {
    const int index = count_->findData(count);
    if (index < 0)
        return;
    if (count_->currentIndex() != index) {
        count_->setCurrentIndex(index); // comes back here through currentIndexChanged
        return;
    }
    // The first row takes what the single fields held, before the next rows are named, and
    // gives it back when one developer is left.
    const QString name = name_->text().trimmed();
    const QString lane = lane_->text().trimmed();
    if (count > 1 && rows_->count() == 0) {
        rows_->setCount(1);
        if (!name.isEmpty())
            rows_->nameField(0)->setText(name);
        if (!name.isEmpty() || !lane.isEmpty())
            rows_->laneField(0)->setText(lane.isEmpty() ? name : lane);
    } else if (count == 1 && rows_->count() > 0) {
        name_->setText(rows_->nameField(0)->text());
        lane_->setText(rows_->laneField(0)->text());
    }
    rows_->setCount(count > 1 ? count : 0);
    describe();
    emit developerCountChanged(count);
}

QString AddMemberForm::hint() const { return hint_->isHidden() ? QString{} : hint_->text(); }
QString AddMemberForm::error() const { return error_->isHidden() ? QString{} : error_->text(); }

void AddMemberForm::setAgent(const TeamAgent& agent) {
    agents_.insert(role_, agent);
    setAgentLabel(agentButton_, team_agents::label(models_, agent));
    agentRow_->setError({});
}

QJsonObject AddMemberForm::payload() const {
    QJsonObject result = agents_.value(role_).json();
    result.insert(QStringLiteral("team_id"), team_.value(QStringLiteral("id")).toString());
    const QString name = name_->text().trimmed();
    if (role_ == reviewer) {
        // Without a name the daemon calls it "Reviewer 2", "Reviewer 3".
        result.insert(QStringLiteral("role"), reviewer);
        if (!name.isEmpty())
            result.insert(QStringLiteral("name"), name);
        return result;
    }
    if (developerCount() > 1) {
        result.insert(QStringLiteral("developers"), rows_->developers());
        return result;
    }
    result.insert(QStringLiteral("name"), name);
    if (const QString lane = lane_->text().trimmed(); !lane.isEmpty())
        result.insert(QStringLiteral("lane"), lane);
    return result;
}

bool AddMemberForm::validate() {
    showNote(error_, {});
    const bool reviewing = role_ == reviewer;
    const bool several = !reviewing && developerCount() > 1;
    const QString rowsProblem = several ? rows_->validate() : QString{};
    rowsRow_->setError(rowsProblem);
    const bool named =
        reviewing || (several ? rowsProblem.isEmpty() : !name_->text().trimmed().isEmpty());
    nameRow_->setError(named || several ? QString{} : tr("Name the developer."));
    if (!named && !several)
        name_->setFocus();
    bool chosen = !agents_.value(role_).isEmpty();
    // faifocode#295: a member chosen before the team lost Full access.
    if (reviewing && team_agents::reviewsWithFullAccess(agents_.value(role_).provider) &&
        !fullAccessTeam()) {
        agentRow_->setError(tr("%1 can review only with Full access.")
                                .arg(provider_display::name(agents_.value(role_).provider)));
        chosen = false;
    } else if (!chosen) {
        if (reviewing)
            agentRow_->setError(tr("The reviewer needs Claude. Set up Claude in Settings → "
                                   "Agents."));
        else
            showNote(error_, tr("Choose the developer's agent."));
    }
    return named && chosen && !isFull();
}

void AddMemberForm::submit(std::function<void()> added) {
    if (!validate())
        return;
    if (teams_->commands()->isPending(addKey(team_)))
        return;
    const QPointer<AddMemberForm> alive(this);
    setEnabled(false);
    teams_->commands()->send(
        addKey(team_), {}, QStringLiteral("team.member.add"), payload(),
        [alive, added = std::move(added)](const QJsonObject&, const QString& error) {
            if (!alive)
                return;
            alive->setEnabled(true);
            if (!error.isEmpty()) {
                showNote(alive->error_, error);
                return;
            }
            if (added)
                added();
        });
}

bool AddMemberForm::event(QEvent* event) {
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::LayoutRequest)
        emit layoutChanged();
    return handled;
}

faifo::Dialog* AddMemberForm::present(QWidget* anchor, TeamDirectory* teams,
                                      const QJsonObject& team, const QVariantList& models,
                                      const QString& role) {
    auto* dialog = new faifo::Dialog(
        tr("Add a member to %1").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("addMemberDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* form = new AddMemberForm(teams, team, models, role);
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    dialog->setBody(scroll);
    // The help lines wrap only once the card has its width, and a role shows other rows: the
    // body grows to the form then, up to the window's limit, so nothing scrolls without need.
    const auto fit = [scroll, form] {
        QTimer::singleShot(0, scroll, [scroll, form] {
            // Wrapped lines make the form taller than its size hint says.
            const int wanted =
                qMax(form->sizeHint().height(),
                     form->layout()->totalHeightForWidth(scroll->viewport()->width()));
            scroll->setMinimumHeight(qMin(wanted, scroll->maximumHeight()));
        });
    };
    QObject::connect(form, &AddMemberForm::layoutChanged, scroll, fit);
    QObject::connect(form, &AddMemberForm::roleChanged, scroll, fit);
    QObject::connect(form, &AddMemberForm::developerCountChanged, scroll, fit);
    dialog->setCardWidth(480);
    auto* cancel = dialog->addButton(tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* add = dialog->addButton(tr("Add"), faifo::ButtonVariant::Primary);
    add->setObjectName(QStringLiteral("addMemberButton"));
    add->setEnabled(!form->isFull());
    // T-4: the button says how many it adds.
    const auto relabel = [add, form] {
        add->setEnabled(!form->isFull());
        const int count = form->role() == QStringLiteral("developer") ? form->developerCount() : 1;
        add->setText(count > 1 ? AddMemberForm::tr("Add %1 developers").arg(count)
                               : AddMemberForm::tr("Add"));
    };
    QObject::connect(form, &AddMemberForm::roleChanged, add, relabel);
    QObject::connect(form, &AddMemberForm::developerCountChanged, add, relabel);
    teams->commands()->bind(add, addKey(team));
    QObject::connect(add, &QAbstractButton::clicked, dialog,
                     [dialog, form] { form->submit([dialog] { dialog->accept(); }); });
    dialog->open();
    fit();
    form->nameField()->setFocus();
    return dialog;
}

} // namespace faifocode
