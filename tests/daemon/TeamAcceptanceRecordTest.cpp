// ADR 0134: the stored acceptance of a Ready task. Who may record one, exactly which fields of
// the task and the team it covers, how a record of an earlier daemon is read, and that a missing,
// unknown or altered record blocks. No provider quota.
//
// fixtures/team-acceptance-v1-*.json are team documents an earlier daemon wrote (see
// team-acceptance-v1.md there); this test never makes a version 1 record itself.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamRoutingEvidence.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

// What a key of the stored task or team is to an acceptance.
enum class Bound {
    Kept,    // in the digest: changing it withdraws the acceptance
    Checked, // not in the digest: valid() reads it as it is now
    Dropped, // neither
};

const QHash<QString, Bound>& taskKeys() {
    using enum Bound;
    static const QHash<QString, Bound> keys{
        {"id", Kept},
        {"title", Kept},
        {"description", Kept},
        {"criteria", Kept},
        {"steps", Kept},
        {"depends_on", Kept},
        {"owner", Kept},
        {"branch", Kept},
        {"base_commit", Kept},
        {"head_commit", Kept},
        {"repository", Kept}, // Through taskScope(), as the place the task works in.
        {"integration_branch", Kept},
        {"review_findings", Kept},
        {"routing_decision", Kept},
        {"state", Checked},
        {"review_block", Checked},
        {"completion_acceptance", Checked},
        {"criteria_met", Checked}, // Of a source no review passed.
        {"lane", Dropped},
        {"worktree", Dropped},
        {"resume_state", Dropped},
        {"question", Dropped},
        {"external_wait_question", Dropped},
        {"pull_request", Dropped},
        {"round", Dropped},
        {"reviewer", Dropped},
        {"missing_verdicts", Dropped},
        {"round_limit", Dropped},
        {"pass_limit", Dropped},
        {"review_place", Dropped},
        {"review_comment", Dropped},
        {"arbitrated_round", Dropped},
        {"arbitration_head", Dropped},
        {"assignment_held", Dropped},
        {"began_work", Dropped},
        {"leader_may_merge", Dropped},
        {"merge_offered", Dropped},
        {"changed_revision", Dropped},
        {"current_step", Dropped},
        {"merged_worktree_cleanup", Dropped},
        {"workplaces", Dropped},
        {"workplaces_confirmed", Dropped},
        {"workplaces_numbered", Dropped},
        {"workplace_records", Dropped},
        {"branch_type", Dropped},
        {"branch_slug", Dropped},
        {"history", Dropped},
        {"planning_round_id", Dropped},
        {"planning_revision", Dropped},
        {"planning_release", Dropped},
        {"sdd_follow_up", Dropped},
        {"folded_sdd_follow_ups", Dropped},
    };
    return keys;
}

