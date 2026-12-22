#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "FaifoTokens.h"
#include "agent/AgentWorkspaceView.h"

#include <QDateTime>
#include <QDir>
#include <QFont>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

using namespace agent_workspace_test;

namespace {
QVariantMap task(const QString& id, const QString& state) {
    return {{"task_id", id},
            {"schema_version", 1},
            {"kind", "process"},
            {"title", "Build and verify the background worker"},
            {"state", state},
            {"revision", 21},
            {"containment_mode", "native_best_effort"},
            {"cleanup_status",
             state == "completed" || state == "failed" ? "best_effort_complete" : "not_required"},
            {"exit_code", 0}};
}
QVariantMap access(const QString& scope = "owner:1") {
    return {{"scope", scope}, {"canRead", true}, {"canControl", true}};
}
} // namespace

void AgentWorkspaceViewTest::managedTaskHeaderTracksStatus() {
    auto& appearance = faifo::Appearance::instance();
    const auto oldMode = appearance.mode();
    const auto oldZoom = appearance.zoom();
    const auto restoreAppearance = qScopeGuard([&] {
        appearance.setMode(oldMode);
        appearance.setZoom(oldZoom);
    });
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setBackgroundTaskState(access());
    view.setBackgroundTasks({task("job", "running")});
    view.setSessionState("Testing", "Completed", false);
    view.setProductSidebarVisible(false);
    view.resize(390, 720);
    view.show();
    auto* window = view.quickView();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto* bar = findVisualItem(window->rootObject(), "backgroundTaskBar");
    QVERIFY(bar);
    auto* header = findVisualItem(bar, "backgroundTaskBarHeader");
    auto* icon = findVisualItem(bar, "backgroundTaskBarStatusIcon");
    auto* label = findVisualItem(bar, "backgroundTaskBarLabel");
    QVERIFY(header && icon && label);
    const auto headline = [label] { return label->property("text").toString(); };
    const auto color = [icon] { return icon->property("color").value<QColor>(); };
    QVariantList history;
    for (int i = 0; i < 15; ++i)
        history.append(task(QString("history-%1").arg(i), "completed"));
    const auto snapshot = [&history](const QString& state) {
        auto records = history;
        records.prepend(task("job", state));
        return records;
    };
    auto dismissedFailure = task("dismissed-failure", "failed");
    dismissedFailure.insert("on_completion", "notify");
    dismissedFailure.insert("error", "Test process failed");
    dismissedFailure.insert("duration_ms", 78000);
    dismissedFailure.insert("created_at", 2000);
    auto done = task("done", "completed");
    done.insert("created_at", 1000);
    view.setBackgroundTasks({done, dismissedFailure});
    QQuickItem* failedCard = nullptr;
    QTRY_VERIFY((failedCard = findVisualItem(bar, "backgroundTaskCard_dismissed-failure")));
    QCOMPARE(failedCard->property("meta").toString(),
             QStringLiteral("Test process failed · 1m 18s"));
    QVERIFY(QMetaObject::invokeMethod(failedCard, "dismissRequested"));
    QTRY_VERIFY(!findVisualItem(bar, "backgroundTaskCard_dismissed-failure"));
    // Dismissing the newest task's card does not let an older one speak for the list.
    QTRY_COMPARE(headline(), QStringLiteral("Failed jobs · 2 background tasks"));
    QCOMPARE(color(), faifo::Tokens::color(u"danger", appearance.theme()));
    // The newest task, by creation time and not list order, sets the header: an older failure
    // or cancellation stays on its own card.
    const auto at = [](QVariantMap record, qint64 createdAt) {
        record.insert("created_at", createdAt);
        return record;
    };
    view.setBackgroundTasks({at(task("waiter", "completed"), 3000),
                             at(task("run", "cancelled"), 2000),
                             at(task("before", "failed"), 1000)});
    QTRY_COMPARE(headline(), QStringLiteral("Completed · 3 background tasks"));
    QTRY_COMPARE(color(), faifo::Tokens::color(u"positive", appearance.theme()));
    view.setBackgroundTasks({at(task("waiter", "completed"), 1000),
                             at(task("run", "cancelled"), 3000),
                             at(task("before", "failed"), 2000)});
    QTRY_COMPARE(headline(), QStringLiteral("Stopped or cancelled jobs · 3 background tasks"));
    view.setBackgroundTasks({at(task("waiter", "completed"), 1000),
                             at(task("run", "cancelled"), 2000),
                             at(task("before", "failed"), 3000)});
    QTRY_COMPARE(headline(), QStringLiteral("Failed jobs · 3 background tasks"));
    // Without creation times the later record is the newer one, as the daemon lists them.
    view.setBackgroundTasks({task("older", "failed"), task("newer", "completed")});
    QTRY_COMPARE(headline(), QStringLiteral("Completed · 2 background tasks"));
    // Only this turn's jobs: one that ended before the newest user message leaves the bar,
    // a live one stays whenever it started, and the bar hides when none is left.
    const auto endedAt = [](QVariantMap record, qint64 ended) {
        record.insert("ended_at", ended);
        return record;
    };
    auto turn = access();
    turn.insert("turnStartedAt", 5000);
    view.setBackgroundTaskState(turn);
    view.setBackgroundTasks({endedAt(task("earlier", "failed"), 4000),
                             endedAt(task("later", "completed"), 6000), task("live", "running")});
    QTRY_COMPARE(headline(), QStringLiteral("1 running · 2 background tasks"));
    QTRY_VERIFY(findVisualItem(bar, "backgroundTaskCard_later"));
    QVERIFY(!findVisualItem(bar, "backgroundTaskCard_earlier"));
    QVERIFY(findVisualItem(bar, "backgroundTaskCard_live"));
    view.setBackgroundTasks(
        {endedAt(task("earlier", "failed"), 4000), endedAt(task("later", "completed"), 6000)});
    QTRY_COMPARE(headline(), QStringLiteral("Completed · 1 background task"));
    view.setBackgroundTasks({endedAt(task("earlier", "failed"), 4000)});
    QTRY_VERIFY(!bar->isVisible());
    view.setBackgroundTaskState(access());
    QTRY_VERIFY(bar->isVisible());
    const auto capture = qEnvironmentVariable("FAIFOCODE_BACKGROUND_CAPTURE_DIR");
    if (!capture.isEmpty())
        QVERIFY(QDir().mkpath(capture));
    for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                            faifo::Appearance::Mode::System}) {
        appearance.setMode(mode);
        int lastFontSize = 0;
        for (const qreal zoom : {0.9, 1.0, 1.1, 1.25}) {
            appearance.setZoom(zoom);
            const auto fontSize = [label] {
                return label->property("font").value<QFont>().pixelSize();
            };
            QTRY_VERIFY(fontSize() > lastFontSize);
            lastFontSize = fontSize();
            // One pixel under the conversation's body text.
            QCOMPARE(lastFontSize, qRound(header->property("bodyPixels").toReal()) - 1);
            QVERIFY(lastFontSize > header->property("recipe").toMap().value("fontPixels").toInt());
            QTRY_VERIFY(header->width() <= bar->width() + 1);
            QTRY_VERIFY(label->height() <= header->height());
            QVERIFY(label->property("contentWidth").toReal() <= label->width() + 1);
            for (const bool collapsed : {false, true}) {
                if (bar->property("collapsed").toBool() != collapsed) {
                    header->forceActiveFocus(Qt::TabFocusReason);
                    QTRY_VERIFY(header->hasActiveFocus());
                    QTest::keyClick(window, Qt::Key_Space);
                    QTRY_COMPARE(bar->property("collapsed").toBool(), collapsed);
                }
                view.setBackgroundTasks(snapshot("queued"));
                QTRY_COMPARE(headline(), QStringLiteral("1 queued · 16 background tasks"));
                QVERIFY(icon->property("name").toString() != "loading");
                view.setBackgroundTasks(snapshot("starting"));
                QTRY_COMPARE(headline(), QStringLiteral("1 starting · 16 background tasks"));
                view.setBackgroundTasks(snapshot("stopping"));
                QTRY_COMPARE(headline(), QStringLiteral("1 stopping · 16 background tasks"));
                auto mixed = snapshot("running");
                mixed[1] = task("history-0", "failed");
                mixed[2] = task("history-1", "queued");
                view.setBackgroundTasks(mixed);
                QTRY_COMPARE(headline(),
                             QStringLiteral("1 running · 1 queued · 16 background tasks"));
                mixed[2] = history.at(1);
                view.setBackgroundTasks(mixed);
                QTRY_COMPARE(headline(), QStringLiteral("1 running · 16 background tasks"));
                QTRY_COMPARE(icon->property("name").toString(), QStringLiteral("loading"));
                QTRY_COMPARE(color(), faifo::Tokens::color(u"accent-text", appearance.theme()));
                const auto save = [&](const QString& state) {
                    const auto modeName = mode == faifo::Appearance::Mode::Light  ? "light"
                                          : mode == faifo::Appearance::Mode::Dark ? "dark"
                                                                                  : "system";
                    return window->grabWindow().save(
                        capture + QString("/header-%1-%2-%3.png")
                                      .arg(modeName, state, collapsed ? "closed" : "open"));
                };
                if (!capture.isEmpty() && zoom == 1.25)
                    QVERIFY(save("running"));
                auto offline = access();
                offline.insert("connected", false);
                view.setBackgroundTaskState(offline);
                QTRY_COMPARE(headline(),
                             QStringLiteral("Offline · 16 background tasks last known"));
                // Reapplying the owner snapshot on reconnect must restore the job summary.
                view.setBackgroundTaskState(access());
                view.setBackgroundTasks(snapshot("running"));
                QTRY_COMPARE(headline(), QStringLiteral("1 running · 16 background tasks"));
                view.setBackgroundTasks({task("job", "completed"), task("other", "failed")});
                QTRY_COMPARE(headline(), QStringLiteral("Failed jobs · 2 background tasks"));
                QTRY_COMPARE(color(), faifo::Tokens::color(u"danger", appearance.theme()));
                for (const auto state : {"timed_out", "interrupted", "unknown"}) {
                    view.setBackgroundTasks({task("job", "completed"), task("other", state)});
                    QTRY_VERIFY(color() != faifo::Tokens::color(u"positive", appearance.theme()));
                }
                auto partial = access();
                partial.insert("nextCursor", "next-page");
                view.setBackgroundTaskState(partial);
                view.setBackgroundTasks(snapshot("completed"));
                QTRY_COMPARE(headline(), QStringLiteral("16 background tasks"));
                view.setBackgroundTaskState(access());
                QTRY_COMPARE(headline(), QStringLiteral("Completed · 16 background tasks"));
                QTRY_COMPARE(color(), faifo::Tokens::color(u"positive", appearance.theme()));
                QVERIFY(icon->property("name").toString() != "loading");
                if (!capture.isEmpty() && zoom == 1.25)
                    QVERIFY(save("completed"));
                view.setBackgroundTaskState(offline);
                QTRY_VERIFY(color() != faifo::Tokens::color(u"positive", appearance.theme()));
                view.setBackgroundTaskState(access());
            }
        }
    }
}

