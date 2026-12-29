// teams.refresh_handover/1 (ADR 2026-12-29): the refresh dialog's steps around the handover
// the user reads before the refresh.
#include "teams/TeamRefreshDraft.h"

#include "FaifoActivityIndicator.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QBoxLayout>
#include <QCoreApplication>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

constexpr int autosaveMs = 1500;
constexpr int closeRetryMs = 50;

QString tr(const char* text) { return QCoreApplication::translate("TeamRefreshDialog", text); }

Text* line(const QString& value, QWidget* parent, QVBoxLayout* layout,
           const QString& tone = QStringLiteral("text-main")) {
    auto* text = new Text(value, parent);
    text->setTextFormat(Qt::PlainText);
    text->setTone(tone);
    layout->addWidget(text);
    return text;
}

int words(const QString& note) {
    static const QRegularExpression space(QStringLiteral("\\s+"));
    return static_cast<int>(note.split(space, Qt::SkipEmptyParts).size());
}

QString wordCount(const QString& note) {
    const int count = words(note);
    return count == 1 ? tr("1 word") : tr("%1 words").arg(count);
}

// What was typed and not saved when the dialog closed on a conflict, by team, for this run.
QHash<QString, QString>& unsaved() {
    static QHash<QString, QString> texts;
    return texts;
}

QString ownTemplate() { return tr("Waiting for the owner\n- \n\nRules the owner set\n- "); }

// Stores what was typed after its dialog closed, once a save on its way is over. `inFlight` is
// that save's note; null without one. A text that cannot be stored comes back on reopening.
void storeAfterClose(TeamDirectory* teams, const QString& key, const QString& teamId,
                     const QString& draftId, const qint64 base, const QString& text,
                     const QString& inFlight) {
    if (teams->commands()->isPending(key)) {
        QTimer::singleShot(closeRetryMs, teams, [=] {
            storeAfterClose(teams, key, teamId, draftId, base, text, inFlight);
        });
        return;
    }
    const auto save = [=](const qint64 revision) {
        teams->commands()->send(key, {}, QStringLiteral("team.refresh_handover.save"),
                                {{QStringLiteral("team_id"), teamId},
                                 {QStringLiteral("draft_id"), draftId},
                                 {QStringLiteral("revision"), revision},
                                 {QStringLiteral("note"), text}},
                                [teamId, text](const QJsonObject&, const QString& failure) {
                                    if (!failure.isEmpty())
                                        unsaved().insert(teamId, text);
                                });
    };
    if (inFlight.isNull()) {
        save(base);
        return;
    }
    // Only the save that was on its way may have moved the revision.
    teams->request(QStringLiteral("team.refresh_handover.get"),
                   {{QStringLiteral("team_id"), teamId}},
                   [=](const QJsonObject& result, const QString& error) {
                       const QString stored = result.value(QStringLiteral("note")).toString();
                       const qint64 revision = result.value(QStringLiteral("draft"))
                                                   .toObject()
                                                   .value(QStringLiteral("revision"))
                                                   .toInteger(-1);
                       if (error.isEmpty() && stored == text)
                           return;
                       if (error.isEmpty() && (stored == inFlight || revision == base))
                           save(revision);
                       else
                           unsaved().insert(teamId, text);
                   });
}

} // namespace

QString teamHandoverText(const QJsonObject& handover) {
    if (handover.isEmpty())
        return tr("This round has no handover.");
    QString text = handover.value(QStringLiteral("note")).toString().trimmed();
    if (text.isEmpty())
        text = tr("The leader wrote nothing");
    const QJsonObject board = handover.value(QStringLiteral("board")).toObject();
    QStringList rows;
    for (const char* section : {"tasks", "decisions"}) {
        const QJsonArray values = board.value(QLatin1String(section)).toArray();
        for (const QJsonValue& value : values)
            rows.append(QStringLiteral("- %1 %2").arg(
                value.toObject().value(QStringLiteral("id")).toString(),
                value.toObject().value(QStringLiteral("title")).toString()));
    }
    if (!rows.isEmpty())
        text += QStringLiteral("\n\n") + tr("On the board") + QLatin1Char('\n') +
                rows.join(QLatin1Char('\n'));
    return text;
}