const QHash<QString, Bound>& teamKeys() {
    using enum Bound;
    static const QHash<QString, Bound> keys{
        {"id", Kept},
        {"repository", Kept}, // Of a task that has none of its own.
        {"integration_branch", Kept},
        {"tasks", Kept}, // The work and requirements of the dependencies.
        {"developer_fixes_minor", Checked},
        {"members", Checked}, // The developer of a developer_verified_fix.
        {"last_routing_decision", Dropped},
        {"leader_handover", Dropped},
        {"leader_handover_tokens", Dropped},
        {"leader_compaction", Dropped},
        {"name", Dropped},
        {"goal", Dropped},
        {"merge_policy", Dropped},
        {"execution_policy", Dropped},
        {"shared_rules", Dropped},
        {"shared_rules_revision", Dropped},
        {"provider", Dropped},
        {"language", Dropped},
        {"leader_writes_requirements", Dropped},
        {"planning", Dropped},
        {"planning_rounds", Dropped},
        {"planning_document_mode", Dropped},
        {"draft_plan_at_start", Dropped},
        {"plan_revision", Dropped},
        {"plan_markdown", Dropped},
        {"plan_pull_request", Dropped},
        {"plan_reviews", Dropped},
        {"planning_workflow_preference", Dropped},
        {"plan_sdd", Dropped},
        {"plan_sdd_history", Dropped},
        {"standard_plan_history", Dropped},
        {"tracks_standard_plan", Dropped},
        {"standard_plan_tasks", Dropped},
        {"plan_switch_worktree", Dropped},
        {"plan_switch_source", Dropped},
        {"paused", Dropped},
        {"paused_reason", Dropped},
        {"quiesced", Dropped},
        {"quiesced_reason", Dropped},
        {"max_rounds", Dropped},
        {"review_place", Dropped},
        {"turn_budget", Dropped},
        {"automatic_turns", Dropped},
        {"leader_updates", Dropped},
        {"context_reset", Dropped},
        {"context_reset_turns", Dropped},
        {"context_reset_tokens", Dropped},
        {"context_reset_idle_minutes", Dropped},
        {"leader_compact_tokens", Dropped},
        {"reviewer_compact_tokens", Dropped},
        {"contexts", Dropped},
        {"plan_approved", Dropped},
        {"leader_started", Dropped},
        {"tasks_done", Dropped},
        {"decisions", Dropped},
        {"open_decisions", Dropped},
        {"held", Dropped},
        {"outbox", Dropped},
        {"reviews", Dropped},
        {"review_waiting", Dropped},
        {"review_queue", Dropped},
        {"reviewing", Dropped},
        {"reviewing_message", Dropped},
        {"relocations", Dropped},
        {"next_task", Dropped},
        {"next_decision", Dropped},
        {"revision", Dropped},
        {"settings_revision", Dropped},
        {"members_revision", Dropped},
        {"created_at", Dropped},
        {"changed_at", Dropped},
        {"start_waiting", Dropped},
        {"status", Dropped},
        {"start_at", Dropped},
        {"start_schedule_id", Dropped},
        {"sidebar_repository", Dropped},
    };
    return keys;
}