// The daemon settles cleanup itself: whatever state a task is in, the user is shown no cleanup
// warning, no acknowledgement control and no assurance line.
void AgentWorkspaceViewTest::managedTaskNeverShowsCleanupToTheUser() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    view.setBackgroundTaskState(access());
    view.setBackgroundTasks(
        {task("running", "running"), task("ended", "interrupted"), task("done", "completed")});
    view.resize(900, 760);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    auto* bar = findVisualItem(root, "backgroundTaskBar");
    QVERIFY(bar);
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(!bar->property("headline").toString().contains("cleanup", Qt::CaseInsensitive));
    QVERIFY(!bar->property("headline").toString().contains("attention", Qt::CaseInsensitive));
    for (const auto* name : {"backgroundTaskAssurance", "backgroundTaskAttention_running",
                             "resolveTaskCleanup_running", "retryTaskCleanup_running",
                             "backgroundTaskAttention_ended", "resolveTaskCleanup_ended"})
        QVERIFY2(!findVisualItem(root, name), name);
    QVERIFY(!root->findChild<QObject*>("backgroundTaskCleanupDialog"));
    QVERIFY(!root->findChild<QObject*>("confirmTaskCleanup"));
    for (const auto* id : {"running", "ended", "done"})
        QVERIFY2(!findVisualItem(root, QByteArray("backgroundTaskDetails_") + id), id);
    QVERIFY(findVisualItem(root, "backgroundTaskCard_running")->isVisible());
    QVERIFY(QMetaObject::invokeMethod(findVisualItem(root, "backgroundTaskCard_ended"),
                                      "dismissRequested"));
    QTRY_VERIFY(!findVisualItem(root, "backgroundTaskCard_ended"));
    // A record an earlier daemon left in the retired state is read as a plain ended task.
    view.setBackgroundTasks({task("legacy", "needs_attention")});
    QTRY_VERIFY(findVisualItem(root, "backgroundTaskCard_legacy"));
    QVERIFY(!findVisualItem(root, "backgroundTaskAttention_legacy"));
    QVERIFY(!findVisualItem(root, "resolveTaskCleanup_legacy"));
}

