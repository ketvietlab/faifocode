#include "app/WorktreeSetupDialog.h"

#include "app/WorktreeSetupForm.h"
#include "app/WorktreeSetupHeld.h"
#include "app/WorktreeSetupText.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTokens.h"
#include "runners/RunnerDialogText.h"
#include "runners/RunnerListModel.h"

#include <QButtonGroup>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextEdit>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {
namespace text = runners::dialog_text;
constexpr int jobPollMs = 1500;

QString tr(const char* source) {
    return QCoreApplication::translate("WorktreeSetupDialog", source);
}

class SetupDialog final : public QObject {
  public:
    SetupDialog(faifo::Dialog* dialog, ExecutionWorktreeRequest request,
                runners::Requester runnerRequest, const QString& taskId,
                std::function<void()> started)
        : QObject(dialog), dialog_(dialog), request_(std::move(request)), taskId_(taskId),
          runnerRequest_(std::move(runnerRequest)), started_(std::move(started)) {
        build();
        poll_.setInterval(jobPollMs);
        poll_.setSingleShot(true);
        connect(&poll_, &QTimer::timeout, this, [this] { readJob(); });
        load();
        readRunners();
    }

  private:
    enum class Place { None, Here, Runner };

    void build() {
        auto* form = new WorktreeSetupForm;
        auto* layout = new QVBoxLayout(form);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);

        intro_ = text::make(tr("Reading this worktree’s setup…"), text::Role::Help, form);
        intro_->setObjectName("worktreeSetupIntro");
        layout->addWidget(intro_);
        notice_ = new faifo::Banner(faifo::BannerTone::Info, {}, {}, form);
        notice_->setObjectName("worktreeSetupNotice");
        noticeAction_ = notice_->setAction(tr("Try again"));
        noticeAction_->setObjectName("worktreeSetupReload");
        connect(noticeAction_, &QAbstractButton::clicked, this, [this] { load(); });
        layout->addWidget(notice_);

        choices_ = new QWidget(form);
        auto* choices = new QVBoxLayout(choices_);
        choices->setContentsMargins(0, 0, 0, 0);
        choices->setSpacing(8);
        here_ = new faifo::Choice(
            tr("On this machine"),
            tr("Set up this folder for tools that need it. One setup at a time runs here."),
            faifo::ToggleKind::Radio, choices_);
        here_->setObjectName("worktreeSetupHere");
        runner_ = new faifo::Choice(
            tr("On a Runner"),
            tr("Set up, build and test a snapshot there. This folder stays as it is."),
            faifo::ToggleKind::Radio, choices_);
        runner_->setObjectName("worktreeSetupRunner");
        auto* places = new QButtonGroup(this);
        for (auto* place : {here_, runner_}) {
            place->setCheckable(true);
            places->addButton(place);
            choices->addWidget(place);
            // Nothing is chosen for the person: one place never stands in for the other.
            connect(place, &QAbstractButton::clicked, this, [this] { load(); });
        }
        label_ = new faifo::Select(choices_);
        label_->setObjectName("worktreeSetupLabel");
        label_->setAccessibleName(tr("Runner label"));
        connect(label_, &QComboBox::activated, this, [this] { load(); });
        labelRow_ = new faifo::FieldRow(tr("Runner label"), label_, {}, choices_);
        choices->addWidget(labelRow_);
        build_ =
            new faifo::Choice(tr("Build after setup"), {}, faifo::ToggleKind::Checkbox, choices_);
        build_->setObjectName("worktreeSetupBuild");
        test_ =
            new faifo::Choice(tr("Test after setup"), {}, faifo::ToggleKind::Checkbox, choices_);
        test_->setObjectName("worktreeSetupTest");
        fresh_ = new faifo::Choice(tr("Run every setup step again"), {},
                                   faifo::ToggleKind::Checkbox, choices_);
        fresh_->setObjectName("worktreeSetupFresh");
        for (auto* option : {build_, test_, fresh_}) {
            option->setCheckable(true);
            choices->addWidget(option);
        }
        connect(build_, &QAbstractButton::clicked, this, [this] { load(); });
        connect(test_, &QAbstractButton::clicked, this, [this] { load(); });
        layout->addWidget(choices_);

