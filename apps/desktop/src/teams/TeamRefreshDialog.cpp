#include "teams/TeamRefreshDialogs.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDeleteWorktrees.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamRefreshDraft.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QFrame>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QScrollArea>
#include <QSet>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

// A team that is busy can become free without a new revision, so the dialog asks again.
constexpr int askAgainMs = 2000;
constexpr int listedStaying = 8;

QString tr(const char* text) { return QCoreApplication::translate("TeamRefreshDialog", text); }

QString counted(const int count, const char* one, const char* many) {
    return count == 1 ? tr(one) : tr(many).arg(count);
}

// A member as the sentence names it, or `fallback` for a conversation no longer on the team.
QString memberTitle(const QJsonObject& team, const QString& sessionId) {
    const QJsonObject member = TeamDirectory::member(team, sessionId);
    const QString title = member.value(QStringLiteral("title")).toString();
    const QString name = member.value(QStringLiteral("name")).toString();
    if (!title.isEmpty())
        return title;
    return name.isEmpty() ? tr("A member") : name;
}

QString blockerLine(const QJsonObject& team, const QJsonObject& blocker) {
    const QString kind = blocker.value(QStringLiteral("kind")).toString();
    const QString task = blocker.value(QStringLiteral("task_id")).toString();
    const auto member = [&] {
        return memberTitle(team, blocker.value(QStringLiteral("session_id")).toString());
    };
    if (kind == QStringLiteral("task_in_progress"))
        return tr("%1 is in progress.").arg(task);
    if (kind == QStringLiteral("task_in_review"))
        return tr("%1 is in review.").arg(task);
    if (kind == QStringLiteral("member_running"))
        return tr("%1 is running a turn.").arg(member());
    if (kind == QStringLiteral("member_waiting_approval"))
        return tr("%1 waits for your approval or answer.").arg(member());
    if (kind == QStringLiteral("background_job"))
        return tr("%1 has a background job that has not ended.").arg(member());
    if (kind == QStringLiteral("messages_pending"))
        return tr("Team messages are still waiting to be delivered.");
    if (kind == QStringLiteral("plan_merging"))
        return tr("The plan is being merged.");
    if (kind == QStringLiteral("worktree_cleanup"))
        return tr("A worktree of the team is being removed.");
    if (kind == QStringLiteral("history_deletion_running"))
        return tr("History of the last refresh is still being deleted.");
    return tr("The team is busy.");
}

QString stayReason(const QString& reason) {
    if (reason == QStringLiteral("open"))
        return tr("not done");
    if (reason == QStringLiteral("worktree"))
        return tr("worktree not cleaned up");
    if (reason == QStringLiteral("decision"))
        return tr("open decision");
    if (reason == QStringLiteral("spec_convergence"))
        return tr("specification not verified");
    if (reason == QStringLiteral("dependency"))
        return tr("another task depends on it");
    return tr("stays");
}

// The worktrees the user unticked, by team, while the app runs: a dialog opened again (to read
// the handover) does not tick them back.
QHash<QString, QStringList>& keptWorktrees() {
    static QHash<QString, QStringList> kept;
    return kept;
}

struct View {
    TeamDirectory* teams{nullptr};
    QString teamId;
    QString key;
    QPointer<faifo::Dialog> dialog;
    faifo::Banner* blocked{nullptr};
    faifo::Banner* deleting{nullptr};
    faifo::Banner* refusal{nullptr};
    Text* archive{nullptr};
    Text* staying{nullptr};
    Text* warning{nullptr};
    faifo::Checkbox* deleteHistory{nullptr};
    faifo::Button* confirm{nullptr};
    // Null for an engine without teams.refresh_worktrees/1.
    TeamDeleteWorktrees* worktrees{nullptr};
    QWidget* start{nullptr};
    // The first page's layout, the whole body's, and where on the first page what moved was.
    QVBoxLayout* first{nullptr};
    QVBoxLayout* body{nullptr};
    int places[3]{};
    bool refreshed{false};
    // The team's revision the worktrees were listed at, and whether a list is on its way.
    QJsonValue listedAt;
    bool listing{false};
    // Null for an engine without teams.refresh_handover/1.
    TeamRefreshDraft* draft{nullptr};
    // The last answer of team.get: the team and `refresh` the dialog shows.
    QJsonObject team;
    QJsonObject state;
    QByteArray seen;
    bool reading{false};