// ADR 0127: a turn that ended on a live job says so in the sidebar, and the opened job says
// when it was created, its timeout and that the agent continues with its result.
void AgentWorkspaceViewTest::managedTaskWaitIsShown() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setBackgroundTaskState(access());
    const auto conversation = []() {
        return QVariantMap{
            {"id", "owner"},         {"title", "Picker check"},
            {"active", true},        {"started", true},
            {"status", "Completed"}, {"liveJobs", 1},
            {"queuedJobs", 0},       {"jobTitle", "Build and verify the background worker"}};
    };
    view.setConversations({conversation()});
    auto running = task("job", "running");
    running.insert("created_at", QDateTime::currentMSecsSinceEpoch() - 194000);
    running.insert("timeout_ms", 30 * 60 * 1000);
    view.setBackgroundTasks({running});
    view.setProductSidebarVisible(true);
    view.resize(1000, 820);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    QVERIFY(root);
    QQuickItem* conversationRow = nullptr;
    QTRY_VERIFY((conversationRow = findVisualItem(root, "conversationRow_owner")) &&
                conversationRow->isVisible());
    QCOMPARE(conversationRow->property("statusLabel").toString(),
             QStringLiteral("Waiting on job · Build and verify the background worker"));

    view.requestBackgroundTaskOutput("job");
    auto* facts = root->findChild<QQuickItem*>("backgroundTaskFacts");
    QVERIFY(facts);
    QTRY_VERIFY(facts->isVisible());
    const auto rows = facts->property("rows").toList();
    QStringList names;
    for (const auto& row : rows)
        names << row.toList().value(0).toString();
    QCOMPARE(names, (QStringList{"Created", "Timeout", "When it ends"}));
    QVERIFY(rows.at(0).toList().value(1).toString().startsWith(QStringLiteral("3m 1")));
    QCOMPARE(rows.at(1).toList().value(1).toString(), QStringLiteral("30m"));
    // FAIFOCODE_JOB_WAIT_CAPTURE_DIR saves the sidebar and the opened job, to set beside
    // FaifoCodeMock --screen=workspace/job-running --open=job.
    const auto captures = qEnvironmentVariable("FAIFOCODE_JOB_WAIT_CAPTURE_DIR");
    const auto capture = [&](const QString& name) {
        if (captures.isEmpty())
            return;
        QTest::qWait(100);
        QVERIFY(QDir().mkpath(captures));
        QVERIFY(view.quickView()->grabWindow().save(captures + "/" + name + ".png"));
    };
    capture("job-waiting");

    // A worktree setup a person started wakes no one, and says what it waits for.
    auto setup = running;
    setup.insert("revision", 21);
    setup.insert("on_completion", "notify");
    setup.insert("execution", QVariantMap{{"worktree_setup",
                                           QVariantMap{{"runs_on", QVariantList{"os:linux"}}}}});
    view.setBackgroundTasks({setup});
    QTRY_COMPARE(facts->property("rows").toList().last().toList().value(1).toString(),
                 QStringLiteral("Its result is shown here; the agent is not woken"));
    setup.insert("state", "queued");
    setup.insert("revision", 22);
    view.setBackgroundTasks({setup});
    QQuickItem* card = nullptr;
    QTRY_VERIFY((card = findVisualItem(root, "backgroundTaskCard_job")) &&
                card->property("meta").toString() == "Waiting for a Runner with os:linux");
    setup.insert("state", "failed");
    setup.insert("reason", "approval_withdrawn");
    setup.insert("ended_at", QDateTime::currentMSecsSinceEpoch());
    setup.insert("revision", 23);
    view.setBackgroundTasks({setup});
    QQuickItem* again = nullptr;
    QTRY_VERIFY((again = findVisualItem(root, "setupAgain_job")) && again->isVisible());
    capture("setup-withdrawn");
    QSignalSpy setupRequested(&view, &faifocode::AgentWorkspaceView::worktreeSetupRequested);
    QVERIFY(QMetaObject::invokeMethod(again, "clicked"));
    QCOMPARE(setupRequested.size(), 1);
    // It names its job: the conversation may work in another worktree by now.
    QCOMPARE(setupRequested.first().first().toString(), QStringLiteral("job"));

    // A job stopping toward cancellation wakes no one (ADR 0127): the pane says so.
    auto cancelling = task("job", "stopping");
    cancelling.insert("revision", 24);
    cancelling.insert("terminal_target", "cancelled");
    view.setBackgroundTasks({cancelling});
    QTRY_COMPARE(facts->property("rows").toList().last().toList().value(1).toString(),
                 QStringLiteral("It ends as cancelled; the agent is not woken"));
}

