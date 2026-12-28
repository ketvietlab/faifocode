#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamTaskForms.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

#include <memory>

// Edit and New task: one form for the title, description, dependencies and criteria.

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

constexpr int kMaximumCriteria = 20;

QJsonObject taskIn(const QJsonObject& team, const QString& taskId) {
    for (const auto& value : team.value(QStringLiteral("tasks")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == taskId)
            return value.toObject();
    return {};
}

struct CriterionRow final {
    QPointer<QWidget> row;
    QPointer<faifo::Checkbox> met;
    QPointer<faifo::TextField> text;
};

// The form's fields. The widgets belong to the dialog's body; this only finds them again.
struct Form final {
    faifo::TextField* title{nullptr};
    faifo::TextArea* description{nullptr};
    QWidget* criteria{nullptr};
    QVBoxLayout* criteriaLines{nullptr};
    faifo::Button* addCriterion{nullptr};
    QList<CriterionRow> rows;
    QList<QPair<QString, faifo::Checkbox*>> dependencies;
    faifo::Checkbox* followUp{nullptr};
    faifo::Select* followUpKind{nullptr};
    QHash<QString, faifo::TextField*> followUpFields;
    Text* error{nullptr};
    bool marks{false};

    void fail(const QString& message) const {
        error->setText(message);
        error->setVisible(!message.isEmpty());
    }
    void prune() {
        rows.removeIf([](const CriterionRow& r) { return r.row.isNull(); });
        addCriterion->setEnabled(rows.size() < kMaximumCriteria);
    }
    [[nodiscard]] QStringList texts() const {
        QStringList result;
        for (const CriterionRow& r : rows)
            if (r.text)
                result.append(r.text->text().trimmed());
        return result;
    }
    [[nodiscard]] QJsonArray dependsOn() const {
        QJsonArray result;
        for (const auto& [id, box] : dependencies)
            if (box->isChecked())
                result.append(id);
        return result;
    }

    void addFollowUpPayload(QJsonObject& payload) const {
        if (!followUp || !followUp->isChecked())
            return;
        const auto value = [this](const QString& key) {
            return followUpFields.value(key)->text().trimmed();
        };
        QJsonObject source{{"kind", followUpKind->currentData().toString()},
                           {"id", value("id")},
                           {"reason", value("reason")},
                           {"round", value("round").toLongLong()},
                           {"revision", value("revision").toLongLong()}};
        if (const auto deliverable = value("deliverable"); !deliverable.isEmpty())
            source.insert("deliverable", deliverable);
        if (source.value("kind") == "cross_repository")
            payload.insert("repository", value("repository"));
        payload.insert("sdd_follow_up", source);
    }
};

void addFollowUpFields(Form& form, QVBoxLayout& fields, QWidget* body, const QJsonObject& team) {
    form.followUp =
        new faifo::Checkbox(TeamTaskForms::tr("Relate to approved Spec Kit work"), body);
    form.followUp->setObjectName(QStringLiteral("teamTaskFormFollowUp"));
    fields.addWidget(form.followUp);
    auto* panel = new QWidget(body);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(px(8));
    const auto addRow = [panel, layout](const QString& title, QWidget* control) {
        auto* row = new faifo::FieldRow(title, control, {}, panel);
        row->setStacked(true);
        layout->addWidget(row);
        return row;
    };
    form.followUpKind = new faifo::Select(panel);
    form.followUpKind->setObjectName(QStringLiteral("teamTaskFormFollowUpKind"));
    form.followUpKind->addItem(TeamTaskForms::tr("Independent work"), "independent");
    form.followUpKind->addItem(TeamTaskForms::tr("Work in another repository"), "cross_repository");
    addRow(TeamTaskForms::tr("Work type"), form.followUpKind);
    const auto addText = [&](const QString& key, const QString& title, int limit) {
        auto* field = new faifo::TextField(panel);
        field->setObjectName(QStringLiteral("teamTaskFormFollowUp_%1").arg(key));
        field->setMaxLength(limit);
        form.followUpFields.insert(key, field);
        return addRow(title, field);
    };
    addText("id", TeamTaskForms::tr("Unique source ID"), 80);
    addText("reason", TeamTaskForms::tr("Reason"), 2000);
    addText("round", TeamTaskForms::tr("Approved round"), 18);
    addText("revision", TeamTaskForms::tr("Approved revision"), 18);
    addText("deliverable", TeamTaskForms::tr("Deliverable ID (optional)"), 80);
    const auto plan = team.value("plan_sdd").toObject();
    if (plan.value("state") == "approved" && plan.value("planning_sdd_version") == 2) {
        form.followUpFields.value("round")->setText(QString::number(
            team.value("plan_pull_request").toObject().value("number").toInteger()));
        form.followUpFields.value("revision")
            ->setText(QString::number(plan.value("revision").toInteger()));
    }
    auto* repository = addText("repository", TeamTaskForms::tr("Path to the main checkout"), 4096);
    repository->hide();
    QObject::connect(form.followUpKind, &QComboBox::currentIndexChanged, repository,
                     [repository](int index) { repository->setVisible(index == 1); });
    auto* note = new Text(TeamTaskForms::tr("Propose requirement changes in Planning."), panel);
    note->setWordWrap(true);
    layout->addWidget(note);
    fields.addWidget(panel);
    panel->hide();
    QObject::connect(form.followUp, &QAbstractButton::toggled, panel, &QWidget::setVisible);
}

void addCriterionRow(const std::shared_ptr<Form>& form, const QString& text, const bool met) {
    auto* row = new QWidget(form->criteria);
    row->setObjectName(QStringLiteral("teamTaskFormCriterion"));
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(px(8));
    CriterionRow entry{.row = row};
    if (form->marks) {
        entry.met = new faifo::Checkbox({}, row);
        entry.met->setObjectName(QStringLiteral("teamTaskFormCriterionMet"));
        entry.met->setChecked(met);
        entry.met->setAccessibleName(TeamTaskForms::tr("Met"));
        entry.met->setToolTip(TeamTaskForms::tr("Met"));
        line->addWidget(entry.met);
    }
    entry.text = new faifo::TextField(row);
    entry.text->setObjectName(QStringLiteral("teamTaskFormCriterionText"));
    entry.text->setText(text);
    entry.text->setMaxLength(2000);
    entry.text->setPlaceholderText(TeamTaskForms::tr("What must hold when the task is done"));
    entry.text->setAccessibleName(TeamTaskForms::tr("Criterion"));
    line->addWidget(entry.text, 1);
    auto* remove = new faifo::Button(TeamTaskForms::tr("Remove"), faifo::ButtonVariant::Ghost, row);
    remove->setObjectName(QStringLiteral("teamTaskFormCriterionRemove"));
    remove->setControlSize(faifo::ControlSize::Small);
    line->addWidget(remove);
    const std::weak_ptr<Form> weak = form;
    QObject::connect(remove, &QAbstractButton::clicked, row, [weak, row] {
        if (const auto alive = weak.lock()) {
            row->hide();
            row->deleteLater();
            alive->rows.removeIf([row](const CriterionRow& r) { return r.row == row; });
            alive->prune();
        }
    });
    form->criteriaLines->addWidget(row);
    form->rows.append(entry);
    form->prune();
}

// The form inside a scroll area that leaves the window room for the dialog's frame.
QWidget* buildForm(const std::shared_ptr<Form>& form, const QJsonObject& team,
                   const QJsonObject& task, const QString& taskId, bool followUpSupported) {
    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("teamTaskFormScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    auto* body = new QWidget;
    body->setAutoFillBackground(false);
    auto* fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, px(12), 0);
    fields->setSpacing(px(14));

    form->title = new faifo::TextField(body);
    form->title->setObjectName(QStringLiteral("teamTaskFormTitle"));
    form->title->setMaxLength(300);
    form->title->setText(task.value(QStringLiteral("title")).toString());
    auto* titleRow = new faifo::FieldRow(TeamTaskForms::tr("Title"), form->title, {}, body);
    titleRow->setStacked(true);
    fields->addWidget(titleRow);

    form->description = new faifo::TextArea(body);
    form->description->setObjectName(QStringLiteral("teamTaskFormDescription"));
    form->description->setMinimumLines(4);
    form->description->setMaxLength(16000);
    form->description->setText(task.value(QStringLiteral("description")).toString());
    auto* descriptionRow = new faifo::FieldRow(TeamTaskForms::tr("Description"), form->description,
                                               TeamTaskForms::tr("Markdown."), body);
    descriptionRow->setStacked(true);
    fields->addWidget(descriptionRow);

    if (!form->marks && followUpSupported &&
        (team.value("planning_workflow_preference") == "spec_driven" ||
         team.value("plan_sdd").toObject().value("planning_sdd_version") == 2))
        addFollowUpFields(*form, *fields, body, team);
    auto sources = task.value("folded_sdd_follow_ups").toArray();
    if (const auto direct = task.value("sdd_follow_up").toObject(); !direct.isEmpty())
        sources.prepend(direct);
    for (const auto& value : sources) {
        const auto source = value.toObject();
        auto* origin = new Text(TeamTaskForms::tr("Source %1 · Planning round %2, revision %3\n%4")
                                    .arg(source.value("id").toString(),
                                         QString::number(source.value("round").toInteger()),
                                         QString::number(source.value("revision").toInteger()),
                                         source.value("reason").toString()),
                                body);
        origin->setTextFormat(Qt::PlainText);
        origin->setWordWrap(true);
        fields->addWidget(origin);
    }

    form->criteria = new QWidget(body);
    form->criteriaLines = new QVBoxLayout(form->criteria);
    form->criteriaLines->setContentsMargins(0, 0, 0, 0);
    form->criteriaLines->setSpacing(px(8));
    auto* criteriaBlock = new QWidget(body);
    auto* criteriaColumn = new QVBoxLayout(criteriaBlock);
    criteriaColumn->setContentsMargins(0, 0, 0, 0);
    criteriaColumn->setSpacing(px(8));
    criteriaColumn->addWidget(form->criteria);
    form->addCriterion = new faifo::Button(TeamTaskForms::tr("Add criterion"),
                                           faifo::ButtonVariant::Ghost, criteriaBlock);
    form->addCriterion->setObjectName(QStringLiteral("teamTaskFormAddCriterion"));
    form->addCriterion->setControlSize(faifo::ControlSize::Small);
    criteriaColumn->addWidget(form->addCriterion, 0, Qt::AlignLeft);
    const std::weak_ptr<Form> weak = form;
    QObject::connect(form->addCriterion, &QAbstractButton::clicked, body, [weak] {
        if (const auto alive = weak.lock()) {
            addCriterionRow(alive, {}, false);
            alive->rows.last().text->setFocus();
        }
    });
    for (const auto& value : task.value(QStringLiteral("criteria")).toArray())
        addCriterionRow(form, value.toObject().value(QStringLiteral("text")).toString(),
                        value.toObject().value(QStringLiteral("met")).toBool());
    auto* criteriaRow = new faifo::FieldRow(
        TeamTaskForms::tr("Acceptance criteria"), criteriaBlock,
        form->marks ? TeamTaskForms::tr("The reviewer checks the pull request against them. "
                                        "Tick the ones that are met.")
                    : TeamTaskForms::tr("The reviewer checks the pull request against them."),
        body);
    criteriaRow->setStacked(true);
    fields->addWidget(criteriaRow);

    QStringList waitsFor;
    for (const auto& value : task.value(QStringLiteral("depends_on")).toArray())
        waitsFor.append(value.toString());
    auto* dependencies = new QWidget(body);
    auto* dependencyLines = new QVBoxLayout(dependencies);
    dependencyLines->setContentsMargins(0, 0, 0, 0);
    dependencyLines->setSpacing(px(6));
    for (const auto& value : team.value(QStringLiteral("tasks")).toArray()) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (id.isEmpty() || id == taskId)
            continue;
        auto* box =
            new faifo::Checkbox(QStringLiteral("%1 · %2").arg(
                                    id, value.toObject().value(QStringLiteral("title")).toString()),
                                dependencies);
        box->setObjectName(QStringLiteral("teamTaskFormDependency"));
        box->setWordWrap(true);
        box->setChecked(waitsFor.contains(id));
        dependencyLines->addWidget(box);
        form->dependencies.append({id, box});
    }
    if (form->dependencies.isEmpty()) {
        auto* none = new Text(TeamTaskForms::tr("No other task yet."), dependencies);
        none->setTone(QStringLiteral("text-secondary"));
        dependencyLines->addWidget(none);
    }
    auto* dependencyRow =
        new faifo::FieldRow(TeamTaskForms::tr("Waits for"), dependencies,
                            TeamTaskForms::tr("The task starts once these are done."), body);
    dependencyRow->setStacked(true);
    fields->addWidget(dependencyRow);

    form->error = new Text({}, body);
    form->error->setObjectName(QStringLiteral("teamTaskFormError"));
    form->error->setTone(QStringLiteral("danger"));
    form->error->setVisible(false);
    fields->addWidget(form->error);
    fields->addStretch(1);
    scroll->setWidget(body);
    const QScreen* screen = QApplication::primaryScreen();
    scroll->setMinimumHeight(px(360));
    scroll->setMaximumHeight(screen ? qMax(px(360), screen->availableGeometry().height() * 3 / 5)
                                    : px(560));
    return scroll;
}