QWidget* teamHandoverView(const QString& note, const QJsonObject& board, QWidget* parent,
                          const bool closed) {
    auto* frame = new QFrame(parent);
    frame->setObjectName(QStringLiteral("teamHandoverView"));
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setAccessibleName(tr("Handover"));
    frame->setFocusPolicy(Qt::TabFocus);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(px(14), px(10), px(14), px(12));
    layout->setSpacing(px(4));
    QStringList all;
    const auto heading = [&](const QString& value) {
        QFont font = line(value, frame, layout)->font();
        font.setBold(true);
        layout->itemAt(layout->count() - 1)->widget()->setFont(font);
    };
    const auto item = [&](const QString& value) {
        line(QStringLiteral("•  ") + value, frame, layout);
    };
    const QStringList lines = note.split(QLatin1Char('\n'));
    for (const QString& entry : lines) {
        if (entry.startsWith(QStringLiteral("- "))) {
            if (const QString value = entry.mid(2).trimmed(); !value.isEmpty())
                item(value);
        } else if (!entry.trimmed().isEmpty()) {
            heading(entry.trimmed());
        }
    }
    if (note.trimmed().isEmpty())
        heading(tr("The leader wrote nothing"));
    if (!board.isEmpty()) {
        heading(tr("On the board"));
        if (!closed)
            line(tr("filled in when you refresh"), frame, layout, QStringLiteral("text-muted"));
        const QJsonArray tasks = board.value(QStringLiteral("tasks")).toArray();
        for (const QJsonValue& value : tasks) {
            const QJsonObject task = value.toObject();
            item(QStringLiteral("%1 %2").arg(task.value(QStringLiteral("id")).toString(),
                                             task.value(QStringLiteral("title")).toString()));
        }
        const QJsonArray decisions = board.value(QStringLiteral("decisions")).toArray();
        for (const QJsonValue& value : decisions) {
            const QJsonObject decision = value.toObject();
            item(QStringLiteral("%1 %2").arg(decision.value(QStringLiteral("id")).toString(),
                                             decision.value(QStringLiteral("title")).toString()));
        }
        const int rest = board.value(QStringLiteral("tasks_total")).toInt() +
                         board.value(QStringLiteral("decisions_total")).toInt() -
                         static_cast<int>(tasks.size() + decisions.size());
        if (rest > 0)
            line(tr("and %1 more").arg(rest), frame, layout, QStringLiteral("text-muted"));
    }
    return frame;
}

