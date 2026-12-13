#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPullRequests.h"

#include <QDateTime>
#include <QProcess>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <optional>
#include <tuple>

namespace faifocode::daemon::team_pull_requests {

QJsonDocument readGitHub(const QString& program, const QString& host, const QString& endpoint,
                         int timeoutMs, const std::atomic_bool* cancelled) {
    if (timeoutMs <= 0 || (cancelled && cancelled->load()))
        return {};
    QProcess process;
    process.setProcessEnvironment(ghEnvironment());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, {QStringLiteral("api"), QStringLiteral("--hostname"), host, endpoint});
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray body;
    while (process.state() != QProcess::NotRunning && elapsed.elapsed() < timeoutMs &&
           !(cancelled && cancelled->load()) && body.size() <= 4 * 1024 * 1024) {
        process.waitForReadyRead(100);
        body += process.readAllStandardOutput();
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    body += process.readAllStandardOutput();
    if (body.size() > 4 * 1024 * 1024 || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return {};
    return QJsonDocument::fromJson(body);
}

QJsonObject summarizeChecks(const QJsonValue& value) {
    QJsonObject counts;
    if (!value.isArray())
        return counts;
    counts = {{"pending", 0},   {"succeeded", 0}, {"failed", 0},
              {"cancelled", 0}, {"other", 0},     {"unknown", 0}};
    for (const auto& item : value.toArray()) {
        const auto check = item.toObject();
        const QString state = check.value("state").toString();
        const QString status = check.value("status").toString();
        const QString conclusion = check.value("conclusion").toString();
        QString key = QStringLiteral("unknown");
        if ((!status.isEmpty() && status != "COMPLETED") || state == "PENDING" ||
            state == "EXPECTED")
            key = QStringLiteral("pending");
        else if (state == "SUCCESS" || conclusion == "SUCCESS")
            key = QStringLiteral("succeeded");
        else if (conclusion == "CANCELLED")
            key = QStringLiteral("cancelled");
        else if (conclusion == "SKIPPED" || conclusion == "NEUTRAL")
            key = QStringLiteral("other");
        else if (state == "ERROR" || state == "FAILURE" || conclusion == "FAILURE" ||
                 conclusion == "TIMED_OUT" || conclusion == "ACTION_REQUIRED" ||
                 conclusion == "STARTUP_FAILURE" || conclusion == "STALE")
            key = QStringLiteral("failed");
        counts.insert(key, counts.value(key).toInt() + 1);
    }
    return counts;
}

namespace {
constexpr int requestBudgetMs = 7000;

struct Requirements {
    QHash<QString, QSet<qint64>> checks;
    QJsonArray workflows;
};

// No admin-scoped endpoints are needed to read classic and ruleset status requirements.
std::optional<Requirements> readRequirements(const QString& program, const QString& host,
                                             const QString& slug, const QString& base,
                                             const QElapsedTimer& budget,
                                             const std::atomic_bool* cancelled) {
    if (base.isEmpty())
        return std::nullopt;
    const QString branch = QString::fromLatin1(QUrl::toPercentEncoding(base));
    const auto branchInfo =
        readGitHub(program, host, QStringLiteral("repos/%1/branches/%2").arg(slug, branch),
                   requestBudgetMs - budget.elapsed(), cancelled)
            .object();
    if (branchInfo.value("name").toString() != base)
        return std::nullopt;
    const auto protection = branchInfo.value("protection").toObject();
    const auto classic = protection.value("required_status_checks").toObject();
    if (branchInfo.value("protected").toBool() && !protection.contains("required_status_checks"))
        return std::nullopt;
    Requirements required;
    if (classic.value("enforcement_level") != "off") {
        for (const auto& value : classic.value("checks").toArray()) {
            const auto check = value.toObject();
            required.checks[check.value("context").toString()].insert(
                check.value("app_id").toInteger());
        }
        for (const auto& value : classic.value("contexts").toArray()) {
            if (!required.checks.contains(value.toString()))
                required.checks[value.toString()].insert(0);
        }
    }
    for (int page = 1;; ++page) {
        const auto active =
            readGitHub(program, host,
                       QStringLiteral("repos/%1/rules/branches/%2?per_page=100&page=%3")
                           .arg(slug, branch, QString::number(page)),
                       requestBudgetMs - budget.elapsed(), cancelled);
        if (!active.isArray())
            return std::nullopt;
        const auto rules = active.array();
        for (const auto& value : rules) {
            const auto rule = value.toObject();
            const auto parameters = rule.value("parameters").toObject();
            if (rule.value("type") == "workflows") {
                const auto workflows = parameters.value("workflows");
                if (!workflows.isArray() || workflows.toArray().isEmpty())
                    return std::nullopt;
                for (const auto& workflow : workflows.toArray()) {
                    const auto definition = workflow.toObject();
                    if (definition.value("repository_id").toInteger() <= 0 ||
                        !definition.value("path").toString().startsWith(".github/workflows/"))
                        return std::nullopt;
                    if (!required.workflows.contains(workflow))
                        required.workflows.append(workflow);
                }
                continue;
            }
            if (rule.value("type") != "required_status_checks")
                continue;
            const auto checks = parameters.value("required_status_checks");
            if (!checks.isArray())
                return std::nullopt;
            for (const auto& entry : checks.toArray()) {
                const auto check = entry.toObject();
                required.checks[check.value("context").toString()].insert(
                    check.value("integration_id").toInteger());
            }
        }
        if (rules.size() < 100)
            return required;
    }
}

void addRequiredResults(QJsonObject& counts, const QJsonArray& results) {
    if (results.isEmpty()) {
        counts.insert("pending", counts.value("pending").toInt() + 1);
        return;
    }
    const auto observed = summarizeChecks(results);
    for (const auto* state : {"pending", "unknown", "failed", "cancelled", "succeeded", "other"})
        counts.insert(state, counts.value(state).toInt() + observed.value(state).toInt());
}

// The status list is newest first and includes the creator. Resolve the authenticated bot
// identity through GitHub's app metadata, never through a status URL or display name.
std::optional<QJsonArray> readAppStatuses(const QString& program, const QString& host,
                                          const QString& slug, const QString& head,
                                          const QHash<QString, QSet<qint64>>& expected,
                                          const QElapsedTimer& budget,
                                          const std::atomic_bool* cancelled) {
    QJsonArray results;
    QHash<QString, qint64> apps;
    auto remaining = expected;
    QSet<QString> seenContexts;
    constexpr int maxStatusPages = 10;
    for (int page = 1; page <= maxStatusPages; ++page) {
        const auto response =
            readGitHub(program, host,
                       QStringLiteral("repos/%1/commits/%2/statuses?per_page=100&page=%3")
                           .arg(slug, head, QString::number(page)),
                       requestBudgetMs - budget.elapsed(), cancelled);
        if (!response.isArray())
            return std::nullopt;
        const auto statuses = response.array();
        for (const auto& value : statuses) {
            const auto status = value.toObject();
            const QString context = status.value("context").toString().toCaseFolded();
            auto sources = remaining.find(context);
            if (sources == remaining.end())
                continue;
            const bool newestForContext = !seenContexts.contains(context);
            seenContexts.insert(context);
            const auto creator = status.value("creator").toObject();
            const QString login = creator.value("login").toString();
            static const QRegularExpression bot(QStringLiteral(R"(\A([a-zA-Z0-9-]+)\[bot\]\z)"));
            const auto match = bot.match(login);
            if (creator.value("type") != "Bot" || !match.hasMatch())
                continue;
            const QString appSlug = match.captured(1);
            if (!apps.contains(appSlug)) {
                const auto app = readGitHub(program, host, QStringLiteral("apps/%1").arg(appSlug),
                                            requestBudgetMs - budget.elapsed(), cancelled)
                                     .object();
                if (app.value("slug").toString().compare(appSlug, Qt::CaseInsensitive) != 0 ||
                    app.value("id").toInteger() <= 0)
                    return std::nullopt;
                apps.insert(appSlug, app.value("id").toInteger());
            }
            const qint64 appId = apps.value(appSlug);
            if (!sources->remove(appId))
                continue;
            const auto state = status.value("state").toString().toUpper();
            // GitHub documents newest-first ordering, but does not promise that branch
            // protection falls back to an older success when a newer source took over.
            if (newestForContext || state != "SUCCESS")
                results.append(
                    QJsonObject{{"context", context}, {"app_id", appId}, {"state", state}});
            if (sources->isEmpty())
                remaining.erase(sources);
        }
        if (remaining.isEmpty() || statuses.size() < 100)
            return results;
    }
    return results;
}

bool checkWorkflows(const QString& program, const QString& host, const QString& slug,
                    qint64 pullRequest, const QString& head, const QJsonArray& workflows,
                    const QElapsedTimer& budget, const std::atomic_bool* cancelled,
                    QJsonObject& counts) {
    if (workflows.isEmpty())
        return true;
    QHash<qint64, QString> sourceRepositories;
    for (const auto& value : workflows) {
        const qint64 id = value.toObject().value("repository_id").toInteger();
        if (sourceRepositories.contains(id))
            continue;
        const auto source = readGitHub(program, host, QStringLiteral("repositories/%1").arg(id),
                                       requestBudgetMs - budget.elapsed(), cancelled)
                                .object();
        const QString name = source.value("full_name").toString().toLower();
        if (source.value("id").toInteger() != id || name.isEmpty())
            return false;
        sourceRepositories.insert(id, name);
    }

    QList<QJsonObject> latest(workflows.size());
    for (int page = 1;; ++page) {
        const auto response =
            readGitHub(program, host,
                       QStringLiteral("repos/%1/actions/runs?head_sha=%2&per_page=100&page=%3")
                           .arg(slug, head, QString::number(page)),
                       requestBudgetMs - budget.elapsed(), cancelled)
                .object();
        if (!response.value("workflow_runs").isArray())
            return false;
        const auto runs = response.value("workflow_runs").toArray();
        for (const auto& value : runs) {
            const auto run = value.toObject();
            const auto repository = run.value("repository").toObject();
            if (run.value("head_sha") != head ||
                repository.value("full_name").toString().toLower() != slug ||
                (run.value("event") != "pull_request" &&
                 run.value("event") != "pull_request_target"))
                continue;
            const auto pulls = run.value("pull_requests").toArray();
            if (std::none_of(pulls.cbegin(), pulls.cend(), [pullRequest](const QJsonValue& pull) {
                    return pull.toObject().value("number").toInteger() == pullRequest;
                }))
                continue;
            const QString location = run.value("path").toString();
            const qsizetype at = location.lastIndexOf(u'@');
            const QString path = at < 0 ? location : location.first(at);
            const QString version = at < 0 ? QString{} : location.sliced(at + 1);
            const auto created =
                QDateTime::fromString(run.value("created_at").toString(), Qt::ISODate);
            if (!created.isValid() || run.value("id").toInteger() <= 0 ||
                run.value("run_attempt").toInteger() <= 0)
                continue;
            for (qsizetype index = 0; index < workflows.size(); ++index) {
                const auto definition = workflows.at(index).toObject();
                const qint64 sourceId = definition.value("repository_id").toInteger();
                const QString configuredPath = definition.value("path").toString();
                const auto sourcePrefix = sourceRepositories.value(sourceId) + u'/';
                const bool qualifiedPath = path.startsWith(sourcePrefix, Qt::CaseInsensitive) &&
                                           path.sliced(sourcePrefix.size()) == configuredPath;
                if (!qualifiedPath &&
                    (repository.value("id").toInteger() != sourceId || path != configuredPath))
                    continue;
                const QString sha = definition.value("sha").toString();
                const QString ref = definition.value("ref").toString();
                const auto shortRef = [](const QString& value) {
                    return value.startsWith("refs/heads/")  ? value.sliced(11)
                           : value.startsWith("refs/tags/") ? value.sliced(10)
                                                            : value;
                };
                const bool matchesRef =
                    ref.isEmpty() || version == ref ||
                    ((!ref.startsWith("refs/") || !version.startsWith("refs/")) &&
                     shortRef(version) == shortRef(ref));
                if (sha.isEmpty() ? !matchesRef : version != sha)
                    continue;
                auto& current = latest[index];
                const auto priority = [](const QJsonObject& candidate, const QDateTime& date) {
                    return std::tuple{date, candidate.value("id").toInteger(),
                                      candidate.value("run_attempt").toInteger()};
                };
                const auto currentDate =
                    QDateTime::fromString(current.value("created_at").toString(), Qt::ISODate);
                if (current.isEmpty() || priority(run, created) > priority(current, currentDate))
                    current = run;
            }
        }
        if (runs.size() < 100)
            break;
    }
    for (const auto& run : latest) {
        QJsonArray result;
        if (!run.isEmpty())
            result.append(
                QJsonObject{{"status", run.value("status").toString().toUpper()},
                            {"conclusion", run.value("conclusion").toString().toUpper()}});
        addRequiredResults(counts, result);
    }
    return true;
}

} // namespace

bool checkRequirements(const QString& program, const QString& host, const QString& slug,
                       qint64 pullRequest, const teams::PullRequestFact& fact,
                       const QJsonArray& checks, QElapsedTimer& budget,
                       const std::atomic_bool* cancelled, QJsonObject& counts) {
    const auto required = readRequirements(program, host, slug, fact.baseBranch, budget, cancelled);
    if (!required)
        return false;
    QSet<QString> reportedRuns;
    QSet<QString> reportedStatuses;
    for (const auto& value : checks) {
        const auto check = value.toObject();
        if (const QString name = check.value("name").toString(); !name.isEmpty())
            reportedRuns.insert(name);
        if (const QString context = check.value("context").toString(); !context.isEmpty())
            reportedStatuses.insert(context.toCaseFolded());
    }
    // GitHub commit status contexts are case-insensitive. Keep CheckRun names as reported.
    QHash<QString, QSet<qint64>> expectedStatuses;
    for (auto entry = required->checks.cbegin(); entry != required->checks.cend(); ++entry) {
        const QString context = entry.key().toCaseFolded();
        if (!reportedStatuses.contains(context))
            continue;
        for (const qint64 app : entry.value()) {
            if (app > 0)
                expectedStatuses[context].insert(app);
        }
    }
    const auto statuses = expectedStatuses.isEmpty()
                              ? std::optional<QJsonArray>(QJsonArray{})
                              : readAppStatuses(program, host, slug, fact.headCommit,
                                                expectedStatuses, budget, cancelled);
    if (!statuses)
        return false;
    for (auto entry = required->checks.cbegin(); entry != required->checks.cend(); ++entry) {
        const bool hasRun = reportedRuns.contains(entry.key());
        const QString context = entry.key().toCaseFolded();
        const bool hasStatus = reportedStatuses.contains(context);
        if (!hasRun && !hasStatus) {
            addRequiredResults(counts, {});
            continue;
        }
        for (const qint64 app : entry.value()) {
            if (app <= 0)
                continue;
            if (hasStatus) {
                QJsonArray authoredStatuses;
                for (const auto& value : *statuses) {
                    const auto status = value.toObject();
                    if (status.value("app_id").toInteger() == app &&
                        status.value("context") == context)
                        authoredStatuses.append(status);
                }
                addRequiredResults(counts, authoredStatuses);
            }
            if (!hasRun)
                continue;
            QJsonArray authoredRuns;
            const QString name = QString::fromLatin1(QUrl::toPercentEncoding(entry.key()));
            const auto response =
                readGitHub(
                    program, host,
                    QStringLiteral("repos/%1/commits/%2/check-runs?check_name=%3&per_page=100")
                        .arg(slug, fact.headCommit, name),
                    requestBudgetMs - budget.elapsed(), cancelled)
                    .object();
            if (!response.value("check_runs").isArray())
                return false;
            for (const auto& value : response.value("check_runs").toArray()) {
                const auto check = value.toObject();
                if (check.value("app").toObject().value("id").toInteger() == app &&
                    check.value("head_sha") == fact.headCommit &&
                    check.value("name") == entry.key())
                    authoredRuns.append(QJsonObject{
                        {"status", check.value("status").toString().toUpper()},
                        {"conclusion", check.value("conclusion").toString().toUpper()}});
            }
            addRequiredResults(counts, authoredRuns);
        }
    }
    return checkWorkflows(program, host, slug, pullRequest, fact.headCommit, required->workflows,
                          budget, cancelled, counts);
}

} // namespace faifocode::daemon::team_pull_requests
