// Past rounds of a team (teams.refresh/1): the list, one round's sections and one archived task.
// Everything here is read; nothing changes a round.
#include "teams/TeamRefreshDialogs.h"
#include "teams/TeamRefreshDraft.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSegmentedControl.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <memory>

namespace faifocode {
namespace {

using team_page::px;
using team_page::shortDateTime;
using team_page::Text;

constexpr int pageRows = 50;
const char* const sections[] = {"tasks", "decisions", "updates"};

QString tr(const char* text) { return QCoreApplication::translate("TeamRoundsDialog", text); }

QString counted(const int count, const char* one, const char* many) {
    return count == 1 ? tr(one) : tr(many).arg(count);
}

QString summary(const QJsonObject& round) {
    QStringList parts{
        counted(round.value(QStringLiteral("tasks")).toInt(), "1 task", "%1 tasks"),
        counted(round.value(QStringLiteral("decisions")).toInt(), "1 decision", "%1 decisions")};
    if (round.value(QStringLiteral("history_deleted")).toBool())
        parts.append(tr("chat history deleted"));
    return parts.join(QStringLiteral(" · "));
}

QString title(const QJsonObject& round) {
    return tr("Round %1 · %2 – %3")
        .arg(round.value(QStringLiteral("round")).toInt())
        .arg(shortDateTime(round.value(QStringLiteral("started_at")).toString()),
             shortDateTime(round.value(QStringLiteral("refreshed_at")).toString()));
}

// The dialog shows one of: the rounds, one round, one task. Each view is built from the answers
// held here, so going back reads nothing again.
struct View {
    TeamDirectory* teams{nullptr};
    QString teamId;
    QPointer<faifo::Dialog> dialog;
    QScrollArea* scroll{nullptr};
    QWidget* form{nullptr};
    QVBoxLayout* layout{nullptr};

    QJsonArray rounds;
    bool moreRounds{false};
    QJsonObject round;
    QJsonObject handover;
    int section{0};
    QJsonArray rows;
    bool moreRows{false};
    qint64 nextBefore{0};
    QJsonObject task;
    QJsonArray history;
    qsizetype historyStart{0};
    QString failure;
    // Answers of an earlier view are dropped.
    int asked{0};
};
using ViewPtr = std::shared_ptr<View>;

void showRounds(const ViewPtr& view);
void showRound(const ViewPtr& view);
void showTask(const ViewPtr& view);

void clear(View& view) {
    while (QLayoutItem* item = view.layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->setObjectName({});
            widget->deleteLater();
        }
        delete item;
    }
}

Text* line(View& view, const QString& value, const char* name,
           const QString& tone = QStringLiteral("text-main")) {
    auto* text = new Text(value, view.form);
    text->setObjectName(QString::fromLatin1(name));
    text->setTone(tone);
    view.layout->addWidget(text);
    return text;
}

faifo::Button* action(View& view, const QString& label, const QString& name) {
    auto* holder = new QWidget(view.form);
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    auto* button = new faifo::Button(label, faifo::ButtonVariant::Ghost, holder);
    button->setObjectName(name);
    row->addWidget(button);
    row->addStretch();
    view.layout->addWidget(holder);
    return button;
}

// A row of a list: its text, and a button that opens it when `open` names one.
faifo::Button* entry(View& view, team_page::Panel* panel, const QString& head, const QString& note,
                     const QString& open, const QString& openName) {
    auto* row = new team_page::Row(panel, panel->layout()->count() > 0);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(px(12), px(8), px(12), px(8));
    layout->setSpacing(px(10));
    auto* texts = new QWidget(row);
    auto* column = new QVBoxLayout(texts);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(px(2));
    column->addWidget(new Text(head, texts));
    if (!note.isEmpty()) {
        auto* second = new Text(note, texts);
        second->setTone(QStringLiteral("text-muted"));
        column->addWidget(second);
    }
    layout->addWidget(texts, 1);
    faifo::Button* button = nullptr;
    if (!open.isEmpty()) {
        button = new faifo::Button(open, faifo::ButtonVariant::Ghost, row);
        button->setObjectName(openName);
        button->setAccessibleName(open + QLatin1Char(' ') + head);
        layout->addWidget(button, 0, Qt::AlignTop);
    }
    panel->layout()->addWidget(row);
    return button;
}

team_page::Panel* list(View& view) {
    auto* panel = new team_page::Panel(view.form);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);
    view.layout->addWidget(panel);
    return panel;
}

