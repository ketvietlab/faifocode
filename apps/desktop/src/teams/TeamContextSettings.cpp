#include "teams/TeamContextSettings.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoRecipes.h"
#include "FaifoSelect.h"
#include "FaifoToast.h"
#include "FaifoTokens.h"
#include "teams/TeamCommands.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

namespace faifocode {
namespace {

using team_context::Kind;
using team_context::Reset;

QString tr(const char* text) { return TeamContextForm::tr(text); }

class Rule final : public QWidget {
  public:
    explicit Rule(QWidget* parent) : QWidget(parent) { setFixedHeight(1); }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter(this).fillRect(rect(),
                                faifo::Tokens::color(QStringLiteral("panel-border"),
                                                     faifo::Appearance::instance().theme()));
    }
};

QString native() {
    return tr("Native: no team limit. Each conversation's own Auto-compact applies.");
}

// When a developer starts a new context, by the team's own rule for it.
QString developersCaption(const Reset reset) {
    if (reset == Reset::Never)
        return tr("This team's context reset rule is \"never\": none of these takes effect, and "
                  "work on another task goes on in the same context. Only each conversation's own "
                  "Auto-compact limits its size. What you set here is kept for when that rule "
                  "changes.");
    const QString limits =
        tr("The next time the team wakes a developer, it starts a new context from a summary of "
           "its task if any of these is reached.");
    return limits + QLatin1Char(' ') +
           (reset == Reset::Limits
                ? tr("Work on another task goes on in the same context: this team's "
                     "context reset rule is \"threshold\".")
                : tr("Work on another task always has its own context."));
}

// The range of a typed number before what the row says anyway.
QString withRange(const TeamContextLimitField* limit, const QString& help) {
    return limit->isCustom() ? limit->range() + QLatin1Char(' ') + help : help;
}

} // namespace

TeamContextForm::TeamContextForm(const QJsonObject& team, const bool leaderAfterPlanning,
                                 QWidget* parent)
    : QWidget(parent), saved_(team_context::of(team)), reset_(team_context::reset(team)),
      reviewed_(TeamDirectory::count(team, QStringLiteral("reviewer")) > 0),
      leaderAfterPlanning_(leaderAfterPlanning),
      failure_(team_dialogs::banner(faifo::BannerTone::Danger, tr("Not saved"), {}, this)) {
    setObjectName(QStringLiteral("teamContextForm"));
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    const bool all = std::all_of(
        team_context::order.begin(), team_context::order.end(), [&team](const Kind kind) {
            // The handover is hidden, not listed, where the engine has none.
            return kind == Kind::Handover || team_context::supported(team, kind);
        });
    if (!all) {
        auto* old = team_dialogs::banner(
            faifo::BannerTone::Info, tr("Update FaifoEngine to set every limit"),
            tr("This FaifoEngine does not keep the limits marked Not available. The team works "
               "with the engine's own limits there."),
            this);
        old->setObjectName(QStringLiteral("teamContextUnsupported"));
        rows->addWidget(old);
    }
    rows->addWidget(
        section(tr("Leader and reviewers"),
                tr("With a limit, they compact after a successful turn that ends above it, on "
                   "Codex and Claude: the conversation goes on from a summary.")));
    add(Kind::Leader, tr("Leader"), tr("Context limit: %1").arg(tr("Leader")));
    add(Kind::Handover, tr("Leader handover"), tr("Handover: %1").arg(tr("Leader")));
    add(Kind::Reviewer, tr("Reviewers"), tr("Context limit: %1").arg(tr("Reviewers")));
    rows->addWidget(new Rule(this));
    rows->addWidget(section(tr("Developers"), developersCaption(reset_)));
    add(Kind::Developer, tr("Context size"), tr("Context limit: %1").arg(tr("Developers")));
    add(Kind::Turns, tr("Turns"), tr("Developer turns"));
    add(Kind::Idle, tr("Rest"), tr("Developer rest"));
    rows->addWidget(new Rule(this));
    rows->addWidget(section(
        tr("When it applies"),
        (reset_ == Reset::Never
             ? tr("Leader and reviewers: from the next turn that ends. Developers: not while the "
                  "team's context reset rule is \"never\". A running turn is not interrupted.")
             : tr("Leader and reviewers: from the next turn that ends. Developers: from the next "
                  "time the team wakes them. A running turn is not interrupted.")) +
            QLatin1Char('\n') +
            tr("Auto-compact is set for each conversation in Model & context and run by its "
               "provider, also during a turn. With Native it is the only limit on context "
               "size.")));
    failure_->setObjectName(QStringLiteral("teamContextFailure"));
    failure_->hide();
    for (const Kind kind : team_context::order) {
        TeamContextLimitField* field = limits_.value(kind);
        if (team_context::supported(team, kind))
            field->setSaved(saved_[kind]);
        else
            field->setAvailable(false);
        if (kind == Kind::Handover && !field->isAvailable())
            rows_.value(kind)->hide();
        if (kind == Kind::Reviewer && !reviewed_)
            field->setEnabled(false);
        describe(kind);
    }
    const auto ceiling = [this] {
        // A limit that is itself wrong is said at its own field only.
        const TeamContextLimitField* leader = limits_.value(Kind::Leader);
        limits_.value(Kind::Handover)->setCeiling(leader->isValid() ? qMax(0, leader->value()) : 0);
    };
    connect(limits_.value(Kind::Leader), &TeamContextLimitField::changed, this, ceiling);
    ceiling();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamContextForm::applyType);
    applyType();
}