TeamRefreshDraft::TeamRefreshDraft(faifo::Dialog* dialog, TeamDirectory* teams,
                                   const QString& teamId, QWidget* start, QVBoxLayout* layout,
                                   faifo::Button* cancel, faifo::Button* refresh)
    : QObject(dialog), dialog_(dialog), teams_(teams), teamId_(teamId),
      key_(TeamCommands::key(teamId, QStringLiteral("refresh_handover"))), start_(start),
      pageLayout_(layout), cancel_(cancel), refresh_(refresh), clock_(new QTimer(this)),
      autosave_(new QTimer(this)) {
    const auto button = [this](const QString& text, const char* name,
                               const faifo::ButtonVariant variant) {
        auto* made = dialog_->addButton(text, variant);
        made->setObjectName(QString::fromLatin1(name));
        made->hide();
        return made;
    };
    edit_ = button(tr("Edit"), "teamDraftEdit", faifo::ButtonVariant::Secondary);
    boardOnly_ =
        button(tr("Use the board only"), "teamDraftBoardOnly", faifo::ButtonVariant::Ghost);
    undo_ = button(tr("Undo my edits"), "teamDraftUndo", faifo::ButtonVariant::Ghost);
    // The mock's footer order, with the three above at its left end.
    auto* footer = qobject_cast<QBoxLayout*>(undo_->parentWidget()->layout());
    // The dialog's footer starts with its stretch: these three go before it.
    int leading = 0;
    for (faifo::Button* moved : {edit_, boardOnly_, undo_}) {
        if (!footer)
            break;
        footer->removeWidget(moved);
        footer->insertWidget(leading++, moved);
    }
    const auto move = [footer](faifo::Button* moved) {
        if (!footer)
            return;
        footer->removeWidget(moved);
        footer->addWidget(moved);
    };
    stop_ = button(tr("Stop writing"), "teamDraftStop", faifo::ButtonVariant::Ghost);
    move(cancel_);
    own_ = button(tr("Write it myself"), "teamDraftOwn", faifo::ButtonVariant::Secondary);
    retry_ = button(tr("Try again"), "teamDraftRetry", faifo::ButtonVariant::Primary);
    write_ = button(tr("Write handover"), "teamDraftWrite", faifo::ButtonVariant::Primary);
    done_ = button(tr("Done"), "teamDraftDone", faifo::ButtonVariant::Primary);
    move(refresh_);

    handingOver_ =
        team_dialogs::banner(faifo::BannerTone::Warning, tr("The leader is handing over"),
                             tr("Write the handover here once that has finished."), start_);
    handingOver_->setObjectName(QStringLiteral("teamDraftHandingOver"));
    handingOver_->hide();
    qobject_cast<QVBoxLayout*>(start_->layout())->insertWidget(1, handingOver_);

    connect(write_, &QAbstractButton::clicked, this, &TeamRefreshDraft::prepare);
    connect(retry_, &QAbstractButton::clicked, this, &TeamRefreshDraft::prepare);
    connect(stop_, &QAbstractButton::clicked, this, [this] { discard(false); });
    // Text that was not read yet cannot be edited: saving over it would lose it.
    connect(this, &TeamRefreshDraft::readChanged, this, [this] { edit_->setEnabled(current()); });
    connect(edit_, &QAbstractButton::clicked, this, [this] {
        editing_ = true;
        show(Step::Edit);
    });
    connect(own_, &QAbstractButton::clicked, this, [this] {
        save(ownTemplate(), [this] {
            editing_ = true;
            show(Step::Edit);
        });
    });
    connect(boardOnly_, &QAbstractButton::clicked, this, [this] { save(QString()); });
    connect(undo_, &QAbstractButton::clicked, this, [this] {
        const QString written = content_.value(QStringLiteral("written_note")).toString();
        if (editor_)
            editor_->setText(written.isEmpty() ? ownTemplate() : written);
    });
    connect(done_, &QAbstractButton::clicked, this, [this] {
        const auto back = [this] {
            editing_ = false;
            show(Step::Read);
        };
        if (dirty_ || teams_->commands()->isPending(key_))
            save(typed_, back);
        else
            back();
    });
    // On the read step Cancel drops the draft; before and after it only closes.
    cancel_->disconnect(dialog_);
    connect(cancel_, &QAbstractButton::clicked, this, [this] {
        if (step_ == Step::Read)
            discard(true);
        else if (dialog_)
            dialog_->reject();
    });
    // Closing keeps the draft, and what was typed.
    connect(dialog_, &faifo::Dialog::finished, this, [this] {
        if (conflicted_)
            unsaved().insert(teamId_, typed_);
        else if (dirty_ && step_ == Step::Edit)
            storeAfterClose(teams_, key_, teamId_,
                            draft_.value(QStringLiteral("draft_id")).toString(), base_, typed_,
                            teams_->commands()->isPending(key_) ? sending_ : QString());
    });
    autosave_->setSingleShot(true);
    autosave_->setInterval(autosaveMs);
    connect(autosave_, &QTimer::timeout, this, [this] {
        if (step_ != Step::Edit)
            return;
        if (teams_->commands()->isPending(key_))
            autosave_->start();
        else if (dirty_)
            save(typed_, std::exchange(after_, {}));
        else if (auto done = std::exchange(after_, {}))
            done();
    });
    connect(clock_, &QTimer::timeout, this, &TeamRefreshDraft::tick);
    for (faifo::Button* bound : {write_, retry_, stop_, own_, boardOnly_})
        teams_->commands()->bind(bound, key_);
}

