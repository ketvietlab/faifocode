#include "teams/TeamReviewSettings.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamReviewSettings", text); }

} // namespace

QString team_review::summary(const int rounds, const QString& place) {
    const QString passes = rounds == unlimitedRounds ? tr("Unlimited review passes")
                           : rounds == 1             ? tr("1 review pass")
                                                     : tr("%1 review passes").arg(rounds);
    return place == pullRequest ? tr("%1 on the pull request").arg(passes)
                                : tr("%1 on the board").arg(passes);
}

QString team_review::summary(const QJsonObject& team) { return summary(rounds(team), place(team)); }

int team_review::rounds(const QJsonObject& team) {
    const int rounds = team.value(QStringLiteral("max_rounds")).toInt(standardRounds);
    return rounds >= unlimitedRounds && rounds <= maximumRounds ? rounds : standardRounds;
}

QString team_review::place(const QJsonObject& team) {
    return team.value(QStringLiteral("review_place")).toString() == pullRequest ? pullRequest
                                                                                : board;
}

// Absent on an older engine's team: on, as the engine reads it.
bool team_review::developerFixesMinor(const QJsonObject& team) {
    return team.value(QStringLiteral("developer_fixes_minor")).toBool(true);
}

// Made without a parent, so the keyboard comes to each control where it is read.
TeamReviewFields::TeamReviewFields(const int rounds, const QString& place,
                                   const bool developerFixesMinor, const QString& note,
                                   QWidget* parent)
    : QWidget(parent), rounds_(new faifo::Select),
      place_(new faifo::SegmentedControl({tr("Board"), tr("Pull request")})),
      minor_(new faifo::Checkbox(tr("Developers fix p2 findings without another pass"))) {
    setObjectName(QStringLiteral("teamReviewFields"));
    auto* grid = new TeamFieldGrid(this, 2);
    rounds_->setObjectName(QStringLiteral("teamReviewRounds"));
    rounds_->setAccessibleName(tr("Review passes per PR"));
    for (int value = 1; value <= team_review::maximumRounds; ++value)
        rounds_->addItem(QString::number(value), value);
    roundsRow_ = new TeamField(tr("Review passes per PR"), rounds_, false);
    roundsRow_->setObjectName(QStringLiteral("teamReviewRoundsRow"));
    grid->add(roundsRow_);
    place_->setObjectName(QStringLiteral("teamReviewPlace"));
    place_->setAccessibleName(tr("Review on"));
    placeRow_ = new TeamField(tr("Review on"), place_, false);
    placeRow_->setObjectName(QStringLiteral("teamReviewPlaceRow"));
    grid->add(placeRow_);
    auto* minorRow = new QWidget;
    minorRow->setObjectName(QStringLiteral("teamReviewMinorRow"));
    auto* column = new QVBoxLayout(minorRow);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(team_page::px(4));
    if (!note.isEmpty()) {
        auto* applies = new QLabel(note);
        applies->setObjectName(QStringLiteral("teamReviewNote"));
        applies->setWordWrap(true);
        styleTeamFormText(applies, TeamFormText::Caption);
        grid->add(applies, 2);
        auto* label = new QLabel(tr("Minor findings"));
        styleTeamFormText(label, TeamFormText::Label);
        column->addWidget(label);
    }
    minor_->setObjectName(QStringLiteral("teamReviewDeveloperFixesMinor"));
    minor_->setAccessibleName(minor_->text());
    column->addWidget(new TeamCheck(
        minor_, tr("When a review finds only p2 or nit findings, the developer fixes them, checks "
                   "the work again and the task is ready to merge. Any p0 or p1 finding still goes "
                   "back to the reviewer.")));
    grid->add(minorRow, 2);
    connect(rounds_, &QComboBox::currentIndexChanged, this, &TeamReviewFields::updateHelp);
    connect(place_, &faifo::SegmentedControl::currentChanged, this, &TeamReviewFields::updateHelp);
    setValues(rounds, place, developerFixesMinor);
}

int TeamReviewFields::rounds() const { return rounds_->currentData().toInt(); }

QString TeamReviewFields::place() const {
    return place_->currentIndex() == 1 ? team_review::pullRequest : team_review::board;
}

bool TeamReviewFields::developerFixesMinor() const { return minor_->isChecked(); }

void TeamReviewFields::setValues(const int rounds, const QString& place,
                                 const bool developerFixesMinor) {
    if (rounds == team_review::unlimitedRounds)
        offerUnlimited(true);
    const int index = rounds_->findData(rounds);
    rounds_->setCurrentIndex(index >= 0 ? index : rounds_->findData(team_review::standardRounds));
    place_->setCurrentIndex(place == team_review::pullRequest ? 1 : 0);
    minor_->setChecked(developerFixesMinor);
    updateHelp();
}

