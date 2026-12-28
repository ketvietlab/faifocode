#include "runtime/TeamGitHubFailures.h"

#include "agents/UntrustedText.h"
#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPullRequestBatch.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

namespace faifocode::daemon::team_pull_requests {
namespace {

constexpr int detailBudgetMs = 5000;
// A pull request's failed checks are mostly jobs of the same few runs.
constexpr int maxDetailedRuns = 3;

struct FailedJobs final {
    QList<QJsonObject> jobs;
    int total{0};
};

// By the same rule as the counts beside it.
bool hasFailed(const QJsonObject& check) {
    return summarizeChecks(QJsonArray{check}).value("failed").toInt() > 0;
}

QJsonObject described(const QString& name, const QString& conclusion) {
    return {{"name", untrusted::label(name)}, {"conclusion", conclusion.toLower()}};
}

// The failed jobs of the latest attempt of each run, by run ID. GitHub picks them out: its REST
// list has every job with every step, and answers too late or not at all for a large matrix.
QHash<QString, FailedJobs> readFailedJobs(const QString& program, const QString& host,
                                          const QString& slug, const QStringList& runs,
                                          const std::atomic_bool* cancelled) {
    QHash<QString, FailedJobs> found;
    if (runs.isEmpty())
        return found;
    QStringList variables;
    QStringList fields;
    QString selections;
    for (qsizetype index = 0; index < runs.size(); ++index) {
        variables.append(QStringLiteral("$u%1:URI!").arg(index));
        selections += QStringLiteral("r%1:resource(url:$u%1){...f}").arg(index);
        fields.append(QStringLiteral("u%1=https://%2/%3/actions/runs/%4")
                          .arg(QString::number(index), host, slug, runs.at(index)));
    }
    fields.prepend(
        QStringLiteral("query=query(%1){%2}"
                       "fragment f on WorkflowRun{databaseId checkSuite{checkRuns(first:20,"
                       "filterBy:{checkType:LATEST,conclusions:[FAILURE,TIMED_OUT,ACTION_REQUIRED,"
                       "STARTUP_FAILURE,STALE]}){totalCount nodes{databaseId name conclusion "
                       "steps(first:100){nodes{name status conclusion}}}}}}")
            .arg(variables.join(u','), selections));
    const auto data =
        QJsonDocument::fromJson(graphQl(program, host, fields, detailBudgetMs, cancelled))
            .object()
            .value("data")
            .toObject();
    for (qsizetype index = 0; index < runs.size(); ++index) {
        const auto run = data.value(QStringLiteral("r%1").arg(index)).toObject();
        if (QString::number(run.value("databaseId").toInteger()) != runs.at(index))
            continue;
        const auto checks = run.value("checkSuite").toObject().value("checkRuns").toObject();
        FailedJobs failed;
        for (const auto& value : checks.value("nodes").toArray()) {
            const auto job = value.toObject();
            const qint64 id = job.value("databaseId").toInteger();
            if (id <= 0)
                continue;
            auto entry =
                described(job.value("name").toString(), job.value("conclusion").toString());
            entry.insert("run_id", runs.at(index));
            entry.insert("job_id", QString::number(id));
            for (const auto& part : job.value("steps").toObject().value("nodes").toArray()) {
                const auto step = part.toObject();
                if (!hasFailed(step))
                    continue;
                entry.insert("failed_step", untrusted::label(step.value("name").toString()));
                break;
            }
            failed.jobs.append(entry);
        }
        failed.total = std::max(checks.value("totalCount").toInt(), int(failed.jobs.size()));
        found.insert(runs.at(index), failed);
    }
    return found;
}

void addFailures(QJsonObject& result, const FailedJobs& failed) {
    if (failed.jobs.isEmpty())
        return;
    QJsonArray named;
    for (const auto& entry :
         failed.jobs.first(std::min<qsizetype>(failed.jobs.size(), maxFailedJobs)))
        named.append(entry);
    result.insert("failed_jobs", named);
    if (failed.total > named.size())
        result.insert("failed_jobs_omitted", failed.total - named.size());
}

} // namespace

void addFailedRunJobs(QJsonObject& result, const QString& program, const QString& host,
                      const QString& slug, const QString& runId, const int attempt,
                      const std::atomic_bool* cancelled) {
    QElapsedTimer budget;
    budget.start();
    const auto failed = readFailedJobs(program, host, slug, {runId}, cancelled).value(runId);
    if (failed.jobs.isEmpty())
        return;
    // Asked after the jobs: if this attempt is still the latest, they were its own.
    const auto latest =
        readGitHub(program, host, QStringLiteral("repos/%1/actions/runs/%2").arg(slug, runId),
                   detailBudgetMs - static_cast<int>(budget.elapsed()), cancelled)
            .object();
    if (latest.value("run_attempt").toInt() == attempt)
        addFailures(result, failed);
}

void addFailedChecks(QJsonObject& result, const QString& program, const QString& host,
                     const QString& slug, const QJsonArray& checks,
                     const std::atomic_bool* cancelled) {
    // Only a link into this repository's own runs names a job here; any app can write the link.
    const QRegularExpression link(
        QStringLiteral(
            R"(\Ahttps://%1/%2/actions/runs/([1-9][0-9]{0,17})/job/([1-9][0-9]{0,17})\z)")
            .arg(QRegularExpression::escape(host), QRegularExpression::escape(slug)),
        QRegularExpression::CaseInsensitiveOption);
    FailedJobs failed;
    QStringList runs;
    for (const auto& value : checks) {
        const auto check = value.toObject();
        if (!hasFailed(check))
            continue;
        ++failed.total;
        if (failed.jobs.size() == maxFailedJobs)
            continue;
        const QString context = check.value("context").toString();
        auto entry = context.isEmpty() ? described(check.value("name").toString(),
                                                   check.value("conclusion").toString())
                                       : described(context, check.value("state").toString());
        if (const auto job = link.match(check.value("detailsUrl").toString()); job.hasMatch()) {
            entry.insert("run_id", job.captured(1));
            entry.insert("job_id", job.captured(2));
            if (runs.size() < maxDetailedRuns && !runs.contains(job.captured(1)))
                runs.append(job.captured(1));
        }
        failed.jobs.append(entry);
    }
    QHash<QString, QJsonValue> steps;
    for (const auto& run : readFailedJobs(program, host, slug, runs, cancelled)) {
        for (const auto& job : run.jobs) {
            if (job.contains("failed_step"))
                steps.insert(job.value("job_id").toString(), job.value("failed_step"));
        }
    }
    for (auto& entry : failed.jobs) {
        if (const auto step = steps.constFind(entry.value("job_id").toString());
            step != steps.cend())
            entry.insert("failed_step", *step);
    }
    addFailures(result, failed);
}

} // namespace faifocode::daemon::team_pull_requests
