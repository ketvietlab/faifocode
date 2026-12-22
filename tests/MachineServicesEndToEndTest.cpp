// SPDX-License-Identifier: MPL-2.0
#include "DaemonClient.h"
#include "FaifoSidebarTree.h"
#include "FakeSshLink.h"
#include "LoopbackDaemon.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "app/PullRequestsPane.h"
#include "app/WorkspacePullRequestFeed.h"
#include "remote/LinuxMachineModel.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxSshMachines.h"
#include "schedules/ComposerSchedule.h"
#include "schedules/ScheduleClient.h"
#include "schedules/ScheduleWindow.h"
#include "schedules/ScheduleWindows.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "ui/Theme.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QAction>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

#include <memory>
#include <optional>

// ADR 0144: Schedules and Pull requests of a Linux machine's window read that machine's daemon.
// The daemon is a real faifoengine behind a loopback sshd, in another time zone, with FakeCodex as
// its provider and a scripted `gh`: no provider quota, GitHub account or real host is used.
using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;

namespace {

void screenshot(QWidget* widget, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty() || widget == nullptr)
        return;
    // A toast names this run's temporary folder; it is not part of the flow.
    for (auto* child : widget->findChildren<QWidget*>())
        if (QByteArray(child->metaObject()->className()).contains("Toast"))
            child->hide();
    QTest::qWait(200);
    widget->grab().save(QDir(folder).filePath(name + ".png"));
}

void write(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
}

// The machine's own gh, signed out until `signed-in` exists. It answers from view.json and
// list.json.
void writeGh(const SshFixture& fixture) {
    write(fixture.path("bin/gh"), R"sh(#!/bin/sh
dir="$(dirname "$0")"
echo "$1 $2" >> "$dir/calls"
if [ ! -f "$dir/signed-in" ]; then
  echo 'To get started with GitHub CLI, please run:  gh auth login' >&2
  exit 4
fi
case "$1 $2" in
  'pr list') cat "$dir/list.json" ;;
  'pr view') cat "$dir/view.json" ;;
  'api graphql') exit 1 ;;
  *) echo '{"workflow_runs":[]}' ;;
esac
)sh");
    QVERIFY(QFile::setPermissions(fixture.path("bin/gh"), QFileDevice::ReadOwner |
                                                              QFileDevice::WriteOwner |
                                                              QFileDevice::ExeOwner));
}

QByteArray git(const QString& worktree, const QStringList& arguments) {
    QProcess process;
    process.start("git", QStringList{"-C", worktree, "-c", "user.name=Machine Test", "-c",
                                     "user.email=test@example.invalid"} +
                             arguments);
    process.waitForFinished();
    return process.readAllStandardOutput().trimmed();
}

// The labels a window shows, joined, for a check of what the user reads.
QString words(const QWidget* window) {
    QStringList all;
    for (const auto* label : window->findChildren<QLabel*>())
        if (label->isVisibleTo(window))
            all.append(label->text());
    return all.join(u'\n');
}

QString pullRequestsNotice(const QWidget& window) {
    const auto* notice = window.findChild<QLabel*>("pullRequestsNotice");
    return notice != nullptr ? notice->text() : QString{};
}

// A machine in the app's one set, connected over the fixture's sshd, with a This Mac window and
// the machine's own window.
struct OpenedMachine {
    OpenedMachine(const QString& store, LinuxSshMachines::LinkFactory link,
                  const QString& workspace) {
        QObject::connect(&machines, &LinuxMachines::machinesChanged, &windows,
                         [this](const QStringList& ids, const QStringList&) { listed = ids; });
        machines.attachSshBackend(store, std::move(link));
        mac = windows.showThisMac();
        mac->openFolder(workspace);
    }
    ~OpenedMachine() {
        delete remote.data();
        delete mac.data();
    }
    bool open() {
        if (listed.isEmpty() || !windows.openMachine(listed.first()))
            return false;
        remote = windows.machineWindow(listed.first());
        return remote != nullptr && remote->windowMachine().daemon != nullptr &&
               remote->windowMachine().daemon->isReady();
    }

