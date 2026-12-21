#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoTextArea.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

// The daemon's limit for a written answer.
constexpr int kAnswerCharacters = 4000;

constexpr qsizetype kChoiceTitleLength = 48;

QString decisionTitle(const QString& question) {
    // Keep internal references such as FEATURE-001 out of the displayed question.
    static const QRegularExpression reference(
        QStringLiteral(R"(^(?:[A-Z][A-Z0-9]*-)+[0-9]+:\s*(?=\S))"));
    return question.mid(reference.match(question).capturedLength());
}

struct ChoiceCopy {
    QString title;
    QString description;
};

ChoiceCopy choiceCopy(const QString& answer) {
    if (answer.size() <= kChoiceTitleLength)
        return {answer, {}};
    // Prefer the leader's own label when the answer already starts with one.
    static const QRegularExpression separator(QStringLiteral(R"(:\s+|\s+[–—-]\s+|\n)"));
    const auto split = separator.match(answer);
    if (split.hasMatch() && split.capturedStart() > 0 &&
        split.capturedStart() <= kChoiceTitleLength &&
        !answer.mid(split.capturedEnd()).trimmed().isEmpty())
        return {answer.left(split.capturedStart()).trimmed(),
                answer.mid(split.capturedEnd()).trimmed()};
    // For a sentence, show its opening words and retain the full answer as supporting text.
    static const QRegularExpression whitespace(QStringLiteral(R"(\s)"));
    const auto end = answer.lastIndexOf(whitespace, kChoiceTitleLength);
    if (end <= 0)
        return {answer, {}};
    return {answer.left(end).trimmed() + QChar(0x2026), answer};
}

} // namespace

QString TeamPage::decisionSettingsKey() const {
    return QStringLiteral("teams/decisionAnswers/") + teamId_;
}

QJsonArray TeamPage::stagedDecisionAnswers() const {
    const auto drafts = decisionAnswers();
    QJsonArray answers;
    for (const auto& id : openDecisionIds_) {
        const auto answer = drafts.value(id).toString().trimmed();
        if (!answer.isEmpty())
            answers.append(QJsonObject{{"decision_id", id}, {"answer", answer}});
    }
    return answers;
}

void TeamPage::refreshDecisionSubmit() {
    if (!decisionSubmit_)
        return;
    const auto count = stagedDecisionAnswers().size();
    const bool pending =
        teams_->commands()->isPending(commandKey(QStringLiteral("decision-batch")));
    decisionSubmit_->setText(pending ? tr("Submitting…") : tr("Submit all (%1)").arg(count));
    decisionSubmit_->setEnabled(count > 0 && !pending);
}

QVariantMap TeamPage::decisionAnswers() const {
    auto drafts = QSettings().value(decisionSettingsKey()).toMap();
    for (auto it = pendingDecisionAnswers_.cbegin(); it != pendingDecisionAnswers_.cend(); ++it) {
        if (it.value().toString().isEmpty())
            drafts.remove(it.key());
        else
            drafts.insert(it.key(), it.value());
    }
    return drafts;
}

void TeamPage::flushDecisionAnswers() {
    decisionSaveTimer_->stop();
    if (pendingDecisionAnswers_.isEmpty())
        return;
    if (teams_->team(teamId_)) {
        const auto drafts = decisionAnswers();
        QSettings settings;
        if (drafts.isEmpty())
            settings.remove(decisionSettingsKey());
        else
            settings.setValue(decisionSettingsKey(), drafts);
    }
    pendingDecisionAnswers_.clear();
}

void TeamPage::stageDecisionAnswer(const QString& id, const QString& answer, const bool debounce) {
    pendingDecisionAnswers_.insert(id, answer);
    if (debounce)
        decisionSaveTimer_->start();
    else
        flushDecisionAnswers();
    refreshDecisionSubmit();
}