// A number with the focus ends its editing while the form is hidden for its removal.
TeamContextForm::~TeamContextForm() {
    for (TeamContextLimitField* field : std::as_const(limits_))
        field->disconnect(this);
}

QWidget* TeamContextForm::section(const QString& title, const QString& caption) {
    auto* block = new QWidget(this);
    block->setObjectName(QStringLiteral("teamContextSection"));
    auto* lines = new QVBoxLayout(block);
    lines->setContentsMargins(0, 0, 0, 0);
    auto* heading = new team_page::Text(title, block);
    heading->setObjectName(QStringLiteral("teamContextHeading"));
    auto* text = new team_page::Text(caption, block);
    text->setObjectName(QStringLiteral("teamContextCaption"));
    text->setTone(QStringLiteral("text-secondary"));
    lines->addWidget(heading);
    lines->addWidget(text);
    return block;
}

void TeamContextForm::add(const Kind kind, const QString& label, const QString& name) {
    auto* field = new TeamContextLimitField(kind, name, this);
    auto* row = new faifo::FieldRow(label, field, {}, this);
    limits_.insert(kind, field);
    rows_.insert(kind, row);
    layout()->addWidget(row);
    connect(field, &TeamContextLimitField::changed, this, [this, kind] {
        describe(kind);
        emit changed();
    });
    connect(field, &TeamContextLimitField::submitted, this, &TeamContextForm::submitted);
}

void TeamContextForm::describe(const Kind kind) {
    const TeamContextLimitField* field = limits_.value(kind);
    const bool none = field->value() == 0;
    QString help;
    if (!field->isAvailable()) {
        help = tr("This FaifoEngine does not keep this limit.");
    } else if (kind == Kind::Leader) {
        help = none                   ? native()
               : leaderAfterPlanning_ ? withRange(field, tr("Applies after planning."))
                                      : field->range();
    } else if (kind == Kind::Reviewer) {
        help = !reviewed_ ? tr("This team has no reviewer, so its leader reviews under the "
                               "leader's limit. Add a reviewer to change this one.")
               : none     ? native()
               : reset_ == Reset::Never
                   ? withRange(field, tr("Only while the task it reviews is unfinished."))
                   : withRange(field, tr("Only while the task it reviews is unfinished. "
                                         "Each task keeps its own context."));
    } else if (kind == Kind::Handover) {
        help = withRange(field, tr("Only after a compaction: when more than this is left, the "
                                   "leader continues in a new context. Codex and Claude."));
    } else if (kind == Kind::Developer) {
        help = !none                    ? field->range()
               : reset_ == Reset::Never ? native()
                                        : tr("Native: no team limit. Each conversation's own "
                                             "Auto-compact applies, and a limit on Turns or Rest "
                                             "below still counts.");
    } else if (kind == Kind::Turns) {
        help = withRange(field, tr("Turns taken in the same context."));
    } else {
        help = withRange(field, tr("Time since its last turn ended. Counts only when the context "
                                   "holds at least 50,000 tokens."));
    }
    faifo::FieldRow* row = rows_.value(kind);
    // The kit's row keeps the height of its longest text: empty, it forgets it.
    row->setError({});
    row->setHelp({});
    row->setHelp(help);
    row->setError(field->error());
}

team_context::Limits TeamContextForm::draft() const {
    team_context::Limits limits;
    for (const Kind kind : team_context::order)
        limits[kind] = limits_.value(kind)->value();
    return limits;
}

QJsonObject TeamContextForm::changes() const { return team_context::changes(saved_, draft()); }

bool TeamContextForm::isValid() const {
    return std::all_of(limits_.cbegin(), limits_.cend(),
                       [](const TeamContextLimitField* field) { return field->isValid(); });
}

bool TeamContextForm::isStandard() const {
    return std::all_of(limits_.cbegin(), limits_.cend(), [](const TeamContextLimitField* field) {
        return !field->isAvailable() ||
               field->value() == team_context::rules(field->kind()).standard;
    });
}

void TeamContextForm::restoreDefaults() {
    setFailure({});
    for (TeamContextLimitField* field : std::as_const(limits_))
        field->load(team_context::rules(field->kind()).standard);
}

void TeamContextForm::setFailure(const QString& message) {
    failure_->setMessage(message);
    failure_->setVisible(!message.isEmpty());
}

// Beside its label a choice would lose the end of its words in a narrow dialog: it goes under it.
void TeamContextForm::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const faifo::Appearance& appearance = faifo::Appearance::instance();
    const faifo::FieldRowRecipe recipe = faifo::fieldRowRecipe(appearance.theme());
    const int beside = qRound(appearance.scaled(recipe.labelWidth + recipe.gap)) +
                       limits_.value(Kind::Leader)->sizeHint().width();
    for (faifo::FieldRow* row : std::as_const(rows_))
        row->setStacked(width() < beside);
}

