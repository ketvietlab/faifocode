#include "teams/TeamReviewSettings.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QPointer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamReviewSettings", text); }

// Two radios side by side, as New team lays out who merges.
QWidget* pair(faifo::Radio* first, faifo::Radio* second, QWidget* parent) {
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* group = new QButtonGroup(row);
    group->addButton(first);
    group->addButton(second);
    layout->addWidget(first);
    layout->addWidget(second);
    layout->addStretch();
    return row;
}

} // namespace

QString team_review::summary(const int rounds, const QString& place) {
    const QString passes = rounds == 1 ? tr("1 review pass") : tr("%1 review passes").arg(rounds);
    return place == pullRequest ? tr("%1 on the pull request").arg(passes)
                                : tr("%1 on the board").arg(passes);
}

QString team_review::summary(const QJsonObject& team) { return summary(rounds(team), place(team)); }

int team_review::rounds(const QJsonObject& team) {
    const int rounds = team.value(QStringLiteral("max_rounds")).toInt(standardRounds);
    return rounds >= 1 && rounds <= maximumRounds ? rounds : standardRounds;
}

QString team_review::place(const QJsonObject& team) {
    return team.value(QStringLiteral("review_place")).toString() == pullRequest ? pullRequest
                                                                                : board;
}

// Absent on an older engine's team: on, as the engine reads it.
bool team_review::developerFixesMinor(const QJsonObject& team) {
    return team.value(QStringLiteral("developer_fixes_minor")).toBool(true);
}

TeamReviewFields::TeamReviewFields(const int rounds, const QString& place,
                                   const bool developerFixesMinor, const QString& note,
                                   QWidget* parent)
    : QWidget(parent), note_(note), rounds_(new faifo::Select(this)),
      board_(new faifo::Radio(tr("Board"), this)),
      pullRequest_(new faifo::Radio(tr("Pull request"), this)),
      minor_(new faifo::Checkbox(tr("Developers fix p2 findings without another pass"), this)) {
    setObjectName(QStringLiteral("teamReviewFields"));
    rounds_->setObjectName(QStringLiteral("teamReviewRounds"));
    for (int value = 1; value <= team_review::maximumRounds; ++value)
        rounds_->addItem(QString::number(value), value);
    board_->setObjectName(QStringLiteral("teamReviewPlaceBoard"));
    pullRequest_->setObjectName(QStringLiteral("teamReviewPlacePullRequest"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(12));
    roundsRow_ = new faifo::FieldRow(tr("Max review passes per PR"), rounds_, {}, this);
    roundsRow_->setObjectName(QStringLiteral("teamReviewRoundsRow"));
    placeRow_ = new faifo::FieldRow(tr("Review on"), pair(board_, pullRequest_, this), {}, this);
    placeRow_->setObjectName(QStringLiteral("teamReviewPlaceRow"));
    layout->addWidget(roundsRow_);
    layout->addWidget(placeRow_);
    minor_->setObjectName(QStringLiteral("teamReviewDeveloperFixesMinor"));
    minor_->setAccessibleName(minor_->text());
    auto* minorRow = new faifo::FieldRow(
        tr("Minor findings"), minor_,
        tr("When a review finds only p2 or nit findings, the developer fixes them, checks the "
           "work again and the task is ready to merge. Any p0 or p1 finding still goes back to "
           "the reviewer."),
        this);
    minorRow->setObjectName(QStringLiteral("teamReviewMinorRow"));
    // New team's column is narrower than the settings dialog, more so when zoomed. Set after
    // the row, which fixes its control at one line and would cut off the wrapped label.
    minor_->setWordWrap(true);
    layout->addWidget(minorRow);
    connect(rounds_, &QComboBox::currentIndexChanged, this, &TeamReviewFields::updateHelp);
    for (faifo::Radio* radio : {board_, pullRequest_})
        connect(radio, &QAbstractButton::toggled, this, &TeamReviewFields::updateHelp);
    setValues(rounds, place, developerFixesMinor);
}

int TeamReviewFields::rounds() const { return rounds_->currentIndex() + 1; }

QString TeamReviewFields::place() const {
    return pullRequest_->isChecked() ? team_review::pullRequest : team_review::board;
}

bool TeamReviewFields::developerFixesMinor() const { return minor_->isChecked(); }

void TeamReviewFields::setValues(const int rounds, const QString& place,
                                 const bool developerFixesMinor) {
    rounds_->setCurrentIndex((rounds >= 1 && rounds <= team_review::maximumRounds
                                  ? rounds
                                  : team_review::standardRounds) -
                             1);
    (place == team_review::pullRequest ? pullRequest_ : board_)->setChecked(true);
    minor_->setChecked(developerFixesMinor);
    updateHelp();
}

void TeamReviewFields::updateHelp() {
    roundsRow_->setHelp(rounds() == 1
                            ? tr("Findings in the only pass go to the leader, who decides.")
                            : tr("Findings go back to the developer until pass %1; findings in "
                                 "pass %1 go to the leader, who decides.")
                                  .arg(rounds()));
    QString help = place() == team_review::pullRequest
                       ? tr("The reviewer reads the same diff, read-only. Its findings are posted "
                            "as a comment on the task's pull request; the board keeps the verdict "
                            "and the link. A task without a pull request is reviewed on the "
                            "board.")
                       : tr("The reviewer's findings are kept in the task's history on the "
                            "board.");
    if (!note_.isEmpty())
        help += QLatin1Char(' ') + note_;
    placeRow_->setHelp(help);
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
    layout->addWidget(fields);
    auto* refusal = new faifo::Banner(faifo::BannerTone::Danger, tr("Not saved"), {}, body);
    refusal->setObjectName(QStringLiteral("teamReviewRefusal"));
    refusal->hide();
    layout->addWidget(refusal);
    dialog->setBody(body);
    dialog->setCardWidth(480);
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
    return dialog;
}

} // namespace faifocode