void AgentWorkspaceViewTest::managedTaskOutputFencesRequestsAndKeepsCursors() {
    faifocode::AgentWorkspaceView view;
    view.setAgentAvailable(true);
    view.setBackgroundTaskState(access());
    view.setBackgroundTasks({task("job", "running")});
    QSignalSpy reads(&view, &faifocode::AgentWorkspaceView::backgroundTaskOutputRequested);
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    const auto old = reads.last().at(2).toULongLong();
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    view.closeBackgroundTaskOutput();
    view.requestBackgroundTaskOutput("job");
    const auto current = reads.last().at(2).toULongLong();
    view.acceptBackgroundTaskResult("job", "output",
                                    {{"request", QString::number(old)}, {"output", "stale"}});
    QVERIFY(!view.backgroundTaskOutput().contains("output"));
    const QString cursor = "opaque/+cursor==";
    view.acceptBackgroundTaskResult("job", "output",
                                    {{"request", QString::number(current)},
                                     {"output", "<b>plain data</b>"},
                                     {"next_cursor", cursor}});
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.last().at(1).toString(), cursor);
    view.acceptBackgroundTaskResult("job", "output",
                                    {{"request", QString::number(reads.last().at(2).toULongLong())},
                                     {"output", "\nsecond page"},
                                     {"next_cursor", "next"},
                                     {"truncated", true}});
    QVERIFY(view.backgroundTaskOutput().value("output").toString().contains("<b>plain data</b>"));
    QVERIFY(view.backgroundTaskOutput().value("output").toString().contains("Output gap:"));
    QVERIFY(view.backgroundTaskOutput().value("output").toString().endsWith("second page"));
    QVERIFY(view.backgroundTaskOutput().value("truncated").toBool());
    view.requestBackgroundTaskOutput("job");
    view.acceptBackgroundTaskResult("job", "output", {{"error", "Permission denied"}});
    QVERIFY(view.backgroundTaskOutput().value("output").toString().contains("second page"));
    view.setAgentAvailable(false);
    const auto before = reads.count();
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), before);
    auto* outputText =
        view.quickView()->rootObject()->findChild<QObject*>("backgroundTaskOutputText");
    QVERIFY(outputText);
    QCOMPARE(outputText->property("textFormat").toInt(),
             0); // Explicit plain text, including markup-like output.
    view.setBackgroundTaskState(access("other-owner:2"));
    QVERIFY(view.backgroundTaskOutput().isEmpty());
    view.acceptBackgroundTaskResult("job", "output", {{"output", "wrong conversation"}});
    QVERIFY(view.backgroundTaskOutput().isEmpty());
}

