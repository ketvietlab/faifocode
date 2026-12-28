#include "teams/TeamMembersFields.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "teams/TeamAgentLabel.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"

#include <QEvent>
#include <QLabel>
#include <QResizeEvent>

namespace faifocode {
namespace {

using team_page::px;

constexpr int kDefaultDevelopers = 2;
constexpr int kDefaultReviewers = 1;
constexpr int kCountX = 104;
constexpr int kCountWidth = 72;
constexpr int kAgentX = 184;
constexpr int kAgentWidth = 280;
// Narrower than this beside its number, the agent gets a line of its own.
constexpr int kLeastAgentWidth = 120;
constexpr int kColumnGap = 16;
constexpr int kLabelGap = 8;
constexpr int kRowGap = 6;
constexpr int kNoteGap = 4;
constexpr int kInfoGap = 6;

const QString leader = QStringLiteral("leader");
const QString developer = QStringLiteral("developer");
const QString reviewer = QStringLiteral("reviewer");

team_context::Kind kindOf(const QString& role) {
    return role == leader      ? team_context::Kind::Leader
           : role == developer ? team_context::Kind::Developer
                               : team_context::Kind::Reviewer;
}

QLabel* text(const QString& value, const TeamFormText kind, QWidget* parent) {
    auto* label = new QLabel(value, parent);
    label->setWordWrap(kind == TeamFormText::Caption);
    styleTeamFormText(label, kind);
    return label;
}

faifo::Select* counts(const int least, const int most, const int standard, const char* name,
                      QWidget* parent) {
    auto* select = new faifo::Select(parent);
    select->setObjectName(QLatin1String(name));
    for (int value = least; value <= most; ++value)
        select->addItem(QString::number(value), value);
    select->setCurrentIndex(standard - least);
    return select;
}

} // namespace

TeamMembersFields::TeamMembersFields(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("teamMembersFields"));
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    // Made in reading order, which is the order the keyboard follows.
    heading_ = text(tr("Members"), TeamFormText::Heading, this);
    membersInfo_ = teamInfoButton(tr("About members"), {}, this);
    membersInfo_->setObjectName(QStringLiteral("teamMembersInfo"));
    agentHeading_ = text(tr("Model and effort"), TeamFormText::Caption, this);
    limitHeading_ = text(tr("Context limit"), TeamFormText::Caption, this);
    limitInfo_ = teamInfoButton(tr("About context limits"), {}, this);
    limitInfo_->setObjectName(QStringLiteral("teamContextInfo"));
    agentHeading_->setWordWrap(false);
    limitHeading_->setWordWrap(false);
    developers_ = nullptr;
    reviewers_ = nullptr;
    for (const QString& role : {leader, developer, reviewer}) {
        Row row;
        row.role = role;
        const QString name = role == leader      ? tr("Leader")
                             : role == developer ? tr("Developers")
                                                 : tr("Reviewers");
        row.label = text(name, TeamFormText::Heading, this);
        if (role == leader) {
            auto* fixed = text(QStringLiteral("1"), TeamFormText::Label, this);
            fixed->setObjectName(QStringLiteral("teamFixedCount_leader"));
            fixed->setToolTip(tr("A team has one leader."));
            row.count = fixed;
        } else if (role == developer) {
            developers_ = counts(1, team_roles::maximumDevelopers, kDefaultDevelopers,
                                 "teamDeveloperCount", this);
            developers_->setAccessibleName(tr("Number of developers"));
            row.count = developers_;
        } else {
            reviewers_ = counts(0, team_roles::maximumReviewers, kDefaultReviewers,
                                "teamReviewerCount", this);
            reviewers_->setAccessibleName(tr("Number of reviewers"));
            reviewers_->setToolTip(tr("With no reviewer, the leader reviews each task itself."));
            row.count = reviewers_;
        }
        row.agent = new faifo::Button({}, faifo::ButtonVariant::Secondary, this);
        row.agent->setObjectName(QStringLiteral("teamAgent_") + role);
        row.agent->setAccessibleName(tr("Agent of the %1").arg(team_roles::label(role).toLower()));
        connect(row.agent, &QAbstractButton::clicked, this,
                [this, role] { emit agentRequested(role); });
        row.limitLabel = text(tr("Context limit"), TeamFormText::Caption, this);
        row.limit =
            new TeamContextLimitField(kindOf(role), tr("Context limit: %1").arg(name), this);
        row.limit->setObjectName(QStringLiteral("teamContextLimit_") + role);
        connect(row.limit, &TeamContextLimitField::changed, this, &TeamMembersFields::refresh);
        row.note = text({}, TeamFormText::Caption, this);
        row.note->setObjectName(QStringLiteral("teamMemberNote_") + role);
        rows_.append(row);
    }
    afterPlanning_ = team_dialogs::banner(
        faifo::BannerTone::Info, tr("The leader's limit applies after planning"),
        tr("While you plan with the leader it stays Native. The limit counts from its first turn "
           "that ends after planning."),
        this);
    afterPlanning_->setObjectName(QStringLiteral("teamLeaderAfterPlanning"));
    note_ = text({}, TeamFormText::Caption, this);
    note_->setObjectName(QStringLiteral("teamContextNote"));
    for (faifo::Select* count : {developers_, reviewers_})
        connect(count, &QComboBox::currentIndexChanged, this, [this] {
            refresh();
            emit countChanged();
        });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamMembersFields::relayout);
    refresh();
}

