#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamTaskDialog.h"
#include "teams/TeamTaskForms.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QPointer>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

// The task dialog's actions: presenting it, reading its history and handing the task over.

namespace faifocode {

QWidget* TeamTaskDialog::pullRequestLink(const QString& value, QWidget* parent) {
    const QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.isRelative() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http")))
        return nullptr;
    auto* open = new faifo::Button(tr("Open"), faifo::ButtonVariant::Ghost, parent);
    open->setControlSize(faifo::ControlSize::Small);
    open->setToolTip(value);
    open->setAccessibleName(tr("Open %1").arg(value));
    connect(open, &QAbstractButton::clicked, open, [url] { QDesktopServices::openUrl(url); });
    return open;
}

void TeamTaskDialog::readHistory(const bool earlier) {
    if (historyPending_) {
        historyAgain_ = historyAgain_ || !earlier;
        return;
    }
    if (earlier && historyStart_ <= 0)
        return;
    historyPending_ = true;
    QJsonObject payload{{QStringLiteral("team_id"), teamId_},
                        {QStringLiteral("task_id"), taskId_},
                        {QStringLiteral("history_limit"), 50}};
    if (earlier)
        payload.insert(QStringLiteral("history_before"), historyStart_);
    const QPointer<TeamTaskDialog> alive(this);
    teams_->request(
        QStringLiteral("team.task.get"), payload,
        [alive, earlier](const QJsonObject& result, const QString& error) {
            if (!alive)
                return;
            alive->historyPending_ = false;
            const QJsonObject task = result.value(QStringLiteral("task")).toObject();
            // A team update while this read was in flight requires a new read. Never let
            // the old reply repaint findings (or queue history) onto the newer task.
            const bool current = error.isEmpty() && !alive->historyAgain_ &&
                                 task.value(QStringLiteral("id")).toString() == alive->taskId_;
            // Only findings that would show differently need a build of their own.
            const QJsonValue findingsBefore = alive->auditFindings();
            if (current)
                alive->auditDetails_ = task;
            // The first read of an archived task is what there is to show.
            const bool detailsChanged =
                current && (alive->auditFindings() != findingsBefore ||
                            (task.contains(QStringLiteral("archived_round")) &&
                             alive->shownInput() != alive->shown_));
            bool rebuilt = false;
            if (current && task.contains(QStringLiteral("history_total"))) {
                const QJsonArray page = task.value(QStringLiteral("history")).toArray();
                const qsizetype start = task.value(QStringLiteral("history_start")).toInteger();
                const qsizetype shownEnd = alive->historyStart_ + alive->history_.size();
                qsizetype first = alive->historyStart_;
                QJsonArray joined;
                if (earlier && alive->historyRead_ && start + page.size() == alive->historyStart_) {
                    // The page before the first entry shown.
                    joined = page;
                    for (const auto& value : alive->history_)
                        joined.append(value);
                    first = start;
                } else if (!earlier && alive->historyRead_ && start >= alive->historyStart_ &&
                           start <= shownEnd) {
                    // A newer page: keep what was read before it.
                    for (qsizetype index = 0; index < start - alive->historyStart_; ++index)
                        joined.append(alive->history_.at(index));
                    for (const auto& value : page)
                        joined.append(value);
                } else {
                    joined = page;
                    first = start;
                }
                const qsizetype total = task.value(QStringLiteral("history_total")).toInteger();
                // T-6: the history as it is shown already builds nothing again.
                const bool same = alive->historyRead_ && joined == alive->history_ &&
                                  first == alive->historyStart_ && total == alive->historyTotal_;
                alive->history_ = joined;
                alive->historyStart_ = first;
                alive->historyTotal_ = total;
                alive->historyRead_ = true;
                if (!same) {
                    alive->rebuild();
                    rebuilt = true;
                }
            }
            // The review details can change while the history stays the same.
            if (detailsChanged && !rebuilt)
                alive->rebuild();
            if (std::exchange(alive->historyAgain_, false))
                alive->readHistory();
        });
}

QString TeamTaskDialog::handoverKey() const {
    return TeamCommands::key(teamId_, QStringLiteral("task/%1/handover").arg(taskId_));
}

faifo::Dialog* TeamTaskDialog::openHandover() {
    if (handover_ || !canHandOver_)
        return handover_;
    auto* dialog = new faifo::Dialog(ownerSession_.isEmpty() ? tr("Assign %1").arg(taskId_)
                                                             : tr("Hand over %1").arg(taskId_),
                                     this);
    dialog->setObjectName(QStringLiteral("teamHandoverDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(form_);
    form_->show();
    error_->setVisible(false);
    reason_->setInvalid(false);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* hand = dialog->addButton(ownerSession_.isEmpty() ? tr("Assign") : tr("Hand over"),
                                   faifo::ButtonVariant::Primary);
    hand->setObjectName(QStringLiteral("teamHandoverButton"));
    teams_->commands()->bind(hand, handoverKey());
    connect(hand, &QAbstractButton::clicked, this, &TeamTaskDialog::handOver);
    // The fields outlive the dialog: they come back here before it deletes its body.
    connect(dialog, &faifo::Dialog::finished, this, [this, dialog] {
        form_->hide();
        form_->setParent(this);
        // A finished dialog only hides: forget it, so Hand over… opens a new one.
        if (handover_ == dialog)
            handover_ = nullptr;
        dialog->deleteLater();
    });
    handover_ = dialog;
    dialog->open();
    return dialog;
}

void TeamTaskDialog::handOver() {
    const QString owner = owner_->currentData().toString();
    const QString reason = reason_->text().trimmed();
    const auto fail = [this](const QString& message) {
        error_->setText(message);
        error_->setVisible(!message.isEmpty());
    };
    if (owner.isEmpty())
        return fail(tr("Choose the new owner."));
    if (reason.isEmpty()) {
        reason_->setInvalid(true);
        return fail(tr("Give the reason for the handover."));
    }
    reason_->setInvalid(false);
    fail({});
    const QPointer<TeamTaskDialog> alive(this);
    // The answer belongs to the dialog that asked. One that was cancelled meanwhile, or
    // replaced by a new one with a new draft, is not touched by it; the task itself shows
    // the new owner either way.
    const QPointer<faifo::Dialog> asked(handover_);
    teams_->commands()->send(handoverKey(), {}, QStringLiteral("team.task.handover"),
                             {{QStringLiteral("team_id"), teamId_},
                              {QStringLiteral("task_id"), taskId_},
                              {QStringLiteral("owner"), owner},
                              {QStringLiteral("reason"), reason}},
                             [alive, asked, fail](const QJsonObject&, const QString& error) {
                                 if (!alive || asked != alive->handover_)
                                     return;
                                 fail(error);
                                 if (!error.isEmpty())
                                     return;
                                 alive->reason_->clear();
                                 // Done: back to the task, which now shows its new owner.
                                 if (alive->handover_)
                                     alive->handover_->accept();
                             });
}

faifo::Dialog* TeamTaskDialog::present(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                       const QString& taskId) {
    const auto team = teams->team(teamId);
    QString title;
    if (team)
        for (const auto& value : team->value(QStringLiteral("tasks")).toArray())
            if (value.toObject().value(QStringLiteral("id")).toString() == taskId)
                title = value.toObject().value(QStringLiteral("title")).toString();
    auto* dialog = new faifo::Dialog(QStringLiteral("%1 · %2").arg(taskId, title), anchor);
    dialog->setObjectName(QStringLiteral("teamTaskDialog"));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new TeamTaskDialog(teams, teamId, taskId);
    dialog->setBody(body);
    dialog->setCardWidth(kCardWidth);
    auto* edit = dialog->addButton(tr("Edit…"), faifo::ButtonVariant::Ghost);
    edit->setObjectName(QStringLiteral("teamTaskEditOpen"));
    connect(edit, &QAbstractButton::clicked, body, [body, teams, teamId, taskId] {
        TeamTaskForms::openEdit(body->window(), teams, teamId, taskId);
    });
    auto* move = dialog->addButton(tr("Change state…"), faifo::ButtonVariant::Ghost);
    move->setObjectName(QStringLiteral("teamTaskStateOpen"));
    connect(move, &QAbstractButton::clicked, body, [body, teams, teamId, taskId] {
        TeamTaskForms::openState(body->window(), teams, teamId, taskId);
    });
    auto* findings = dialog->addButton(tr("Close findings…"), faifo::ButtonVariant::Ghost);
    findings->setObjectName(QStringLiteral("teamTaskFindingsOpen"));
    connect(findings, &QAbstractButton::clicked, body, [body, teams, teamId, taskId] {
        TeamTaskForms::openFindings(body->window(), teams, teamId, taskId);
    });
    auto* hand = dialog->addButton(tr("Hand over…"), faifo::ButtonVariant::Ghost);
    hand->setObjectName(QStringLiteral("teamHandoverOpen"));
    connect(hand, &QAbstractButton::clicked, body, &TeamTaskDialog::openHandover);
    auto* owner = dialog->addButton(tr("Open the owner"));
    owner->setObjectName(QStringLiteral("teamTaskOpenOwner"));
    connect(owner, &QAbstractButton::clicked, body, [body, dialog] {
        const QString session = body->ownerSession_;
        dialog->accept();
        emit body->ownerRequested(session);
    });
    auto* close = dialog->addButton(tr("Close"), faifo::ButtonVariant::Primary);
    connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    const auto follow = [edit, move, findings, hand, owner, body, teams](const bool hasOwner,
                                                                         const bool canHandOver) {
        // ADR 0144: a Linux machine that is away leaves the task to be read only.
        for (faifo::Button* change : {edit, move, findings, hand}) {
            change->setEnabled(!teams->isReadOnly());
            change->setToolTip(teams->isReadOnly() ? teams->unavailableReason() : QString{});
        }
        edit->setVisible(!body->state_.isEmpty() && body->state_ != QStringLiteral("done"));
        move->setVisible(!TeamTaskForms::stateChanges(body->state_).isEmpty());
        findings->setVisible(body->openFindings_ > 0 &&
                             (body->state_ == QStringLiteral("in_progress") ||
                              body->state_ == QStringLiteral("blocked")));
        owner->setVisible(hasOwner);
        hand->setVisible(canHandOver);
        hand->setText(body->ownerSession_.isEmpty() ? tr("Assign…") : tr("Hand over…"));
    };
    connect(body, &TeamTaskDialog::actionsChanged, dialog, follow);
    follow(!body->ownerSession_.isEmpty(), body->canHandOver_);
    dialog->open();
    return dialog;
}

} // namespace faifocode