void AgentWorkspaceViewTest::managedTaskOutputRetriesAfterReadError() {
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setBackgroundTaskState(access());
    view.setBackgroundTasks({task("job", "completed")});
    view.setProductSidebarVisible(false);
    view.resize(900, 760);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    QSignalSpy reads(&view, &faifocode::AgentWorkspaceView::backgroundTaskOutputRequested);
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    view.acceptBackgroundTaskResult("job", "output", {{"error", "Temporary read failure"}});
    auto* root = view.quickView()->rootObject();
    auto* retry = findVisualItem(root, "backgroundTaskOutputRetry");
    QVERIFY(retry);
    QTRY_VERIFY(retry->isVisible());
    QTRY_VERIFY(retry->isEnabled());

    auto denied = access();
    denied.insert("canRead", false);
    view.setBackgroundTaskState(denied);
    QTRY_VERIFY(!retry->isEnabled());
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    auto disconnected = access();
    disconnected.insert("connected", false);
    view.setBackgroundTaskState(disconnected);
    QTRY_VERIFY(!retry->isEnabled());
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    view.setBackgroundTaskState(access());
    view.setAgentAvailable(false);
    QTRY_VERIFY(!retry->isEnabled());
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 1);
    view.setAgentAvailable(true);
    QTRY_VERIFY(retry->isEnabled());

    QTest::mouseClick(view.quickView(), Qt::LeftButton, Qt::NoModifier,
                      retry->mapToScene(retry->boundingRect().center()).toPoint());
    QTRY_COMPARE(reads.count(), 2);
    QTRY_VERIFY(!retry->isEnabled());
    view.requestBackgroundTaskOutput("job");
    QCOMPARE(reads.count(), 2); // The retry remains fenced while the read is pending.
    view.acceptBackgroundTaskResult("job", "output",
                                    {{"request", QString::number(reads.last().at(2).toULongLong())},
                                     {"output", "Recovered output"}});
    QTRY_VERIFY(!retry->isVisible());
    QVERIFY(view.backgroundTaskOutput().value("error").toString().isEmpty());
    QCOMPARE(view.backgroundTaskOutput().value("output").toString(), "Recovered output");
    auto* output = root->findChild<QObject*>("backgroundTaskOutputText");
    QVERIFY(output);
    QTRY_COMPARE(output->property("text").toString(), "Recovered output");
    // The opened output, not the row, names the task.
    auto* footer = findVisualItem(root, "backgroundTaskOutputFooter");
    QVERIFY(footer);
    QTRY_VERIFY(footer->isVisible());
    QCOMPARE(footer->property("text").toString(), "Task job");
    view.setBackgroundTasks({task("job", "running")});
    QTRY_COMPARE(footer->property("text").toString(), "Task job");
}