// A number with the focus ends its editing while the table is hidden for its removal.
TeamMembersFields::~TeamMembersFields() {
    for (const Row& row : std::as_const(rows_))
        row.limit->disconnect(this);
}

int TeamMembersFields::developers() const { return developers_->currentData().toInt(); }

int TeamMembersFields::reviewers() const { return reviewers_->currentData().toInt(); }

void TeamMembersFields::setAgentText(const QString& role, const QString& text) {
    setTeamAgentLabel(agentButton(role), text, QStringLiteral("  ▾"));
}

faifo::Button* TeamMembersFields::agentButton(const QString& role) const {
    for (const Row& row : rows_)
        if (row.role == role)
            return row.agent;
    return nullptr;
}

TeamContextLimitField* TeamMembersFields::limit(const QString& role) const {
    for (const Row& row : rows_)
        if (row.role == role)
            return row.limit;
    return nullptr;
}

QWidget* TeamMembersFields::note(const QString& role) const {
    for (const Row& row : rows_)
        if (row.role == role)
            return row.note;
    return nullptr;
}

void TeamMembersFields::setAgentError(const QString& role, const QString& message) {
    for (Row& row : rows_)
        if (row.role == role)
            row.agentError = message;
    refresh();
}

void TeamMembersFields::setLimitsSupported(const bool supported) {
    if (supported_ == supported)
        return;
    supported_ = supported;
    for (const Row& row : std::as_const(rows_))
        row.limit->setAvailable(supported);
    refresh();
}

void TeamMembersFields::setLeaderAfterPlanning(const bool supported) {
    if (leaderAfterPlanning_ == supported)
        return;
    leaderAfterPlanning_ = supported;
    refresh();
}

bool TeamMembersFields::checkLimits() {
    TeamContextLimitField* wrong = nullptr;
    for (const Row& row : std::as_const(rows_))
        if (row.limit->isEnabled() && !row.limit->check() && !wrong)
            wrong = row.limit;
    if (wrong)
        wrong->field()->setFocus();
    return !wrong;
}

QJsonObject TeamMembersFields::limits() const {
    QJsonObject payload;
    if (!supported_)
        return payload;
    for (const Row& row : rows_) {
        const team_context::Rules& rule = team_context::rules(kindOf(row.role));
        payload.insert(rule.key, row.role == reviewer && reviewers() == 0 ? rule.standard
                                                                          : row.limit->value());
    }
    return payload;
}

void TeamMembersFields::refresh() {
    bool native = false;
    for (const Row& row : std::as_const(rows_)) {
        const bool used = row.role != reviewer || reviewers() > 0;
        row.agent->setEnabled(used);
        row.limit->setEnabled(used && supported_);
        native = native || (used && row.limit->value() == 0);
        // Only what this row needs to say: what is wrong, a number's range, or who reviews.
        const QString wrong = !row.agentError.isEmpty() ? row.agentError
                              : used                    ? row.limit->error()
                                                        : QString{};
        const QString said = !wrong.isEmpty() ? wrong
                             : used           ? row.limit->range()
                                              : tr("No reviewer: the leader reviews");
        styleTeamFormText(row.note, wrong.isEmpty() ? TeamFormText::Caption : TeamFormText::Error);
        row.note->setText(said);
        row.note->setVisible(!said.isEmpty());
    }
    // With Native there is no limit to postpone.
    afterPlanning_->setVisible(leaderAfterPlanning_ && supported_ &&
                               rows_.first().limit->value() != 0);
    const QString turns = tr("Developers also start a new context after %1 turns, or after %2 "
                             "minutes of rest when the context holds at least 50,000 tokens.")
                              .arg(team_context::rules(team_context::Kind::Turns).standard)
                              .arg(team_context::rules(team_context::Kind::Idle).standard);
    note_->setText(!supported_
                       ? tr("This FaifoEngine does not take context limits for a new team, so the "
                            "team uses the engine's own. Update FaifoEngine to choose them.")
                   : native ? tr("Native: no team limit, only each conversation's Auto-compact.") +
                                  QLatin1Char(' ') + turns
                            : turns);
    relayout();
}

void TeamMembersFields::relayout() {
    updateGeometry();
    if (width() > 0)
        place(width(), true);
}