QJsonObject TeamRefreshDraft::chosen() const {
    if (draft_.isEmpty())
        return {};
    return {{QStringLiteral("draft_id"), draft_.value(QStringLiteral("draft_id"))},
            {QStringLiteral("revision"),
             content_.value(QStringLiteral("draft")).toObject().value(QStringLiteral("revision"))}};
}

bool TeamRefreshDraft::current() const {
    if (draft_.isEmpty())
        return true;
    const QJsonObject read = content_.value(QStringLiteral("draft")).toObject();
    return read.value(QStringLiteral("draft_id")) == draft_.value(QStringLiteral("draft_id")) &&
           read.value(QStringLiteral("revision")) == draft_.value(QStringLiteral("revision"));
}

void TeamRefreshDraft::update(const QJsonObject& team, const QJsonObject& refresh) {
    team_ = team;
    available_ = refresh.value(QStringLiteral("available")).toBool();
    const QJsonObject record = team.value(QStringLiteral("leader_handover")).toObject();
    const bool isDraft =
        record.value(QStringLiteral("source")) == QStringLiteral("refresh_draft") &&
        record.value(QStringLiteral("state")) != QStringLiteral("deliver");
    draft_ = isDraft ? record : QJsonObject{};
    emit readChanged();
    const QString state = draft_.value(QStringLiteral("state")).toString();
    // A handover the leader's menu or a threshold asked for leaves no draft to open.
    handingOver_->setVisible(!isDraft && TeamDirectory::leaderHandoverUnderWay(
                                             record.value(QStringLiteral("state")).toString()));
    if (!isDraft) {
        unsaved().remove(teamId_);
        conflicted_ = false;
        editing_ = false;
        show(Step::Start);
        return;
    }
    if (state == QStringLiteral("failed")) {
        editing_ = false;
        show(Step::Failed);
        return;
    }
    if (state != QStringLiteral("drafted")) {
        editing_ = false;
        show(Step::Writing);
        return;
    }
    fetch();
}

void TeamRefreshDraft::fetch() {
    const QString wanted = draft_.value(QStringLiteral("draft_id")).toString() +
                           QString::number(draft_.value(QStringLiteral("revision")).toInteger());
    if (wanted == fetched_ && !content_.isEmpty()) {
        show(editing_ || unsaved().contains(teamId_) ? Step::Edit : Step::Read);
        return;
    }
    teams_->request(
        QStringLiteral("team.refresh_handover.get"), {{QStringLiteral("team_id"), teamId_}},
        [guard = QPointer(this), wanted](const QJsonObject& result, const QString& error) {
            if (!guard || !error.isEmpty() || guard->draft_.isEmpty())
                return;
            // A save on its way moves the revision itself; its answer asks again.
            if (guard->step_ == Step::Edit && guard->teams_->commands()->isPending(guard->key_))
                return;
            guard->content_ = result;
            guard->fetched_ = wanted;
            emit guard->readChanged();
            const qint64 revision = guard->draft_.value(QStringLiteral("revision")).toInteger();
            if (guard->step_ != Step::Edit) {
                guard->editing_ = guard->editing_ || unsaved().contains(guard->teamId_);
                guard->show(guard->editing_ ? Step::Edit : Step::Read);
            } else if (revision != guard->base_) {
                // What the user is typing is not replaced under them.
                if (guard->dirty_ || guard->conflicted_) {
                    guard->conflict();
                } else {
                    guard->rebuildPage();
                    emit guard->resized();
                }
            }
        });
}