// What the form says, or why it cannot be sent.
QString check(const Form& form) {
    if (form.title->text().trimmed().isEmpty()) {
        form.title->setInvalid(true);
        return TeamTaskForms::tr("Give the task a title.");
    }
    form.title->setInvalid(false);
    for (const CriterionRow& r : form.rows)
        if (r.text && r.text->text().trimmed().isEmpty()) {
            r.text->setInvalid(true);
            return TeamTaskForms::tr("Write each criterion, or remove the empty one.");
        }
    if (form.followUp && form.followUp->isChecked()) {
        const auto value = [&form](const QString& key) {
            return form.followUpFields.value(key)->text().trimmed();
        };
        if (value("id").isEmpty() || value("reason").isEmpty() ||
            value("round").toLongLong() <= 0 || value("revision").toLongLong() <= 0)
            return TeamTaskForms::tr("Enter the source ID, reason, approved round and revision.");
        if (form.followUpKind->currentData() == "cross_repository" && value("repository").isEmpty())
            return TeamTaskForms::tr("Enter the path to the main checkout.");
    }
    return {};
}

faifo::Dialog* openForm(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                        const QString& taskId) {
    const auto team = teams->team(teamId);
    if (!team)
        return nullptr;
    const bool editing = !taskId.isEmpty();
    const QJsonObject task = editing ? taskIn(*team, taskId) : QJsonObject{};
    if (editing && task.isEmpty())
        return nullptr;
    auto* dialog = new faifo::Dialog(
        editing ? TeamTaskForms::tr("Edit %1").arg(taskId) : TeamTaskForms::tr("New task"), anchor);
    dialog->setObjectName(editing ? QStringLiteral("teamTaskEditDialog")
                                  : QStringLiteral("teamTaskCreateDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // A finished dialog only hides: it goes, and the next opening builds a new one.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->setCardWidth(640);
    auto form = std::make_shared<Form>();
    form->marks = editing;
    dialog->setBody(buildForm(form, *team, task, taskId, teams->sddFollowUpSupported()));
    auto* cancel = dialog->addButton(TeamTaskForms::tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* save =
        dialog->addButton(editing ? TeamTaskForms::tr("Save") : TeamTaskForms::tr("Create"),
                          faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamTaskFormSave"));
    const QString key = TeamCommands::key(
        teamId, editing ? QStringLiteral("task/%1/edit").arg(taskId) : QStringLiteral("task/new"));
    teams->commands()->bind(save, key);
    QStringList before;
    for (const auto& value : task.value(QStringLiteral("criteria")).toArray())
        before.append(value.toObject().value(QStringLiteral("text")).toString());
    const QPointer<faifo::Dialog> asked(dialog);
    QObject::connect(save, &QAbstractButton::clicked, dialog, [=] {
        if (const QString wrong = check(*form); !wrong.isEmpty())
            return form->fail(wrong);
        form->fail({});
        const auto done = [asked, form](const QJsonObject&, const QString& error) {
            if (!asked)
                return;
            form->fail(error);
            if (error.isEmpty())
                asked->accept();
        };
        if (!editing) {
            QJsonObject payload{
                {QStringLiteral("team_id"), teamId},
                {QStringLiteral("title"), form->title->text().trimmed()},
                {QStringLiteral("description"), form->description->text()},
                {QStringLiteral("criteria"), QJsonArray::fromStringList(form->texts())},
                {QStringLiteral("depends_on"), form->dependsOn()}};
            if (form->followUp && form->followUp->isChecked() && !teams->sddFollowUpSupported())
                return form->fail(
                    TeamTaskForms::tr("This daemon cannot save Spec Kit follow-ups."));
            form->addFollowUpPayload(payload);
            teams->commands()->send(key, {}, QStringLiteral("team.task.create"), payload, done);
            return;
        }
        QJsonArray met;
        for (int index = 0; index < form->rows.size(); ++index)
            if (form->rows.at(index).met)
                met.append(
                    QJsonObject{{QStringLiteral("index"), index},
                                {QStringLiteral("met"), form->rows.at(index).met->isChecked()}});
        const QJsonObject update{{QStringLiteral("team_id"), teamId},
                                 {QStringLiteral("task_id"), taskId},
                                 {QStringLiteral("title"), form->title->text().trimmed()},
                                 {QStringLiteral("description"), form->description->text()},
                                 {QStringLiteral("depends_on"), form->dependsOn()},
                                 {QStringLiteral("met"), met}};
        const auto sendUpdate = [teams, key, update, done] {
            teams->commands()->send(key, {}, QStringLiteral("team.task.update"), update, done);
        };
        // The criteria first: the marks name them by their place in the new list.
        if (form->texts() == before)
            return sendUpdate();
        teams->commands()->send(
            key, {}, QStringLiteral("team.task.criteria.set"),
            {{QStringLiteral("team_id"), teamId},
             {QStringLiteral("task_id"), taskId},
             {QStringLiteral("criteria"), QJsonArray::fromStringList(form->texts())}},
            [asked, form, sendUpdate](const QJsonObject&, const QString& error) {
                if (!asked)
                    return;
                form->fail(error);
                if (error.isEmpty())
                    sendUpdate();
            });
    });
    dialog->open();
    form->title->setFocus();
    return dialog;
}

} // namespace

faifo::Dialog* TeamTaskForms::openEdit(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                       const QString& taskId) {
    return openForm(anchor, teams, teamId, taskId);
}

faifo::Dialog* TeamTaskForms::openCreate(QWidget* anchor, TeamDirectory* teams,
                                         const QString& teamId) {
    return openForm(anchor, teams, teamId, {});
}

} // namespace faifocode
