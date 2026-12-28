// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningRecovery.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"

#include <QJsonArray>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

namespace faifocode::team_planning {
namespace {

using Tr = TeamPage;
using team_page::Text;

class Recovery final : public QObject {
  public:
    Recovery(faifo::Dialog* dialog, QWidget* anchor, TeamDirectory* teams, const QString& id,
             qint64 round)
        : QObject(dialog), teams_(teams), request_{{"team_id", id}, {"round", round}} {
        dialog->setObjectName(QStringLiteral("teamPlanningRecoveryDialog"));
        dialog->setCardWidth(620);
        dialog->setCardHeight(600);
        auto* body = new QWidget;
        auto* layout = new QVBoxLayout(body);
        layout->setSpacing(team_page::px(8));
        layout->addWidget(new Text(Tr::tr("Merged pull request URL"), body));
        url_ = new faifo::TextField(body);
        url_->setObjectName(QStringLiteral("teamPlanningRecoveryUrl"));
        url_->setAccessibleName(Tr::tr("Merged pull request URL"));
        layout->addWidget(url_);
        status_ = new Text({}, body);
        status_->setWordWrap(true);
        status_->setObjectName(QStringLiteral("teamPlanningRecoveryStatus"));
        layout->addWidget(status_);
        auto* results = new QWidget(body);
        results_ = new QVBoxLayout(results);
        results_->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(results);
        dialog->setBody(team_dialogs::scrolling(body, anchor));
        connect(dialog->addButton(Tr::tr("Close"), faifo::ButtonVariant::Ghost),
                &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
        preview_ = dialog->addButton(Tr::tr("Verify source"), faifo::ButtonVariant::Secondary);
        preview_->setObjectName(QStringLiteral("teamPlanningRecoveryPreview"));
        apply_ = dialog->addButton(Tr::tr("Confirm recovery"), faifo::ButtonVariant::Primary);
        apply_->setObjectName(QStringLiteral("teamPlanningRecoveryConfirm"));
        apply_->setEnabled(false);
        connect(preview_, &QAbstractButton::clicked, this, [this] { submit(false); });
        connect(apply_, &QAbstractButton::clicked, this, [this] { submit(true); });
        connect(url_, &QLineEdit::textChanged, this, [this] { resetPreview(); });
        url_->setFocus();
    }

  private:
    void resetPreview() {
        choices_.clear();
        previewId_.clear();
        while (auto* item = results_->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        status_->clear();
        updateButtons();
    }

    void updateButtons() {
        const bool available = teams_ && teams_->isAvailable() && !pending_ && !completed_;
        preview_->setEnabled(available && !url_->text().trimmed().isEmpty());
        bool complete = available && !previewId_.isEmpty();
        for (auto* choice : choices_)
            complete &= choice->currentIndex() > 0;
        apply_->setEnabled(complete);
    }

    void submit(bool confirm) {
        if (!teams_ || pending_)
            return;
        auto payload = request_;
        payload.insert("pull_request", url_->text().trimmed());
        if (confirm) {
            QJsonObject selected;
            for (auto it = choices_.cbegin(); it != choices_.cend(); ++it) {
                const auto task = it.value()->currentData().toString();
                selected.insert(it.key(),
                                task.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(task));
            }
            payload.insert("choices", selected);
            payload.insert("preview_id", previewId_);
        } else {
            resetPreview();
        }
        pending_ = true;
        url_->setReadOnly(true);
        updateButtons();
        status_->setText(confirm ? Tr::tr("Confirming recovery…") : Tr::tr("Verifying source…"));
        teams_->request(confirm ? QStringLiteral("team.planning.sdd.recover")
                                : QStringLiteral("team.planning.sdd.recover.preview"),
                        payload,
                        [self = QPointer<Recovery>(this), confirm](const QJsonObject& reply,
                                                                   const QString& error) {
                            if (self)
                                self->takeReply(confirm, reply, error);
                        });
    }

    void takeReply(bool confirm, const QJsonObject& reply, const QString& error) {
        pending_ = false;
        if (!error.isEmpty() || reply.value("ok") != true) {
            url_->setReadOnly(false);
            auto message = reply.value("error_message").toString(error);
            QStringList deliverables;
            for (const auto& value : reply.value("deliverables").toArray())
                if (value.isString())
                    deliverables.append(value.toString());
            if (!deliverables.isEmpty())
                message += Tr::tr("\nDeliverables to reconcile: %1").arg(deliverables.join(", "));
            status_->setText(message.isEmpty() ? Tr::tr("Recovery is unavailable.") : message);
            updateButtons();
            return;
        }
        if (confirm) {
            completed_ = true;
            status_->setText(Tr::tr("Planning approval recovered."));
            updateButtons();
            return;
        }
        url_->setReadOnly(false);
        const auto preview = reply.value("preview").toObject();
        previewId_ = preview.value("preview_id").toString();
        auto source =
            Tr::tr("%1\nFeature: %2\nBranches: %3 → %4\nChecked head: %5\nMerge: %6")
                .arg(preview.value("pull_request").toString(), preview.value("feature").toString(),
                     preview.value("branch").toString(), preview.value("base").toString(),
                     preview.value("head").toString(), preview.value("merge_commit").toString());
        if (preview.value("expected_branch") != preview.value("branch"))
            source += Tr::tr("\nThe round used a different branch name: %1.")
                          .arg(preview.value("expected_branch").toString());
        const auto previous = preview.value("previous_pull_request").toString();
        if (!previous.isEmpty() && previous != preview.value("pull_request").toString())
            source += Tr::tr("\nPreviously recorded PR: %1").arg(previous);
        status_->setText(source);
        for (const auto& value : preview.value("groups").toArray())
            addChoice(value.toObject());
        updateButtons();
    }

    void addChoice(const QJsonObject& group) {
        const auto id = group.value("deliverable").toString();
        if (id.isEmpty())
            return;
        auto* select = new faifo::Select;
        const auto title = Tr::tr("%1 · %2").arg(id, group.value("title").toString());
        auto* label = new Text(title, results_->parentWidget());
        label->setWordWrap(true);
        results_->addWidget(label);
        for (const auto& value : group.value("sources").toArray()) {
            const auto source = value.toObject();
            auto* location = new Text(Tr::tr("%1:%2 · %3")
                                          .arg(source.value("path").toString())
                                          .arg(source.value("line").toInt())
                                          .arg(source.value("excerpt").toString()),
                                      results_->parentWidget());
            location->setWordWrap(true);
            results_->addWidget(location);
        }
        select->setAccessibleName(title);
        select->addItem(Tr::tr("Choose a task mapping"));
        const auto candidates = group.value("candidates").toArray();
        if (candidates.isEmpty())
            select->addItem(Tr::tr("No existing task"));
        else {
            for (const auto& value : candidates) {
                const auto candidate = value.toObject();
                const auto task = candidate.value("task").toString();
                if (candidate.value("available") == true)
                    select->addItem(task, task);
                else
                    results_->addWidget(
                        new Text(Tr::tr("Task %1 is unavailable for linking.").arg(task),
                                 results_->parentWidget()));
            }
            if (select->count() == 1)
                results_->addWidget(new Text(Tr::tr("Resolve the existing task's source or scope, "
                                                    "then verify the pull request again."),
                                             results_->parentWidget()));
        }
        results_->addWidget(select);
        choices_.insert(id, select);
        connect(select, &QComboBox::currentIndexChanged, this, [this] { updateButtons(); });
    }

    QPointer<TeamDirectory> teams_;
    QJsonObject request_;
    QMap<QString, faifo::Select*> choices_;
    faifo::TextField* url_{nullptr};
    Text* status_{nullptr};
    QVBoxLayout* results_{nullptr};
    faifo::Button* preview_{nullptr};
    faifo::Button* apply_{nullptr};
    QString previewId_;
    bool pending_{false};
    bool completed_{false};
};

} // namespace

void openRecovery(QWidget* anchor, TeamDirectory* teams, const QString& teamId, qint64 round) {
    auto* dialog = new faifo::Dialog(Tr::tr("Recover Planning round %1").arg(round), anchor);
    new Recovery(dialog, anchor, teams, teamId, round);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
}

} // namespace faifocode::team_planning