void TeamRefreshDraft::send(const QString& command, QJsonObject payload,
                            std::function<void()> done) {
    payload.insert(QStringLiteral("team_id"), teamId_);
    teams_->commands()->send(
        key_, {}, command, payload,
        [guard = QPointer(this), done = std::move(done)](const QJsonObject& result,
                                                         const QString& failure) {
            if (!guard)
                return;
            if (!failure.isEmpty()) {
                if (guard->step_ == Step::Edit &&
                    result.value(QStringLiteral("error_code")) == QStringLiteral("stale_draft")) {
                    // Read the other text; the typed one stays in the editor.
                    guard->conflict();
                    guard->fetched_.clear();
                    emit guard->stale();
                    return;
                }
                const QString message = result.value(QStringLiteral("error_message")).toString();
                emit guard->refused(message.isEmpty() ? failure : message);
                emit guard->stale();
                return;
            }
            const QJsonObject draft = result.value(QStringLiteral("draft")).toObject();
            if (!draft.isEmpty() && !guard->draft_.isEmpty()) {
                guard->draft_.insert(QStringLiteral("revision"),
                                     draft.value(QStringLiteral("revision")));
                guard->draft_.insert(QStringLiteral("state"), draft.value(QStringLiteral("state")));
            }
            if (done)
                done();
            emit guard->stale();
        });
}

void TeamRefreshDraft::save(const QString& note, std::function<void()> done) {
    if (conflicted_)
        return;
    if (teams_->commands()->isPending(key_)) {
        after_ = std::move(done);
        autosave_->start();
        return;
    }
    autosave_->stop();
    after_ = {};
    sending_ = note;
    const bool typing = step_ == Step::Edit;
    if (!typing)
        content_.insert(QStringLiteral("note"), note);
    // What was typed is saved against the text it started from, never over a newer one.
    send(QStringLiteral("team.refresh_handover.save"),
         {{QStringLiteral("draft_id"), draft_.value(QStringLiteral("draft_id"))},
          {QStringLiteral("revision"),
           typing ? QJsonValue(base_) : draft_.value(QStringLiteral("revision"))},
          {QStringLiteral("note"), note}},
         [this, note, typing, done = std::move(done)] {
             if (typing) {
                 base_ = draft_.value(QStringLiteral("revision")).toInteger();
                 content_.insert(QStringLiteral("note"), note);
                 if (typed_ == note)
                     dirty_ = false;
             }
             // The text now stored is the one on screen.
             content_.insert(QStringLiteral("draft"), draft_);
             emit readChanged();
             if (!done)
                 return;
             // Typed while this save was on its way: stored before Done does its part.
             if (typing && dirty_)
                 save(typed_, done);
             else
                 done();
         });
}

void TeamRefreshDraft::conflict() {
    conflicted_ = true;
    dirty_ = true;
    autosave_->stop();
    done_->setEnabled(false);
    if (conflictRow_)
        conflictRow_->show();
    emit resized();
}

void TeamRefreshDraft::resolve(const bool keepMine) {
    conflicted_ = false;
    done_->setEnabled(true);
    unsaved().remove(teamId_);
    if (conflictRow_)
        conflictRow_->hide();
    base_ = draft_.value(QStringLiteral("revision")).toInteger();
    if (keepMine) {
        save(typed_);
    } else {
        dirty_ = false;
        rebuildPage();
    }
    emit resized();
}

void TeamRefreshDraft::prepare() {
    content_ = {};
    fetched_.clear();
    send(QStringLiteral("team.refresh_handover.prepare"),
         {{QStringLiteral("expected_revision"), team_.value(QStringLiteral("revision"))}});
}

void TeamRefreshDraft::discard(const bool close) {
    dirty_ = false;
    send(QStringLiteral("team.refresh_handover.discard"),
         {{QStringLiteral("draft_id"), draft_.value(QStringLiteral("draft_id"))}}, [this, close] {
             if (close && dialog_)
                 dialog_->reject();
         });
}

