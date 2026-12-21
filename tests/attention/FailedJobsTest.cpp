// SPDX-License-Identifier: MPL-2.0
// Which failed background jobs of a conversation still wait: a replacement answers for the job it
// replaces, never for another job or for the same one in another worktree.
#include "agent/AgentSessionState.h"

#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap job(const QString& id, const QString& state, const qint64 created,
                const QVariantMap& execution = {{"cwd", "/work/a"}},
                const QString& title = QStringLiteral("Run tests")) {
    return {{"task_id", id},           {"schema_version", 1},   {"kind", "process"},
            {"title", title},          {"state", state},        {"created_at", created},
            {"ended_at", created + 5}, {"execution", execution}};
}

QStringList waiting(const QVariantList& tasks) {
    QStringList ids;
    for (const auto& value : unresolvedFailedJobs(tasks))
        ids.append(value.toMap().value("taskId").toString());
    return ids;
}

} // namespace

class FailedJobsTest final : public QObject {
    Q_OBJECT

  private slots:
    void everyFailureWaits() {
        QCOMPARE(waiting({job("a", "failed", 1), job("b", "timed_out", 2, {{"cwd", "/work/b"}}),
                          job("c", "interrupted", 3, {{"cwd", "/work/c"}}),
                          job("d", "cancelled", 4, {{"cwd", "/work/d"}}),
                          job("e", "running", 5, {{"cwd", "/work/e"}}),
                          job("f", "completed", 6, {{"cwd", "/work/f"}})}),
                 (QStringList{"a", "b", "c"}));
        auto exited = job("a", "failed", 1);
        exited.insert("exit_code", 2);
        exited.insert("error", "tests failed");
        const auto row = unresolvedFailedJobs({exited}).constFirst().toMap();
        QCOMPARE(row.value("exitCode").toInt(), 2);
        QCOMPARE(row.value("detail").toString(), QStringLiteral("tests failed"));
        QCOMPARE(row.value("endedAt").toLongLong(), 6);
    }

    void aReplacementAnswersForTheSameWork() {
        const auto failed = job("a", "failed", 1);
        QCOMPARE(waiting({failed, job("b", "completed", 2)}), QStringList{});
        // The order the registry lists them in does not matter.
        QCOMPARE(waiting({job("b", "completed", 2), failed}), QStringList{});
        // The replacement failed too: only its failure counts.
        QCOMPARE(waiting({failed, job("b", "failed", 2)}), QStringList{"b"});
        // One that still runs, or was cancelled, has answered nothing.
        QCOMPARE(waiting({failed, job("b", "running", 2)}), QStringList{"a"});
        QCOMPARE(waiting({failed, job("b", "cancelled", 2)}), QStringList{"a"});
        // An earlier success says nothing about a later failure.
        QCOMPARE(waiting({job("z", "completed", 0), failed}), QStringList{"a"});
    }

    void anotherJobOrWorktreeAnswersNothing() {
        const auto failed = job("a", "failed", 1);
        QCOMPARE(waiting({failed, job("b", "completed", 2, {{"cwd", "/work/b"}})}),
                 QStringList{"a"});
        QCOMPARE(waiting({failed, job("b", "completed", 2, {{"cwd", "/work/a"}}, "Build")}),
                 QStringList{"a"});
        auto agent = job("b", "completed", 2);
        agent.insert("kind", "agent");
        QCOMPARE(waiting({failed, agent}), QStringList{"a"});
    }

    void theSameCommandRunOrContinuationIsTheSameWork() {
        const auto with = [](const QString& id, const QString& state, const qint64 created,
                             const QString& field, const QVariant& value) {
            return job(id, state, created, {{"cwd", "/work/a"}, {field, value}}, "Job " + id);
        };
        for (const QString field : {"execution_digest", "run_id", "pull_request"}) {
            QCOMPARE(waiting({with("a", "failed", 1, field, "7"),
                              with("b", "completed", 2, field, "7")}),
                     QStringList{});
            QCOMPARE(waiting({with("a", "failed", 1, field, "7"),
                              with("b", "completed", 2, field, "8")}),
                     QStringList{"a"});
        }
        QCOMPARE(
            waiting({job("a", "failed", 1), with("b", "completed", 2, "continues_task_id", "a")}),
            QStringList{});
    }

    // Two jobs of one directory can share a title: what they ran tells them apart.
    void aSharedTitleIsNotTheSameWork() {
        const auto with = [](const QString& id, const QString& state, const qint64 created,
                             const QVariantMap& ran) {
            QVariantMap execution{{"cwd", "/work/a"}};
            execution.insert(ran);
            return job(id, state, created, execution);
        };
        for (const QString field : {"execution_digest", "run_id", "pull_request", "prompt"}) {
            const auto failed = with("a", "failed", 1, {{field, "7"}});
            QCOMPARE(waiting({failed, with("b", "completed", 2, {{field, "8"}})}),
                     QStringList{"a"});
            QCOMPARE(waiting({failed, with("b", "completed", 2, {{field, "7"}})}), QStringList{});
            // One that does not say what it ran is not known to be the same.
            QCOMPARE(waiting({failed, with("b", "completed", 2, {})}), QStringList{"a"});
        }
        QCOMPARE(waiting({with("a", "failed", 1, {{"run_id", "7"}}),
                          with("b", "completed", 2, {{"pull_request", 7}})}),
                 QStringList{"a"});
        // Both failures wait, each on its own.
        QCOMPARE(waiting({with("a", "failed", 1, {{"execution_digest", "x"}}),
                          with("b", "failed", 2, {{"execution_digest", "y"}}),
                          with("c", "completed", 3, {{"execution_digest", "y"}})}),
                 QStringList{"a"});
    }

    // What a provider reports by itself has no record of when it was made.
    void onlyTheLedgersJobsCount() {
        auto native = job("a", "failed", 1);
        native.remove("schema_version");
        QCOMPARE(waiting({native}), QStringList{});
    }
};

QTEST_MAIN(FailedJobsTest)
#include "FailedJobsTest.moc"