void TeamReviewFields::offerUnlimited(const bool offered) {
    const int index = rounds_->findData(team_review::unlimitedRounds);
    if (offered == (index >= 0))
        return;
    if (offered) {
        rounds_->addItem(tr("Unlimited"), team_review::unlimitedRounds);
    } else {
        if (rounds_->currentIndex() == index)
            rounds_->setCurrentIndex(rounds_->findData(team_review::standardRounds));
        rounds_->removeItem(index);
    }
    // Measures the select again: the new item is wider than a digit.
    roundsRow_->setControlWidth(0);
}

void TeamReviewFields::setUnlimitedSupported(const bool supported) {
    offerUnlimited(supported);
    updateHelp();
}

void TeamReviewFields::focusRounds() { rounds_->setFocus(); }

void TeamReviewFields::updateHelp() {
    const bool unlimited = rounds() == team_review::unlimitedRounds;
    roundsRow_->setHelp(unlimited ? tr("Reviews until no finding blocks. The automatic turn "
                                       "limit still applies.")
                                  : tr("After pass %1, the leader decides.").arg(rounds()));
    roundsRow_->setInfo(
        tr("About review passes"),
        unlimited ? tr("Findings go back to the developer and are reviewed again until none "
                       "blocks. The team's limit of automatic turns still applies.")
        : rounds() == 1
            ? tr("Findings in the only pass go to the leader, who decides.")
            : tr("Findings go back to the developer until pass %1; findings in pass %1 go to "
                 "the leader, who decides.")
                  .arg(rounds()));
    placeRow_->setHelp(place() == team_review::pullRequest
                           ? tr("Findings become a PR comment; the board keeps the verdict and "
                                "link. Without a PR, they stay on the board.")
                           : tr("Findings stay on the task."));
}

faifo::Dialog* teamReviewSettings(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team) {
    const QString teamId = team.value(QStringLiteral("id")).toString();
    auto* dialog = new faifo::Dialog(
        tr("Review for %1").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("teamReviewDialog"));
    // The kit's dialog hides when it finishes; this one is made for one change.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(10));
    auto* fields = new TeamReviewFields(team_review::rounds(team), team_review::place(team),
                                        team_review::developerFixesMinor(team),
                                        tr("Applies from the next review request; a review in "
                                           "progress keeps its passes and place. A task that "
                                           "already had more passes goes to the leader."),
                                        body);
    fields->setUnlimitedSupported(teams->reviewUnlimitedSupported() ||
                                  team_review::rounds(team) == team_review::unlimitedRounds);
    QObject::connect(teams, &TeamDirectory::reviewUnlimitedSupportChanged, fields, [teams, fields] {
        fields->setUnlimitedSupported(teams->reviewUnlimitedSupported());
    });
    layout->addWidget(fields);
    auto* refusal = team_dialogs::banner(faifo::BannerTone::Danger, tr("Not saved"), {}, body);
    refusal->setObjectName(QStringLiteral("teamReviewRefusal"));
    refusal->hide();
    layout->addWidget(refusal);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* save = dialog->addButton(tr("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamReviewSave"));
    const QString key = TeamCommands::key(teamId, QStringLiteral("review"));
    teams->commands()->bind(save, key);
    const int rounds = team_review::rounds(team);
    const QString place = team_review::place(team);
    const bool minorFixes = team_review::developerFixesMinor(team);
    QObject::connect(
        save, &QAbstractButton::clicked, dialog,
        [dialog, teams, teamId, key, fields, refusal, rounds, place, minorFixes] {
            if (fields->rounds() == rounds && fields->place() == place &&
                fields->developerFixesMinor() == minorFixes) {
                dialog->accept();
                return;
            }
            if (teams->commands()->isPending(key))
                return;
            const QPointer<faifo::Dialog> alive(dialog);
            teams->commands()->send(
                key, {}, QStringLiteral("team.update"),
                {{QStringLiteral("team_id"), teamId},
                 {QStringLiteral("max_rounds"), fields->rounds()},
                 {QStringLiteral("review_place"), fields->place()},
                 {QStringLiteral("developer_fixes_minor"), fields->developerFixesMinor()}},
                [alive, refusal](const QJsonObject& result, const QString& failure) {
                    if (!alive)
                        return;
                    if (failure.isEmpty()) {
                        alive->accept();
                        return;
                    }
                    const QString message =
                        result.value(QStringLiteral("error_message")).toString();
                    refusal->setMessage(message.isEmpty() ? failure : message);
                    refusal->show();
                });
        });
    dialog->open();
    // The dialog takes the first Tab stop, which is the row's info button.
    fields->focusRounds();
    return dialog;
}

} // namespace faifocode