void TeamRefreshDraft::show(const Step step) {
    if (!dialog_)
        return;
    const bool changed = !shown_ || step != step_;
    shown_ = true;
    step_ = step;
    const bool start = step == Step::Start;
    start_->setVisible(start);
    write_->setVisible(start);
    write_->setEnabled(available_ && !handingOver_->isVisibleTo(start_) &&
                       !teams_->commands()->isPending(key_));
    cancel_->setVisible(start || step == Step::Read);
    edit_->setVisible(step == Step::Read);
    refresh_->setVisible(step == Step::Read);
    stop_->setVisible(step == Step::Writing);
    undo_->setVisible(step == Step::Edit);
    done_->setVisible(step == Step::Edit);
    boardOnly_->setVisible(step == Step::Failed);
    own_->setVisible(step == Step::Failed);
    retry_->setVisible(step == Step::Failed);
    const QString name = team_.value(QStringLiteral("name")).toString();
    dialog_->setTitle(step == Step::Read   ? tr("Read the handover")
                      : step == Step::Edit ? tr("Edit the handover")
                                           : tr("Refresh %1?").arg(name));
    // The editor keeps its cursor; only the read view follows a new revision.
    if (changed || step == Step::Read)
        rebuildPage();
    if (step == Step::Writing) {
        clock_->start(1000);
        tick();
    } else {
        clock_->stop();
    }
    if (changed) {
        QWidget* focus = step == Step::Edit && editor_ ? static_cast<QWidget*>(editor_->editor())
                         : step == Step::Read          ? static_cast<QWidget*>(refresh_)
                         : step == Step::Failed        ? static_cast<QWidget*>(retry_)
                         : step == Step::Writing       ? static_cast<QWidget*>(stop_)
                                                       : static_cast<QWidget*>(cancel_);
        focus->setFocus();
    }
    emit resized();
}