    // The Refresh button of the handover is on the read step, so the worktrees and the counts
    // their ticks change show there too, above the handover: nothing is removed that was not on
    // screen with the button.
    void placeWorktrees() {
        if (!worktrees || !draft)
            return;
        const bool reading = draft->reading();
        if (reading == (worktrees->parentWidget() != start))
            return;
        // In the order of the first page, so each returns to where it was.
        QWidget* const moved[] = {archive, staying, worktrees};
        if (reading)
            for (int index = 0; index < 3; ++index)
                places[index] = first->indexOf(moved[index]);
        for (int index = 0; index < 3; ++index) {
            const bool hidden = moved[index]->isHidden();
            if (reading)
                body->insertWidget(index, moved[index]);
            else
                first->insertWidget(places[index], moved[index]);
            moved[index]->setVisible(!hidden);
        }
    }

    void enable() {
        confirm->setEnabled(state.value(QStringLiteral("available")).toBool() &&
                            !teams->commands()->isPending(key) && (!draft || draft->current()) &&
                            (!worktrees || !worktrees->loading()));
    }

    void style() {
        bool loses = false;
        for (const QJsonValue& row : worktrees ? worktrees->chosenRows() : QJsonArray{})
            loses = loses || row.toObject().value(QStringLiteral("uncommitted")).toInt() > 0;
        confirm->setVariant(deleteHistory->isChecked() || loses ? faifo::ButtonVariant::Danger
                                                                : faifo::ButtonVariant::Primary);
    }

    // What moves and what stays, with the ticked worktrees gone.
    void count() {
        if (state.isEmpty())
            return;
        QSet<QString> freed;
        for (const QJsonValue& row : worktrees ? worktrees->chosenRows() : QJsonArray{})
            for (const QJsonValue& id :
                 row.toObject().value(QStringLiteral("frees_task_ids")).toArray())
                freed.insert(id.toString());
        const QJsonObject moving = state.value(QStringLiteral("archive")).toObject();
        archive->setText(
            tr("%1, %2 and the team's Updates up to now move to a past round. Nothing there is "
               "deleted, and task and decision numbers go on.")
                .arg(counted(moving.value(QStringLiteral("tasks")).toInt() +
                                 static_cast<int>(freed.size()),
                             "1 done task", "%1 done tasks"),
                     counted(moving.value(QStringLiteral("decisions")).toInt(), "1 closed decision",
                             "%1 closed decisions")));

        const QJsonObject stay = state.value(QStringLiteral("stay")).toObject();
        QJsonArray tasks;
        for (const QJsonValue& task : stay.value(QStringLiteral("tasks")).toArray())
            if (!freed.contains(task.toObject().value(QStringLiteral("id")).toString()))
                tasks.append(task);
        const int total = qMax(0, stay.value(QStringLiteral("tasks_total")).toInt() -
                                      static_cast<int>(freed.size()));
        QStringList kept{tr("%1 and %2 stay on the board.")
                             .arg(counted(total, "1 task", "%1 tasks"),
                                  counted(stay.value(QStringLiteral("decisions")).toInt(),
                                          "1 decision", "%1 decisions"))};
        for (qsizetype index = 0; index < tasks.size() && index < listedStaying; ++index) {
            const QJsonObject task = tasks.at(index).toObject();
            kept.append(QStringLiteral("%1 · %2").arg(
                task.value(QStringLiteral("id")).toString(),
                stayReason(task.value(QStringLiteral("reason")).toString())));
        }
        if (const int rest = total - qMin<int>(listedStaying, static_cast<int>(tasks.size()));
            rest > 0 && total > 0)
            kept.append(tr("and %1 more").arg(rest));
        staying->setText(kept.join(QLatin1Char('\n')));
    }