void TeamPage::buildDecisions(const QJsonObject& team) {
    QList<QJsonObject> open;
    openDecisionIds_.clear();
    const auto decisions = team.value(QStringLiteral("decisions")).toArray();
    const auto drafts = decisionAnswers();
    for (const auto& value : decisions) {
        const auto decision = value.toObject();
        const auto id = decision.value("id").toString();
        if (decision.value("state").toString() == "open") {
            open.append(decision);
            openDecisionIds_.append(id);
        } else if (drafts.contains(id) || pendingDecisionAnswers_.contains(id)) {
            pendingDecisionAnswers_.insert(id, QString{});
        }
    }
    if (!decisionSaveTimer_->isActive())
        flushDecisionAnswers();
    const auto staged = decisionAnswers();
    const auto submitKey = commandKey(QStringLiteral("decision-batch"));
    // A written answer is kept only while its decision is open.
    for (auto it = decisionDrafts_.begin(); it != decisionDrafts_.end();)
        it = std::any_of(open.cbegin(), open.cend(),
                         [&](const QJsonObject& decision) {
                             return decision.value(QStringLiteral("id")).toString() == it.key();
                         })
                 ? std::next(it)
                 : decisionDrafts_.erase(it);
    // Absent when nothing waits.
    if (open.isEmpty())
        return;
    addSection(tr("Waiting for you"),
               open.size() == 1 ? tr("1 decision") : tr("%1 decisions").arg(open.size()),
               "teamWaitingHeading");
    auto* submitHelp =
        new Text(tr("Choose your answers, then select Submit all to send them."), column_);
    submitHelp->setTone(QStringLiteral("text-secondary"));
    layout_->addWidget(submitHelp);
    for (const QJsonObject& decision : std::as_const(open)) {
        const QString id = decision.value(QStringLiteral("id")).toString();
        const QString question =
            decisionTitle(decision.value(QStringLiteral("question")).toString());
        const QString task = decision.value(QStringLiteral("task_id")).toString();
        auto* card = new team_page::Panel(column_, true);
        card->setObjectName(QStringLiteral("teamDecision_") + id);
        card->setAccessibleName(question);
        auto* column = new QVBoxLayout(card);
        column->setContentsMargins(px(18), px(16), px(18), px(16));
        column->setSpacing(px(6));
        auto* asked = new Text(question, card);
        asked->setObjectName(QStringLiteral("teamDecisionQuestion"));
        asked->setType(16, QFont::DemiBold);
        column->addWidget(asked);
        if (const QString context = decision.value(QStringLiteral("context")).toString();
            !context.isEmpty()) {
            auto* detail = new Text(context, card);
            detail->setObjectName(QStringLiteral("teamDecisionContext"));
            detail->setTone(QStringLiteral("text-secondary"));
            column->addWidget(detail);
        }
        if (!task.isEmpty()) {
            const QString label = tr("Blocks %1").arg(task);
            auto* blocked = new faifo::Badge(label, faifo::BadgeTone::Warning, card);
            blocked->setObjectName(QStringLiteral("teamDecisionBlockedTask"));
            blocked->setAccessibleName(label);
            column->addWidget(blocked, 0, Qt::AlignLeft);
        }
        column->addSpacing(px(4));

        QStringList ordered;
        for (const auto& value : decision.value(QStringLiteral("choices")).toArray())
            ordered.append(value.toString());
        const QString recommended = decision.value(QStringLiteral("recommended")).toString();
        if (ordered.removeAll(recommended) > 0)
            ordered.prepend(recommended);

        const auto selected = staged.value(id).toString();
        if (!selected.isEmpty() && !ordered.contains(selected) && !decisionDrafts_.contains(id))
            decisionDrafts_[id].text = selected;
        const bool writing = decisionDrafts_.contains(id);
        auto* group = new QButtonGroup(card);
        for (const QString& choice : std::as_const(ordered)) {
            const bool best = choice == recommended;
            const auto copy = choiceCopy(choice);
            auto* option =
                new faifo::Choice(best ? tr("%1 · Recommended").arg(copy.title) : copy.title,
                                  copy.description, faifo::ToggleKind::Radio, card);
            option->setObjectName(QStringLiteral("teamDecisionChoice"));
            option->setProperty("choice", choice);
            option->setAccessibleName(best ? tr("%1, recommended").arg(choice) : choice);
            group->addButton(option);
            option->setChecked(!writing && selected == choice);
            teams_->commands()->bind(option, submitKey);
            connect(option, &QAbstractButton::clicked, this, [this, id, choice] {
                const bool wasWriting = decisionDrafts_.remove(id) > 0;
                stageDecisionAnswer(id, choice);
                if (wasWriting)
                    QMetaObject::invokeMethod(this, &TeamPage::rebuild, Qt::QueuedConnection);
            });
            column->addWidget(option);
        }
        const auto what = QStringLiteral("decision-batch");
        auto* other = decisionOther(card, id, what);
        group->addButton(other);
        other->setChecked(writing);
        column->addWidget(other);
        if (writing)
            column->addWidget(decisionDraft(card, id, what));

        const QString skipEffect = task.isEmpty()
                                       ? tr("Clears this answer. The decision stays open.")
                                       : tr("Clears this answer. %1 stays blocked.").arg(task);
        auto* skip = new faifo::Button(tr("Skip for now"), faifo::ButtonVariant::Secondary, card);
        skip->setObjectName(QStringLiteral("teamDecisionSkip"));
        skip->setAccessibleName(tr("Skip for now"));
        skip->setAccessibleDescription(skipEffect);
        teams_->commands()->bind(skip, submitKey);
        connect(skip, &QAbstractButton::clicked, this, [this, id] {
            decisionDrafts_.remove(id);
            stageDecisionAnswer(id, {});
            QMetaObject::invokeMethod(this, &TeamPage::rebuild, Qt::QueuedConnection);
        });
        auto* foot = new QHBoxLayout;
        foot->setSpacing(px(8));
        foot->addWidget(skip, 0, Qt::AlignTop);
        auto* effect = new Text(skipEffect, card);
        effect->setObjectName(QStringLiteral("teamDecisionSkipEffect"));
        effect->setTone(QStringLiteral("text-secondary"));
        foot->addWidget(effect, 1);
        column->addLayout(foot);

        const QString raisedBy = decision.value(QStringLiteral("raised_by")).toString();
        const QStringList about{
            id, raisedBy == QStringLiteral("daemon") ? tr("FaifoCode") : memberName(team, raisedBy),
            team_page::shortDateTime(decision.value(QStringLiteral("raised_at")).toString())};
        auto* meta = new Text(about.join(QStringLiteral(" · ")), card, Text::Fit::Elide);
        meta->setObjectName(QStringLiteral("teamDecisionAbout"));
        meta->setTone(QStringLiteral("text-muted"));
        meta->setType(12);
        column->addWidget(meta);
        layout_->addWidget(card);
    }
    auto* status = new Text({}, column_);
    status->setObjectName(QStringLiteral("teamDecisionError"));
    status->setTone(QStringLiteral("danger"));
    status->hide();
    layout_->addWidget(status);
    teams_->commands()->bindStatus(status, submitKey);
    if (!decisionRejections_.isEmpty()) {
        status->setText(decisionRejections_);
        status->show();
    }
    decisionSubmit_ = new faifo::Button({}, faifo::ButtonVariant::Primary, column_);
    decisionSubmit_->setObjectName(QStringLiteral("teamDecisionSubmitAll"));
    layout_->addWidget(decisionSubmit_, 0, Qt::AlignLeft);
    teams_->commands()->bind(decisionSubmit_, submitKey, QStringLiteral("submit"));
    refreshDecisionSubmit();
    connect(teams_->commands(), &TeamCommands::pendingChanged, decisionSubmit_,
            [this, submitKey](const QString& key) {
                if (key == submitKey)
                    refreshDecisionSubmit();
            });
    connect(decisionSubmit_, &QAbstractButton::clicked, this, [this, submitKey] {
        const auto answers = stagedDecisionAnswers();
        if (answers.isEmpty())
            return;
        flushDecisionAnswers();
        decisionRejections_.clear();
        const auto key = decisionSettingsKey();
        const QPointer<TeamPage> page(this);
        teams_->commands()->send(
            submitKey, QStringLiteral("submit"), QStringLiteral("team.decisions.answer_batch"),
            {{"team_id", teamId_}, {"answers", answers}},
            [key, page](const QJsonObject& result, const QString&) {
                QSettings settings;
                auto drafts = settings.value(key).toMap();
                for (const auto& id : result.value("accepted").toArray())
                    drafts.remove(id.toString());
                if (drafts.isEmpty())
                    settings.remove(key);
                else
                    settings.setValue(key, drafts);
                if (!page)
                    return;
                page->refreshDecisionSubmit();
                QStringList errors;
                for (const auto& error : result.value("rejected").toArray())
                    errors.append(error.toObject().value("error_message").toString());
                page->decisionRejections_ = errors.join(QLatin1Char('\n'));
                if (!errors.isEmpty())
                    if (auto* label = page->findChild<QLabel*>("teamDecisionError")) {
                        label->setText(page->decisionRejections_);
                        label->show();
                    }
            });
    });
}