void TeamRefreshDraft::rebuildPage() {
    delete std::exchange(page_, nullptr);
    if (step_ == Step::Start)
        return;
    page_ = new QWidget(start_->parentWidget());
    auto* layout = new QVBoxLayout(page_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(px(10));
    pageLayout_->insertWidget(pageLayout_->indexOf(start_) + 1, page_);
    const QString note = content_.value(QStringLiteral("note")).toString();
    if (step_ == Step::Writing) {
        line(tr("The leader is writing its handover. Nothing has changed yet, and you can read it "
                "before the team is refreshed."),
             page_, layout);
        line(QStringLiteral("✓  ") + tr("Open tasks and decisions read from the board"), page_,
             layout, QStringLiteral("text-muted"));
        auto* row = new QHBoxLayout;
        row->addWidget(new faifo::ActivityIndicator(page_));
        auto* elapsed = new Text({}, page_);
        elapsed->setObjectName(QStringLiteral("teamDraftElapsed"));
        row->addWidget(elapsed, 1);
        layout->addLayout(row);
        elapsed_ = elapsed;
        line(tr("You read it"), page_, layout, QStringLiteral("text-muted"));
        line(tr("You can close this. The handover waits here when you open Refresh again. The team "
                "takes no new work until you refresh or stop."),
             page_, layout, QStringLiteral("text-muted"));
    } else if (step_ == Step::Read) {
        line(tr("The leader starts the new round knowing only this and the board. Add what is "
                "missing."),
             page_, layout);
        layout->addWidget(
            teamHandoverView(note, content_.value(QStringLiteral("board")).toObject(), page_));
        QString meta = wordCount(note);
        if (const qint64 tokens =
                content_.value(QStringLiteral("leader_context_tokens")).toInteger(-1);
            tokens >= 0)
            meta += QStringLiteral("    ·    ") +
                    tr("Leader holds %1k tokens now").arg((tokens + 500) / 1000);
        line(meta, page_, layout, QStringLiteral("text-muted"));
    } else if (step_ == Step::Edit) {
        auto* editor = new faifo::TextArea(page_);
        editor->setObjectName(QStringLiteral("teamDraftText"));
        editor->editor()->setAccessibleName(tr("Handover text"));
        editor->setMinimumLines(12);
        editor->setMaximumLines(16);
        editor->setText(note);
        editor_ = editor;
        layout->addWidget(editor);
        auto* meta = line(wordCount(note) + QStringLiteral("    ·    ") +
                              tr("Open tasks and decisions are added from the board"),
                          page_, layout, QStringLiteral("text-muted"));
        typed_ = note;
        dirty_ = false;
        base_ = draft_.value(QStringLiteral("revision")).toInteger();
        auto* row = new QWidget(page_);
        auto* choose = new QVBoxLayout(row);
        choose->setContentsMargins(0, 0, 0, 0);
        auto* changedElsewhere = team_dialogs::banner(
            faifo::BannerTone::Warning, tr("The handover changed somewhere else"),
            tr("Your text is kept here. Choose which one to keep."), row);
        changedElsewhere->setObjectName(QStringLiteral("teamDraftConflict"));
        choose->addWidget(changedElsewhere);
        auto* buttons = new QHBoxLayout;
        auto* mine = new faifo::Button(tr("Keep my text"), faifo::ButtonVariant::Secondary, row);
        mine->setObjectName(QStringLiteral("teamDraftKeepMine"));
        auto* theirs =
            new faifo::Button(tr("Use the other text"), faifo::ButtonVariant::Secondary, row);
        theirs->setObjectName(QStringLiteral("teamDraftUseOther"));
        buttons->addWidget(mine);
        buttons->addWidget(theirs);
        buttons->addStretch();
        choose->addLayout(buttons);
        layout->addWidget(row);
        row->hide();
        conflictRow_ = row;
        connect(mine, &QAbstractButton::clicked, this, [this] { resolve(true); });
        connect(theirs, &QAbstractButton::clicked, this, [this] { resolve(false); });
        // Text left unsaved on a conflict comes back with the choice still open.
        if (unsaved().contains(teamId_)) {
            editor->setText(unsaved().value(teamId_));
            typed_ = unsaved().value(teamId_);
            conflict();
        }
        connect(editor->editor(), &QTextEdit::textChanged, this, [this, meta] {
            if (!editor_)
                return;
            typed_ = editor_->text();
            dirty_ = true;
            if (!conflicted_)
                autosave_->start();
            meta->setText(wordCount(typed_) + QStringLiteral("    ·    ") +
                          tr("Open tasks and decisions are added from the board"));
        });
    } else if (step_ == Step::Failed) {
        auto* banner = team_dialogs::banner(faifo::BannerTone::Danger,
                                            tr("The leader could not write a handover"),
                                            draft_.value(QStringLiteral("error")).toString() +
                                                QLatin1Char(' ') + tr("The team is unchanged."),
                                            page_);
        banner->setObjectName(QStringLiteral("teamDraftFailure"));
        layout->addWidget(banner);
        line(tr("Try again later, write it yourself, or go on with only the open tasks and "
                "decisions. In that case the leader forgets questions and rules that are not on "
                "the board."),
             page_, layout);
    }
}

void TeamRefreshDraft::tick() {
    auto* elapsed = qobject_cast<Text*>(elapsed_.data());
    if (!elapsed)
        return;
    const QDateTime started =
        QDateTime::fromString(draft_.value(QStringLiteral("started_at")).toString(), Qt::ISODate);
    const qint64 seconds =
        started.isValid() ? qMax<qint64>(0, started.secsTo(QDateTime::currentDateTimeUtc())) : 0;
    elapsed->setText(tr("Leader is writing, %1:%2")
                         .arg(seconds / 60)
                         .arg(seconds % 60, 2, 10, QLatin1Char('0')));
}

} // namespace faifocode