// A GitHub job is no shell: its card names the run, the opened card links to it on GitHub
// instead of an empty output, and nothing polls the engine for output it does not have.
void AgentWorkspaceViewTest::managedGitHubTaskShowsItsRun() {
    const auto github = [](const QString& state) {
        auto record = task("deploy", state);
        record.insert("kind", "github");
        record.insert("title", "Deploy bitadev rerun");
        record.insert("started_at", QDateTime::currentMSecsSinceEpoch() - 5000);
        record.insert("created_at", QDateTime::currentMSecsSinceEpoch() - 5000);
        record.insert("timeout_ms", 3000000);
        record.insert("execution", QVariantMap{{"host", "github.com"},
                                               {"repository", "octo/widgets"},
                                               {"run_id", "101"},
                                               {"attempt", 2}});
        record.remove("exit_code");
        return record;
    };
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setBackgroundTaskState(access());
    view.setBackgroundTasks({github("running")});
    view.setProductSidebarVisible(false);
    view.resize(900, 760);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    // Cards are rebuilt as the list changes: look each one up again rather than keep it.
    const auto meta = [root](const char* id) {
        auto* card = findVisualItem(root, QStringLiteral("backgroundTaskCard_") + id);
        return card ? card->property("meta").toString() : QString{};
    };
    QTRY_VERIFY(meta("deploy").startsWith("GitHub run · "));

    QSignalSpy reads(&view, &faifocode::AgentWorkspaceView::backgroundTaskOutputRequested);
    view.requestBackgroundTaskOutput("deploy");
    QCOMPARE(reads.count(), 1);
    view.acceptBackgroundTaskResult(
        "deploy", "output",
        {{"request", QString::number(reads.last().at(2).toULongLong())}, {"output", ""}});
    auto* open = findVisualItem(root, "backgroundTaskOpenOnGitHub");
    QVERIFY(open);
    QTRY_VERIFY(open->isVisible());
    auto* output = root->findChild<QQuickItem*>("backgroundTaskOutputText");
    QVERIFY(output);
    QVERIFY(!output->isVisible());
    QTRY_VERIFY(findVisualItem(root, "backgroundTaskFacts") &&
                findVisualItem(root, "backgroundTaskFacts")->isVisible());
    // A live shell job's output refreshes every 2 s; a GitHub job has none to refresh.
    QTest::qWait(2500);
    QCOMPARE(reads.count(), 1);

    auto failed = github("failed");
    failed.insert("error", "failure");
    failed.insert("reason", "failure");
    failed.insert("duration_ms", 126000);
    failed.insert("ended_at", QDateTime::currentMSecsSinceEpoch());
    failed.insert("result", QVariantMap{{"outcome", "failure"}, {"conclusion", "failure"}});
    view.setBackgroundTasks({failed});
    QTRY_COMPARE(meta("deploy"), QStringLiteral("GitHub run failed · 2m 6s"));

    auto pullRequest = github("running");
    pullRequest.insert("task_id", "checks");
    pullRequest.insert("execution", QVariantMap{{"host", "github.com"},
                                                {"repository", "octo/widgets"},
                                                {"pull_request", 4},
                                                {"head_commit", QString(40, u'a')}});
    view.setBackgroundTasks({pullRequest});
    QTRY_VERIFY(meta("checks").startsWith("GitHub pull request · "));
}