void request(const ViewPtr& view, const QString& type, QJsonObject payload,
             std::function<void(const QJsonObject&)> done, std::function<void()> redraw) {
    payload.insert(QStringLiteral("team_id"), view->teamId);
    const int asked = ++view->asked;
    view->failure.clear();
    view->teams->request(type, payload,
                         [view, asked, done = std::move(done), redraw = std::move(redraw)](
                             const QJsonObject& result, const QString& error) {
                             if (!view->dialog || asked != view->asked)
                                 return;
                             if (error.isEmpty()) {
                                 done(result);
                             } else {
                                 const QString message =
                                     result.value(QStringLiteral("error_message")).toString();
                                 view->failure = message.isEmpty() ? error : message;
                             }
                             redraw();
                         });
}

void readRounds(const ViewPtr& view) {
    QJsonObject payload{{QStringLiteral("limit"), pageRows}};
    if (!view->rounds.isEmpty())
        payload.insert(QStringLiteral("before"),
                       view->rounds.last().toObject().value(QStringLiteral("round")));
    request(
        view, QStringLiteral("team.rounds.list"), payload,
        [view](const QJsonObject& result) {
            for (const QJsonValue& round : result.value(QStringLiteral("rounds")).toArray())
                view->rounds.append(round);
            view->moreRounds = result.value(QStringLiteral("has_more")).toBool();
        },
        [view] { showRounds(view); });
}

void readRound(const ViewPtr& view) {
    QJsonObject payload{{QStringLiteral("round"), view->round.value(QStringLiteral("round"))},
                        {QStringLiteral("section"), QString::fromLatin1(sections[view->section])},
                        {QStringLiteral("limit"), pageRows}};
    if (view->nextBefore > 0)
        payload.insert(QStringLiteral("before"), view->nextBefore);
    request(
        view, QStringLiteral("team.round.get"), payload,
        [view](const QJsonObject& result) {
            view->handover = result.value(QStringLiteral("handover")).toObject();
            for (const QJsonValue& row :
                 result.value(QString::fromLatin1(sections[view->section])).toArray())
                view->rows.append(row);
            view->moreRows = result.value(QStringLiteral("has_more")).toBool();
            view->nextBefore = result.value(QStringLiteral("next_before")).toInteger();
        },
        [view] { showRound(view); });
}

void openSection(const ViewPtr& view, const int section) {
    view->section = section;
    view->rows = {};
    view->moreRows = false;
    view->nextBefore = 0;
    readRound(view);
    showRound(view);
}

void readTask(const ViewPtr& view, const QString& taskId) {
    QJsonObject payload{{QStringLiteral("task_id"), taskId},
                        {QStringLiteral("round"), view->round.value(QStringLiteral("round"))},
                        {QStringLiteral("history_limit"), pageRows}};
    if (!view->task.isEmpty())
        payload.insert(QStringLiteral("history_before"), view->historyStart);
    request(
        view, QStringLiteral("team.task.get"), payload,
        [view](const QJsonObject& result) {
            const QJsonObject task = result.value(QStringLiteral("task")).toObject();
            QJsonArray history = task.value(QStringLiteral("history")).toArray();
            for (const QJsonValue& earlier : std::as_const(view->history))
                history.append(earlier);
            view->history = history;
            view->historyStart = task.value(QStringLiteral("history_start")).toInteger();
            view->task = task;
        },
        [view] { showTask(view); });
}

