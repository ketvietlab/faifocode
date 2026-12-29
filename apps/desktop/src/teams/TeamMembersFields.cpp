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
// The least the agent keeps when the handover has a column.
constexpr int kHandoverAgentWidth = 180;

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
        if (role == leader) {
            // Read after the leader's limit.
            handoverHeading_ = text(tr("Handover"), TeamFormText::Caption, this);
            handoverHeading_->setWordWrap(false);
            handoverInfo_ = teamInfoButton(tr("About handover"), {}, this);
            handoverInfo_->setObjectName(QStringLiteral("teamHandoverInfo"));
            setTeamInfo(handoverInfo_,
                        tr("Looked at only after a compaction: when more than this is left, the "
                           "leader writes a note and continues in a new context that remembers "
                           "only the note. Compaction summarizes the same context. On Codex and "
                           "Claude."));
            handover_ = new TeamContextLimitField(team_context::Kind::Handover,
                                                  tr("Handover: %1").arg(name), this);
            handover_->setObjectName(QStringLiteral("teamHandoverLimit"));
            connect(handover_, &TeamContextLimitField::changed, this, &TeamMembersFields::refresh);
            handoverNote_ = text({}, TeamFormText::Caption, this);
            handoverNote_->setObjectName(QStringLiteral("teamHandoverNote"));
        }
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
    handover_->disconnect(this);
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

void TeamMembersFields::setHandoverSupported(const bool supported) {
    if (handoverSupported_ == supported)
        return;
    handoverSupported_ = supported;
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
    if (offersHandover() && !handover_->check() && !wrong)
        wrong = handover_;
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
    if (offersHandover())
        payload.insert(team_context::rules(team_context::Kind::Handover).key, handover_->value());
    return payload;
}

void TeamMembersFields::refresh() {
    // Setting up the rows comes here before the handover exists.
    if (rows_.size() == 3) {
        // A limit that is itself wrong is said at its own field only.
        const TeamContextLimitField* limit = rows_.first().limit;
        handover_->setCeiling(limit->isValid() ? qMax(0, limit->value()) : 0);
        const QString wrong = handover_->error();
        styleTeamFormText(handoverNote_,
                          wrong.isEmpty() ? TeamFormText::Caption : TeamFormText::Error);
        handoverNote_->setText(!wrong.isEmpty()         ? wrong
                               : handover_->isCustom()  ? handover_->range()
                               : handover_->value() > 0 ? tr("Checked after compaction.")
                                                        : QString{});
    }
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

bool TeamMembersFields::beside(const int width) const {
    return offersHandover() && width >= px(kAgentX + kHandoverAgentWidth + 2 * kColumnGap) +
                                            2 * handover_->choiceWidthHint();
}

bool TeamMembersFields::wide(const int width) const {
    if (beside(width))
        return true;
    return width >= px(kAgentX) + px(kAgentWidth) + px(kColumnGap) +
                        rows_.first().limit->besideSizeHint().width();
}

// Returns the height the table needs in `width`; with `apply`, also places it.
int TeamMembersFields::place(const int width, const bool apply) const {
    const bool column = wide(width);
    const bool three = beside(width);
    if (apply) {
        for (const Row& row : rows_)
            row.limit->setCompact(three);
        handover_->setCompact(three);
    }
    const int choice = handover_->choiceWidthHint();
    // Three columns leave the agent what two choices do not take.
    const int agentWidth =
        three ? qMin(px(kAgentWidth), width - px(kAgentX + 2 * kColumnGap) - 2 * choice)
              : px(kAgentWidth);
    const int limitWidth = three ? choice : rows_.first().limit->besideSizeHint().width();
    const int limitX = three                               ? px(kAgentX + kColumnGap) + agentWidth
                       : column                            ? px(kAgentX + kAgentWidth + kColumnGap)
                       : width - px(kCountX) >= limitWidth ? px(kCountX)
                                                           : 0;
    const int handoverX = three ? limitX + choice + px(kColumnGap) : limitX;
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
    if (three) {
        const int after = one(handoverHeading_, handoverX);
        put(handoverInfo_, after, (header - handoverInfo_->height()) / 2, handoverInfo_->width(),
            handoverInfo_->height());
    }
    if (apply) {
        handover_->setVisible(offersHandover());
        handoverNote_->setVisible(offersHandover() && !handoverNote_->text().isEmpty());
        // Under the limit, its help stays beside its label.
        handoverHeading_->setVisible(offersHandover());
        handoverInfo_->setVisible(offersHandover());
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
        const int height = row.limit->besideSizeHint().height();
        const bool leads = row.role == leader;
        // Compact fields are taller with a typed number.
        const auto fieldHeight = [three, height](const TeamContextLimitField* field) {
            return three ? qMax(height, field->compactHeight()) : height;
        };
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
        put(row.agent, agentX, y, qMin(agentWidth, width - agentX), height);
        if (!column)
            y += height + px(kRowGap);
        if (apply)
            row.limitLabel->setVisible(!column && limitX > 0);
        centered(row.limitLabel, 0, y, px(kCountX - kLabelGap));
        // A field with what is said under it, from `top`; returns where that ends.
        const auto stack = [&](TeamContextLimitField* field, QLabel* note, const bool said,
                               const int x, const int top, const int w) {
            const int tall = fieldHeight(field);
            put(field, x, top, qMin(limitWidth, w), tall);
            int end = top + tall;
            if (said) {
                const int noteHeight = note->heightForWidth(w);
                put(note, x, end + px(kNoteGap), w, noteHeight);
                end += px(kNoteGap) + noteHeight;
            }
            return end;
        };
        const bool hand = leads && offersHandover();
        const bool handSaid = hand && !handoverNote_->text().isEmpty();
        int end = stack(row.limit, row.note, !row.note->isHidden(), limitX, y,
                        three ? choice : width - limitX);
        if (hand && three) {
            end = qMax(end,
                       stack(handover_, handoverNote_, handSaid, handoverX, y, width - handoverX));
        } else if (hand) {
            end += px(kRowGap);
            // Its own line, named where the columns have no heading for it.
            const int after = px(kInfoGap) + handoverHeading_->sizeHint().width();
            put(handoverHeading_, 0, end, handoverHeading_->sizeHint().width(), height);
            put(handoverInfo_, after, end + (height - handoverInfo_->height()) / 2,
                handoverInfo_->width(), handoverInfo_->height());
            const int x = limitX > 0 ? limitX : 0;
            const int top = limitX > 0 ? end : end + height;
            end = stack(handover_, handoverNote_, handSaid, x, top, width - x);
        }
        y = qMax(y + height, end) + px(kRowGap);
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
        px(kAgentX + kAgentWidth + kColumnGap) + rows_.first().limit->besideSizeHint().width();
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