bool TeamMembersFields::wide(const int width) const {
    return width >=
           px(kAgentX) + px(kAgentWidth) + px(kColumnGap) + rows_.first().limit->sizeHint().width();
}

// Returns the height the table needs in `width`; with `apply`, also places it.
int TeamMembersFields::place(const int width, const bool apply) const {
    const bool column = wide(width);
    const int limitWidth = rows_.first().limit->sizeHint().width();
    const int limitX = column                              ? px(kAgentX + kAgentWidth + kColumnGap)
                       : width - px(kCountX) >= limitWidth ? px(kCountX)
                                                           : 0;
    const auto put = [apply](QWidget* widget, const int x, const int y, const int w, const int h) {
        if (apply)
            widget->setGeometry(x, y, w, h);
    };
    const int header = qMax(heading_->sizeHint().height(), membersInfo_->height());
    const auto middle = [header](const QWidget* widget) {
        return (header - widget->sizeHint().height()) / 2;
    };
    const auto one = [&](QLabel* label, const int x) {
        const QSize size = label->sizeHint();
        put(label, x, middle(label), size.width(), size.height());
        return x + size.width() + px(kInfoGap);
    };
    const int afterHeading = one(heading_, 0);
    put(membersInfo_, afterHeading, (header - membersInfo_->height()) / 2, membersInfo_->width(),
        membersInfo_->height());
    one(agentHeading_, px(kAgentX));
    const int afterLimit = one(limitHeading_, limitX);
    put(limitInfo_, afterLimit, (header - limitInfo_->height()) / 2, limitInfo_->width(),
        limitInfo_->height());
    if (apply) {
        for (QWidget* only : {static_cast<QWidget*>(agentHeading_),
                              static_cast<QWidget*>(limitHeading_), limitInfo_})
            only->setVisible(column);
        // The limit has no heading of its own in a narrow dialog, so its help is with the members.
        const QString members =
            tr("A team has one leader and up to three reviewers. Create starts every member as a "
               "new conversation; the leader gives each developer its lane.");
        const QString limits =
            tr("With a limit, the leader and reviewers compact after a turn that ends above it: "
               "the conversation goes on from a summary. A developer at or above it starts a new "
               "context from a summary of its task the next time the team wakes it.");
        setTeamInfo(membersInfo_, column ? members : members + QStringLiteral("\n\n") + limits);
        setTeamInfo(limitInfo_, limits);
    }
    int y = header + px(kRowGap);
    for (const Row& row : rows_) {
        const int height = row.limit->sizeHint().height();
        const auto centered = [&](QLabel* label, const int x, const int top, const int w) {
            put(label, x, top, w, height);
        };
        centered(row.label, 0, y, px(kCountX - kLabelGap));
        if (auto* fixed = qobject_cast<QLabel*>(row.count))
            // Lined up with the number inside the choices below it.
            centered(fixed, px(kCountX + 11), y, px(kCountWidth - 11));
        else
            put(row.count, px(kCountX), y, px(kCountWidth), height);
        const bool under = width < px(kAgentX + kLeastAgentWidth);
        const int agentX = under ? 0 : px(kAgentX);
        if (under)
            y += height + px(kRowGap);
        put(row.agent, agentX, y, qMin(px(kAgentWidth), width - agentX), height);
        if (!column)
            y += height + px(kRowGap);
        if (apply)
            row.limitLabel->setVisible(!column && limitX > 0);
        centered(row.limitLabel, 0, y, px(kCountX - kLabelGap));
        put(row.limit, limitX, y, qMin(limitWidth, width - limitX), height);
        y += height;
        if (!row.note->isHidden()) {
            y += px(kNoteGap);
            const int noteHeight = row.note->heightForWidth(width - limitX);
            put(row.note, limitX, y, width - limitX, noteHeight);
            y += noteHeight;
        }
        y += px(kRowGap);
    }
    if (!afterPlanning_->isHidden()) {
        const int wanted = afterPlanning_->heightForWidth(width);
        const int alert = wanted > 0 ? wanted : afterPlanning_->sizeHint().height();
        put(afterPlanning_, 0, y, width, alert);
        y += alert + px(kRowGap);
    }
    const int noteHeight = note_->heightForWidth(width);
    put(note_, 0, y, width, noteHeight);
    return y + noteHeight;
}

int TeamMembersFields::heightForWidth(const int width) const { return place(width, false); }

QSize TeamMembersFields::sizeHint() const {
    const int width =
        px(kAgentX + kAgentWidth + kColumnGap) + rows_.first().limit->sizeHint().width();
    return {width, heightForWidth(width)};
}

QSize TeamMembersFields::minimumSizeHint() const { return {px(kCountX + kCountWidth), 0}; }

void TeamMembersFields::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    place(width(), true);
}

bool TeamMembersFields::event(QEvent* event) {
    if (event->type() == QEvent::LayoutRequest)
        relayout();
    return QWidget::event(event);
}

} // namespace faifocode