void toTop(View& view) { view.scroll->verticalScrollBar()->setValue(0); }

void showRounds(const ViewPtr& view) {
    clear(*view);
    if (!view->failure.isEmpty())
        line(*view, view->failure, "teamRoundsFailure", QStringLiteral("danger"));
    else if (view->rounds.isEmpty())
        line(*view,
             tr("No past rounds yet. Refresh team… moves finished tasks, closed decisions and "
                "Updates into one."),
             "teamRoundsEmpty", QStringLiteral("text-muted"));
    if (!view->rounds.isEmpty()) {
        auto* panel = list(*view);
        for (const QJsonValue& value : std::as_const(view->rounds)) {
            const QJsonObject round = value.toObject();
            auto* open = entry(*view, panel, title(round), summary(round), tr("Open"),
                               QStringLiteral("teamRoundOpen%1")
                                   .arg(round.value(QStringLiteral("round")).toInt()));
            QObject::connect(open, &QAbstractButton::clicked, view->dialog, [view, round] {
                view->round = round;
                view->handover = {};
                toTop(*view);
                openSection(view, 0);
            });
        }
    }
    if (view->moreRounds)
        QObject::connect(action(*view, tr("Older rounds"), QStringLiteral("teamRoundsOlder")),
                         &QAbstractButton::clicked, view->dialog, [view] { readRounds(view); });
    view->layout->addStretch();
}

void showRound(const ViewPtr& view) {
    clear(*view);
    QObject::connect(action(*view, tr("All rounds"), QStringLiteral("teamRoundsBack")),
                     &QAbstractButton::clicked, view->dialog, [view] {
                         ++view->asked;
                         view->failure.clear();
                         toTop(*view);
                         showRounds(view);
                     });
    line(*view, title(view->round), "teamRoundTitle");
    line(*view, summary(view->round), "teamRoundSummary", QStringLiteral("text-muted"));
    if (!view->handover.isEmpty())
        view->layout->addWidget(teamHandoverView(
            view->handover.value(QStringLiteral("note")).toString(),
            view->handover.value(QStringLiteral("board")).toObject(), view->form, true));
    auto* tabs =
        new faifo::SegmentedControl({tr("Tasks"), tr("Decisions"), tr("Updates")}, view->form);
    tabs->setObjectName(QStringLiteral("teamRoundSections"));
    tabs->setCurrentIndex(view->section);
    view->layout->addWidget(tabs, 0, Qt::AlignLeft);
    QObject::connect(tabs, &faifo::SegmentedControl::activated, view->dialog,
                     [view](const int section) {
                         if (section != view->section)
                             openSection(view, section);
                     });
    if (!view->failure.isEmpty())
        line(*view, view->failure, "teamRoundsFailure", QStringLiteral("danger"));
    if (!view->rows.isEmpty()) {
        auto* panel = list(*view);
        for (const QJsonValue& value : std::as_const(view->rows)) {
            const QJsonObject row = value.toObject();
            const QString id = row.value(QStringLiteral("id")).toString();
            if (view->section == 0) {
                auto* open = entry(*view, panel,
                                   id + QStringLiteral(" · ") +
                                       row.value(QStringLiteral("title")).toString(),
                                   row.value(QStringLiteral("lane")).toString(), tr("Open"),
                                   QStringLiteral("teamRoundTask") + id);
                QObject::connect(open, &QAbstractButton::clicked, view->dialog, [view, id] {
                    view->task = {};
                    view->history = {};
                    view->historyStart = 0;
                    toTop(*view);
                    readTask(view, id);
                });
            } else if (view->section == 1) {
                const QString answer = row.value(QStringLiteral("answer")).toString();
                entry(*view, panel,
                      id + QStringLiteral(" · ") + row.value(QStringLiteral("question")).toString(),
                      answer.isEmpty() ? tr("Withdrawn") : tr("Answer: %1").arg(answer), {}, {});
            } else {
                entry(*view, panel, row.value(QStringLiteral("text")).toString(),
                      shortDateTime(row.value(QStringLiteral("at")).toString()), {}, {});
            }
        }
    } else if (view->failure.isEmpty()) {
        line(*view, tr("Nothing here in this round."), "teamRoundEmpty",
             QStringLiteral("text-muted"));
    }
    if (view->moreRows)
        QObject::connect(action(*view, tr("Load more"), QStringLiteral("teamRoundMore")),
                         &QAbstractButton::clicked, view->dialog, [view] { readRound(view); });
    view->layout->addStretch();
}