faifo::Choice* TeamPage::decisionOther(QWidget* card, const QString& id, const QString& what) {
    auto* other = new faifo::Choice(tr("Other…"), tr("Opens a field for your own answer."),
                                    faifo::ToggleKind::Radio, card);
    other->setObjectName(QStringLiteral("teamDecisionOther"));
    other->setAccessibleName(tr("Other, write your own answer"));
    teams_->commands()->bind(other, commandKey(what));
    connect(other, &QAbstractButton::clicked, this, [this, id] {
        if (decisionDrafts_.contains(id))
            return;
        decisionDrafts_.insert(id, {});
        stageDecisionAnswer(id, {});
        focusDraft_ = id;
        QMetaObject::invokeMethod(this, &TeamPage::rebuild, Qt::QueuedConnection);
    });
    return other;
}

QWidget* TeamPage::decisionDraft(QWidget* card, const QString& id, const QString& what) {
    const QString key = commandKey(what);
    auto* box = new QWidget(card);
    box->setObjectName(QStringLiteral("teamDecisionOtherBox"));
    auto* column = new QVBoxLayout(box);
    column->setContentsMargins(0, px(4), 0, 0);
    column->setSpacing(px(8));
    auto* field = new faifo::TextArea(box);
    field->setObjectName(QStringLiteral("teamDecisionOtherText"));
    field->setAccessibleName(tr("Your answer"));
    field->setPlaceholderText(tr("Write your answer…"));
    field->setMinimumLines(2);
    field->setMaximumLines(8);
    field->setMaxLength(kAnswerCharacters);
    // Read before setText, which reports the change and would record the cursor it leaves.
    const DecisionDraft draft = decisionDrafts_.value(id);
    field->setText(draft.text);
    if (draft.position < 0) {
        field->editor()->moveCursor(QTextCursor::End);
    } else {
        const int end = static_cast<int>(field->text().size());
        QTextCursor cursor = field->editor()->textCursor();
        cursor.setPosition(qBound(0, draft.anchor, end));
        cursor.setPosition(qBound(0, draft.position, end), QTextCursor::KeepAnchor);
        field->editor()->setTextCursor(cursor);
    }
    // Where the user is in the text, for the next rebuild.
    const auto remember = [this, editor = QPointer<QTextEdit>(field->editor()), id] {
        if (!editor || !decisionDrafts_.contains(id))
            return;
        const QTextCursor cursor = editor->textCursor();
        DecisionDraft& kept = decisionDrafts_[id];
        kept.anchor = cursor.anchor();
        kept.position = cursor.position();
    };
    connect(field->editor(), &QTextEdit::cursorPositionChanged, this, remember);
    connect(field->editor(), &QTextEdit::selectionChanged, this, remember);
    column->addWidget(field);

    const QPointer<faifo::TextArea> alive(field);
    connect(field, &faifo::TextArea::textChanged, this, [this, alive, id] {
        if (!alive)
            return;
        decisionDrafts_[id].text = alive->text();
        stageDecisionAnswer(id, alive->text(), true);
    });
    field->setEnabled(!teams_->commands()->isPending(key));
    connect(teams_->commands(), &TeamCommands::pendingChanged, field,
            [this, alive, key](const QString& changed) {
                if (alive && changed == key)
                    alive->setEnabled(!teams_->commands()->isPending(key));
            });
    if (focusDraft_ == id) {
        focusDraft_.clear();
        draftFocus_ = field->editor();
    }
    return box;
}

void TeamPage::revealDecision(const QString& decisionId) {
    // The page is laid out at its real width on the next turn of the event loop.
    QTimer::singleShot(0, this, [this, name = QStringLiteral("teamDecision_") + decisionId] {
        auto* card = findChild<QWidget*>(name);
        if (card == nullptr)
            return;
        scroll_->ensureWidgetVisible(card, 0, px(24));
        for (QWidget* part : card->findChildren<QWidget*>())
            if ((part->focusPolicy() & Qt::TabFocus) != 0 && part->isVisibleTo(card)) {
                part->setFocus(Qt::OtherFocusReason);
                return;
            }
    });
}

} // namespace faifocode