    void show() {
        const QJsonArray blockers = state.value(QStringLiteral("blockers")).toArray();
        QStringList lines;
        for (const QJsonValue& blocker : blockers)
            lines.append(blockerLine(team, blocker.toObject()));
        lines.removeDuplicates();
        blocked->setMessage(lines.join(QLatin1Char('\n')));
        blocked->setVisible(!lines.isEmpty());

        count();

        const QJsonArray draining = state.value(QStringLiteral("history_deletion"))
                                        .toObject()
                                        .value(QStringLiteral("sessions"))
                                        .toArray();
        const bool providerOnly =
            !draining.isEmpty() && std::ranges::all_of(draining, [](const QJsonValue& row) {
                return row.toObject().value(QStringLiteral("reason")) == QStringLiteral("provider");
            });
        deleting->setMessage(providerOnly
                                 ? tr("The history of the last refresh is deleted here. A provider "
                                      "thread is not yet; FaifoEngine tries again by itself.")
                                 : tr("The history of the last refresh is still being deleted."));
        deleting->setVisible(!draining.isEmpty());
        enable();
        if (draft)
            draft->update(team, state);
    }
};

void listWorktrees(const std::shared_ptr<View>& view) {
    if (!view->dialog || view->listing)
        return;
    view->listing = true;
    view->listedAt = view->team.value(QStringLiteral("revision"));
    view->teams->request(QStringLiteral("team.worktrees.list"),
                         {{QStringLiteral("team_id"), view->teamId},
                          {QStringLiteral("purpose"), QStringLiteral("refresh")}},
                         [view](const QJsonObject& result, const QString& error) {
                             view->listing = false;
                             if (!view->dialog)
                                 return;
                             if (error.isEmpty())
                                 view->worktrees->setRows(
                                     result.value(QStringLiteral("worktrees")).toArray());
                             else
                                 view->worktrees->setError(error);
                         });
}

void read(const std::shared_ptr<View>& view) {
    if (!view->dialog || view->reading)
        return;
    view->reading = true;
    view->teams->request(QStringLiteral("team.get"), {{QStringLiteral("team_id"), view->teamId}},
                         [view](const QJsonObject& result, const QString& error) {
                             view->reading = false;
                             if (!view->dialog || !error.isEmpty() ||
                                 !result.value(QStringLiteral("refresh")).isObject())
                                 return;
                             view->team = result.value(QStringLiteral("team")).toObject();
                             view->state = result.value(QStringLiteral("refresh")).toObject();
                             view->show();
                             // Only while the user can see what a new list ticks.
                             if (view->worktrees && view->worktrees->parentWidget()->isVisible() &&
                                 view->listedAt != view->team.value(QStringLiteral("revision")))
                                 listWorktrees(view);
                         });
}

} // namespace

QScrollArea* team_refresh::scrollBody(QWidget*& form, QVBoxLayout*& layout) {
    auto* scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    form = new QWidget;
    layout = new QVBoxLayout(form);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(10));
    scroll->setWidget(form);
    form->setAutoFillBackground(false);
    return scroll;
}