    ThemeManager theme{*qApp};
    LinuxMachines machines;
    MachineWindows windows{machines, [this](const WindowMachine& machine) {
                               auto* window = new MainWindow(theme, machine);
                               window->setAttribute(Qt::WA_DeleteOnClose);
                               window->useLinuxMachines(&machines);
                               window->resize(1100, 760);
                               return window;
                           }};
    QStringList listed;
    QPointer<MainWindow> mac;
    QPointer<MainWindow> remote;
};

} // namespace

class MachineServicesEndToEndTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir settings_;
    QTemporaryDir workspace_;

    // One conversation of the machine, as the user opens it from the sidebar.
    static void openConversation(MainWindow& window, const QString& worktree) {
        bool done = false;
        QString failure;
        window.windowMachine().daemon->call("session.start_turn",
                                            {{"worktree_path", worktree}, {"prompt", "continue"}},
                                            {}, -1, [&](const QJsonObject&, const QString& error) {
                                                done = true;
                                                failure = error;
                                            });
        QTRY_VERIFY_WITH_TIMEOUT(done, patience);
        QVERIFY2(failure.isEmpty(), qPrintable(failure));
        const auto row = [&window]() -> faifo::SidebarRow* {
            for (auto* candidate : window.findChildren<faifo::SidebarRow*>())
                if (candidate->isVisibleTo(&window) &&
                    candidate->text() == QStringLiteral("continue"))
                    return candidate;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(row() != nullptr, patience);
        QTest::mouseClick(row(), Qt::LeftButton);
        auto* agent = window.findChild<AgentWorkspaceView*>("agentWorkspaceView");
        QTRY_VERIFY_WITH_TIMEOUT(!agent->activePath().isEmpty(), patience);
    }

    static LinuxSshMachines::LinkFactory over(const SshFixture& fixture) {
        return [&fixture](const SshTarget& target) {
            return std::make_unique<SshTunnelLink>(target, fixture.options());
        };
    }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && workspace_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        // This Mac's daemon is never this user's running one.
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", QDir(settings_.path()).filePath("daemon").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", QDir(settings_.path()).filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                QDir(settings_.path()).filePath("conversation-worktrees.sqlite").toUtf8());
    }

    void schedulesAreTheMachinesInItsTimeZone() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("worktree")));
        const QString worktree = QFileInfo(fixture.path("worktree")).canonicalFilePath();
        git(worktree, {"init", "-q", "-b", "work"});
        git(worktree, {"commit", "-q", "--allow-empty", "-m", "Work"});

        // The machine is never in this computer's zone, and neither zone has summer time.
        const bool tokyo = QTimeZone::systemTimeZoneId() == "Asia/Tokyo";
        const QString zone = tokyo ? "Asia/Dubai" : "Asia/Tokyo";
        const QString offset = tokyo ? "GMT+4" : "GMT+9";
        LoopbackDaemon daemon(fixture);
        daemon.variables.insert("TZ", zone);
        QVERIFY(daemon.start());
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add({"fixture", {}, 0}));
        }
        OpenedMachine opened(fixture.path("machines.json"), over(fixture), workspace_.path());
        opened.machines.model()->requestConnect(opened.machines.model()->machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(opened.open(), patience);
        MainWindow& remote = *opened.remote;
        const QString name = remote.windowMachine().name;
        QCOMPARE(remote.windowMachine().daemon->hostTimeZone(), zone);
        openConversation(remote, worktree);
        if (QTest::currentTestFailed())
            return;

        auto* windows = remote.findChild<ScheduleWindows*>();
        QVERIFY(windows != nullptr);
        auto* client = windows->client();
        QTRY_VERIFY_WITH_TIMEOUT(client->isAvailable(), patience);
        QVERIFY(client->schedules().isEmpty());

        // Scheduling a send from the composer: 08:00 where the machine is.
        auto* composer = remote.findChild<ComposerSchedule*>();
        QVERIFY(composer != nullptr);
        QVERIFY(composer->zones().contains(zone));
        composer->setContext(true, {}, worktree, "codex", "fixture-model", "medium");
        composer->setMode(2);
        composer->setRepeatKind("daily");
        composer->setTime("08:00");
        composer->setZone(zone);
        QVERIFY(composer->apply());
        QCOMPARE(composer->summary(), QStringLiteral("Daily 08:00 (%1)").arg(offset));
        composer->setDraftPrompt("Check the build");
        QSignalSpy created(composer, &ComposerSchedule::created);
        QSignalSpy failed(composer, &ComposerSchedule::sendFailed);
        QVERIFY(composer->send());
        QTRY_VERIFY_WITH_TIMEOUT(!created.isEmpty() || !failed.isEmpty(), patience);
        QVERIFY2(failed.isEmpty(), qPrintable(composer->lastError()));
        QTRY_COMPARE_WITH_TIMEOUT(client->schedules().size(), 1, patience);
        const QString id = client->schedules().first().id;

        // The window names the machine, both zones and the zone of each time.
        auto* action = remote.findChild<QAction*>("schedulesMenuAction");
        QVERIFY(action != nullptr && action->isEnabled());
        action->trigger();
        ScheduleWindow* window = windows->window();
        QVERIFY(window != nullptr);
        QVERIFY(window->windowTitle().contains(name));
        const QString machine = window->findChild<QLabel*>("schedulesMachine")->text();
        QVERIFY2(machine.contains(name) && machine.contains(zone) &&
                     machine.contains(QString::fromUtf8(QTimeZone::systemTimeZoneId())),
                 qPrintable(machine));
        const auto times = [window] {
            const auto* label = window->findChild<QLabel*>("scheduleRowTimes");
            return label != nullptr ? label->text() : QString{};
        };
        QTRY_VERIFY2(times().contains(QStringLiteral("08:00 (%1)").arg(offset)),
                     qPrintable(times()));
        screenshot(window, "machine-schedules");

        // This Mac's window has none of it.
        auto* local = opened.mac->findChild<ScheduleWindows*>();
        QVERIFY(local != nullptr);
        QVERIFY(local->client()->schedules().isEmpty());
        QVERIFY(local->client()->machineName().isEmpty());

        // Edit, disable.
        window->findChild<QAbstractButton*>("scheduleEdit")->click();
        auto* nameEdit = window->findChild<QLineEdit*>("scheduleNameEdit");
        QVERIFY(nameEdit != nullptr);
        nameEdit->setText("Morning build");
        window->findChild<QAbstractButton*>("scheduleSave")->click();
        QTRY_COMPARE_WITH_TIMEOUT(client->schedule(id)->name, QStringLiteral("Morning build"),
                                  patience);
        // The zone survives the editor.
        QVERIFY(client->schedule(id)->rule.contains(zone));
        window->findChild<QAbstractButton*>("schedulePause")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!client->schedule(id)->enabled, patience);

        // The connection drops: the list stays, read-only, with the reason.
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(!client->isAvailable(), patience);
        QCOMPARE(client->schedules().size(), 1);
        const auto* banner = window->findChild<QLabel*>("schedulesBanner");
        QVERIFY(banner->isVisibleTo(window));
        QCOMPARE(banner->text(), QStringLiteral("%1 is not connected.").arg(name));
        for (const char* button : {"scheduleEdit", "schedulePause", "scheduleDelete"})
            QVERIFY(!window->findChild<QAbstractButton*>(button)->isEnabled());
        screenshot(window, "machine-schedules-disconnected");

        // Back again: what the machine kept, and delete.
        QVERIFY(daemon.start());
        const auto reconnected = [&] {
            for (const auto& row : opened.machines.model()->machines())
                if (row.state == LinuxMachine::State::Offline)
                    opened.machines.model()->requestConnect(row.id);
            return client->isAvailable() && client->listError().isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(reconnected(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(window->findChild<QAbstractButton*>("scheduleDelete")->isEnabled(),
                                 patience);
        QCOMPARE(client->schedule(id)->name, QStringLiteral("Morning build"));
        window->findChild<QAbstractButton*>("scheduleDelete")->click();
        window->findChild<QAbstractButton*>("scheduleDeleteConfirm")->click();
        QTRY_VERIFY_WITH_TIMEOUT(client->schedules().isEmpty(), patience);

        // A time that has passed on the machine: it turns the schedule off as it answers, which is
        // what the composer reads to keep the draft.
        QJsonObject answer;
        QString refused;
        client->request(
            "schedule.create",
            {{"name", "Too late"},
             {"enabled", true},
             {"prompt", "Too late"},
             {"target", QJsonObject{{"kind", "new"},
                                    {"workspace", worktree},
                                    {"provider", "codex"},
                                    {"model", "fixture-model"},
                                    {"effort", "medium"},
                                    {"isolated_worktree", false},
                                    {"title_template", QString{}}}},
             {"rule", QStringLiteral(R"({"kind":"once","at":"2026-01-05T08:00","time_zone":"%1"})")
                          .arg(zone)},
             {"busy_policy", "queue"},
             {"missed_policy", "run_once"}},
            [&](const QJsonObject& result, const QString& error) {
                answer = result.value("schedule").toObject();
                refused = error;
            });
        QTRY_VERIFY_WITH_TIMEOUT(!answer.isEmpty() || !refused.isEmpty(), patience);
        QVERIFY2(refused.isEmpty(), qPrintable(refused));
        QCOMPARE(answer.value("enabled"), QJsonValue(false));
        const auto late = client->schedule(answer.value("id").toString());
        QVERIFY(late.has_value());
        QVERIFY(!late->enabled && late->nextRunAt.isEmpty() && late->lastRunAt.isEmpty());
    }

    void pullRequestsUseTheMachinesGitHubSignIn() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("worktree")) && QDir().mkpath(fixture.path("bin")));
        const QString worktree = QFileInfo(fixture.path("worktree")).canonicalFilePath();
        git(worktree, {"init", "-q", "-b", "work"});
        git(worktree, {"remote", "add", "origin", "https://github.com/octo/widgets.git"});
        git(worktree, {"commit", "-q", "--allow-empty", "-m", "Work"});
        const QString head = git(worktree, {"rev-parse", "HEAD"});
        QCOMPARE(head.size(), 40);

        const QJsonObject request{
            {"url", "https://github.com/octo/widgets/pull/4"},
            {"state", "OPEN"},
            {"title", "Machine work"},
            {"isDraft", false},
            {"isCrossRepository", false},
            {"headRefName", "work"},
            {"headRefOid", head},
            {"baseRefName", "main"},
            {"statusCheckRollup",
             QJsonArray{QJsonObject{{"status", "COMPLETED"}, {"conclusion", "SUCCESS"}}}}};
        write(fixture.path("bin/view.json"), QJsonDocument(request).toJson());
        write(fixture.path("bin/list.json"), QJsonDocument(QJsonArray{request}).toJson());
        writeGh(fixture);
        if (QTest::currentTestFailed())
            return;

        LoopbackDaemon daemon(fixture);
        daemon.variables.insert("PATH", fixture.path("bin") + u':' + qEnvironmentVariable("PATH"));
        QVERIFY(daemon.start());
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add({"fixture", {}, 0}));
        }
        OpenedMachine opened(fixture.path("machines.json"), over(fixture), workspace_.path());
        opened.machines.model()->requestConnect(opened.machines.model()->machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(opened.open(), patience);
        MainWindow& remote = *opened.remote;
        const QString name = remote.windowMachine().name;
        openConversation(remote, worktree);
        if (QTest::currentTestFailed())
            return;

        // Signed out: guidance for this machine.
        auto* agent = remote.findChild<AgentWorkspaceView*>("agentWorkspaceView");
        emit agent->pullRequestsRequested();
        auto* pane = remote.findChild<PullRequestsPane*>();
        QVERIFY(pane != nullptr);
        QTRY_VERIFY2_WITH_TIMEOUT(pullRequestsNotice(remote).contains("not signed in"),
                                  qPrintable(pullRequestsNotice(remote)), patience);
        QVERIFY(pullRequestsNotice(remote).contains(name));
        QVERIFY(pullRequestsNotice(remote).contains("gh auth login"));
        QVERIFY(QFile::exists(fixture.path("bin/calls")));
        screenshot(&remote, "machine-pull-requests-signed-out");

        // The connection drops, someone signs in on the machine, and it comes back.
        daemon.stop();
        QTRY_COMPARE_WITH_TIMEOUT(pullRequestsNotice(remote),
                                  QStringLiteral("%1 is not connected.").arg(name), patience);
        write(fixture.path("bin/signed-in"), "yes");
        QVERIFY(daemon.start());
        const auto readAgain = [&] {
            for (const auto& row : opened.machines.model()->machines())
                if (row.state == LinuxMachine::State::Offline)
                    opened.machines.model()->requestConnect(row.id);
            return words(pane).contains("octo/widgets #4");
        };
        QTRY_VERIFY2_WITH_TIMEOUT(readAgain(), qPrintable(words(pane)), patience);
        QVERIFY(words(pane).contains("Machine work"));
        QVERIFY(pullRequestsNotice(remote).isEmpty());
        screenshot(&remote, "machine-pull-requests");

        // Gone again: the last rows stay and say they are not current.
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(
            pullRequestsNotice(remote).startsWith(QStringLiteral("%1 is not connected.").arg(name)),
            patience);
        QTRY_VERIFY2(words(pane).contains("octo/widgets #4"), qPrintable(words(pane)));
        screenshot(&remote, "machine-pull-requests-disconnected");
    }

    // A team's page shows the pull requests of its tasks, read with the machine's own gh.
    void aTeamsPullRequestsAreReadOnItsMachine() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("shop")) && QDir().mkpath(fixture.path("bin")));
        const QString shop = QFileInfo(fixture.path("shop")).canonicalFilePath();
        git(shop, {"init", "-q", "-b", "main"});
        // Nothing here may reach the real host.
        git(shop, {"config", "protocol.https.allow", "never"});
        git(shop, {"commit", "-q", "--allow-empty", "-m", "Start"});
        const QString head = git(shop, {"rev-parse", "HEAD"});
        QCOMPARE(head.size(), 40);
        writeGh(fixture);
        write(fixture.path("bin/signed-in"), "yes");
        if (QTest::currentTestFailed())
            return;

        LoopbackDaemon daemon(fixture);
        daemon.variables.insert("PATH", fixture.path("bin") + u':' + qEnvironmentVariable("PATH"));
        QVERIFY(daemon.start());
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add({"fixture", {}, 0}));
        }
        OpenedMachine opened(fixture.path("machines.json"), over(fixture), workspace_.path());
        opened.machines.model()->requestConnect(opened.machines.model()->machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(opened.open(), patience);
        MainWindow& remote = *opened.remote;
        const QString name = remote.windowMachine().name;
        auto* teams = remote.findChild<TeamDirectory*>();
        QVERIFY(teams != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(teams->isAvailable(), patience);

        // The daemon's answer, or what it refused.
        const auto ask = [&remote](const QString& type, const QJsonObject& payload) {
            const auto answer = std::make_shared<std::optional<QJsonObject>>();
            remote.windowMachine().daemon->call(
                type, payload, {}, -1, [answer](const QJsonObject& reply, const QString& error) {
                    *answer = error.isEmpty() ? reply : QJsonObject{{"refused", error}};
                });
            (void)QTest::qWaitFor([&answer] { return answer->has_value(); }, patience);
            return answer->value_or(QJsonObject{{"refused", "no answer"}});
        };
        const QJsonObject codex{{"provider", "codex"}};
        const QJsonObject created = ask(
            "team.create",
            {{"repository", shop},
             {"name", "Shop"},
             {"integration_branch", "main"},
             {"merge_policy", "user"},
             {"execution_policy", "full"},
             {"risk_acknowledged", true},
             {"plan", QJsonObject{{"leader", codex},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewers", QJsonArray{}}}}});
        QCOMPARE(created.value("refused").toString(), QString{});
        const QJsonObject team = created.value("team").toObject();
        const QString teamId = team.value("id").toString();
        QString developer;
        for (const QJsonValue& member : team.value("members").toArray())
            if (member["role"].toString() == QStringLiteral("developer"))
                developer = member["session_id"].toString();
        QVERIFY(!teamId.isEmpty() && !developer.isEmpty());
        QCOMPARE(ask("team.task.create", {{"team_id", teamId}, {"title", "Cart"}})
                     .value("refused")
                     .toString(),
                 QString{});
        const QJsonObject assigned = ask(
            "team.task.assign", {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}});
        QCOMPARE(assigned.value("refused").toString(), QString{});
        const QString branch = assigned.value("task")["branch"].toString();
        QVERIFY(!branch.isEmpty());
        // Only now: assigning a task fetches from an origin.
        git(shop, {"remote", "add", "origin", "https://github.com/octo/widgets.git"});
        const QString url = QStringLiteral("https://github.com/octo/widgets/pull/7");
        write(fixture.path("bin/view.json"),
              QJsonDocument(QJsonObject{{"url", url},
                                        {"state", "OPEN"},
                                        {"title", "Cart on the machine"},
                                        {"isDraft", false},
                                        {"headRefName", branch},
                                        {"headRefOid", head},
                                        {"baseRefName", "main"},
                                        {"statusCheckRollup", QJsonArray{}}})
                  .toJson());
        QCOMPARE(ask("team.task.update",
                     {{"team_id", teamId}, {"task_id", "T-1"}, {"pull_request", url}})
                     .value("refused")
                     .toString(),
                 QString{});

        QTRY_VERIFY_WITH_TIMEOUT(teams->team(teamId).has_value(), patience);
        emit remote.findChild<SidebarRepositoryList*>()->teamRequested(teamId);
        QTRY_VERIFY_WITH_TIMEOUT(remote.findChild<TeamPage*>("teamPage") != nullptr, patience);
        auto* page = remote.findChild<TeamPage*>("teamPage");
        const auto button = [page] {
            return page->findChild<QAbstractButton*>("teamPullRequestsButton");
        };
        QTRY_VERIFY_WITH_TIMEOUT(button() != nullptr && button()->isEnabled(), patience);
        button()->click();
        QVERIFY(page->pullRequestsVisible());
        const auto* pane = page->findChild<PullRequestsPane*>();
        QVERIFY(pane != nullptr);
        QTRY_VERIFY2_WITH_TIMEOUT(words(pane).contains("T-1 \u00b7 octo/widgets #7"),
                                  qPrintable(words(pane)), patience);
        QVERIFY(words(pane).contains("Cart on the machine"));
        QFile calls(fixture.path("bin/calls"));
        QVERIFY(calls.open(QIODevice::ReadOnly) && calls.readAll().contains("pr view"));
        QVERIFY(opened.mac->findChild<TeamDirectory*>()->teams().isEmpty());
        screenshot(&remote, "machine-team-pull-requests");

        // Away: the last rows stay, with the reason, and the button still opens them.
        daemon.stop();
        QTRY_VERIFY_WITH_TIMEOUT(
            words(pane).contains(QStringLiteral("%1 is not connected.").arg(name)), patience);
        QTRY_VERIFY_WITH_TIMEOUT(teams->isReadOnly(), patience);
        QVERIFY(words(pane).contains("octo/widgets #7"));
        QVERIFY(button() != nullptr && button()->isEnabled());
    }

    // The machine's daemon has no gh: the window names that machine, never This Mac.
    void aMachineWithoutGhSaysWhereToInstallIt() {
        QTemporaryDir store;
        const QString socket =
            QStringLiteral("faifocode-machine-no-gh-%1").arg(QCoreApplication::applicationPid());
        FakeDaemon daemon(socket);
        daemon.answers.insert(
            "pull_requests.get",
            {{"ok", true}, {"freshness", "unavailable"}, {"reason", "gh_missing"}});
        OpenedMachine opened(
            store.filePath("machines.json"),
            [socket](const SshTarget&) { return std::make_unique<FakeLink>(socket); },
            workspace_.path());
        opened.machines.model()->requestSshConnect("build-node-01");
        QTRY_VERIFY(opened.open());
        const auto machine = opened.remote->windowMachine();

        WorkspacePullRequestFeed feed(machine.daemon, nullptr, machine.name);
        feed.select("conversation", "s-1", "One", "/home/dev/app");
        QTRY_COMPARE(
            feed.snapshot().notice,
            QStringLiteral("GitHub CLI (gh) is not installed on %1. Install it there, then run "
                           "“gh auth login” in a terminal on %1.")
                .arg(machine.name));
        QCOMPARE(feed.snapshot().freshness, WorkspacePullRequests::Freshness::Unavailable);
        QVERIFY(feed.snapshot().rows.isEmpty());
    }

    // A daemon from before either feature, on a fake link.
    void anOldDaemonAsksForAnUpdate() {
        QTemporaryDir store;
        const QString socket =
            QStringLiteral("faifocode-machine-old-%1").arg(QCoreApplication::applicationPid());
        FakeDaemon daemon(socket);
        daemon.unknownOperations = {"pull_requests.get", "schedule.list"};
        OpenedMachine opened(
            store.filePath("machines.json"),
            [socket](const SshTarget&) { return std::make_unique<FakeLink>(socket); },
            workspace_.path());
        opened.machines.model()->requestSshConnect("build-node-01");
        QTRY_VERIFY(opened.open());
        const auto machine = opened.remote->windowMachine();

        auto* windows = opened.remote->findChild<ScheduleWindows*>();
        QTRY_COMPARE(windows->client()->unavailableReason(),
                     QStringLiteral("Update FaifoEngine on this machine."));
        QVERIFY(!windows->client()->isAvailable());
        windows->show();
        QVERIFY(words(windows->window()).contains("Update FaifoEngine on this machine."));
        QVERIFY(!daemon.requests.contains("schedule.list"));

        WorkspacePullRequestFeed feed(machine.daemon, nullptr, machine.name);
        using Freshness = WorkspacePullRequests::Freshness;
        feed.select("conversation", "s-1", "One", "/home/dev/app");
        QTRY_COMPARE(feed.snapshot().notice, QStringLiteral("Update FaifoEngine on this machine."));
        QCOMPARE(feed.snapshot().freshness, Freshness::Unavailable);

        // Another worktree of the same conversation starts over.
        feed.select("conversation", "s-1", "One", "/home/dev/app-fix");
        QCOMPARE(feed.snapshot().freshness, Freshness::Loading);
        QVERIFY(feed.snapshot().notice.isEmpty());
        QTRY_COMPARE(daemon.requests.count("pull_requests.get"), 2);

        // No client at all: never This Mac's.
        WorkspacePullRequestFeed gone(nullptr, nullptr, machine.name);
        gone.select("conversation", "s-1", "One", "/home/dev/app");
        QCOMPARE(gone.snapshot().freshness, Freshness::Unavailable);
        QCOMPARE(gone.snapshot().notice, QStringLiteral("%1 is not connected.").arg(machine.name));
    }
};

QTEST_MAIN(MachineServicesEndToEndTest)
#include "MachineServicesEndToEndTest.moc"
