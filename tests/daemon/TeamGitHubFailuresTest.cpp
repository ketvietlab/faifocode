// SPDX-License-Identifier: MPL-2.0
// A GitHub wait that ends in a failure names what failed, so the agent it wakes opens the right
// log at once. The names never change the outcome, and nothing is read when nothing failed.
#include "runtime/TeamGitHubFailures.h"
#include "TestPaths.h"
#include "runtime/TeamPullRequests.h"

#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode::daemon;

namespace {

const QString head(40, u'a');

QJsonObject step(const QString& name, const QString& conclusion) {
    return {{"name", name}, {"status", "COMPLETED"}, {"conclusion", conclusion}};
}

// A failed job as the GraphQL API gives it.
QJsonObject job(const qint64 id, const QString& name, const QString& conclusion,
                const QJsonArray& steps = {}) {
    return {{"databaseId", id},
            {"name", name},
            {"conclusion", conclusion},
            {"steps", QJsonObject{{"nodes", steps}}}};
}

QJsonObject failedRun(const qint64 id, const QJsonArray& jobs, const int total = 0) {
    const QJsonObject checks{{"totalCount", total > 0 ? total : int(jobs.size())}, {"nodes", jobs}};
    return {{"databaseId", id}, {"checkSuite", QJsonObject{{"checkRuns", checks}}}};
}

QJsonObject run(const QString& status, const QString& conclusion, const int attempt = 2) {
    return {{"id", 101},
            {"run_attempt", attempt},
            {"head_sha", head},
            {"status", status},
            {"conclusion", conclusion.isEmpty() ? QJsonValue() : QJsonValue(conclusion)},
            {"updated_at", "2026-12-28T00:00:00Z"},
            {"repository", QJsonObject{{"full_name", "octo/widgets"}}}};
}

QJsonObject checkRun(const QString& name, const QString& conclusion, const QString& link) {
    return {
        {"name", name}, {"status", "COMPLETED"}, {"conclusion", conclusion}, {"detailsUrl", link}};
}

QString jobLink(const int runId, const int jobId, const QString& slug = "octo/widgets") {
    return QStringLiteral("https://github.com/%1/actions/runs/%2/job/%3")
        .arg(slug, QString::number(runId), QString::number(jobId));
}

} // namespace

class TeamGitHubFailuresTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> directory_;

    [[nodiscard]] QString tool() const { return directory_->filePath("gh"); }

    // What `gh` answers to an API path, or to `gh pr view` for the key "pr".
    void answer(const QString& path, const QJsonDocument& body) {
        QFile file(directory_->filePath(QString(path).replace(QRegularExpression("[/?&=]"), "-")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(body.toJson(QJsonDocument::Compact));
    }
    // What GitHub's GraphQL API answers for the runs asked about, in their order.
    void answerJobs(const QJsonArray& runs) {
        QJsonObject data;
        for (qsizetype index = 0; index < runs.size(); ++index)
            data.insert(QStringLiteral("r%1").arg(index), runs.at(index));
        answer("graphql", QJsonDocument(QJsonObject{{"data", data}}));
    }
    void answerPullRequest(const QJsonArray& checks) {
        answer("pr", QJsonDocument(QJsonObject{{"state", "OPEN"},
                                               {"baseRefName", "integration"},
                                               {"headRefOid", head},
                                               {"url", "https://github.com/octo/widgets/pull/4"},
                                               {"statusCheckRollup", checks}}));
        answer("repos/octo/widgets/branches/integration",
               QJsonDocument(QJsonObject{{"name", "integration"}, {"protected", false}}));
        answer("repos/octo/widgets/rules/branches/integration?per_page=100&page=1",
               QJsonDocument(QJsonArray{}));
    }
    [[nodiscard]] QStringList jobReads() const {
        QFile calls(directory_->filePath("calls"));
        if (!calls.open(QIODevice::ReadOnly))
            return {};
        return QString::fromUtf8(calls.readAll()).split(u'\n').filter("graphql");
    }
    [[nodiscard]] QJsonObject readRun(const int attempt = 0) const {
        QJsonObject execution{
            {"host", "github.com"}, {"repository", "octo/widgets"}, {"run_id", "101"}};
        if (attempt > 0)
            execution.insert("attempt", attempt);
        return team_pull_requests::readJob(execution, tool(), nullptr);
    }
    [[nodiscard]] QJsonObject readPullRequest() const {
        return team_pull_requests::readJob({{"host", "github.com"},
                                            {"repository", "octo/widgets"},
                                            {"pull_request", 4},
                                            {"head_commit", head}},
                                           tool(), nullptr);
    }

  private slots:
    void init() {
        FAIFOCODE_SKIP_ON_WINDOWS("The fake gh is a shell script.");
        directory_ = std::make_unique<QTemporaryDir>();
        QFile gh(tool());
        QVERIFY(gh.open(QIODevice::WriteOnly));
        gh.write("#!/bin/sh\n"
                 "cd \"$(dirname \"$0\")\" || exit 1\n"
                 "if test \"$1\" = pr; then exec cat pr; fi\n"
                 "if test \"$2\" = graphql; then\n"
                 "  printf '%s ' \"$@\" >> calls; echo >> calls; exec cat graphql\n"
                 "fi\n"
                 "echo \"$4\" >> calls\n"
                 "exec cat \"$(printf '%s' \"$4\" | tr '/?&=' '----')\"\n");
        gh.close();
        QVERIFY(gh.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
    void cleanup() { directory_.reset(); }

    void aFailedRunNamesItsJobsAndSteps() {
        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run("completed", "failure")));
        const QString name = QStringLiteral("linux\n") + QChar(0x202e) + QStringLiteral("tests");
        answerJobs({failedRun(101, {job(2, name, "FAILURE",
                                        {step("Build", "SUCCESS"), step("Skip", "SKIPPED"),
                                         step("Test", "FAILURE"), step("Upload", "FAILURE")}),
                                    job(4, "macos", "TIMED_OUT", {step("Build", "CANCELLED")})})});
        const auto result = readRun();
        QCOMPARE(result.value("conclusion"), "failure");
        const auto failed = result.value("failed_jobs").toArray();
        QCOMPARE(failed.size(), 2);
        const auto first = failed.at(0).toObject();
        QCOMPARE(first.value("run_id"), "101");
        QCOMPARE(first.value("job_id"), "2");
        QCOMPARE(first.value("conclusion"), "failure");
        QCOMPARE(first.value("failed_step"), "Test");
        const auto shown = first.value("name").toString();
        QVERIFY(shown.startsWith("linux") && shown.endsWith("tests"));
        QVERIFY(!shown.contains(u'\n') && !shown.contains(QChar(0x202e)));
        QCOMPARE(failed.at(1).toObject().value("job_id"), "4");
        QVERIFY(!failed.at(1).toObject().contains("failed_step"));
        QVERIFY(!result.contains("failed_jobs_omitted"));
        const auto reads = jobReads();
        QCOMPARE(reads.size(), 1);
        QVERIFY(
            reads.constFirst().contains("u0=https://github.com/octo/widgets/actions/runs/101 "));
    }

    // GitHub gives the failed jobs of the latest attempt only.
    void anOlderAttemptIsNotGivenTheLatestJobs() {
        answer("repos/octo/widgets/actions/runs/101/attempts/2",
               QJsonDocument(run("completed", "failure")));
        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run("in_progress", {}, 3)));
        answerJobs({failedRun(101, {job(9, "linux", "FAILURE")})});
        auto result = readRun(2);
        QCOMPARE(result.value("attempt"), 2);
        QCOMPARE(result.value("conclusion"), "failure");
        QVERIFY(!result.contains("failed_jobs"));

        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run("completed", "failure")));
        result = readRun(2);
        QCOMPARE(result.value("failed_jobs").toArray().size(), 1);
    }

    void jobsAreNotReadWhenNothingFailed_data() {
        QTest::addColumn<QString>("status");
        QTest::addColumn<QString>("conclusion");
        QTest::newRow("running") << "in_progress" << "";
        QTest::newRow("success") << "completed" << "success";
        QTest::newRow("skipped") << "completed" << "skipped";
    }
    void jobsAreNotReadWhenNothingFailed() {
        QFETCH(QString, status);
        QFETCH(QString, conclusion);
        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run(status, conclusion)));
        const auto result = readRun();
        QCOMPARE(result.value("status"), status);
        QVERIFY(!result.contains("failed_jobs"));
        QCOMPARE(jobReads(), QStringList{});
    }

    void unreadableJobsLeaveTheOutcome() {
        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run("completed", "failure")));
        const auto result = readRun();
        QCOMPARE(jobReads().size(), 1);
        QCOMPARE(result.value("conclusion"), "failure");
        QCOMPARE(result.value("run_id"), "101");
        QVERIFY(!result.contains("failed_jobs"));
    }

    void failuresBeyondTheLimitAreCounted() {
        answer("repos/octo/widgets/actions/runs/101", QJsonDocument(run("completed", "failure")));
        QJsonArray jobs;
        for (int id = 1; id <= 20; ++id)
            jobs.append(job(id, QStringLiteral("shard %1").arg(id), "FAILURE"));
        answerJobs({failedRun(101, jobs, 35)});
        const auto result = readRun();
        const auto failed = result.value("failed_jobs").toArray();
        QCOMPARE(failed.size(), team_pull_requests::maxFailedJobs);
        QCOMPARE(failed.first().toObject().value("job_id"), "1");
        QCOMPARE(failed.last().toObject().value("job_id"), "10");
        QCOMPARE(result.value("failed_jobs_omitted"), 25);
    }

    void aPullRequestNamesItsFailedChecks() {
        answerPullRequest({checkRun("build", "SUCCESS", jobLink(7, 70)),
                           checkRun("tests", "FAILURE", jobLink(7, 71)),
                           checkRun("elsewhere", "FAILURE", jobLink(8, 80, "octo/other")),
                           QJsonObject{{"context", "deploy"}, {"state", "ERROR"}}});
        answerJobs({failedRun(7, {job(71, "tests", "FAILURE", {step("Test shard", "FAILURE")})})});
        const auto result = readPullRequest();
        QCOMPARE(result.value("checks").toObject().value("failed"), 3);
        const QJsonArray expected{QJsonObject{{"name", "tests"},
                                              {"conclusion", "failure"},
                                              {"run_id", "7"},
                                              {"job_id", "71"},
                                              {"failed_step", "Test shard"}},
                                  QJsonObject{{"name", "elsewhere"}, {"conclusion", "failure"}},
                                  QJsonObject{{"name", "deploy"}, {"conclusion", "error"}}};
        QCOMPARE(result.value("failed_jobs").toArray(), expected);
        const auto reads = jobReads();
        QCOMPARE(reads.size(), 1);
        QVERIFY(!reads.constFirst().contains("octo/other"));
    }

    void aPullRequestStillWaitingNamesNothing_data() {
        QTest::addColumn<bool>("requiredMissing");
        QTest::newRow("another check runs") << false;
        QTest::newRow("a required check has not reported") << true;
    }
    void aPullRequestStillWaitingNamesNothing() {
        QFETCH(bool, requiredMissing);
        QJsonArray checks{checkRun("tests", "FAILURE", jobLink(7, 71))};
        if (!requiredMissing)
            checks.append(QJsonObject{{"name", "build"}, {"status", "IN_PROGRESS"}});
        answerPullRequest(checks);
        if (requiredMissing)
            answer("repos/octo/widgets/branches/integration",
                   QJsonDocument(QJsonObject{
                       {"name", "integration"},
                       {"protected", true},
                       {"protection",
                        QJsonObject{{"required_status_checks",
                                     QJsonObject{{"contexts", QJsonArray{"required-ci"}}}}}}}));
        const auto result = readPullRequest();
        QCOMPARE(result.value("pr_state"), "open");
        QCOMPARE(result.value("required_checks").toObject().value("pending").toInt(),
                 requiredMissing ? 1 : 0);
        QVERIFY(!result.contains("failed_jobs"));
        QCOMPARE(jobReads(), QStringList{});
    }
};

QTEST_GUILESS_MAIN(TeamGitHubFailuresTest)
#include "TeamGitHubFailuresTest.moc"
