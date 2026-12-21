#include "agent/TranscriptActivityGroups.h"
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentMessageModel.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/TranscriptTurnFiles.h"

#include <QtTest>

using namespace faifocode::agent_message;

namespace {

QVariantMap activity(const QString& key, const QString& subtype, const QString& turn = "turn-1",
                     const QString& status = "completed") {
    return {{"messageKey", key},
            {"category", "activity"},
            {"kind", "tool"},
            {"subtype", subtype},
            {"turnId", turn},
            {"status", status},
            {"running", status == "running"}};
}

QVariantMap text(const QString& key, const QString& category, const QString& turn = "turn-1") {
    return {{"messageKey", key}, {"category", category}, {"turnId", turn}};
}

QVariantMap fileChange(const QString& key, int added, int removed) {
    QVariantMap row = activity(key, "fileChange");
    row.insert("fileChanges",
               QVariantList{QVariantMap{
                   {"path", "a.cpp"}, {"added", added}, {"removed", removed}, {"known", true}}});
    return row;
}

} // namespace

class TranscriptActivityGroupsTest final : public QObject {
    Q_OBJECT

  private slots:
    // The turn's changed files: its file-change rows and its daemon groups' files, merged by
    // path in the order first changed, never another turn's and never a failed change.
    void turnFilesGatherOnlyThisTurnsChanges() {
        using namespace faifocode::agent_message;
        const auto stats = [](const QString& path, int added, int removed,
                              const QString& operation = "Edited", bool known = true,
                              qint64 cursor = 0) {
            return QVariantMap{{"path", path},
                               {"destination", ""},
                               {"operation", operation},
                               {"added", added},
                               {"removed", removed},
                               {"known", known},
                               {"resourceEventCursor", cursor}};
        };
        const QList<QVariantMap> rows{
            {{"kind", "user"}, {"turnId", "t1"}},
            {{"subtype", "fileChange"},
             {"turnId", "t1"},
             {"fileChanges", QVariantList{stats("old.cpp", 1, 0)}}},
            {{"subtype", "turnEnd"}, {"turnId", "t1"}},
            {{"kind", "user"}, {"turnId", "t2"}},
            {{"subtype", "fileChange"},
             {"turnId", "t2"},
             {"resourceEventCursor", qint64(41)},
             {"fileChanges", QVariantList{stats("src/a.cpp", 1, 0)}}},
            {{"subtype", "daemonGroup"},
             {"turnId", "t2"},
             {"groupFiles", QVariantList{stats("src/a.cpp", 2, 1, "Edited", false),
                                         stats("src/b.cpp", 4, 0, "Created")}}},
            {{"subtype", "fileChange"},
             {"turnId", "t2"},
             {"status", "failed"},
             {"fileChanges", QVariantList{stats("src/c.cpp", 9, 9)}}},
            {{"subtype", "turnEnd"}, {"turnId", "t2"}}};
        const QVariantList files = turnChangedFiles(rows, rows.size() - 1);
        QCOMPARE(files.size(), 2);
        // The file keeps the event that changed it, for a checkout the conversation left.
        QCOMPARE(files.at(0).toMap(), stats("src/a.cpp", 3, 1, "Edited", false, 41));
        QCOMPARE(files.at(1).toMap(), stats("src/b.cpp", 4, 0, "Created"));
        QCOMPARE(turnChangedFiles(rows, 2).size(), 1);
        QVERIFY(turnChangedFiles(rows, 99).isEmpty());
        // ADR 0022: a daemon group row carries its summary's files.
        const auto group = daemonActivityGroupMessage(
            {{"item_id", "activity-group:7"},
             {"group_id", "7"},
             {"count", 1},
             {"families", QJsonArray{QJsonObject{{"family", "edit"}, {"count", 1}}}},
             {"files", QJsonArray{QJsonObject{{"path", "src/a.cpp"}, {"added", 2}}}}},
            3);
        QCOMPARE(group.value("groupFiles").toList().size(), 1);
        QCOMPARE(group.value("groupFiles").toList().first().toMap().value("added").toInt(), 2);
        QCOMPARE(group.value("groupFilesTotal").toInt(), 1);
        // A steer stays in the turn it steers: the changes before and after it both count.
        const QList<QVariantMap> steered{
            {{"kind", "user"}, {"turnId", "t3"}},
            {{"subtype", "fileChange"},
             {"turnId", "t3"},
             {"fileChanges", QVariantList{stats("before.cpp", 1, 0)}}},
            {{"kind", "user"}, {"eventType", "turn.steered"}, {"turnId", "t3"}},
            {{"subtype", "fileChange"},
             {"turnId", "t3"},
             {"fileChanges", QVariantList{stats("after.cpp", 2, 0)}}},
            {{"subtype", "turnEnd"}, {"turnId", "t3"}}};
        bool complete = false;
        const QVariantList both = turnChangedFiles(steered, steered.size() - 1, &complete);
        QCOMPARE(both.size(), 2);
        QCOMPARE(both.at(0).toMap().value("path").toString(), QStringLiteral("before.cpp"));
        QVERIFY(complete);
        // A group that listed only some of its files leaves the turn's list incomplete.
        const auto bounded = daemonActivityGroupMessage(
            {{"item_id", "activity-group:8"},
             {"group_id", "8"},
             {"count", 1},
             {"families", QJsonArray{QJsonObject{{"family", "edit"}, {"count", 60}}}},
             {"files", QJsonArray{QJsonObject{{"path", "gen/0.cpp"}, {"added", 1}}}},
             {"files_total", 60}},
            3);
        QCOMPARE(bounded.value("groupFilesTotal").toInt(), 60);
        auto truncated = steered;
        truncated.insert(4, {{"subtype", "daemonGroup"},
                             {"turnId", "t3"},
                             {"groupFiles", bounded.value("groupFiles")},
                             {"groupFilesTotal", 60}});
        QCOMPARE(turnChangedFiles(truncated, truncated.size() - 1, &complete).size(), 3);
        QVERIFY(!complete);
    }
    void daemonGroupsReadAsLocalGroups() {
        const auto summary = [](const QJsonArray& families, const QJsonObject& extra = {}) {
            QJsonObject data{
                {"item_id", "activity-group:9"}, {"group_id", "9"}, {"families", families}};
            for (auto it = extra.begin(); it != extra.end(); ++it)
                data.insert(it.key(), it.value());
            return daemonActivityGroupMessage(data, 1).value("groupSummary").toString();
        };
        const auto family = [](const QString& name, int count) {
            return QJsonObject{{"family", name}, {"count", count}};
        };
        QCOMPARE(
            summary({family("command", 2), family("edit", 1)},
                    {{"files_total", 2},
                     {"files",
                      QJsonArray{
                          QJsonObject{{"path", "a"}, {"added", 4}, {"removed", 1}, {"known", true}},
                          QJsonObject{{"path", "b"}, {"added", 1}, {"known", true}}}}}),
            QStringLiteral("Ran 2 commands, edited 2 files +5 -1"));
        QCOMPARE(summary({family("browser", 3), family("tool:node_repl", 2)}),
                 QStringLiteral("Used faifocode_browser 3 times, used node_repl 2 times"));
        QCOMPARE(
            summary({family("command", 1), family("tool:node_repl", 1), family("subagent", 1),
                     family("subagent.step", 2), family("wait", 1)},
                    {{"failed_count", 1}}),
            QStringLiteral("Ran a command, used node_repl, used a subagent, waited (1 failed)"));
        QCOMPARE(summary({family("codeSearch", 2), family("fileSearch", 1), family("read", 1)}),
                 QStringLiteral("Searched code 2 times, searched files, read a file"));
        // Totals only when every file is listed and counted.
        const QJsonObject four{{"path", "a"}, {"added", 4}, {"known", true}};
        QCOMPARE(
            summary({family("edit", 2)},
                    {{"files_total", 2},
                     {"files", QJsonArray{four, QJsonObject{{"path", "b"}, {"known", false}}}}}),
            QStringLiteral("Edited 2 files"));
        QCOMPARE(summary({family("edit", 51)}, {{"files_total", 51}, {"files", QJsonArray{four}}}),
                 QStringLiteral("Edited 51 files"));
        QList<QVariantMap> local{fileChange("e1", 4, 0), fileChange("e2", 1, 0)};
        auto unknown = local.at(1).value("fileChanges").toList().first().toMap();
        unknown.insert("path", "b.cpp");
        unknown.insert("known", false);
        local[1].insert("fileChanges", QVariantList{unknown});
        QCOMPARE(activityGroupSummary(local, 0, 2), QStringLiteral("Edited 2 files"));
        QCOMPARE(summary({family("webSearch", 1), family("search", 2)}),
                 QStringLiteral("Searched the web, searched 2 times"));
    }

