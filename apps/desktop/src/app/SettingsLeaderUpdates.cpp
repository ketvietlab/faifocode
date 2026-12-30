#include "app/SettingsLeaderUpdates.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "app/SettingsRows.h"
#include "teams/TeamFieldGrid.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

const QString kKey = QStringLiteral("leader_updates");

QLabel* textLabel(const QString& text, const char* objectName, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QString::fromLatin1(objectName));
    label->setWordWrap(true);
    return label;
}

} // namespace

SettingsLeaderUpdates::SettingsLeaderUpdates(Requester requester, QWidget* parent)
    : QWidget(parent), requester_(std::move(requester)),
      routine_(new TeamLeaderHoldField(TeamLeaderHoldField::Kind::Routine,
                                       tr("Hold routine updates"), this)),
      reply_(new TeamLeaderHoldField(TeamLeaderHoldField::Kind::Reply,
                                     tr("Hold replies to the leader"), this)),
      info_(new faifo::Checkbox(tr("Send information-only updates with the next update"), this)),
      restore_(new faifo::Button(tr("Restore defaults"), faifo::ButtonVariant::Ghost, this)),
      error_(textLabel({}, "leaderUpdatesError", this)) {
    setObjectName(QStringLiteral("settingsLeaderUpdates"));
    routine_->setObjectName(QStringLiteral("leaderUpdatesRoutine"));
    reply_->setObjectName(QStringLiteral("leaderUpdatesReply"));
    info_->setObjectName(QStringLiteral("leaderUpdatesInfo"));
    info_->setAccessibleName(info_->text());
    info_->setWordWrap(true);
    restore_->setObjectName(QStringLiteral("leaderUpdatesDefaults"));
    styleTeamFormText(error_, TeamFormText::Error);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addSpacing(20);
    layout->addWidget(settings_rows::divider(this));
    layout->addSpacing(20);
    layout->addWidget(textLabel(tr("Leader updates"), "settingsWorkspaceSubheading", this));
    layout->addSpacing(6);
    layout->addWidget(textLabel(
        tr("Updates that can wait reach the leader together, in one turn. A longer hold uses "
           "fewer tokens, but the leader reacts later."),
        "settingsWorkspaceIntro", this));
    layout->addSpacing(14);
    layout->addWidget(settings_rows::field(
        tr("Hold routine updates"),
        tr("Idle developers, tasks ready to merge, messages that need no reply."), routine_, this));
    layout->addSpacing(14);
    layout->addWidget(settings_rows::field(tr("Hold replies to the leader"),
                                           tr("Answers to what the leader asked."), reply_, this));
    layout->addSpacing(14);
    layout->addWidget(info_);
    layout->addSpacing(4);
    layout->addWidget(textLabel(
        tr("A linked pull request, a merge that was seen, a task that became ready, a clean "
           "review whose merge check is still running. They go out alone after 10 minutes if "
           "nothing else comes."),
        "settingsWorkspaceHelp", this));
    layout->addSpacing(14);
    layout->addWidget(textLabel(
        tr("Never held: your messages and decisions, blocked tasks, and requests that need a "
           "reply. What is being held goes out with them. Teams use these values, existing ones "
           "too, unless a team has its own."),
        "settingsWorkspaceHelp", this));
    layout->addSpacing(8);
    layout->addWidget(error_);
    auto* actions = new QHBoxLayout;
    actions->addStretch(1);
    actions->addWidget(restore_);
    layout->addLayout(actions);

    // The row gives its control 200 px, and what is inside these grows with the zoom.
    const auto fitZoom = [this] {
        const int width = qRound(faifo::Appearance::instance().scaled(200));
        routine_->setFixedWidth(width);
        reply_->setFixedWidth(width);
    };
    fitZoom();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, fitZoom);
    connect(routine_, &TeamLeaderHoldField::chosen, this, &SettingsLeaderUpdates::save);
    connect(reply_, &TeamLeaderHoldField::chosen, this, &SettingsLeaderUpdates::save);
    connect(info_, &QAbstractButton::clicked, this, &SettingsLeaderUpdates::save);
    connect(restore_, &QAbstractButton::clicked, this, [this] {
        display(standard_);
        save();
    });
    showError({});
    setVisible(false);
}

QString SettingsLeaderUpdates::error() const { return error_->text(); }

void SettingsLeaderUpdates::load(const QJsonObject& settings) {
    const auto values = leader_updates::fromJson(settings.value(kKey));
    setVisible(values.has_value());
    // What the user chose meanwhile is on its way and its own answer shows it.
    if (!values || pending_)
        return;
    standard_ = leader_updates::fromJson(settings.value(kKey + QStringLiteral("_default")))
                    .value_or(leader_updates::Values{});
    saved_ = *values;
    if (!routine_->isTyping() && !reply_->isTyping())
        display(saved_);
    restore_->setEnabled(saved_ != standard_);
    showError({});
}

void SettingsLeaderUpdates::save() {
    leader_updates::Values values{routine_->seconds(), reply_->seconds(), info_->isChecked()};
    // A number that is not usable says so beside its field and keeps no other choice back.
    if (values.routineSeconds < 0)
        values.routineSeconds = saved_.routineSeconds;
    if (values.replySeconds < 0)
        values.replySeconds = saved_.replySeconds;
    if (pending_ || !requester_ || values == saved_)
        return;
    pending_ = true;
    showError({});
    const QPointer<SettingsLeaderUpdates> alive(this);
    requester_(QStringLiteral("team.settings.update"),
               QJsonObject{{kKey, leader_updates::toJson(values)}},
               [alive, values](const QJsonObject& result, const QString& error) {
                   if (!alive)
                       return;
                   alive->receive(result, error);
                   // What was chosen while this was out is saved now.
                   if (error.isEmpty() && alive->saved_ == values)
                       alive->save();
               });
}

void SettingsLeaderUpdates::receive(const QJsonObject& result, const QString& error) {
    pending_ = false;
    if (!error.isEmpty()) {
        const QString message = result.value(QStringLiteral("error_message")).toString();
        // The controls say what the engine keeps, not what it refused.
        display(saved_);
        showError(message.isEmpty() ? error : message);
        return;
    }
    if (const auto values = leader_updates::fromJson(
            result.value(QStringLiteral("settings")).toObject().value(kKey)))
        saved_ = *values;
    restore_->setEnabled(saved_ != standard_);
}

void SettingsLeaderUpdates::display(const leader_updates::Values& values) {
    routine_->load(values.routineSeconds);
    reply_->load(values.replySeconds);
    info_->setChecked(values.infoRides);
}

void SettingsLeaderUpdates::showError(const QString& message) {
    error_->setText(message);
    error_->setVisible(!message.isEmpty());
}

} // namespace faifocode
