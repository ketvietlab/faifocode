// ADR 2026-12-21: what the host adds to a leader's context, measured part by part on one
// synthetic conversation: repeated instructions, Team digests, the tool schemas the host serves
// and images. It prints each number before it checks a bound, so the same file run on an older
// revision gives the figures to compare. No provider and no recorded transcript is used.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "agents/AgentMcpServer.h"
#include "runtime/TeamGit.h"

#include <QDirIterator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTest>
#include <QtEndian>

using namespace faifocode::daemon;

namespace {

void report(const char* part, const QJsonObject& numbers) {
    qInfo().noquote() << "context-budget" << part
                      << QJsonDocument(numbers).toJson(QJsonDocument::Compact);
}

qsizetype jsonBytes(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

// The patches of 32 pixels an image is billed as at a detail: `original` keeps up to 10,000,
// `high` up to 2,500. An estimate from the provider's published limits, not its own count.
qint64 patches(const int width, const int height, const QString& detail) {
    const qint64 whole = qint64((width + 31) / 32) * ((height + 31) / 32);
    return std::min<qint64>(whole, detail == QStringLiteral("high") ? 2500 : 10000);
}

// The head of a PNG is all the host reads of one: its kind and its size.
QString png(const QString& path, const quint32 width, const quint32 height) {
    QByteArray bytes("\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\0\0\0\0\0\x08\x02\0\0\0", 29);
    qToBigEndian(width, bytes.data() + 16);
    qToBigEndian(height, bytes.data() + 20);
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() ? path : QString{};
}

} // namespace

class LeaderContextBudgetTest final : public QObject {
    Q_OBJECT

  private:
    struct Leader final {
        agent_test::Fixture fixture;
        QString leader;
        QString developer;