        base_ = new faifo::Select(form);
        base_->setObjectName("worktreeSetupBase");
        base_->setAccessibleName(tr("Branch the configuration is read from"));
        connect(base_, &QComboBox::activated, this, [this] { load(); });
        baseRow_ = new faifo::FieldRow(tr("Commands from"), base_, {}, form);
        layout->addWidget(baseRow_);

        approval_ = new QWidget(form);
        auto* approval = new QVBoxLayout(approval_);
        approval->setContentsMargins(0, 0, 0, 0);
        approval->setSpacing(8);
        source_ = text::make({}, text::Role::Help, approval_);
        source_->setObjectName("worktreeSetupSource");
        approval->addWidget(source_);
        commands_ = new faifo::TextArea(approval_);
        commands_->setObjectName("worktreeSetupCommands");
        commands_->setMinimumLines(3);
        commands_->setMaximumLines(12);
        commands_->editor()->setReadOnly(true);
        commands_->editor()->setAccessibleName(tr("Commands that will run"));
        commands_->editor()->setLineWrapMode(QTextEdit::WidgetWidth);
        approval->addWidget(commands_);
        files_ = text::make({}, text::Role::Help, approval_);
        files_->setObjectName("worktreeSetupFiles");
        approval->addWidget(files_);
        state_ = new faifo::Banner(faifo::BannerTone::Warning, {}, {}, approval_);
        state_->setObjectName("worktreeSetupApproval");
        withdraw_ = state_->setAction(tr("Withdraw approval"));
        withdraw_->setObjectName("worktreeSetupWithdraw");
        connect(withdraw_, &QAbstractButton::clicked, this,
                [this] { withdraw(wanted().value("runs_on")); });
        approval->addWidget(state_);
        read_ = new faifo::Choice(tr("I read these commands and approve them for this repository"),
                                  {}, faifo::ToggleKind::Checkbox, approval_);
        read_->setObjectName("worktreeSetupRead");
        read_->setCheckable(true);
        connect(read_, &QAbstractButton::toggled, this, [this](const bool read) {
            readDigest_ = read ? preview_.value("digest").toString() : QString();
            refreshButtons();
        });
        approval->addWidget(read_);
        layout->addWidget(approval_);
        held_ = new WorktreeSetupHeld([this](const QJsonValue& place) { withdraw(place); }, form);
        layout->addWidget(held_);
        layout->addStretch(1);