    void groupsConsecutiveActivityWithinATurn() {
        QList<QVariantMap> rows{text("user", "user"),       activity("c1", "fileRead"),
                                activity("r1", "fileRead"), activity("c2", "fileRead"),
                                fileChange("e1", 1, 1),     activity("r2", "fileRead"),
                                activity("c3", "fileRead"), text("answer", "final")};
        assignActivityGroups(rows);

        // Steps of different kinds between two messages read as one line, as on the phone.
        QCOMPARE(rows.at(0).value("groupRole").toString(), QString());
        QCOMPARE(rows.at(1).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(1).value("groupSize").toInt(), 6);
        QCOMPARE(rows.at(1).value("groupSummary").toString(),
                 QStringLiteral("Read 5 files, edited a file +1 -1"));
        QCOMPARE(rows.at(4).value("groupRole").toString(), QStringLiteral("member"));
        QCOMPARE(rows.at(6).value("groupRole").toString(), QStringLiteral("member"));
        QCOMPARE(rows.at(7).value("groupRole").toString(), QString());
    }

    void boundariesSplitGroups() {
        QList<QVariantMap> rows{
            activity("a1", "fileRead"),           activity("a2", "fileRead"),
            text("commentary", "commentary"),     activity("b1", "fileRead"),
            activity("b2", "fileRead", "turn-2"), activity("b3", "fileRead", "turn-2"),
            activity("q", "question", "turn-2"),  activity("c1", "fileRead", "turn-2")};
        assignActivityGroups(rows);

        QCOMPARE(rows.at(0).value("groupSize").toInt(), 2);
        // A single activity row between boundaries stays ungrouped.
        QCOMPARE(rows.at(3).value("groupRole").toString(), QString());
        QCOMPARE(rows.at(4).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(4).value("groupSummary").toString(), QStringLiteral("Read 2 files"));
        // Questions stay visible and are never folded into a group.
        QCOMPARE(rows.at(6).value("groupRole").toString(), QString());
        QCOMPARE(rows.at(7).value("groupRole").toString(), QString());
    }