faifo::Dialog* teamRefreshDialog(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team) {
    auto view = std::make_shared<View>();
    view->teams = teams;
    view->teamId = team.value(QStringLiteral("id")).toString();
    view->key = TeamCommands::key(view->teamId, QStringLiteral("refresh"));
    auto* dialog = new faifo::Dialog(
        tr("Refresh %1?").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("teamRefreshDialog"));
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    view->dialog = dialog;

    QWidget* form = nullptr;
    QVBoxLayout* layout = nullptr;
    QScrollArea* scroll = team_refresh::scrollBody(form, layout);
    auto* start = new QWidget(form);
    auto* first = new QVBoxLayout(start);
    first->setContentsMargins(0, 0, 0, 0);
    first->setSpacing(px(10));
    layout->addWidget(start);
    const bool drafts = teams->refreshDraftSupported();
    const auto text = [start, first](const QString& value, const char* name,
                                     const QString& tone = QStringLiteral("text-main")) {
        auto* line = new Text(value, start);
        line->setObjectName(QString::fromLatin1(name));
        line->setTone(tone);
        first->addWidget(line);
        return line;
    };
    // An engine without the handover leaves the leader's context as it is.
    const QString leader =
        teams->leaderHandoverSupported()
            ? tr("The leader writes a handover note and then continues with a new context too; "
                 "its chat stays.")
            : tr("The leader keeps its context and chat.");
    if (drafts) {
        text(tr("Start a new round with the same team. Members, conversation numbers, lanes, "
                "settings and schedules stay."),
             "teamRefreshIntro");
        text(tr("Leader — Writes a handover, then starts a new context from it. Its chat stays."),
             "teamRefreshLeader");
        text(tr("Developers, reviewers — Start their next turn with a new context."),
             "teamRefreshMembers");
    } else {
        text(tr("Start a new round with the same team. Developers and reviewers begin their next "
                "turn with a new context. %1 Members, conversation numbers, lanes, settings and "
                "schedules stay.")
                 .arg(leader),
             "teamRefreshIntro");
    }
    view->blocked = team_dialogs::banner(faifo::BannerTone::Warning, tr("The team is busy"),
                                         QStringLiteral(" "), start);
    view->blocked->setObjectName(QStringLiteral("teamRefreshBlockers"));
    view->blocked->hide();
    first->addWidget(view->blocked);
    view->archive = text(tr("Reading the team…"), "teamRefreshArchive");
    view->staying = text({}, "teamRefreshStaying", QStringLiteral("text-muted"));
    view->deleting = team_dialogs::banner(faifo::BannerTone::Info, tr("History deletion"),
                                          QStringLiteral(" "), start);
    view->deleting->setObjectName(QStringLiteral("teamRefreshDeleting"));
    view->deleting->hide();
    first->addWidget(view->deleting);
    view->start = start;
    view->team = team;
    if (teams->refreshWorktreesSupported()) {
        view->worktrees = new TeamDeleteWorktrees(team, start);
        view->first = first;
        view->body = layout;
        first->addWidget(view->worktrees);
        view->worktrees->keep(keptWorktrees().value(view->teamId));
        QObject::connect(dialog, &faifo::Dialog::finished, view->worktrees,
                         [shown = view.get(), id = view->teamId] {
                             // The next round's choice starts afresh.
                             if (shown->refreshed)
                                 keptWorktrees().remove(id);
                             else
                                 keptWorktrees().insert(id, shown->worktrees->kept());
                         });
    }
    view->deleteHistory = new faifo::Checkbox(
        tr("Also delete the old chat history of the developers and reviewers"), start);
    view->deleteHistory->setObjectName(QStringLiteral("teamRefreshDeleteHistory"));
    view->deleteHistory->setWordWrap(true);
    first->addWidget(view->deleteHistory);
    view->warning =
        text(tr("Removes their history from before this refresh on this computer, their provider "
                "threads where the provider supports it, and the copies on devices that support "
                "it. This cannot be undone. The leader's history stays."),
             "teamRefreshDeleteWarning", QStringLiteral("text-muted"));
    view->warning->hide();
    view->refusal = team_dialogs::banner(faifo::BannerTone::Danger, tr("Not refreshed"),
                                         QStringLiteral(" "), form);
    view->refusal->setObjectName(QStringLiteral("teamRefreshRefusal"));
    view->refusal->hide();
    layout->addWidget(view->refusal);
    layout->addStretch();
    dialog->setBody(scroll);
    dialog->setCardWidth(560);

    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    cancel->setObjectName(QStringLiteral("teamRefreshCancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    view->confirm = dialog->addButton(tr("Refresh team"), faifo::ButtonVariant::Primary);
    view->confirm->setObjectName(QStringLiteral("teamRefreshConfirm"));
    view->confirm->setEnabled(false);
    teams->commands()->bind(view->confirm, view->key);
    // The raw pointer: the view lives as long as these connections, which end with the dialog.
    View* shown = view.get();
    QObject::connect(view->deleteHistory, &QAbstractButton::toggled, dialog, [shown](bool on) {
        shown->warning->setVisible(on);
        shown->style();
    });
    if (view->worktrees)
        QObject::connect(view->worktrees, &TeamDeleteWorktrees::changed, dialog,
                         [shown, dialog, scroll, form] {
                             shown->count();
                             shown->style();
                             shown->enable();
                             team_dialogs::fitBody(dialog, scroll, form);
                         });
    const QString name = team.value(QStringLiteral("name")).toString();
    QObject::connect(
        view->confirm, &QAbstractButton::clicked, dialog,
        [view, name, window = QPointer<QWidget>(anchor)] {
            if (!view->state.value(QStringLiteral("available")).toBool() ||
                view->teams->commands()->isPending(view->key))
                return;
            view->refusal->hide();
            QJsonObject payload{
                {QStringLiteral("team_id"), view->teamId},
                {QStringLiteral("delete_history"), view->deleteHistory->isChecked()},
                {QStringLiteral("expected_revision"),
                 view->team.value(QStringLiteral("revision"))}};
            if (const QJsonObject draft = view->draft ? view->draft->chosen() : QJsonObject{};
                !draft.isEmpty())
                payload.insert(QStringLiteral("handover"), draft);
            const QJsonArray chosenRows =
                view->worktrees ? view->worktrees->chosenRows() : QJsonArray{};
            if (!chosenRows.isEmpty()) {
                payload.insert(QStringLiteral("worktrees"), view->worktrees->chosen());
                view->worktrees->setEnabled(false);
            }
            view->teams->commands()->send(
                view->key, {}, QStringLiteral("team.refresh"), payload,
                [view, name, window, chosenRows](const QJsonObject& result,
                                                 const QString& failure) {
                    // Said even when the dialog was closed while the worktrees went.
                    if (window && !chosenRows.isEmpty())
                        if (auto* kept = teamKeptWorktrees(window, result, chosenRows, name, true))
                            kept->open();
                    if (failure.isEmpty()) {
                        view->refreshed = true;
                        keptWorktrees().remove(view->teamId);
                    }
                    if (!view->dialog || !view->dialog->isOpen())
                        return;
                    if (failure.isEmpty()) {
                        view->dialog->accept();
                        return;
                    }
                    QString message = result.value(QStringLiteral("error_message")).toString();
                    if (message.isEmpty())
                        message = failure;
                    if (result.value(QStringLiteral("worktrees")).isObject())
                        message += QLatin1Char(' ') + teamWorktreesSummary(result);
                    view->refusal->setMessage(message);
                    view->refusal->show();
                    // Some may be gone and others changed: list them again.
                    if (view->worktrees) {
                        view->worktrees->setEnabled(true);
                        listWorktrees(view);
                    }
                    // The team moved or became busy: show it as it is now.
                    QTimer::singleShot(0, view->dialog, [view] { read(view); });
                });
        });
    // Read again when the team changes, and while something blocks.
    QObject::connect(teams, &TeamDirectory::changed, dialog, [view] {
        const auto team = view->teams->team(view->teamId);
        const QByteArray now =
            team ? QJsonDocument(*team).toJson(QJsonDocument::Compact) : QByteArray{};
        if (now == view->seen)
            return;
        view->seen = now;
        QTimer::singleShot(0, view->dialog, [view] { read(view); });
    });
    auto* again = new QTimer(dialog);
    QObject::connect(again, &QTimer::timeout, dialog, [view] {
        if (!view->state.value(QStringLiteral("available")).toBool())
            read(view);
    });
    again->start(askAgainMs);
    view->seen = QJsonDocument(team).toJson(QJsonDocument::Compact);

    dialog->open();
    team_dialogs::keepFitted(dialog, scroll, form);
    cancel->setFocus();
    if (drafts) {
        view->confirm->hide();
        view->draft =
            new TeamRefreshDraft(dialog, teams, view->teamId, start, layout, cancel, view->confirm);
        QObject::connect(view->draft, &TeamRefreshDraft::refused, dialog,
                         [shown](const QString& message) {
                             shown->refusal->setMessage(message);
                             shown->refusal->show();
                         });
        QObject::connect(view->draft, &TeamRefreshDraft::stale, dialog,
                         [view] { QTimer::singleShot(0, view->dialog, [view] { read(view); }); });
        QObject::connect(view->draft, &TeamRefreshDraft::readChanged, dialog,
                         [view] { view->enable(); });
        QObject::connect(view->draft, &TeamRefreshDraft::resized, dialog,
                         [shown, dialog, scroll, form] {
                             shown->placeWorktrees();
                             team_dialogs::fitBody(dialog, scroll, form);
                         });
        // Until team.get answers: the first page.
        view->draft->update(team, {});
    }
    if (view->worktrees)
        listWorktrees(view);
    read(view);
    return dialog;
}

} // namespace faifocode