        // In a repository the leader has a checkout and its turns carry the planning state.
        bool open(const bool inRepository = false, const bool planning = false) {
            if (!fixture.open(true))
                return false;
            QString path = fixture.directory.path();
            if (inRepository) {
                path = QDir(QFileInfo(path).canonicalFilePath()).filePath("repo");
                const auto git = [&path](const QStringList& arguments) {
                    return faifocode::daemon::team_git::output(path, arguments).has_value();
                };
                if (!QDir().mkpath(path) || !git({"init", "-q", "-b", "integration"}) ||
                    !git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                          "-c", "commit.gpgsign=false", "commit", "-qm", "seed", "--allow-empty"}))
                    return false;
            }
            const auto created = fixture.host->handleCommand(
                agent_test::request(
                    "team.create",
                    {{"repository", path},
                     {"name", "Synthetic"},
                     {"goal", "Measure the leader's context"},
                     {"integration_branch", "integration"},
                     {"planning", planning},
                     {"planning_mode", "pull_request"},
                     {"execution_policy", "full"},
                     {"risk_acknowledged", true},
                     {"plan",
                      QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}}),
                "desktop-test");
            for (const auto& value : created.value("team").toObject().value("members").toArray()) {
                const auto member = value.toObject();
                if (member.value("role") == "leader")
                    leader = member.value("session_id").toString();
                if (member.value("role") == "developer")
                    developer = member.value("session_id").toString();
            }
            // The team's opening message is a turn of its own, before what a test sends.
            return !leader.isEmpty() && !developer.isEmpty() &&
                   QTest::qWaitFor([this] { return fixture.count(leader, "turn.completed") > 0; },
                                   15000) &&
                   settled();
        }
        [[nodiscard]] qint64 revision() const {
            for (const StoredSession& session : fixture.journal->sessions())
                if (session.id == leader)
                    return session.contextRevision;
            return 0;
        }
        [[nodiscard]] bool idle(const QString& id) const {
            for (const StoredSession& session : fixture.journal->sessions())
                if (session.id == id)
                    return session.state == "ready" || session.state == "completed";
            return false;
        }
        bool settled() {
            return QTest::qWaitFor([this] { return idle(leader) && idle(developer); }, 15000);
        }
        // The text and image blocks of every turn the provider was given, in order.
        [[nodiscard]] QList<QJsonArray> inputs() const {
            QList<QJsonArray> result;
            for (const QByteArray& line : agent_test::logText(fixture.codexLog).split('\n'))
                if (line.startsWith("input:"))
                    result << QJsonDocument::fromJson(line.mid(6)).array();
            return result;
        }
        // The rules the leader's thread was started or resumed with.
        [[nodiscard]] QString instructions() const {
            QString found;
            for (const QByteArray& line : agent_test::logText(fixture.codexLog).split('\n')) {
                if (!line.startsWith("setup:"))
                    continue;
                const QString text = QJsonDocument::fromJson(line.mid(6))
                                         .object()
                                         .value("developerInstructions")
                                         .toString();
                if (text.contains("leader"))
                    found = text;
            }
            return found;
        }
    };

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
    }
    void cleanupTestCase() { qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT"); }

    // 40 turns of a leader in its own checkout, 30 of them started by a developer's message:
    // every byte that is not the message itself is the host's.
    void repeatedInstructions_data() {
        QTest::addColumn<bool>("planning");
        QTest::newRow("implementation") << false;
        QTest::newRow("planning open") << true;
    }
    void repeatedInstructions() {
        QFETCH(bool, planning);
        Leader run;
        QVERIFY(run.open(true, planning));
        // A conversation that left its first directory names its worktree in each turn.
        QVERIFY2(run.revision() > 1, qPrintable(QString::number(run.revision())));
        run.fixture.restart(true);
        const qsizetype before = run.inputs().size();
        qsizetype own = 0;
        for (int index = 0; index < 40; ++index) {
            const int turns = run.fixture.count(run.leader, "turn.completed");
            const QString body =
                QStringLiteral("Synthetic update %1 of the leader's day.").arg(index);
            own += body.toUtf8().size();
            if (index % 4 == 3) {
                // As a client does: the host prepares the leader's checkout, then takes the turn.
                QJsonObject started;
                QVERIFY2(
                    QTest::qWaitFor(
                        [&] {
                            started = run.fixture.host->handleCommand(
                                agent_test::request("session.start_turn",
                                                    {{"prompt", body},
                                                     {"expected_context_revision", run.revision()}},
                                                    run.leader, 1),
                                "desktop-test");
                            return started.value("error_code") != "team_checkout_preparing";
                        },
                        15000) &&
                        started.value("ok").toBool(),
                    qPrintable(agent_test::text(started)));
            } else {
                const auto sent =
                    run.fixture.agents(run.developer, "agents.send",
                                       {{"to", run.fixture.number(run.leader)}, {"text", body}});
                QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            }
            QVERIFY(QTest::qWaitFor(
                [&] {
                    return run.fixture.count(run.leader, "turn.completed") > turns &&
                           run.idle(run.leader);
                },
                15000));
        }
        qsizetype wake = 0;
        qsizetype context = 0;
        qsizetype planningState = 0;
        qsizetype envelope = 0;
        qsizetype once = 0;
        const auto turns = run.inputs();
        for (const auto& input : turns.first(before))
            for (const auto& value : input) {
                const QString text = value.toObject().value("text").toString();
                if (text.startsWith("[FaifoCode conversation context]"))
                    once += text.toUtf8().size();
            }
        QVERIFY(once > 0);
        const auto all = turns.mid(before);
        QCOMPARE(all.size(), 40);
        for (const auto& input : all)
            for (const auto& value : input) {
                const QString text = value.toObject().value("text").toString();
                const qsizetype bytes = text.toUtf8().size();
                if (text.contains("<faifocode_agent_turn>"))
                    wake += bytes;
                else if (text.startsWith("FaifoCode execution context"))
                    context += bytes;
                else if (text.contains("Synthetic update"))
                    envelope += bytes;
                else if (text.contains("lanning") || text.contains("plans are merged"))
                    planningState += bytes;
                else
                    QFAIL(qPrintable("Unknown text in the leader's turn: " + text));
            }
        envelope -= own;
        const qsizetype fixed = run.instructions().toUtf8().size();
        report("instructions", {{"turns", 40},
                                {"wake_bytes", wake},
                                {"execution_context_bytes", context},
                                {"planning_open", planning},
                                {"planning_bytes", planningState},
                                {"envelope_bytes", envelope},
                                {"per_turn_total_bytes", wake + context + planningState + envelope},
                                {"once_per_thread_bytes", fixed + once}});
        QVERIFY(wake > 0 && context > 0 && planningState > 0 && envelope > 0);
        // 30 wakes, 40 contexts, 40 planning states and 30 envelopes.
        QVERIFY2(wake <= 30 * 360, qPrintable(QString::number(wake)));
        QVERIFY2(envelope <= 30 * 420, qPrintable(QString::number(envelope)));
        QVERIFY2(planningState <= 40 * 200, qPrintable(QString::number(planningState)));
        QVERIFY2(context <= 40 * 240, qPrintable(QString::number(context)));
    }

    // A native compaction may be told after its turn completed, or while the next one runs. It may
    // have dropped the worktree notice, so the turn after it carries the whole notice again.
    void aLateCompactionSendsTheWholeNoticeAgain() {
        Leader run;
        QVERIFY(run.open(true));
        QVERIFY(run.revision() > 1);
        const auto notice = [&run](const QString& prompt) -> QString {
            const int turns = run.fixture.count(run.leader, "turn.completed");
            QJsonObject started;
            const bool ready = QTest::qWaitFor(
                [&] {
                    started = run.fixture.host->handleCommand(
                        agent_test::request(
                            "session.start_turn",
                            {{"prompt", prompt}, {"expected_context_revision", run.revision()}},
                            run.leader, 1),
                        "desktop-test");
                    return started.value("error_code") != "team_checkout_preparing";
                },
                15000);
            if (!ready || !started.value("ok").toBool() ||
                !QTest::qWaitFor(
                    [&] {
                        return run.fixture.count(run.leader, "turn.completed") > turns &&
                               run.idle(run.leader);
                    },
                    15000))
                return agent_test::text(started);
            const QJsonArray input = run.inputs().last();
            for (const auto& value : input) {
                const QString text = value.toObject().value("text").toString();
                if (text.startsWith("FaifoCode execution context"))
                    return text.contains("(unchanged)")          ? QStringLiteral("short")
                           : text.contains("Re-read the target") ? QStringLiteral("whole")
                                                                 : text;
            }
            return QStringLiteral("none");
        };
        const auto compactions = [&run] {
            int count = 0;
            for (const auto& payload : run.fixture.payloads(run.leader, "item.completed"))
                count += payload.value("item_type") == "contextCompaction" ? 1 : 0;
            return count;
        };
        (void)notice("First");
        QCOMPARE(notice("Second"), "short");
        QCOMPARE(notice("post-turn 10 native-late"), "short");
        QTRY_COMPARE(compactions(), 1);
        QCOMPARE(notice("After a late compaction"), "whole");
        QCOMPARE(notice("post-turn 10 native-previous"), "short");
        QCOMPARE(compactions(), 2);
        QCOMPARE(notice("After the previous turn's compaction"), "whole");
        QCOMPARE(notice("Last"), "short");
    }

    // 36 digests of four tasks: the notes, checks and moves of work that goes on, and one thing
    // that needs the leader in each.
    void digests() {
        QTemporaryDir directory;
        team_test::FakeHost host;
        for (const QString& id : {"lead", "dev1", "dev2", "dev3"})
            host.add(id);
        host.add("rev", "claude");
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        teams::TeamCoordinator coordinator(&journal, &host);
        coordinator.setQuietPeriod(60 * 60 * 1000);
        coordinator.load();
        const qint64 team = coordinator.create(team_test::standardTeam(), "user").teamId;
        QVERIFY(team > 0);
        QStringList tasks;
        for (int index = 0; index < 4; ++index) {
            QString id;
            QVERIFY(coordinator
                        .createTask(team,
                                    {.title = QStringLiteral("Synthetic task %1").arg(index),
                                     .lane = "Web",
                                     .criteria = {"Works"}},
                                    "lead", &id)
                        .ok());
            tasks << id;
        }
        host.messages.clear();
        const auto add = [&](const QString& kind, const QString& task, const QString& text,
                             const bool actionable = false, const QJsonObject& data = {}) {
            return journal
                .appendTeamUpdate({.teamId = team,
                                   .at = "2026-01-01T00:00:00.000Z",
                                   .actor = "dev1",
                                   .kind = kind,
                                   .taskId = task,
                                   .text = text,
                                   .data = data,
                                   .actionable = actionable})
                .has_value();
        };
        const QString prose =
            "ran the focused suites, fixed what they found and went on with the next step; the "
            "remaining checks are listed in the handoff note with their commands and results. ";
        for (int round = 0; round < 36; ++round) {
            for (int index = 0; index < tasks.size(); ++index) {
                const QString& id = tasks.at(index);
                for (int note = 0; note < 3; ++note)
                    QVERIFY(
                        add("note", id,
                            QStringLiteral("%1: Round %2, note %3: ").arg(id).arg(round).arg(note) +
                                prose + prose));
                for (int check = 0; check < 3; ++check) {
                    QVERIFY(
                        add("pull_request_checks", id,
                            QStringLiteral("%1: pull request checks changed.").arg(id), false,
                            {{"counts", QJsonObject{{"passed", check}, {"pending", 3 - check}}}}));
                    QVERIFY(add("workflow_run", id,
                                QStringLiteral("%1: workflow run %2 (attempt 1) is completed.")
                                    .arg(id)
                                    .arg(1000 + round * 10 + check)));
                }
                QVERIFY(add("met", id, QStringLiteral("%1 criterion 1 met.").arg(id)));
            }
            const QString& asking = tasks.at(round % tasks.size());
            QVERIFY(add("state", asking,
                        QStringLiteral("%1 in progress → blocked: Which endpoint for round %2?")
                            .arg(asking)
                            .arg(round),
                        true, {{"to", "blocked"}}));
            coordinator.memberTurnEnded("lead");
            QTRY_COMPARE(host.of("digest").size(), round + 1);
        }
        qsizetype total = 0;
        qsizetype largest = 0;
        int round = 0;
        for (const auto& digest : host.of("digest")) {
            const qsizetype bytes = digest.body.toUtf8().size();
            total += bytes;
            largest = std::max(largest, bytes);
            // Nothing that needs the leader is lost to the summary.
            QVERIFY2(
                digest.body.contains(QStringLiteral("Which endpoint for round %1?").arg(round++)),
                qPrintable(digest.body));
        }
        report("digests", {{"digests", 36}, {"total_bytes", total}, {"largest_bytes", largest}});
        QVERIFY2(largest <= 8192, qPrintable(QString::number(largest)));
        QVERIFY2(total <= 36 * 2600, qPrintable(QString::number(total)));
    }

    // The schemas FaifoCode serves. What a provider adds of its own, such as Codex's
    // `additional_tools`, is not the host's and is not measured here.
    //
    // ADR 0140 added team_task_cleanup for the leader and team_task_places for every role, about
    // 2,150 and 1,200 bytes. The leader had 630 bytes of room left and a reviewer 830, so those
    // two bounds went up by 2,000 and 500; a developer's did not have to. ADR 0106 later took the
    // work report from both members, which lowered their bounds.
    //
    // A developer got team_task_close (ADR 0134, 2026-12-29), about 1,000 bytes, so its bound went
    // up by 1,000.
    void toolSchemas_data() {
        QTest::addColumn<QString>("role");
        QTest::addColumn<int>("bound");
        QTest::newRow("leader") << "leader" << 36000;
        QTest::newRow("developer") << "developer" << 19000;
        QTest::newRow("reviewer") << "reviewer" << 15500;
        QTest::newRow("no team") << "" << 15500;
    }
    void toolSchemas() {
        QFETCH(QString, role);
        QFETCH(int, bound);
        const auto call = [&role](const QString& operation, const QJsonObject&) -> QJsonObject {
            if (operation == "daemon.hello")
                return {
                    {"managed_agent", QJsonObject{{"continue", true},
                                                  {"contexts", QJsonArray{"fresh", "fork"}},
                                                  {"isolation", QJsonArray{"none", "worktree"}}}}};
            if (role.isEmpty())
                return {{"ok", true}};
            return {{"ok", true},
                    {"team", QJsonObject{{"role", role}, {"planning_document_mode", true}}}};
        };
        const auto answer = agent_mcp::handleMessage(
            {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}, call, true, true);
        const auto tools = answer.value("result").toObject().value("tools").toArray();
        QVERIFY(!tools.isEmpty());
        qsizetype total = 0;
        qsizetype eager = 0;
        for (const auto& value : tools) {
            QJsonObject tool = value.toObject();
            const bool loaded =
                tool.take("_meta").toObject().value("anthropic/alwaysLoad").toBool();
            const qsizetype bytes = jsonBytes(tool);
            total += bytes;
            eager += loaded ? bytes : 0;
        }
        report("schema", {{"role", role},
                          {"tools", tools.size()},
                          {"listed_bytes", total},
                          {"always_loaded_bytes", eager}});
        QVERIFY2(total <= bound, qPrintable(QString::number(total)));
    }

    // A field a role may not use is not listed for it; every role keeps the way to the details.
    void eachRoleSeesTheFieldsItMayUse() {
        const auto fields = [](const QString& role, const QString& name) {
            const auto call = [&role](const QString&, const QJsonObject&) -> QJsonObject {
                return {{"ok", true},
                        {"team", QJsonObject{{"role", role}, {"planning_document_mode", true}}}};
            };
            const auto answer = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}, call);
            for (const auto& tool : answer.value("result").toObject().value("tools").toArray())
                if (tool.toObject().value("name") == name) {
                    const auto schema = tool.toObject().value("inputSchema").toObject();
                    return schema.value("properties").toObject().keys();
                }
            return QStringList{};
        };
        QCOMPARE(fields("leader", "team_task_update"),
                 QStringList({"branch_slug", "branch_type", "depends_on", "description", "note",
                              "planning_revision", "planning_round_id", "pull_request", "task_id",
                              "title"}));
        QCOMPARE(fields("developer", "team_task_update"),
                 QStringList({"head_commit", "met", "note", "pull_request", "question", "state",
                              "task_id"}));
        QVERIFY(fields("reviewer", "team_task_update").isEmpty());
        QVERIFY(fields("leader", "team_status").contains("updates_before"));
        QVERIFY(!fields("developer", "team_status").contains("updates_before"));
        QVERIFY(fields("leader", "team_task_places").contains("cleaned"));
        for (const auto* role : {"developer", "reviewer"})
            QCOMPARE(fields(role, "team_task_places"),
                     QStringList({"confirm", "places", "task_id", "withdraw"}));
        for (const auto* role : {"leader", "developer", "reviewer"})
            QVERIFY(fields(role, "team_tasks").contains("entry"));
    }

    // One screenshot larger than `high` keeps and one that is not, then a turn without images.
    void images() {
        Leader run;
        QVERIFY(run.open());
        const QString large = png(run.fixture.directory.filePath("large.png"), 3840, 2160);
        const QString small = png(run.fixture.directory.filePath("small.png"), 1280, 720);
        QVERIFY(!large.isEmpty() && !small.isEmpty());
        const auto send = [&run](const QJsonArray& input) {
            const int turns = run.fixture.count(run.leader, "turn.completed");
            const auto started = run.fixture.host->handleCommand(
                agent_test::request("session.start_turn",
                                    {{"prompt", "Synthetic look"}, {"input", input}}, run.leader,
                                    1),
                "desktop-test");
            return started.value("ok").toBool() &&
                   QTest::qWaitFor(
                       [&] {
                           return run.fixture.count(run.leader, "turn.completed") > turns &&
                                  run.idle(run.leader);
                       },
                       15000);
        };
        const QJsonObject text{{"type", "text"}, {"text", "Synthetic look"}};
        QVERIFY(send({text, QJsonObject{{"type", "localImage"}, {"path", large}},
                      QJsonObject{{"type", "localImage"}, {"path", small}}}));
        QVERIFY(send({text}));
        const auto all = run.inputs();
        QVERIFY(all.size() >= 2);
        const auto count = [](const QJsonArray& input, qint64* cost) {
            int images = 0;
            for (const auto& value : input) {
                const auto block = value.toObject();
                if (block.value("type") != "localImage" && block.value("type") != "image")
                    continue;
                ++images;
                const bool first = images == 1;
                *cost += patches(first ? 3840 : 1280, first ? 2160 : 720,
                                 block.value("detail").toString("original"));
            }
            return images;
        };
        qint64 cost = 0;
        qint64 later = 0;
        QCOMPARE(count(all.at(all.size() - 2), &cost), 2);
        QCOMPARE(count(all.last(), &later), 0);
        report("images",
               {{"images", 2}, {"estimated_patches", cost}, {"next_turn_patches", later}});
        QVERIFY2(cost <= 2500 + 920, qPrintable(QString::number(cost)));
        // The smaller image loses nothing; the larger one says where its original is.
        const QString last = all.at(all.size() - 2).last().toObject().value("text").toString();
        QVERIFY2(last.contains("image 1 (3840x2160): "), qPrintable(last));
        QVERIFY2(!last.contains("image 2"), qPrintable(last));
        const QString original = last.section(": ", -1);
        QFile stored(original);
        QFile sent(large);
        QVERIFY2(stored.open(QIODevice::ReadOnly) && sent.open(QIODevice::ReadOnly),
                 qPrintable(original));
        QCOMPARE(stored.readAll(), sent.readAll());
        // The user's message keeps the whole image, by reference and without the path.
        const auto messages = run.fixture.payloads(run.leader, "user.message");
        const auto shown = messages.at(messages.size() - 2);
        QCOMPARE(shown.value("images").toArray().size(), 2);
        QVERIFY(!agent_test::text(shown).contains("scaled down"));
        QVERIFY(!agent_test::text(shown).contains(original));
    }

    // An image whose sender asked for its original stays whole, a value the provider would
    // refuse is replaced, and only a Codex leader's images are touched.
    void imageDetailFollowsTheSenderTheRoleAndTheProvider() {
        Leader run;
        QVERIFY(run.open());
        const QString large = png(run.fixture.directory.filePath("large.png"), 3840, 2160);
        const auto image = [&large](const QString& detail) {
            QJsonObject block{{"type", "localImage"}, {"path", large}};
            if (!detail.isEmpty())
                block.insert("detail", detail);
            return block;
        };
        const auto send = [&](const QString& session, const QJsonObject& block,
                              const QJsonObject& options = {}) {
            const int turns = run.fixture.count(session, "turn.completed");
            QJsonObject payload{
                {"prompt", "Look"},
                {"input", QJsonArray{QJsonObject{{"type", "text"}, {"text", "Look"}}, block}}};
            if (!options.isEmpty())
                payload.insert("options", options);
            const auto started = run.fixture.host->handleCommand(
                agent_test::request("session.start_turn", payload, session, 1), "desktop-test");
            if (!started.value("ok").toBool() ||
                !QTest::qWaitFor(
                    [&] {
                        return run.fixture.count(session, "turn.completed") > turns &&
                               run.idle(session);
                    },
                    15000))
                return QJsonArray{agent_test::text(started)};
            return run.inputs().last();
        };
        const auto detailOf = [](const QJsonArray& input) {
            for (const auto& value : input)
                if (value.toObject().value("type") == "localImage")
                    return value.toObject().value("detail").toString("none");
            return QString("no image");
        };
        const auto scaled = [](const QJsonArray& input) {
            return QJsonDocument(input).toJson().contains("scaled down");
        };
        const auto original = send(run.leader, image("original"));
        QCOMPARE(detailOf(original), "original");
        QVERIFY(!scaled(original));
        const auto unknown = send(run.leader, image("huge"));
        QCOMPARE(detailOf(unknown), "high");
        QVERIFY(scaled(unknown));
        const auto developer = send(run.developer, image({}));
        QCOMPARE(detailOf(developer), "none");
        QVERIFY(!scaled(developer));

        // A steer takes the bytes with it, at the same detail.
        QVERIFY(run.fixture.host
                    ->handleCommand(agent_test::request("session.start_turn", {{"prompt", "hang"}},
                                                        run.leader, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_VERIFY(run.fixture.count(run.leader, "turn.started") > 0 && !run.idle(run.leader));
        QTRY_VERIFY(
            run.fixture.host
                ->handleCommand(
                    agent_test::request(
                        "session.steer",
                        {{"prompt", "Look"},
                         {"input",
                          QJsonArray{QJsonObject{{"type", "text"}, {"text", "Look"}}, image({})}}},
                        run.leader, 1),
                    "desktop-test")
                .value("ok")
                .toBool());
        QTRY_VERIFY(agent_test::logText(run.fixture.codexLog).contains("steer-input:"));
        QJsonArray steered;
        for (const QByteArray& line : agent_test::logText(run.fixture.codexLog).split('\n'))
            if (line.startsWith("steer-input:"))
                steered = QJsonDocument::fromJson(line.mid(12)).array();
        QCOMPARE(steered.at(1).toObject().value("type").toString(), "image");
        QCOMPARE(steered.at(1).toObject().value("detail").toString(), "high");
        QVERIFY(steered.at(1).toObject().value("url").toString().startsWith("data:image/png"));
        QVERIFY(scaled(steered));
    }

    // An image the host cannot offer again, inline, past the fifth or not one the store takes,
    // keeps its original detail; the others are still scaled, each named by its own place.
    void anImageWithoutAStoredOriginalStaysWhole() {
        Leader run;
        QVERIFY(run.open());
        const QDir directory(run.fixture.directory.path());
        const QString large = png(directory.filePath("large.png"), 3840, 2160);
        QFile source(large);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QString url = "data:image/png;base64," + source.readAll().toBase64();
        QFile unknown(directory.filePath("unknown.jpg"));
        QVERIFY(unknown.open(QIODevice::WriteOnly) && unknown.write("no image") > 0);
        unknown.close();
        const auto local = [](const QString& path) {
            return QJsonObject{{"type", "localImage"}, {"path", path}};
        };
        const auto send = [&run](const QJsonArray& images) {
            const int turns = run.fixture.count(run.leader, "turn.completed");
            QJsonArray input{QJsonObject{{"type", "text"}, {"text", "Look"}}};
            for (const auto& image : images)
                input.append(image);
            const auto started = run.fixture.host->handleCommand(
                agent_test::request("session.start_turn", {{"prompt", "Look"}, {"input", input}},
                                    run.leader, 1),
                "desktop-test");
            if (!started.value("ok").toBool() ||
                !QTest::qWaitFor(
                    [&] {
                        return run.fixture.count(run.leader, "turn.completed") > turns &&
                               run.idle(run.leader);
                    },
                    15000))
                return QJsonArray{agent_test::text(started)};
            return run.inputs().last();
        };
        const auto details = [](const QJsonArray& input) {
            QStringList result;
            for (const auto& value : input)
                if (value.toObject().value("type").toString().endsWith("mage"))
                    result << value.toObject().value("detail").toString("none");
            return result;
        };
        const auto mixed = send({QJsonObject{{"type", "image"}, {"url", url}},
                                 local(unknown.fileName()), local(large)});
        QCOMPARE(details(mixed), QStringList({"original", "original", "high"}));
        const QString note = mixed.last().toObject().value("text").toString();
        QVERIFY2(note.contains("image 3 (3840x2160): "), qPrintable(note));
        QVERIFY2(!note.contains("image 1 ") && !note.contains("image 2 "), qPrintable(note));

        QJsonArray many;
        for (int index = 0; index < 6; ++index)
            many.append(local(
                png(directory.filePath(QStringLiteral("%1.png").arg(index)), 3000 + index, 2160)));
        const auto six = send(many);
        QCOMPARE(details(six), QStringList({"high", "high", "high", "high", "high", "original"}));
        const QString named = six.last().toObject().value("text").toString();
        QVERIFY2(named.contains("image 5 (3004x2160): ") && !named.contains("image 6 "),
                 qPrintable(named));
    }

    // A leader that changes provider hands over a transcript that names its images; no image is
    // sent again, and the new provider gets no Codex setting.
    void aProviderChangeResendsNoImage() {
        Leader run;
        QVERIFY(run.open());
        const QString large = png(run.fixture.directory.filePath("large.png"), 3840, 2160);
        const auto turn = [&](const QJsonObject& payload) {
            const int turns = run.fixture.count(run.leader, "turn.completed");
            const auto started = run.fixture.host->handleCommand(
                agent_test::request("session.start_turn", payload, run.leader, 1), "desktop-test");
            return started.value("ok").toBool() &&
                   QTest::qWaitFor(
                       [&] {
                           return run.fixture.count(run.leader, "turn.completed") > turns &&
                                  run.idle(run.leader);
                       },
                       15000);
        };
        QVERIFY(
            turn({{"prompt", "Look"},
                  {"input", QJsonArray{QJsonObject{{"type", "text"}, {"text", "Look"}},
                                       QJsonObject{{"type", "localImage"}, {"path", large}}}}}));
        const QJsonObject claude{{"provider", "claude"}, {"permission", "workspace-write"}};
        QVERIFY(turn({{"prompt", "Go on"}, {"options", claude}}));
        const QByteArray log = agent_test::logText(run.fixture.claudeLog);
        QVERIFY(log.contains("Go on"));
        QVERIFY(!log.contains(large.toUtf8()));
        QVERIFY(!log.contains("base64"));
        QVERIFY(!log.contains("scaled down"));
        // The transcript it is pointed at names the image and where the original is kept.
        QString transcript;
        QDirIterator files(run.fixture.directory.path(), {"*.md"}, QDir::Files,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            if (file.open(QIODevice::ReadOnly))
                transcript += QString::fromUtf8(file.readAll());
        }
        const auto named =
            QRegularExpression(
                "Attached image:\\*\\* large\\.png \\(3840x2160\\), stored at (.+)\n")
                .match(transcript);
        QVERIFY2(named.hasMatch(), qPrintable(transcript));
        QVERIFY(QFileInfo(named.captured(1)).isFile());
    }
};

QTEST_GUILESS_MAIN(LeaderContextBudgetTest)
#include "LeaderContextBudgetTest.moc"