void AgentWorkspaceViewTest::managedTaskStatesRender_data() {
    QTest::addColumn<bool>("dark");
    QTest::addColumn<int>("width");
    for (bool dark : {false, true})
        for (int width : {390, 900})
            QTest::newRow(qPrintable(QString("%1-%2").arg(dark ? "dark" : "light").arg(width)))
                << dark << width;
}

void AgentWorkspaceViewTest::managedTaskStatesRender() {
    QFETCH(bool, dark);
    QFETCH(int, width);
    faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                               : faifo::Appearance::Mode::Light);
    faifo::Appearance::instance().setZoom(width == 390 ? 1.25 : 1.0);
    faifocode::AgentWorkspaceView view;
    view.applyTheme(testPalette());
    view.setAgentAvailable(true);
    view.setActivePath(QDir::tempPath());
    auto page = access();
    page.insert("nextCursor", "opaque-registry-page");
    view.setBackgroundTaskState(page);
    QVariantList tasks;
    for (const auto& state : {"queued", "starting", "running", "stopping", "completed", "failed",
                              "cancelled", "timed_out", "interrupted"}) {
        auto record = task(state, state);
        record.insert("completion",
                      QVariantMap{{"status", QString(state) == "completed" ? "delivered"
                                             : QString(state) == "failed"  ? "suppressed"
                                                                           : "pending"},
                                  {"reason", "owner_busy"}});
        tasks.append(record);
    }
    for (int i = 0; i < 15; ++i)
        tasks.append(task(QString("queued-%1").arg(i), "queued"));
    view.setBackgroundTasks(tasks);
    view.setProductSidebarVisible(false);
    view.resize(width, 820);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(view.quickView()));
    auto* root = view.quickView()->rootObject();
    auto* bar = findVisualItem(root, "backgroundTaskBar");
    QVERIFY(bar);
    QTRY_VERIFY(bar->isVisible());
    QTRY_VERIFY(findVisualItem(root, "backgroundTaskCard_queued-14"));
    QCOMPARE(view.backgroundTasks().size(), 24);
    for (const auto& value : tasks) {
        const auto id = value.toMap().value("task_id").toString();
        auto* card = findVisualItem(root, "backgroundTaskCard_" + id);
        QVERIFY(card);
        QVERIFY2(!card->property("meta").toString().contains("undefined"), qPrintable(id));
        // No note under a card: the agent's follow-up state is not the reader's to act on.
        QVERIFY2(!findVisualItem(root, "backgroundTaskDetails_" + id), qPrintable(id));
        QVERIFY2(!card->property("meta").toString().contains("follow-up"), qPrintable(id));
    }
    QSignalSpy pages(&view, &faifocode::AgentWorkspaceView::backgroundTasksRequested);
    auto* more = findVisualItem(root, "backgroundTasksLoadMore");
    QVERIFY(more);
    QVERIFY(QMetaObject::invokeMethod(more, "clicked"));
    QCOMPARE(pages.count(), 1);
    QVERIFY(pages.first().at(0).toBool());
    QTRY_VERIFY(bar->width() > 0);
    const auto barRight = bar->mapToScene(QPointF(bar->width(), 0)).x();
    QVERIFY2(barRight <= view.quickView()->width() + 1, qPrintable(QString::number(barRight)));
    QVERIFY(bar->height() < view.height());
    auto* scroll = findVisualItem(root, "backgroundTaskRows");
    QVERIFY(scroll);
    const auto captures = qEnvironmentVariable("FAIFOCODE_BACKGROUND_CAPTURE_DIR");
    if (!captures.isEmpty()) {
        QVERIFY(QDir().mkpath(captures));
        QTest::qWait(100);
        const auto image = view.quickView()->grabWindow();
        QVERIFY(!image.isNull());
        QVERIFY(image.save(captures +
                           QString("/tasks-%1-%2.png").arg(dark ? "dark" : "light").arg(width)));
    }
    view.acceptBackgroundTaskResult("running", "stop", {{"error", "Task changed. Try again."}});
    auto* failure = findVisualItem(root, "backgroundTaskActionError_running");
    QVERIFY(failure);
    QTRY_VERIFY(failure->isVisible());
    QTRY_VERIFY(failure->mapToScene(QPointF(0, failure->height())).y() <=
                scroll->mapToScene(QPointF(0, scroll->height())).y() + 1);
    view.acceptBackgroundTaskResult("running", "stop", {{"ok", true}});
    QPointer<QQuickItem> focused = findVisualItem(root, "backgroundTaskCard_queued");
    QVERIFY(focused);
    view.quickView()->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(view.quickView()));
    focused->forceActiveFocus(Qt::TabFocusReason);
    QTRY_VERIFY(focused && focused->hasActiveFocus());
    QTRY_VERIFY(focused->mapToScene(QPointF(0, focused->height())).y() <=
                scroll->mapToScene(QPointF(0, scroll->height())).y() + 1);
    page.insert("loading", true);
    view.setBackgroundTaskState(page);
    QTRY_VERIFY(focused && focused->hasActiveFocus());
    QCOMPARE(findVisualItem(root, "backgroundTaskCard_queued"), focused.data());
    page.insert("loading", false);
    view.setBackgroundTaskState(page);
    faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Light
                                               : faifo::Appearance::Mode::Dark);
    faifo::Appearance::instance().setZoom(width == 390 ? 1.0 : 1.25);
    view.applyTheme(testPalette());
    QTRY_VERIFY(bar->mapToScene(QPointF(bar->width(), 0)).x() <= view.quickView()->width() + 1);
    QCOMPARE(view.backgroundTasks().size(), 24);
}