void showTask(const ViewPtr& view) {
    clear(*view);
    QObject::connect(action(*view, tr("Back to the round"), QStringLiteral("teamRoundTaskBack")),
                     &QAbstractButton::clicked, view->dialog, [view] {
                         ++view->asked;
                         view->failure.clear();
                         toTop(*view);
                         showRound(view);
                     });
    if (!view->failure.isEmpty())
        line(*view, view->failure, "teamRoundsFailure", QStringLiteral("danger"));
    if (view->task.isEmpty()) {
        view->layout->addStretch();
        return;
    }
    const QJsonObject& task = view->task;
    line(*view,
         task.value(QStringLiteral("id")).toString() + QStringLiteral(" · ") +
             task.value(QStringLiteral("title")).toString(),
         "teamRoundTaskTitle");
    line(*view, task.value(QStringLiteral("description")).toString(), "teamRoundTaskDescription",
         QStringLiteral("text-muted"));
    const QJsonArray criteria = task.value(QStringLiteral("criteria")).toArray();
    if (!criteria.isEmpty()) {
        auto* panel = list(*view);
        for (const QJsonValue& value : criteria) {
            const QJsonObject criterion = value.toObject();
            entry(*view, panel, criterion.value(QStringLiteral("text")).toString(),
                  criterion.value(QStringLiteral("met")).toBool() ? tr("Met") : tr("Not met"), {},
                  {});
        }
    }
    if (view->historyStart > 0)
        QObject::connect(
            action(*view, tr("Earlier history"), QStringLiteral("teamRoundTaskEarlier")),
            &QAbstractButton::clicked, view->dialog,
            [view] { readTask(view, view->task.value(QStringLiteral("id")).toString()); });
    if (!view->history.isEmpty()) {
        auto* panel = list(*view);
        for (const QJsonValue& value : std::as_const(view->history)) {
            const QJsonObject item = value.toObject();
            entry(*view, panel, item.value(QStringLiteral("text")).toString(),
                  shortDateTime(item.value(QStringLiteral("at")).toString()), {}, {});
        }
    }
    view->layout->addStretch();
}

} // namespace

faifo::Dialog* teamPastRoundsDialog(QWidget* anchor, TeamDirectory* teams,
                                    const QJsonObject& team) {
    auto view = std::make_shared<View>();
    view->teams = teams;
    view->teamId = team.value(QStringLiteral("id")).toString();
    auto* dialog = new faifo::Dialog(
        tr("Past rounds of %1").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("teamRoundsDialog"));
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    view->dialog = dialog;
    view->scroll = team_refresh::scrollBody(view->form, view->layout);
    dialog->setBody(view->scroll);
    dialog->setCardWidth(720);
    // A long list scrolls inside a card that keeps its height from view to view.
    dialog->setCardHeight(640);
    auto* close = dialog->addButton(tr("Close"), faifo::ButtonVariant::Ghost);
    close->setObjectName(QStringLiteral("teamRoundsClose"));
    QObject::connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    dialog->open();
    line(*view, tr("Reading…"), "teamRoundsReading", QStringLiteral("text-muted"));
    readRounds(view);
    return dialog;
}

} // namespace faifocode