        dialog_->setBody(new WorktreeSetupScroll(form));
        text::follow(form);
        stop_ = dialog_->addButton(tr("Stop setup"), faifo::ButtonVariant::GhostDanger);
        stop_->setObjectName("worktreeSetupStop");
        connect(stop_, &QAbstractButton::clicked, this, [this] { stopJob(); });
        cancel_ = dialog_->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
        cancel_->setObjectName("worktreeSetupCancel");
        connect(cancel_, &QAbstractButton::clicked, dialog_, &faifo::Dialog::reject);
        start_ = dialog_->addButton(tr("Set up"), faifo::ButtonVariant::Primary);
        start_->setObjectName("worktreeSetupStart");
        connect(start_, &QAbstractButton::clicked, this, [this] { start(); });
        show();
    }

    [[nodiscard]] Place place() const {
        return here_->isChecked()     ? Place::Here
               : runner_->isChecked() ? Place::Runner
                                      : Place::None;
    }

    [[nodiscard]] QJsonObject wanted() const {
        QJsonObject payload{{"build", build_->isChecked()}, {"test", test_->isChecked()}};
        if (base_->currentIndex() >= 0)
            payload.insert("base_ref", base_->currentData().toString());
        if (place() == Place::Runner)
            payload.insert("runs_on", QJsonArray{label_->currentData().toString()});
        return payload;
    }

    void send(const QString& type, QJsonObject payload,
              std::function<void(const QJsonObject&, const QString&)> done) {
        if (!taskId_.isEmpty())
            payload.insert("setup_task_id", taskId_);
        request_(type, payload, std::move(done));
    }

    void load() {
        const int serial = ++serial_;
        loading_ = true;
        refreshButtons();
        const QPointer<SetupDialog> guard(this);
        send("session.setup.preview", wanted(),
             [guard, serial](const QJsonObject& reply, const QString& error) {
                 if (!guard || guard->serial_ != serial)
                     return;
                 guard->loading_ = false;
                 guard->failed_ = {};
                 if (!error.isEmpty() || !reply.value("ok").toBool()) {
                     guard->preview_ = {};
                     guard->failed_ = !error.isEmpty() ? error
                                      : !reply.value("error_message").toString().isEmpty()
                                          ? reply.value("error_message").toString()
                                          : tr("The setup could not be read.");
                 } else {
                     guard->preview_ = reply;
                     // Another branch may have no build or test to go on with.
                     if (guard->dropMissing()) {
                         guard->load();
                         return;
                     }
                 }
                 guard->show();
             });
    }

    // Whether a chosen build or test is not in the configuration that was read.
    bool dropMissing() {
        if (!configured())
            return false;
        bool dropped = false;
        for (const auto& [option, key] : {std::pair{build_, "has_build"}, {test_, "has_test"}}) {
            if (option->isChecked() && !preview_.value(key).toBool()) {
                option->setChecked(false);
                dropped = true;
            }
        }
        return dropped;
    }

    void readRunners() {
        if (!runnerRequest_) {
            runnersRead_ = true;
            show();
            return;
        }
        const QPointer<SetupDialog> guard(this);
        runnerRequest_("runner.list", {}, [guard](const QJsonObject& reply, const QString& error) {
            if (!guard)
                return;
            guard->runners_ = runners::parseRunnerList(reply, error);
            guard->runnersRead_ = true;
            QStringList labels;
            for (const auto& row : std::as_const(guard->runners_.rows))
                if (row.trusted() && !row.removed())
                    labels += row.labels;
            labels.removeDuplicates();
            labels.sort();
            const QSignalBlocker quiet(guard->label_);
            for (const auto& label : std::as_const(labels))
                guard->label_->addItem(label, label);
            guard->show();
        });
    }

    // What a chosen label can expect now; a job waits when no Runner is free.
    [[nodiscard]] QString availability() const {
        QStringList idle;
        int busy = 0;
        int offline = 0;
        for (const auto& row : runners_.rows) {
            if (!row.trusted() || !row.labels.contains(label_->currentData().toString()))
                continue;
            if (row.state == u"idle")
                idle.append(row.name);
            else if (row.state == u"busy")
                ++busy;
            else
                ++offline;
        }
        if (!idle.isEmpty())
            return tr("%1 is free now.").arg(idle.join(QStringLiteral(", ")));
        if (busy > 0)
            return tr("Every Runner with this label is busy. The setup waits for one; it does not "
                      "run on this machine instead.");
        return tr("No Runner with this label is online. The setup waits for one; it does not run "
                  "on this machine instead.");
    }

    // The configuration was read, whatever can be run of it with what is chosen now.
    [[nodiscard]] bool configured() const {
        return preview_.value("config").toObject().value("state") == "ready";
    }
    [[nodiscard]] QJsonObject job() const { return preview_.value("job").toObject(); }
    [[nodiscard]] bool approved() const { return preview_.value("approved").toBool(); }

    void show() {
        const auto problem = preview_.value("problem").toObject();
        const auto code = problem.value("code").toString();
        const auto current = job();
        const bool live = current.value("live").toBool();
        const bool readable = !preview_.isEmpty();

        if (readable) {
            const auto branch = preview_.value("branch").toString();
            dialog_->setTitle(
                tr("Set up or test %1")
                    .arg(branch.isEmpty()
                             ? QFileInfo(preview_.value("worktree_path").toString()).fileName()
                             : branch));
            const auto machine = preview_.value("machine").toString();
            if (!machine.isEmpty())
                here_->setText(tr("On %1").arg(machine));
        }
        intro_->setVisible(!readable && failed_.isEmpty());
        choices_->setVisible(configured() && !live);
        approval_->setVisible(configured() && !live && place() != Place::None && code.isEmpty());
        // Without usable commands, another branch may still have them.
        baseRow_->setVisible(approval_->isVisibleTo(dialog_) ||
                             (readable && !live && !configured() &&
                              preview_.value("base_candidates").toArray().size() > 1));

        showNotice(problem, current);
        const bool canRun = runnersRead_ && label_->count() > 0;
        runner_->setEnabled(canRun);
        if (runnersRead_ && !canRun)
            runner_->setDescription(runners_.ok()
                                        ? tr("No paired Runner. Pair one in Settings → Runners.")
                                        : tr("Runners are unavailable right now."));
        labelRow_->setVisible(place() == Place::Runner);
        if (place() == Place::Runner)
            labelRow_->setHelp(availability());
        const bool setup = preview_.value("has_setup").toBool();
        build_->setText(setup ? tr("Build after setup") : tr("Build"));
        test_->setText(setup ? tr("Test after setup") : tr("Test"));
        build_->setVisible(preview_.value("has_build").toBool());
        test_->setVisible(preview_.value("has_test").toBool());
        const auto finished = preview_.value("finished").toObject();
        const int completed = finished.value("completed").toInt();
        const int total = finished.value("total").toInt();
        fresh_->setVisible(setup && (place() == Place::Runner || completed > 0));
        fresh_->setDescription(
            place() == Place::Runner
                ? tr("Otherwise steps this Runner already finished for the same "
                     "inputs are kept.")
            : completed == total
                ? tr("This folder is already set up for these inputs.")
                : tr("Otherwise it goes on after step %1 of %2.").arg(completed).arg(total));
        showApproval();
        showHeld();
        text::follow(dialog_->body());
        refreshButtons();
        if (live)
            poll_.start();
    }

    void showNotice(const QJsonObject& problem, const QJsonObject& current) {
        using Tone = faifo::BannerTone;
        const auto say = [this](Tone tone, const QString& title, const QString& message,
                                bool retry) {
            notice_->setTone(tone);
            notice_->setTitle(title);
            notice_->setMessage(message);
            noticeAction_->setVisible(retry);
            notice_->show();
        };
        if (!failed_.isEmpty()) {
            say(Tone::Danger, tr("The setup could not be read"), failed_, true);
        } else if (current.value("live").toBool()) {
            say(Tone::Info, setupLiveTitle(current),
                tr("You can keep reading, editing and reviewing. Its output is in the background "
                   "tasks of the conversation that started it."),
                false);
        } else if (problem.value("code") == "config_missing") {
            say(Tone::Info, tr("This repository has no setup commands"),
                tr("Add %1 to %2 to set worktrees up, build and test them on request. This "
                   "worktree works without it.")
                    .arg(preview_.value("config").toObject().value("path").toString(),
                         preview_.value("config")
                             .toObject()
                             .value("base")
                             .toObject()
                             .value("label")
                             .toString()),
                true);
        } else if (problem.value("code") == "no_setup") {
            say(Tone::Info, tr("There is nothing to set up"),
                tr("This repository only has commands to build or test. Choose what to run."),
                false);
        } else if (problem.value("code") == "unsupported_platform") {
            say(Tone::Warning, tr("Commands cannot run here"), problem.value("message").toString(),
                false);
        } else if (!problem.isEmpty()) {
            const int line = problem.value("line").toInt();
            say(Tone::Warning, tr("The setup cannot run as it is"),
                line > 0 ? tr("%1 (%2, line %3)")
                               .arg(problem.value("message").toString(),
                                    preview_.value("config").toObject().value("path").toString())
                               .arg(line)
                         : problem.value("message").toString(),
                true);
        } else if (!preview_.value("refusal").toString().isEmpty()) {
            say(Tone::Warning, tr("Commands cannot run here"), preview_.value("refusal").toString(),
                false);
        } else if (current.value("state") == "failed" || current.value("state") == "timed_out" ||
                   current.value("state") == "interrupted") {
            say(Tone::Danger, tr("The last run failed"), setupFailure(current), false);
        } else {
            notice_->hide();
        }
    }

    void showApproval() {
        const auto config = preview_.value("config").toObject();
        const auto base = config.value("base").toObject();
        {
            const QSignalBlocker quiet(base_);
            base_->clear();
            for (const auto value : preview_.value("base_candidates").toArray()) {
                const auto candidate = value.toObject();
                base_->addItem(candidate.value("label").toString(),
                               candidate.value("ref").toString());
            }
            const int index = base_->findData(base.value("ref").toString());
            if (index < 0 && !base.isEmpty())
                base_->addItem(base.value("label").toString(), base.value("ref").toString());
            base_->setCurrentIndex(index < 0 ? base_->count() - 1 : index);
        }
        const auto folder = QDir::toNativeSeparators(preview_.value("worktree_path").toString());
        const auto commit = base.value("commit").toString().left(9);
        source_->setText(
            place() == Place::Runner
                ? tr("%1 from %2 at %3 · runs on a Runner with %4, in a snapshot of %5")
                      .arg(config.value("path").toString(), base.value("label").toString(), commit,
                           label_->currentText(), folder)
                : tr("%1 from %2 at %3 · runs on %4, in %5")
                      .arg(config.value("path").toString(), base.value("label").toString(), commit,
                           preview_.value("machine").toString(), folder));
        QStringList lines;
        for (const auto value : preview_.value("steps").toArray()) {
            const auto step = value.toObject();
            const auto directory = step.value("directory").toString();
            // The approval is for the whole file, so what does not run this time is shown too.
            lines.append(
                QStringLiteral("# %1: %2%3%4")
                    .arg(step.value("section").toString(), step.value("name").toString(),
                         directory == u"." ? QString() : tr(" · in %1").arg(directory),
                         step.value("runs").toBool() ? QString() : tr(" · not this time")));
            lines.append(step.value("command").toString().trimmed());
        }
        if (const auto shown = lines.join(u'\n'); commands_->text() != shown)
            commands_->setText(shown);
        QStringList inputs;
        for (const auto value : preview_.value("files").toArray())
            inputs.append(value.toString());
        files_->setText(tr("Setup is reused until the commands or these files change: %1.")
                            .arg(inputs.join(QStringLiteral(", "))));
        files_->setVisible(!inputs.isEmpty());

        if (preview_.value("digest").toString() != readDigest_)
            read_->setChecked(false);
        const bool before = approved();
        const bool other = preview_.value("approved_other").toBool();
        const bool remote = place() == Place::Runner;
        read_->setVisible(!before);
        // An earlier version stays approved until it is withdrawn, also once another is shown.
        withdraw_->setVisible(before || other);
        state_->setTone(before ? faifo::BannerTone::Info : faifo::BannerTone::Warning);
        state_->setTitle(before  ? tr("You approved these commands")
                         : other ? tr("The commands changed since you approved them")
                                 : tr("You have not approved these commands yet"));
        const QString scope =
            remote ? tr("One approval covers every worktree of this repository on Runners with %1, "
                        "until the file changes.")
                         .arg(label_->currentText())
                   : tr("One approval covers every worktree of this repository on this machine, "
                        "a team’s new tasks included, until the file changes.");
        const QString access =
            remote ? tr("The commands have the access of the Runner’s user.")
                   : tr("There is no sandbox: the commands run with your account’s full access.");
        QStringList said{scope, access};
        if (other && !before)
            said.append(tr("The version you approved before can still run if the branch goes back "
                           "to it, until you withdraw it."));
        state_->setMessage(said.join(QLatin1Char(' ')));
    }

    // What is approved for this repository, by place, where the approval above does not show it:
    // the file is gone or cannot be used, a setup is at work, or the place cannot be chosen now.
    void showHeld() {
        const bool choosing = configured() && !job().value("live").toBool() &&
                              preview_.value("problem").toObject().isEmpty();
        QJsonArray places;
        for (const auto place : preview_.value("approved_places").toArray()) {
            const auto labels = place.toArray();
            const bool offered =
                !runnersRead_ || labels.isEmpty() ||
                (labels.size() == 1 && label_->findData(labels.first().toString()) >= 0);
            if (!choosing || !offered)
                places.append(place);
        }
        held_->showPlaces(places, preview_.value("machine").toString());
    }

    void refreshButtons() {
        const bool live = job().value("live").toBool();
        const bool remote = place() == Place::Runner;
        const bool before = approved();
        const bool ready = !loading_ && !starting_ && !live && failed_.isEmpty() &&
                           place() != Place::None &&
                           !preview_.value("digest").toString().isEmpty() &&
                           preview_.value("problem").toObject().isEmpty() &&
                           preview_.value("refusal").toString().isEmpty();
        start_->setEnabled(ready && (before || read_->isChecked()) &&
                           (!remote || label_->currentIndex() >= 0));
        start_->setVisible(!live);
        const bool runs = configured() && !preview_.value("has_setup").toBool();
        start_->setText(starting_ ? tr("Starting…")
                        : remote  ? (before ? tr("Send to Runner") : tr("Approve and send"))
                        : runs
                            ? (before || place() == Place::None ? tr("Run") : tr("Approve and run"))
                        : before || place() == Place::None ? tr("Set up")
                                                           : tr("Approve and set up"));
        stop_->setVisible(live);
        stop_->setEnabled(live && job().value("state") != "stopping");
        withdraw_->setEnabled(!loading_ && !starting_);
        held_->setEnabled(!loading_ && !starting_);
        cancel_->setText(live ? tr("Close") : tr("Cancel"));
    }

    void start() {
        auto payload = wanted();
        payload.insert("digest", preview_.value("digest"));
        payload.insert("approve", read_->isVisibleTo(dialog_) && read_->isChecked());
        payload.insert("fresh", fresh_->isVisibleTo(dialog_) && fresh_->isChecked());
        payload.insert("expected_context_revision", preview_.value("context_revision"));
        payload.insert("client_request_id", QUuid::createUuid().toString(QUuid::WithoutBraces));
        starting_ = true;
        refreshButtons();
        const QPointer<SetupDialog> guard(this);
        send("session.setup.start", payload,
             [guard](const QJsonObject& reply, const QString& error) {
                 if (!guard)
                     return;
                 guard->starting_ = false;
                 if (error.isEmpty() && reply.value("ok").toBool()) {
                     if (guard->started_)
                         guard->started_();
                     guard->dialog_->accept();
                     return;
                 }
                 guard->read_->setChecked(false);
                 const auto code = reply.value("error_code").toString();
                 if (reply.value("preview").isObject()) {
                     guard->preview_ = reply.value("preview").toObject();
                     guard->show();
                     return;
                 }
                 if (code == u"setup_running") {
                     guard->load();
                     return;
                 }
                 guard->failed_ = !error.isEmpty() ? error
                                  : !reply.value("error_message").toString().isEmpty()
                                      ? reply.value("error_message").toString()
                                      : tr("The setup could not start.");
                 guard->show();
             });
    }

    // Takes back what is approved for one place: `runsOn` as a request has it, null for this
    // computer. Every version is withdrawn, whichever one is shown.
    void withdraw(const QJsonValue& runsOn) {
        loading_ = true;
        const int serial = ++serial_;
        refreshButtons();
        auto payload = wanted();
        payload.remove("runs_on");
        if (runsOn.isArray())
            payload.insert("runs_on", runsOn);
        const QPointer<SetupDialog> guard(this);
        send("session.setup.revoke", payload,
             [guard, serial](const QJsonObject& reply, const QString& error) {
                 if (!guard || guard->serial_ != serial)
                     return;
                 if (error.isEmpty() && reply.value("ok").toBool()) {
                     guard->load(); // the place shown may be another one
                     return;
                 }
                 guard->loading_ = false;
                 guard->failed_ =
                     !error.isEmpty() ? error : reply.value("error_message").toString();
                 guard->show();
             });
    }

    void stopJob() {
        stop_->setEnabled(false);
        const QPointer<SetupDialog> guard(this);
        // Stopped as its own conversation's job, whichever conversation opened this.
        send("session.setup.stop", {{"task_id", job().value("task_id")}},
             [guard](const QJsonObject& reply, const QString& error) {
                 if (!guard)
                     return;
                 if (!error.isEmpty() || !reply.value("ok").toBool())
                     guard->failed_ =
                         !error.isEmpty() ? error : reply.value("error_message").toString();
                 guard->readJob();
             });
    }

    void readJob() {
        const QPointer<SetupDialog> guard(this);
        send("session.setup.status", {}, [guard](const QJsonObject& reply, const QString& error) {
            if (!guard)
                return;
            const auto job = reply.value("job").toObject();
            if (error.isEmpty() && reply.value("ok").toBool() && job.value("live").toBool()) {
                guard->preview_.insert("job", job);
                guard->show();
                return;
            }
            guard->load(); // it ended: read what counts now
        });
    }

    faifo::Dialog* dialog_;
    ExecutionWorktreeRequest request_;
    QString taskId_;
    runners::Requester runnerRequest_;
    std::function<void()> started_;
    QJsonObject preview_;
    QString failed_;
    QString readDigest_; // what the person ticked as read
    runners::RunnerList runners_;
    bool runnersRead_{false};
    bool loading_{false};
    bool starting_{false};
    int serial_{0};
    QTimer poll_;

    QLabel* intro_{};
    faifo::Banner* notice_{};
    faifo::Button* noticeAction_{};
    QWidget* choices_{};
    faifo::Choice* here_{};
    faifo::Choice* runner_{};
    faifo::Select* label_{};
    faifo::FieldRow* labelRow_{};
    faifo::Choice* build_{};
    faifo::Choice* test_{};
    faifo::Choice* fresh_{};
    QWidget* approval_{};
    faifo::Select* base_{};
    faifo::FieldRow* baseRow_{};
    QLabel* source_{};
    faifo::TextArea* commands_{};
    QLabel* files_{};
    faifo::Banner* state_{};
    faifo::Button* withdraw_{};
    faifo::Choice* read_{};
    WorktreeSetupHeld* held_{};
    faifo::Button* stop_{};
    faifo::Button* cancel_{};
    faifo::Button* start_{};
};
} // namespace

void showWorktreeSetupDialog(QWidget* parent, ExecutionWorktreeRequest request,
                             runners::Requester runners, const QString& taskId,
                             std::function<void()> started) {
    auto* dialog = new faifo::Dialog(tr("Set up or test this worktree"), parent);
    dialog->setObjectName("worktreeSetupDialog");
    dialog->setCardWidth(600);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    new SetupDialog(dialog, std::move(request), std::move(runners), taskId, std::move(started));
    dialog->open();
}

} // namespace faifocode