    void approvalsStayOutsideGroups() {
        // A permission request lands between the commands of a running turn.
        QList<QVariantMap> rows{activity("c1", "fileRead"), activity("c2", "fileRead"),
                                activity("p", "approval", "turn-1", "running"),
                                activity("c3", "fileRead"), activity("c4", "fileRead")};
        assignActivityGroups(rows);

        QCOMPARE(rows.at(2).value("groupRole").toString(), QString());
        QCOMPARE(rows.at(2).value("groupKey").toString(), QString());
        // It splits the commands instead of joining either side.
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 2);
        QCOMPARE(rows.at(3).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(3).value("groupSize").toInt(), 2);
    }

    void summaryReportsFailuresAndRunningState() {
        QList<QVariantMap> rows{activity("c1", "fileRead", "turn-1", "failed"),
                                activity("c2", "fileRead"), activity("m1", "fileRead"),
                                activity("i1", "fileRead"),
                                activity("c3", "fileRead", "turn-1", "running")};
        assignActivityGroups(rows);

        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral("Read 5 files (1 failed)"));
        QCOMPARE(rows.at(0).value("groupFailed").toInt(), 1);
        QVERIFY(rows.at(0).value("groupRunning").toBool());
    }

    // T-91: while a group runs, its heading names the step it is on, worded as that row, and
    // follows each row that joins; once it ends, the heading counts all it did.
    void aRunningGroupNamesItsLatestStepThenEverything() {
        const auto titled = [](QVariantMap row, const QString& title) {
            row.insert("title", title);
            return row;
        };
        auto mcp = titled(activity("m1", "integration"), "Used github · list_issues");
        mcp.insert("activityFacts", QVariantMap{{"server", "github"}});
        auto mcp2 = mcp;
        mcp2.insert("messageKey", "m2");
        QList<QVariantMap> rows{text("u", "user"),
                                titled(activity("c1", "command"), "Ran git fetch"),
                                titled(activity("t1", "thought"), "Thought"),
                                mcp,
                                mcp2,
                                titled(activity("r1", "fileRead"), "Read AGENTS.md"),
                                titled(fileChange("e1", 3, 1), "Edited a.cpp"),
                                titled(activity("c2", "command", "turn-1", "running"),
                                       "Running git status --short --branch\n(and more)")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(1).value("groupRole").toString(), QStringLiteral("leader"));
        QVERIFY(rows.at(1).value("groupRunning").toBool());
        // One line, as the row's own title reads.
        QCOMPARE(rows.at(1).value("groupLatest").toString(),
                 QStringLiteral("Running git status --short --branch"));

        // A row joins: the heading follows it.
        rows.append(titled(activity("r2", "fileRead", "turn-1", "running"), "Reading README.md"));
        const auto changed = assignActivityGroups(rows, int(rows.size()) - 1, int(rows.size()) - 1);
        QVERIFY(changed.contains(1));
        QCOMPARE(rows.at(1).value("groupLatest").toString(), QStringLiteral("Reading README.md"));

        // The steps finish and the agent writes: the group has ended and counts everything,
        // naming the tool server with its count and leaving the thought out.
        rows[8] = titled(activity("r2", "fileRead"), "Read README.md");
        rows[7] = titled(activity("c2", "command"), "Ran git status --short --branch");
        rows.append(text("a", "assistant"));
        assignActivityGroups(rows);
        QVERIFY(!rows.at(1).value("groupRunning").toBool());
        QCOMPARE(rows.at(1).value("groupSummary").toString(),
                 QStringLiteral(
                     "Ran 2 commands, used github 2 times, read 2 files, edited a file +3 -1"));
    }

    void aFailedStepIsCountedOnTheWholeGroup() {
        QList<QVariantMap> rows{activity("c1", "command", "turn-1", "failed"),
                                activity("c2", "command"), activity("t1", "thought"),
                                activity("r1", "fileRead")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral("Ran 2 commands, read a file (1 failed)"));
        QCOMPARE(rows.at(0).value("groupFailed").toInt(), 1);
    }

    // A single step is no group: it shows as its own row, with nothing to name.
    void aSingleStepIsItsOwnRow() {
        QList<QVariantMap> rows{text("u", "user"), activity("c1", "command", "turn-1", "running"),
                                text("a", "assistant")};
        rows[1].insert("title", "Running make");
        assignActivityGroups(rows);
        QVERIFY(rows.at(1).value("groupRole").toString().isEmpty());
        QVERIFY(rows.at(1).value("groupLatest").toString().isEmpty());
    }

    // A group of thoughts alone still says what it was.
    void aGroupOfThoughtsAloneSaysSo() {
        QList<QVariantMap> rows{activity("t1", "thought"), activity("t2", "thought")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSummary").toString(), QStringLiteral("Thought"));
    }

    void genericCommandsUseTheirExecutable_data() {
        QTest::addColumn<QString>("command");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<bool>("completed");
        QTest::newRow("plain") << QStringLiteral("cmake -S . -B build")
                               << QStringLiteral("Running cmake") << false;
        QTest::newRow("quoted-path") << QStringLiteral("'/opt/Build Tools/cmake' -S .")
                                     << QStringLiteral("Running cmake") << false;
        QTest::newRow("assignment") << QStringLiteral("BUILD_MODE='fast path' ninja -C build")
                                    << QStringLiteral("Running ninja") << false;
        QTest::newRow("codex-running")
            << QStringLiteral("/bin/zsh -lc 'npm test'") << QStringLiteral("Running npm") << false;
        QTest::newRow("codex-completed")
            << QStringLiteral("/bin/zsh -lc 'npm test'") << QStringLiteral("Ran npm") << true;
        QTest::newRow("shell-with-quoted-executable")
            << QStringLiteral("/bin/zsh -lc \"'/opt/Build Tools/cmake'\"")
            << QStringLiteral("Running cmake") << false;
        QTest::newRow("shell-c-with-cd") << QStringLiteral("/bin/bash -c \"cd 'some dir' && make\"")
                                         << QStringLiteral("Running make") << false;
        QTest::newRow("leading-cd")
            << QStringLiteral("cd build && make") << QStringLiteral("Running make") << false;
        QTest::newRow("shell-command-group")
            << QStringLiteral("(cd pkg; make)") << QStringLiteral("Running make") << false;
        QTest::newRow("standalone-cd")
            << QStringLiteral("cd pkg") << QStringLiteral("Running cd") << false;
        QTest::newRow("non-shell-c")
            << QStringLiteral("python -c 'print(1)'") << QStringLiteral("Running python") << false;
        QTest::newRow("named-command") << QStringLiteral("/bin/zsh -lc 'git status --short'")
                                       << QStringLiteral("Checking Git status") << false;
        QTest::newRow("named-command-after-cd")
            << QStringLiteral("cd build && ctest") << QStringLiteral("Running tests") << false;
        // Claude names a Bash call before its input arrives: no program yet.
        QTest::newRow("tool-placeholder")
            << QStringLiteral("Bash") << QStringLiteral("Running a command") << false;
    }

    void genericCommandsUseTheirExecutable() {
        QFETCH(QString, command);
        QFETCH(QString, expected);
        QFETCH(bool, completed);
        QJsonObject item{{"type", "commandExecution"},
                         {"id", "cmd"},
                         {"command", command},
                         {"status", completed ? "completed" : "inProgress"}};
        if (command == QStringLiteral("Bash"))
            item.insert("tool", "Bash");
        QCOMPARE(activityGroupLatest(activityMessage(item, completed)), expected);
        const QJsonObject summary{
            {"item_id", "activity-group:4"},
            {"group_id", "4"},
            {"count", 1},
            {"running_count", completed ? 0 : 1},
            {"latest", QJsonObject{{"item", item}, {"completed", completed}}}};
        QCOMPARE(daemonActivityGroupMessage(summary, 2).value("groupLatest").toString(), expected);
    }

    // A running group's heading is the step it is on, in the agent's own words when it gave
    // them: each new command renames it, so a long run never reads as one stuck step.
    void aGroupHeadingFollowsEachCommandsDescription() {
        const auto step = [](const QString& id, const QString& command, const QString& description,
                             bool completed) {
            return activityMessage(QJsonObject{{"type", "commandExecution"},
                                               {"id", id},
                                               {"command", command},
                                               {"description", description},
                                               {"status", completed ? "completed" : "inProgress"}},
                                   completed);
        };
        QCOMPARE(activityGroupLatest(step("c1", "mkdir -p deploy && cat > deploy/a.yaml",
                                          "Write access, database and service manifests", false)),
                 QStringLiteral("Write access, database and service manifests"));
        QCOMPARE(activityGroupLatest(step("c2", "cat > deploy/web.yaml",
                                          "Write web/worker workloads and migration Job manifests",
                                          true)),
                 QStringLiteral("Write web/worker workloads and migration Job manifests"));
        QList<QVariantMap> rows{
            activity("r1", "fileRead"),
            step("c1", "mkdir -p deploy", "Write access, database and service manifests", true),
            step("c2", "cat > deploy/web.yaml",
                 "Write web/worker workloads and migration Job manifests", false)};
        for (QVariantMap& row : rows)
            row.insert("turnId", "turn-1");
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupLatest").toString(),
                 QStringLiteral("Write web/worker workloads and migration Job manifests"));
        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral("Read a file, ran 2 commands"));
    }

    void aDaemonGroupNamesTheNewestThought() {
        const QJsonObject item{
            {"type", "reasoning"}, {"id", "thought"}, {"summary", "Private reasoning"}};
        QJsonObject summary{
            {"item_id", "activity-group:4"},
            {"group_id", "4"},
            {"count", 2},
            {"running_count", 1},
            {"families", QJsonArray{QJsonObject{{"family", "read"}, {"count", 1}},
                                    QJsonObject{{"family", "thought"}, {"count", 1}}}},
            {"latest", QJsonObject{{"item", item}, {"completed", false}}}};
        const auto running = daemonActivityGroupMessage(summary, 2);
        QCOMPARE(running.value("groupLatest").toString(), QStringLiteral("Thinking"));

        summary.insert("latest", QJsonObject{{"item", item}, {"completed", true}});
        summary.insert("running_count", 0);
        const auto finished = daemonActivityGroupMessage(summary, 2);
        QCOMPARE(finished.value("groupLatest").toString(), QStringLiteral("Thought"));
        QCOMPARE(finished.value("groupSummary").toString(), QStringLiteral("Read a file"));
    }

    // The daemon's summary carries its last step's item; the heading words it as that row.
    void aDaemonGroupNamesItsLatestStep() {
        const QJsonObject running{
            {"item_id", "activity-group:4"},
            {"group_id", "4"},
            {"count", 3},
            {"running_count", 1},
            {"families", QJsonArray{QJsonObject{{"family", "command"}, {"count", 2}},
                                    QJsonObject{{"family", "tool:github"}, {"count", 1}}}},
            {"latest", QJsonObject{{"item", QJsonObject{{"type", "commandExecution"},
                                                        {"id", "cmd-2"},
                                                        {"command", "git status --short --branch"},
                                                        {"status", "inProgress"}}},
                                   {"completed", false}}}};
        const auto row = daemonActivityGroupMessage(running, 2);
        QVERIFY(row.value("groupRunning").toBool());
        // Worded as the step's own row reads, here the command's description.
        const auto step =
            activityMessage(running.value("latest").toObject().value("item").toObject(), false);
        QVERIFY(!step.value("title").toString().isEmpty());
        QCOMPARE(row.value("groupLatest").toString(), step.value("title").toString());
        QCOMPARE(row.value("groupSummary").toString(),
                 QStringLiteral("Ran 2 commands, used github"));

        auto tool = running;
        tool.insert("latest", QJsonObject{{"item", QJsonObject{{"type", "mcpToolCall"},
                                                               {"id", "mcp-1"},
                                                               {"server", "github"},
                                                               {"tool", "list_issues"},
                                                               {"status", "inProgress"}}},
                                          {"completed", false}});
        QVERIFY2(daemonActivityGroupMessage(tool, 2)
                     .value("groupLatest")
                     .toString()
                     .startsWith(QStringLiteral("Using github")),
                 qPrintable(daemonActivityGroupMessage(tool, 2).value("groupLatest").toString()));

        // A one-step daemon group names its step too, and an older daemon sends no step.
        auto single = running;
        single.insert("count", 1);
        single.insert("families", QJsonArray{QJsonObject{{"family", "command"}, {"count", 1}}});
        QCOMPARE(daemonActivityGroupMessage(single, 2).value("groupLatest").toString(),
                 step.value("title").toString());
        auto older = running;
        older.remove("latest");
        QVERIFY(daemonActivityGroupMessage(older, 2).value("groupLatest").toString().isEmpty());

        // Ended: the whole group, failures kept.
        auto ended = running;
        ended.insert("running_count", 0);
        ended.insert("failed_count", 1);
        const auto settled = daemonActivityGroupMessage(ended, 2);
        QVERIFY(!settled.value("groupRunning").toBool());
        QCOMPARE(settled.value("groupSummary").toString(),
                 QStringLiteral("Ran 2 commands, used github (1 failed)"));
    }

    void recomputingUnchangedRowsReportsNoChanges() {
        QList<QVariantMap> rows{activity("c1", "fileRead"), activity("c2", "fileRead")};
        QVERIFY(!assignActivityGroups(rows).isEmpty());
        QVERIFY(assignActivityGroups(rows).isEmpty());

        rows.append(activity("c3", "fileRead"));
        const QList<int> changed = assignActivityGroups(rows);
        // The leader's summary and the new member change; the existing member does not.
        QCOMPARE(changed, QList<int>({0, 2}));
        QCOMPARE(rows.at(0).value("groupSummary").toString(), QStringLiteral("Read 3 files"));
    }

    void rangedRecomputeTouchesOnlyTheAffectedRun() {
        QList<QVariantMap> rows{activity("a1", "fileRead"), activity("a2", "fileRead"),
                                text("answer", "final"), activity("b1", "fileRead"),
                                activity("b2", "fileRead", "turn-1", "running")};
        assignActivityGroups(rows);
        QVERIFY(rows.at(4).value("groupRunning").toBool());
        QVERIFY(!rows.at(0).value("groupRunning").toBool());

        rows[4].insert("status", "completed");
        rows[4].insert("running", false);
        // Only the second run (leader + member) changes; the first run is outside the range.
        QCOMPARE(assignActivityGroups(rows, 4, 4), QList<int>({3, 4}));
        QVERIFY(!rows.at(3).value("groupRunning").toBool());

        rows.removeLast();
        QCOMPARE(assignActivityGroups(rows, 3, 3), QList<int>({3}));
        QCOMPARE(rows.at(3).value("groupRole").toString(), QString());
    }

    void groupKeySurvivesLeaderChanges() {
        QList<QVariantMap> rows{activity("c2", "fileRead"), activity("c3", "fileRead"),
                                activity("c4", "fileRead")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupKey").toString(), QStringLiteral("c2"));

        // Prepending older same-turn activity changes the leader, not the identity.
        rows.prepend(activity("c1", "fileRead"));
        assignActivityGroups(rows, 0, 1);
        QCOMPARE(rows.at(0).value("groupRole").toString(), QStringLiteral("leader"));
        for (const QVariantMap& row : rows)
            QCOMPARE(row.value("groupKey").toString(), QStringLiteral("c2"));
        QCOMPARE(rows.at(3).value("groupLeaderKey").toString(), QStringLiteral("c1"));

        // Trimming the leader (and the original first row) from the front keeps it too.
        rows.removeFirst();
        rows.removeFirst();
        assignActivityGroups(rows, 0, 0);
        QCOMPARE(rows.at(0).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(0).value("groupKey").toString(), QStringLiteral("c2"));
        QCOMPARE(rows.at(1).value("groupLeaderKey").toString(), QStringLiteral("c3"));

        // Back trims keep it; a run reduced to one row is ungrouped.
        rows.append(activity("c5", "fileRead"));
        assignActivityGroups(rows, 2, 2);
        rows.removeLast();
        assignActivityGroups(rows, 1, 1);
        QCOMPARE(rows.at(1).value("groupKey").toString(), QStringLiteral("c2"));
        rows.removeLast();
        assignActivityGroups(rows, 0, 0);
        QCOMPARE(rows.at(0).value("groupKey").toString(), QString());
        QVERIFY(!rows.at(0).contains("groupLeaderKey"));
    }

    void splitRunKeepsKeyOnFirstPart() {
        QList<QVariantMap> rows{activity("a1", "fileRead"), activity("a2", "fileRead"),
                                activity("a3", "fileRead"), activity("a4", "fileRead"),
                                activity("a5", "fileRead")};
        assignActivityGroups(rows);
        rows[2] = text("a3", "commentary");
        assignActivityGroups(rows, 2, 2);
        QCOMPARE(rows.at(0).value("groupKey").toString(), QStringLiteral("a1"));
        // The second part cannot share the identity (its expansion state is separate).
        QCOMPARE(rows.at(3).value("groupKey").toString(), QStringLiteral("a4"));
        QCOMPARE(rows.at(4).value("groupKey").toString(), QStringLiteral("a4"));
    }

    void commandsSearchesAndToolCallsCollapseWithFileSteps() {
        QList<QVariantMap> rows{activity("c1", "command"),          activity("c2", "command"),
                                activity("b1", "faifocodeBrowser"), activity("s1", "webSearch"),
                                activity("r1", "fileRead"),         activity("g1", "generic")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 6);
        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral("Ran 2 commands, used faifocode_browser, searched the web, read a "
                                "file, used a tool"));
    }

    // As in the mock, MCP tool calls, image steps, waits and subagents stay in the group, and
    // its line names each server with its count (T-91): "Used faifocode_browser 2 times, …".
    void toolServersImagesAndWaitsCollapseIntoTheGroup() {
        const auto served = [](const QString& key, const QString& subtype, const QString& server) {
            auto row = activity(key, subtype);
            row.insert("activityFacts", QVariantMap{{"server", server}});
            return row;
        };
        QList<QVariantMap> rows{served("b1", "faifocodeBrowser", "faifocode_browser"),
                                served("b2", "faifocodeBrowser", "faifocode_browser"),
                                served("m1", "integration", "node_repl"),
                                served("m2", "integration", "node_repl"),
                                activity("w1", "webSearch"),
                                activity("v1", "imageView"),
                                activity("i1", "imageGeneration"),
                                activity("z1", "wait"),
                                activity("a1", "collaboration")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupRole").toString(), QStringLiteral("leader"));
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 9);
        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral(
                     "Used faifocode_browser 2 times, used node_repl 2 times, searched the web, "
                     "viewed an image, generated an image, waited, used a subagent"));
    }

    void groupsUseTheMocksWording() {
        // "Read 4 files, listed 1 folder" and "Searched the web, loaded tools, used a
        // skill": reads count files, Codex listings count folders, and text-only steps group.
        auto listing = activity("l1", "fileSearch");
        listing.insert("activityFacts", QVariantMap{{"listedFolders", 1}});
        QList<QVariantMap> rows{
            activity("r1", "fileRead"),  activity("r2", "fileRead"), listing,
            activity("w1", "webSearch"), activity("f1", "webFetch"), activity("t1", "toolsLoaded"),
            activity("s1", "skill"),     activity("m1", "monitor"),  activity("x1", "taskStopped")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 9);
        QCOMPARE(
            rows.at(0).value("groupSummary").toString(),
            QStringLiteral("Read 2 files, listed 1 folder, searched the web, fetched a "
                           "page, loaded tools, used a skill, waited, stopped a background task"));
        QCOMPARE(daemonActivityGroupMessage(
                     {{"item_id", "activity-group:3"},
                      {"group_id", "3"},
                      {"families", QJsonArray{QJsonObject{{"family", "read"}, {"count", 4}},
                                              QJsonObject{{"family", "list"}, {"count", 2}},
                                              QJsonObject{{"family", "skill"}, {"count", 1}}}}},
                     1)
                     .value("groupSummary")
                     .toString(),
                 QStringLiteral("Read 4 files, listed 2 folders, used a skill"));
        // "list:2" is one command that listed two folders: "ls src && ls tests".
        QCOMPARE(daemonActivityGroupMessage(
                     {{"item_id", "activity-group:4"},
                      {"group_id", "4"},
                      {"families", QJsonArray{QJsonObject{{"family", "list"}, {"count", 1}},
                                              QJsonObject{{"family", "list:2"}, {"count", 1}},
                                              QJsonObject{{"family", "command"}, {"count", 1}}}}},
                     1)
                     .value("groupSummary")
                     .toString(),
                 QStringLiteral("Listed 3 folders, ran a command"));
    }

    void summaryFactsSurviveTheProjectionAndTheModel() {
        // Rows reach the grouping after the projection and the model moved details out; the
        // server, the agents and the listing must still read in the group line.
        const auto completed = [](qint64 cursor, const QJsonObject& item) {
            return QJsonObject{
                {"cursor", cursor},
                {"turn_sequence", 1},
                {"event_type", "item.completed"},
                {"payload", QJsonObject{{"item_id", item.value("id")}, {"item", item}}}};
        };
        const QJsonArray events{
            completed(1, {{"id", "repl"},
                          {"type", "mcpToolCall"},
                          {"server", "node_repl"},
                          {"tool", "js"},
                          {"status", "completed"}}),
            completed(2, {{"id", "spawn"},
                          {"type", "collabAgentToolCall"},
                          {"tool", "spawnAgent"},
                          {"receiverThreadIds", QJsonArray{"agent-1"}},
                          {"status", "completed"}}),
            completed(3, {{"id", "wait"},
                          {"type", "collabAgentToolCall"},
                          {"tool", "wait"},
                          {"receiverThreadIds", QJsonArray{"agent-1"}},
                          {"status", "completed"}}),
            completed(4, {{"id", "ls"},
                          {"type", "commandExecution"},
                          {"command", "ls src"},
                          {"exitCode", 0},
                          {"status", "completed"},
                          {"commandActions",
                           QJsonArray{QJsonObject{{"type", "listFiles"}, {"path", "src"}}}}})};
        faifocode::AgentMessageModel model;
        model.reset(daemonWindowMessages({{"events", events}}));
        QCOMPARE(model.get(0).value("groupSize").toInt(), 4);
        QCOMPARE(model.get(0).value("groupSummary").toString(),
                 QStringLiteral("Used node_repl, used a subagent, listed 1 folder"));
    }

    void thoughtsCollapseWithTheirSteps() {
        // A thought is a step of the group it starts, but not one the line counts (T-91).
        QList<QVariantMap> rows{activity("t1", "thought"), activity("r1", "fileRead"),
                                activity("r2", "fileRead")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 3);
        QCOMPARE(rows.at(0).value("groupSummary").toString(), QStringLiteral("Read 2 files"));
    }

    void subagentsCollapseWithCommands() {
        // The mock's Cursor turn: "Ran 3 commands, used a subagent".
        QList<QVariantMap> rows{activity("c1", "command"), activity("c2", "command"),
                                activity("s1", "subAgent"), activity("c3", "command")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 4);
        QCOMPARE(rows.at(0).value("groupSummary").toString(),
                 QStringLiteral("Ran 3 commands, used a subagent"));
    }

    void collaborationStepsCountDistinctAgents() {
        // Spawning and waiting on one agent is one subagent, as the formatter's rows carry it.
        const auto step = [](const QString& id, const QString& tool, const QString& receiver) {
            auto row = activityMessage({{"id", id},
                                        {"type", "collabAgentToolCall"},
                                        {"tool", tool},
                                        {"status", "completed"},
                                        {"receiverThreadIds", QJsonArray{receiver}}},
                                       true);
            row.insert("messageKey", id);
            row.insert("turnId", "turn-1");
            return row;
        };
        QList<QVariantMap> rows{step("s1", "spawnAgent", "same-agent"),
                                step("w1", "wait", "same-agent")};
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSize").toInt(), 2);
        QCOMPARE(rows.at(0).value("groupSummary").toString(), QStringLiteral("Used a subagent"));
        rows.append(step("s2", "spawnAgent", "other-agent"));
        assignActivityGroups(rows);
        QCOMPARE(rows.at(0).value("groupSummary").toString(), QStringLiteral("Used 2 subagents"));
    }

    void unknownRowsAndQuestionsRemainIndividuallyVisible() {
        QList<QVariantMap> rows{activity("c1", "command"), activity("u1", "futureTool"),
                                activity("c2", "command"), activity("q1", "question"),
                                activity("c3", "command")};
        assignActivityGroups(rows);
        for (const auto& row : rows)
            QVERIFY(row.value("groupRole").toString().isEmpty());
    }

    void browserStepsWithoutImagesCollapse_data() {
        QTest::addColumn<QString>("tool");
        for (const char* tool : {"browser_open", "browser_observe", "browser_act", "browser_wait",
                                 "browser_logs", "browser_network", "browser_inspect",
                                 "browser_create_session", "browser_close_session"})
            QTest::newRow(tool) << QString::fromLatin1(tool);
    }

    void browserStepsWithoutImagesCollapse() {
        QFETCH(QString, tool);
        const QJsonObject item{{"id", "step"},
                               {"type", "mcpToolCall"},
                               {"server", "faifocode_browser"},
                               {"tool", tool}};
        for (const bool completed : {false, true}) {
            auto step = activityMessage(item, completed);
            step.insert("turnId", "turn-1");
            QList<QVariantMap> rows{activity("before", "faifocodeBrowser"), step,
                                    activity("after", "faifocodeBrowser")};
            assignActivityGroups(rows);
            QCOMPARE(rows.at(0).value("groupSummary").toString(), "Used faifocode_browser 3 times");
            QCOMPARE(rows.at(0).value("groupSize").toInt(), 3);
            QCOMPARE(rows.at(1).value("groupRole").toString(), "member");
            QCOMPARE(rows.at(0).value("groupRunning").toBool(), !completed);
        }
    }

    void captureAndComparisonAreBrowserSteps_data() {
        QTest::addColumn<QString>("tool");
        QTest::newRow("capture") << QStringLiteral("browser_capture");
        QTest::newRow("compare") << QStringLiteral("visual_compare");
    }

    // As in the mock (a browser group with its Captured step),
    // a capture or comparison is a step of its group; the open group shows its image.
    void captureAndComparisonAreBrowserSteps() {
        QFETCH(QString, tool);
        auto capture = activityMessage({{"id", "capture"},
                                        {"type", "mcpToolCall"},
                                        {"server", "faifocode_browser"},
                                        {"tool", tool}},
                                       false);
        capture.insert("turnId", "turn-1");
        for (const char* event : {"browser.screenshot", "browser.observe", "browser.compare"}) {
            auto evidence = activity("evidence", "faifocodeBrowser");
            evidence.insert("eventType", event);
            evidence.insert("images", QVariantList{"faifocode-media-unavailable:0"});
            QList<QVariantMap> rows{activity("before", "faifocodeBrowser"), capture,
                                    activity("middle", "faifocodeBrowser"), evidence,
                                    activity("after", "faifocodeBrowser")};
            assignActivityGroups(rows);
            QCOMPARE(rows.at(0).value("groupSize").toInt(), 5);
            for (const int member : {1, 2, 3, 4})
                QCOMPARE(rows.at(member).value("groupRole").toString(), "member");
        }
    }

    // A command keeps what the agent said it is for, to read above the command itself.
    void commandsCarryTheirDescription() {
        const auto row = activityMessage(QJsonObject{{"id", "c"},
                                                     {"type", "commandExecution"},
                                                     {"command", "ssh host uptime"},
                                                     {"description", "  Check the runner\n host "},
                                                     {"status", "completed"}},
                                         true);
        QCOMPARE(row.value("commandDescription").toString(),
                 QStringLiteral("Check the runner host"));
        QCOMPARE(row.value("command").toString(), QStringLiteral("ssh host uptime"));
    }

    // A trailing pager names no file. Reading its flag as one titled the row
    // "Read -20" where the reader expected a file name.
    void readerTitlesNeedAFileOperandRatherThanAFlag_data() {
        QTest::addColumn<QString>("command");
        QTest::addColumn<QString>("subtype");
        QTest::addColumn<QString>("title");
        QTest::newRow("pager at the end of a pipeline")
            << "grep -rn Reading modules | head -20" << "command" << QString();
        QTest::newRow("pager before another command")
            << "grep -rn Reading modules | head -20; echo done" << "command" << QString();
        QTest::newRow("pager inside a substitution")
            << "ps -o pid -p $(pgrep -f faifoengine | head -1) 2>&1" << "command" << QString();
        QTest::newRow("file after a count flag")
            << "head -8 modules/ai/src/agent/AgentSessionHistory.cpp" << "fileRead"
            << "Read: AgentSessionHistory.cpp";
        QTest::newRow("file after a valued flag")
            << "head -n 20 src/main.cpp" << "fileRead" << "Read: main.cpp";
        QTest::newRow("file with no flag") << "cat /tmp/out.txt" << "fileRead" << "Read: out.txt";
    }

    void readerTitlesNeedAFileOperandRatherThanAFlag() {
        QFETCH(QString, command);
        QFETCH(QString, subtype);
        QFETCH(QString, title);
        const auto row = commandMessage(command, QStringLiteral("completed"), QStringLiteral("c"));
        QCOMPARE(row.value("subtype").toString(), subtype);
        if (!title.isEmpty())
            QCOMPARE(row.value("title").toString(), title);
        else
            QCOMPARE(row.value("title").toString(), QStringLiteral("Ran: ") + command);
    }
};

QTEST_GUILESS_MAIN(TranscriptActivityGroupsTest)
#include "TranscriptActivityGroupsTest.moc"