// The keys `function` of Team.cpp writes, read from its source: a key it writes only sometimes
// is found too, and a new one is missing from the tables above until someone sorts it.
QStringList writtenKeys(const QString& function) {
    QFile file(QStringLiteral(FAIFOCODE_DAEMON_SOURCE_DIR "/teams/Team.cpp"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QString source = QString::fromUtf8(file.readAll()).remove(QLatin1Char('\r'));
    const qsizetype start = source.indexOf(function);
    const qsizetype end = source.indexOf(QStringLiteral("\n}\n"), start);
    if (start < 0 || end < 0)
        return {};
    static const QRegularExpression key(
        QStringLiteral("(?:\\{|insert\\(\\s*)(?:QStringLiteral\\()?\"([a-z_]+)\""));
    QStringList keys;
    auto found = key.globalMatch(source.mid(start, end - start));
    while (found.hasNext())
        keys.append(found.next().captured(1));
    keys.removeDuplicates();
    return keys;
}

QJsonObject document(const QString& name) {
    QFile file(QStringLiteral(FAIFOCODE_TEAM_FIXTURES "/team-acceptance-v1-") + name + ".json");
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()
                                          : QJsonObject{};
}

QJsonObject taskOf(const QJsonObject& team, const QString& id) {
    for (const auto& value : team["tasks"].toArray())
        if (value.toObject().value("id").toString() == id)
            return value.toObject();
    return {};
}

QJsonObject withTask(QJsonObject team, const QJsonObject& task) {
    QJsonArray tasks = team["tasks"].toArray();
    for (qsizetype i = 0; i < tasks.size(); ++i)
        if (tasks.at(i).toObject().value("id") == task.value("id"))
            tasks[i] = task;
    team["tasks"] = tasks;
    return team;
}

// Another value of the same kind.
QJsonValue other(const QJsonValue& value) {
    switch (value.type()) {
    case QJsonValue::Bool:
        return !value.toBool();
    case QJsonValue::Double:
        return value.toInt() + 1;
    case QJsonValue::String:
        return value.toString() + "x";
    default:
        return {};
    }
}

const QString model = QStringLiteral("T-1");
const QString page = QStringLiteral("T-2");
const QString smallFix = QStringLiteral("T-3");
const QString owned = QStringLiteral("T-4");

} // namespace

class TeamAcceptanceRecordTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<QTemporaryDir> directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    const Team& team() const { return *teams_->team(team_); }
    const Task& get(const QString& id) const { return *team().task(id); }
    bool valid(const QString& id) const { return completion::valid(team(), get(id)); }

    // Starts the daemon's coordinator on a journal that holds exactly this team document.
    void start(const QJsonObject& stored) {
        teams_.reset();
        journal_.reset();
        directory_ = std::make_unique<QTemporaryDir>();
        journal_ = std::make_unique<LocalJournal>(directory_->filePath("journal.sqlite3"));
        QStringList sessions;
        for (const auto& member : stored["members"].toArray())
            sessions.append(member.toObject().value("session_id").toString());
        const auto id = journal_->insertTeam(stored["repository"].toString(), stored, sessions);
        QVERIFY(id);
        QCOMPARE(QString::number(*id), stored["id"].toString());
        QVERIFY(journal_->saveTeam(*id, 1, stored, sessions));
        // Git still has every task where it was handed in.
        for (const auto& value : stored["tasks"].toArray()) {
            const QJsonObject task = value.toObject();
            host_.heads.insert(task["branch"].toString(), task["head_commit"].toString());
        }
        team_ = *id;
        restart();
    }
    void restart() {
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
        QVERIFY(teams_->team(team_));
    }
    QJsonObject stored() const { return journal_->teamDocuments().value(0); }
    void checkBlocked(const QString& id) {
        QCOMPARE(get(id).state, state::blocked);
        QCOMPARE(get(id).reviewBlock, QStringLiteral("acceptance_stale"));
        QVERIFY(!get(id).acceptance);
        QCOMPARE(taskOf(stored(), id)["state"].toString(), state::blocked);
        QVERIFY(!taskOf(stored(), id).contains("completion_acceptance"));
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::blocked);
    }
    // A team document of this daemon, its Ready tasks with version 2 records.
    QJsonObject current() {
        start(document("matching"));
        return stored();
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        for (const char* name : {"matching", "lagging", "team-question"})
            QVERIFY2(!document(name).isEmpty(), name);
    }
    void cleanup() {
        teams_.reset();
        journal_.reset();
        directory_.reset();
    }

    // The one place that checks who accepts.
    void onlyTheRightRoleSealsAnAcceptance() {
        const QString head(40, 'a');
        const QStringList everyone{"lead", "dev1", "dev2", "rev", "user", "daemon", "stranger", ""};
        const QList<std::pair<QString, QString>> allowed{
            {"independent_review", "rev"}, {"leader_review", "lead"},
            {"leader_policy", "lead"},     {"leader_targeted_verification", "lead"},
            {"leader_acceptance", "lead"}, {"developer_verified_fix", "dev2"},
            {"owner_acceptance", "user"},  {"somebody_said_so", "nobody"},
        };
        Team team = teamFromJson(document("matching"));
        QCOMPARE(team.task(smallFix)->owner, QStringLiteral("dev2"));
        for (const auto& [source, actor] : allowed)
            for (const QString& who : everyone) {
                Task task = *team.task(smallFix);
                QVERIFY(task.acceptance);
                const bool sealed = completion::seal(team, task, source, who);
                QVERIFY2(sealed == (who == actor), qPrintable(source + " by " + who));
                // A refusal also leaves no earlier record behind.
                QCOMPARE(task.acceptance.has_value(), sealed);
                QCOMPARE(completion::valid(team, task), sealed);
            }
        // Nobody accepts their own work, whatever their role.
        for (const auto& [source, actor] : allowed) {
            if (source == "developer_verified_fix" || source == "owner_acceptance")
                continue;
            Task task = *team.task(smallFix);
            task.owner = actor;
            QVERIFY2(!completion::seal(team, task, source, actor), qPrintable(source));
            QVERIFY(!task.acceptance);
        }
        // The developer's own fix needs the setting.
        team.developerFixesMinor = false;
        Task task = *team.task(smallFix);
        QVERIFY(!completion::seal(team, task, "developer_verified_fix", "dev2"));
    }

    void everyKeyOfATaskIsSorted() {
        const QStringList written = writtenKeys(
            QStringLiteral("QJsonObject toJson(const Task& task, const bool withHistory) {"));
        QVERIFY(written.size() > 40);
        // Of one criterion, inside "criteria".
        const QStringList inner{"text", "met", "step"};
        for (const QString& key : written)
            QVERIFY2(inner.contains(key) || taskKeys().contains(key),
                     qPrintable("Sort the task's \"" + key +
                                "\" here and in ADR 0134: does it change what was accepted?"));
        for (auto it = taskKeys().cbegin(); it != taskKeys().cend(); ++it)
            QVERIFY2(written.contains(it.key()), qPrintable(it.key() + " is not written."));
    }
    void everyKeyOfATeamIsSorted() {
        const QStringList written =
            writtenKeys(QStringLiteral("QJsonObject toJson(const Team& team) {"));
        QVERIFY(written.size() > 50);
        // Inside "contexts", "relocations", "reviews", "start_at" and "plan_pull_request".
        const QStringList inner{"task",        "thread",   "since",    "parked",  "adapter",
                                "turns",       "session",  "from",     "queue",   "last_turn_ended",
                                "at",          "timezone", "ungraded", "posting", "context_tokens",
                                "reviewer",    "number",   "branch",   "url",     "head_commit",
                                "merge_commit"};
        for (const QString& key : written)
            QVERIFY2(inner.contains(key) || teamKeys().contains(key),
                     qPrintable("Sort the team's \"" + key +
                                "\" here and in ADR 0134: does it change what was accepted?"));
        for (auto it = teamKeys().cbegin(); it != teamKeys().cend(); ++it)
            QVERIFY2(written.contains(it.key()), qPrintable(it.key() + " is not written."));
    }
    // The tables are what the digest does: each key of the task is changed in turn.
    void theDigestCoversExactlyTheKeptKeysOfATask() {
        const QJsonObject base = current();
        const Team before = teamFromJson(base);
        const auto digest = [&](const QJsonObject& changed) {
            const Team team = teamFromJson(withTask(base, changed));
            const Task* task = team.task(changed["id"].toString());
            return completion::context(team, *task, *before.task(page)->acceptance);
        };
        const QJsonObject task = taskOf(base, page);
        const QString accepted = digest(task);
        QCOMPARE(accepted, before.task(page)->acceptance->context);

        QHash<QString, QJsonObject> changes;
        for (auto it = task.constBegin(); it != task.constEnd(); ++it)
            if (const QJsonValue value = other(it.value()); !value.isNull()) {
                QJsonObject changed = task;
                changed[it.key()] = value;
                changes[it.key()] = changed;
            }
        const auto change = [&](const QString& key, const QJsonObject& values) {
            QJsonObject changed = task;
            for (auto it = values.constBegin(); it != values.constEnd(); ++it)
                changed[it.key()] = it.value();
            changes[key] = changed;
        };
        QJsonArray criteria = task["criteria"].toArray();
        QJsonObject criterion = criteria[0].toObject();
        criterion["met"] = false;
        criteria[0] = criterion;
        change("criteria_met", {{"criteria", criteria}});
        criterion["text"] = "Another requirement";
        criteria[0] = criterion;
        change("criteria", {{"criteria", criteria}});
        change("steps", {{"steps", QJsonArray{QJsonObject{{"title", "Page"}, {"kind", ""}}}}});
        change("depends_on", {{"depends_on", QJsonArray{}}});
        change("repository",
               {{"repository", "/elsewhere"}, {"integration_branch", base["integration_branch"]}});
        change("integration_branch",
               {{"repository", base["repository"]}, {"integration_branch", "main"}});
        change("review_findings", {{"review_findings", taskOf(base, smallFix)["review_findings"]}});
        change("completion_acceptance",
               {{"completion_acceptance", taskOf(base, owned)["completion_acceptance"]}});
        change("arbitrated_round",
               {{"arbitrated_round", 1}, {"arbitration_head", QString(40, 'e')}});
        change("began_work", {{"began_work", !task["began_work"].toBool()}});
        change("merged_worktree_cleanup", {{"merged_worktree_cleanup", QJsonObject{{"a", 1}}}});
        change("workplaces", {{"workplaces", QJsonArray{QJsonObject{{"id", "W-1"}}}},
                              {"workplaces_numbered", 1}});
        change("workplaces_confirmed", {{"workplaces_confirmed", QJsonObject{{"dev1", "now"}}},
                                        {"workplaces_numbered", 1}});
        change("workplaces_numbered", {{"workplaces_numbered", 7}});
        change("workplace_records",
               {{"workplace_records", QJsonObject{{"W-1", QJsonObject{{"inode", "7"}}}}},
                {"workplaces_numbered", 1}});
        change("branch_slug", {{"branch_type", "docs"}, {"branch_slug", "another"}});
        change("history", {{"history", QJsonArray{}}});
        change("external_wait_question", {{"external_wait_question", "When?"}});
        change("planning_round_id", {{"planning_round_id", "P-1"}, {"planning_revision", 3}});
        change("planning_release", {{"planning_release", "P-1"}});
        const QJsonObject followUp{{"id", "post-approval"}, {"reason", "Observed after approval"}};
        change("sdd_follow_up", {{"sdd_follow_up", followUp}});
        change("folded_sdd_follow_ups", {{"folded_sdd_follow_ups", QJsonArray{followUp}}});
        // Written with another key, derived, or with a test of its own below.
        const QStringList elsewhere{"arbitration_head", "branch_type", "planning_revision",
                                    "current_step", "routing_decision"};
        for (auto it = taskKeys().cbegin(); it != taskKeys().cend(); ++it) {
            if (elsewhere.contains(it.key()))
                continue;
            QVERIFY2(changes.contains(it.key()), qPrintable("Nothing changes " + it.key()));
            if (it.key() == "id") // Below.
                continue;
            // The stored task really is another one.
            const Task read = *teamFromJson(withTask(base, changes[it.key()])).task(page);
            QVERIFY2(toJson(read) != toJson(*before.task(page)), qPrintable(it.key()));
            QVERIFY2((digest(changes[it.key()]) != accepted) == (it.value() == Bound::Kept),
                     qPrintable(it.key()));
        }
        // The same work under another id, and a route that was decided for it.
        Task renamed = *before.task(page);
        renamed.id = "T-9";
        QVERIFY(completion::context(before, renamed, *renamed.acceptance) != accepted);
        Task routed = *before.task(page);
        routed.routingDecision = risk::Decision{};
        QVERIFY(completion::context(before, routed, *routed.acceptance) != accepted);
    }
    void theDigestCoversExactlyTheKeptKeysOfATeam() {
        const QJsonObject base = current();
        const Team before = teamFromJson(base);
        const TaskAcceptance record = *before.task(page)->acceptance;
        const auto digest = [&](const QJsonObject& changed) {
            const Team team = teamFromJson(changed);
            return completion::context(team, *team.task(page), record);
        };
        QCOMPARE(digest(base), record.context);
        for (auto it = teamKeys().cbegin(); it != teamKeys().cend(); ++it) {
            if (it.key() == "tasks")
                continue;
            QJsonObject changed = base;
            const QJsonValue was = base[it.key()];
            if (it.key() == "id")
                changed["id"] = "99";
            else if (it.key() == "members")
                changed["members"] = QJsonArray{was[0], was[1], was[2]};
            else if (it.key() == "decisions")
                changed["decisions"] = QJsonArray{QJsonObject{{"id", "D-90"}, {"kind", "question"}},
                                                  QJsonObject{{"id", "D-91"}, {"task_id", page}}};
            else if (const QJsonValue value = other(was); !value.isNull())
                changed[it.key()] = value;
            QVERIFY2((digest(changed) != record.context) == (it.value() == Bound::Kept),
                     qPrintable(it.key()));
        }
        // Of its dependency: the work and the requirements, not how far it got.
        const QJsonObject dependency = taskOf(base, model);
        for (const QString& key : {"title", "description", "branch", "head_commit"}) {
            QJsonObject changed = dependency;
            changed[key] = other(changed[key]);
            QVERIFY2(digest(withTask(base, changed)) != record.context, qPrintable(key));
        }
        QJsonObject moved = dependency;
        moved["repository"] = "/elsewhere";
        moved["integration_branch"] = base["integration_branch"];
        QVERIFY(digest(withTask(base, moved)) != record.context);
        QJsonObject further = dependency;
        for (const QString& key : {"round", "reviewer", "state", "pull_request", "worktree", "lane",
                                   "owner", "review_comment", "changed_revision"})
            further[key] = other(further[key]);
        further.remove("completion_acceptance");
        QCOMPARE(digest(withTask(base, further)), record.context);
    }

    void editingAndClearingSharedRulesKeepsReadyAcceptance() {
        start(document("matching"));
        QCOMPARE(get(page).state, state::ready);
        QVERIFY(valid(page));
        const auto receipt = taskOf(stored(), page).value("completion_acceptance");
        const auto revision = team().sharedRulesRevision;
        const QStringList changes{QStringLiteral("Use the Team test fixtures."),
                                  QStringLiteral("")};
        for (const auto& text : changes) {
            QVERIFY(
                teams_
                    ->updateSharedRules(team_,
                                        {{"expected_rules_revision", team().sharedRulesRevision},
                                         {"shared_rules", text}},
                                        "user")
                    .ok());
            restart();
            QCOMPARE(team().sharedRules, text);
            QCOMPARE(get(page).state, state::ready);
            QVERIFY(valid(page));
            QCOMPARE(taskOf(stored(), page).value("completion_acceptance"), receipt);
        }
        QCOMPARE(team().sharedRulesRevision, revision + changes.size());
    }

    // ADR 0133: a routing receipt is short-lived and still covers the whole team.
    void aRoutingReceiptIsAsStrictAsBefore() {
        const Team before = teamFromJson(current());
        const Task& task = *before.task(page);
        const auto digest = [&](const auto& change) {
            Team team = before;
            change(team);
            return RoutingEvidence::semanticRevision(team, *team.task(page), task.headCommit);
        };
        const QString receipt = digest([](Team&) {});
        QCOMPARE(digest([](Team& team) { ++team.revision; }), receipt);
        QVERIFY(digest([](Team& team) { team.members.removeLast(); }) != receipt);
        QVERIFY(digest([](Team& team) { ++team.membersRevision; }) != receipt);
        QVERIFY(digest([](Team& team) { ++team.settingsRevision; }) != receipt);
        QVERIFY(digest([](Team& team) { team.mergePolicy += "x"; }) != receipt);
        QVERIFY(digest([](Team& team) { ++team.turnBudget; }) != receipt);
        QVERIFY(digest([](Team& team) { team.paused = !team.paused; }) != receipt);
        QVERIFY(digest([](Team& team) {
                    team.decisions.append({.id = "D-90", .kind = "question"});
                }) != receipt);
        QVERIFY(digest([](Team& team) { ++team.task(model)->round; }) != receipt);
    }

    // Team documents written by the daemon before version 2.
    void anEarlierRecordThatHoldsIsConvertedOnce_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("as it was written last") << "matching";
        // Sealed when questions about the whole team were still part of what was accepted.
        QTest::newRow("with a question about the team") << "team-question";
    }
    void anEarlierRecordThatHoldsIsConvertedOnce() {
        QFETCH(QString, name);
        const QJsonObject was = document(name);
        start(was);
        const QHash<QString, QString> sources{{page, "independent_review"},
                                              {smallFix, "developer_verified_fix"},
                                              {owned, "owner_acceptance"}};
        const auto check = [&] {
            for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
                const QJsonObject old = taskOf(was, it.key())["completion_acceptance"].toObject();
                QCOMPARE(old["version"].toInt(), 1);
                QCOMPARE(get(it.key()).state, state::ready);
                QVERIFY(valid(it.key()));
                const QJsonObject now =
                    taskOf(stored(), it.key())["completion_acceptance"].toObject();
                QCOMPARE(now, completion::toJson(*get(it.key()).acceptance));
                QCOMPARE(now["version"].toInt(), 2);
                QCOMPARE(now["source"].toString(), it.value());
                for (const char* key : {"head", "source", "actor", "at", "repository_id"})
                    QCOMPARE(now[QLatin1String(key)], old[QLatin1String(key)]);
                QVERIFY(now["context"] != old["context"]);
            }
        };
        check();
        if (QTest::currentTestFailed())
            return;
        // The done task keeps what it was closed with.
        QCOMPARE(taskOf(stored(), model)["completion_acceptance"],
                 taskOf(was, model)["completion_acceptance"]);
        const qint64 revision = team().revision;
        restart();
        QCOMPARE(team().revision, revision);
        QVERIFY(teams_->update(team_, {{"name", "Checkout again"}}, "user").ok());
        QVERIFY(teams_->updateTask(team_, model, {{"note", "Done."}}, "lead").ok());
        restart();
        check();
        if (QTest::currentTestFailed())
            return;
        for (const QString& id : sources.keys())
            host_.merged.insert(id);
        teams_->checkMerged(team_);
        for (const QString& id : sources.keys())
            QCOMPARE(get(id).state, state::done);
    }
    // The earlier daemon stamped a renamed team after it had checked its acceptances: what it
    // stored last does not match them, and that is not guessed around.
    void anEarlierRecordThatDoesNotMatchBlocks() {
        start(document("lagging"));
        for (const QString& id : {page, smallFix, owned})
            checkBlocked(id);
        if (QTest::currentTestFailed())
            return;
        restart();
        for (const QString& id : {page, smallFix, owned})
            checkBlocked(id);
    }
    void anEarlierRecordOfChangedWorkBlocks_data() {
        QTest::addColumn<QString>("key");
        for (const char* key : {"title", "owner", "branch", "head_commit", "reviewer"})
            QTest::newRow(key) << key;
    }
    void anEarlierRecordOfChangedWorkBlocks() {
        QFETCH(QString, key);
        const QJsonObject was = document("matching");
        QJsonObject task = taskOf(was, page);
        task[key] = other(task[key]);
        start(withTask(was, task));
        checkBlocked(page);
        QVERIFY(valid(smallFix));
        QVERIFY(valid(owned));
    }
    // A value an earlier daemon never wrote is not read as an empty one.
    void anEarlierRecordOfTheWrongShapeBlocks_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QJsonValue>("value");
        const QJsonValue gone(QJsonValue::Undefined);
        QTest::newRow("no repository") << "repository_id" << gone;
        QTest::newRow("a repository as a number") << "repository_id" << QJsonValue(23);
        QTest::newRow("a repository of null") << "repository_id" << QJsonValue(QJsonValue::Null);
        QTest::newRow("a repository as a list") << "repository_id" << QJsonValue(QJsonArray{});
        QTest::newRow("a repository that is no digest") << "repository_id" << QJsonValue("shop");
        for (const char* key : {"version", "head", "context", "source", "actor", "at"}) {
            QTest::addRow("no %s", key) << key << gone;
            QTest::addRow("%s as a list", key) << key << QJsonValue(QJsonArray{});
        }
        QTest::newRow("a version in words") << "version" << QJsonValue("1");
    }
    void anEarlierRecordOfTheWrongShapeBlocks() {
        QFETCH(QString, key);
        QFETCH(QJsonValue, value);
        const QJsonObject was = document("matching");
        QJsonObject task = taskOf(was, page);
        QJsonObject record = task["completion_acceptance"].toObject();
        QCOMPARE(record["version"].toInt(), 1);
        QVERIFY(record.contains(key));
        if (value.isUndefined())
            record.remove(key);
        else
            record[key] = value;
        task["completion_acceptance"] = record;
        start(withTask(was, task));
        checkBlocked(page);
        QVERIFY(valid(smallFix));
        QVERIFY(valid(owned));
    }
    // Only loading judges a version 1 record, by its own rules; afterwards it is never valid.
    void anEarlierRecordIsNotValidAfterTheTeamIsLoaded() {
        const Team read = teamFromJson(document("matching"));
        for (const QString& id : {page, smallFix, owned}) {
            QCOMPARE(read.task(id)->state, state::ready);
            QCOMPARE(read.task(id)->acceptance->version, 1);
            QVERIFY(!completion::valid(read, *read.task(id)));
        }
        Team upgraded = read;
        QVERIFY(completion::upgrade(upgraded));
        QVERIFY(!completion::upgrade(upgraded));
        for (const QString& id : {page, smallFix, owned})
            QVERIFY(completion::valid(upgraded, *upgraded.task(id)));
    }

    void aMissingUnknownOrAlteredRecordBlocks_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QJsonValue>("value");
        const QJsonValue gone(QJsonValue::Undefined);
        QTest::newRow("no record") << "" << gone;
        QTest::newRow("no version") << "version" << gone;
        QTest::newRow("a version not made yet") << "version" << QJsonValue(3);
        QTest::newRow("called an earlier version") << "version" << QJsonValue(1);
        QTest::newRow("a version in words") << "version" << QJsonValue("2");
        QTest::newRow("another head") << "head" << QJsonValue(QString(40, 'e'));
        QTest::newRow("a short head") << "head" << QJsonValue("abc");
        QTest::newRow("another digest") << "context" << QJsonValue(QString(64, 'e'));
        QTest::newRow("no digest") << "context" << gone;
        QTest::newRow("another source") << "source" << QJsonValue("leader_acceptance");
        QTest::newRow("the user's source") << "source" << QJsonValue("owner_acceptance");
        QTest::newRow("an unknown source") << "source" << QJsonValue("somebody_said_so");
        QTest::newRow("another actor") << "actor" << QJsonValue("lead");
        QTest::newRow("no actor") << "actor" << QJsonValue("");
        QTest::newRow("another time") << "at" << QJsonValue("2026-01-02T03:04:05.678Z");
        QTest::newRow("no time") << "at" << gone;
        QTest::newRow("another repository") << "repository_id" << QJsonValue(QString(64, 'e'));
        QTest::newRow("no repository") << "repository_id" << gone;
        QTest::newRow("a repository as a number") << "repository_id" << QJsonValue(23);
    }
    void aMissingUnknownOrAlteredRecordBlocks() {
        QFETCH(QString, key);
        QFETCH(QJsonValue, value);
        const QJsonObject base = current();
        QJsonObject task = taskOf(base, page);
        QJsonObject record = task["completion_acceptance"].toObject();
        QCOMPARE(record["version"].toInt(), 2);
        if (key.isEmpty()) {
            task.remove("completion_acceptance");
        } else {
            if (value.isUndefined())
                record.remove(key);
            else
                record[key] = value;
            QVERIFY(record != task["completion_acceptance"].toObject());
            task["completion_acceptance"] = record;
        }
        start(withTask(base, task));
        checkBlocked(page);
        QVERIFY(valid(smallFix));
        QVERIFY(valid(owned));
    }
    // A record moved to another task accepts nothing there.
    void aRecordOfAnotherTaskBlocks() {
        const QJsonObject base = current();
        QJsonObject task = taskOf(base, page);
        QJsonObject record = taskOf(base, owned)["completion_acceptance"].toObject();
        record["head"] = task["head_commit"];
        task["completion_acceptance"] = record;
        start(withTask(base, task));
        checkBlocked(page);
    }
};

QTEST_GUILESS_MAIN(TeamAcceptanceRecordTest)
#include "TeamAcceptanceRecordTest.moc"