void TeamContextForm::applyType() {
    layout()->setSpacing(team_page::px(12));
    for (QWidget* block : findChildren<QWidget*>(QStringLiteral("teamContextSection")))
        block->layout()->setSpacing(team_page::px(4));
    for (auto* text : findChildren<team_page::Text*>(QStringLiteral("teamContextHeading")))
        text->setType(14, QFont::DemiBold);
    for (auto* text : findChildren<team_page::Text*>(QStringLiteral("teamContextCaption")))
        text->setType(12);
}

faifo::Dialog* teamContextSettings(QWidget* anchor, TeamDirectory* teams,
                                   const QJsonObject& listed) {
    const QString id = listed.value(QStringLiteral("id")).toString();
    // The menu may have been open while another client changed the team.
    const QJsonObject team = teams->team(id).value_or(listed);
    const QString name = team.value(QStringLiteral("name")).toString();
    auto* dialog = new faifo::Dialog(tr("Context for %1").arg(name), anchor);
    dialog->setObjectName(QStringLiteral("teamContextDialog"));
    // The kit's dialog hides when it finishes; this one is made for one change.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* form = new TeamContextForm(team, teams->leaderAfterPlanningSupported());
    // Stays under the fields when they scroll, beside the buttons that try again.
    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(team_page::px(12));
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    column->addWidget(scroll);
    column->addWidget(form->findChild<faifo::Banner*>(QStringLiteral("teamContextFailure")));
    dialog->setBody(body);
    // A choice and its typed number share the control's row.
    dialog->setCardWidth(580);

    auto* restore = dialog->addButton(tr("Restore defaults"), faifo::ButtonVariant::Ghost);
    restore->setObjectName(QStringLiteral("teamContextDefaults"));
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    cancel->setObjectName(QStringLiteral("teamContextCancel"));
    auto* save = dialog->addButton(tr("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamContextSave"));
    const auto saving = std::make_shared<bool>(false);
    const auto refresh = [dialog, scroll, form, restore, cancel, save, saving] {
        form->setEnabled(!*saving);
        restore->setEnabled(!*saving && !form->isStandard());
        cancel->setText(*saving ? tr("Close") : tr("Cancel"));
        save->setText(*saving ? tr("Saving…") : tr("Save"));
        save->setEnabled(!*saving && form->isValid() && !form->changes().isEmpty());
        team_dialogs::fitBody(dialog, scroll, form);
    };
    QObject::connect(form, &TeamContextForm::changed, dialog, refresh);
    QObject::connect(restore, &QAbstractButton::clicked, form, &TeamContextForm::restoreDefaults);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(form, &TeamContextForm::submitted, save, &QAbstractButton::click);
    const QString key = TeamCommands::key(id, QStringLiteral("context"));
    // A save that takes long says so on the button.
    teams->commands()->bind(save, key);
    const QPointer<QWidget> window(anchor->window());
    QObject::connect(save, &QAbstractButton::clicked, dialog, [=] {
        const QJsonObject changes = form->changes();
        if (*saving || !form->isValid() || changes.isEmpty() || teams->commands()->isPending(key))
            return;
        form->setFailure({});
        *saving = true;
        refresh();
        QJsonObject payload = changes;
        payload.insert(QStringLiteral("team_id"), id);
        const QPointer<faifo::Dialog> alive(dialog);
        teams->commands()->send(
            key, {}, QStringLiteral("team.update"), payload,
            [=](const QJsonObject& result, const QString& failure) {
                QString wrong;
                if (!failure.isEmpty()) {
                    const QString message =
                        result.value(QStringLiteral("error_message")).toString();
                    wrong = tr("%1 Your changes are still here; save again.")
                                .arg(message.isEmpty() ? failure : message);
                } else {
                    // An engine that does not know a field answers ok and drops it.
                    const QJsonObject kept = result.value(QStringLiteral("team")).toObject();
                    for (auto it = changes.begin(); it != changes.end(); ++it)
                        if (kept.value(it.key()) != it.value())
                            wrong = tr("FaifoEngine answered without keeping the new limits.");
                }
                if (alive && alive->isOpen()) {
                    *saving = false;
                    refresh();
                    if (!wrong.isEmpty()) {
                        form->setFailure(wrong);
                        save->setFocus();
                        return;
                    }
                    alive->accept();
                }
                if (window)
                    faifo::Toast::showMessage(
                        window,
                        wrong.isEmpty() ? tr("%1: context limits saved").arg(name)
                                        : tr("%1: context limits were not saved").arg(name),
                        wrong.isEmpty() ? faifo::ToastTone::Success : faifo::ToastTone::Neutral);
            });
    });
    dialog->open();
    refresh();
    team_dialogs::keepFitted(dialog, scroll, form);
    form->limit(team_context::Kind::Leader)->choice()->setFocus();
    return dialog;
}

} // namespace faifocode
