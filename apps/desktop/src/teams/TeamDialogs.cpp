#include "teams/TeamDialogs.h"

#include "agent/ProviderDisplay.h"

#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "teams/TeamAgentLabel.h"
#include "teams/TeamAgentRules.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDeveloperRows.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"

#include <QButtonGroup>
#include <QCoreApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

// One added member per team at a time.
QString addKey(const QJsonObject& team) {
    return TeamCommands::key(team.value(QStringLiteral("id")).toString(),
                             QStringLiteral("members/add"));
}

QString tr(const char* text) { return QCoreApplication::translate("TeamDialogs", text); }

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
    const team_agents::Defaults defaults = team_agents::defaults(models, fullAccessTeam());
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
        auto* dialog = TeamAgentChooser::present(
            window(), team_roles::label(role_), models_, agents_.value(role_),
            role_ != reviewer  ? AgentChoice::member
            : fullAccessTeam() ? AgentChoice::fullAccessReviewer
                               : AgentChoice::reviewer,
            [alive](const TeamAgent& agent) {
                if (alive)
                    alive->setAgent(agent);
            },
            role_ == reviewer ? TeamAgentRole::reviewer : TeamAgentRole::developer);
        auto* chooser = dialog->findChild<TeamAgentChooser*>();
        connect(this, &AddMemberForm::modelsChanged, chooser,
                [this, chooser, role = role_](const QVariantList& models) {
                    chooser->followModels(models, agents_.value(role));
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
    setTeamAgentLabel(agentButton_, team_agents::label(models_, agents_.value(role_)));
    agentRow_->setHelp(
        reviewing ? (fullAccessTeam()
                         ? tr("A reviewer runs on Claude, which keeps a review "
                              "read-only, or on Codex, Antigravity or Grok Build, which review "
                              "with "
                              "Full access; FaifoCode checks the branch after each "
                              "review.")
                         : tr("A reviewer runs on Claude, which keeps a review "
                              "read-only. Codex, Antigravity and Grok Build can review only with "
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
    chosen_.insert(role_);
    setTeamAgentLabel(agentButton_, team_agents::label(models_, agent));
    agentRow_->setError({});
}

void AddMemberForm::setModels(const QVariantList& models) {
    if (models == models_)
        return;
    models_ = models;
    team_agents::follow(agents_, chosen_, models_, fullAccessTeam());
    setTeamAgentLabel(agentButton_, team_agents::label(models_, agents_.value(role_)));
    if (!agents_.value(role_).isEmpty())
        agentRow_->setError({});
    emit modelsChanged(models_);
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
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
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
