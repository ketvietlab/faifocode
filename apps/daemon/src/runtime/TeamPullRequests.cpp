// ADR 0118: the pull request probe. `gh` is the tool the app's agents already use and sign in
// with; without it, or offline, every pull request is unknown and nothing is marked done.
#include "runtime/TeamPullRequests.h"

#include "ProcessEnvironment.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPullRequestStreams.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace faifocode::daemon::team_pull_requests {
namespace {

teams::PullRequestFact failure(const QString& error) {
    return {.state = {}, .mergeCommit = {}, .error = error};
}

} // namespace

QString findGh() {
    QString found = QStandardPaths::findExecutable(QStringLiteral("gh"));
    // A daemon started by the desktop app may not have the shell's path.
    if (found.isEmpty())
        found = QStandardPaths::findExecutable(
            QStringLiteral("gh"), {QStringLiteral("/opt/homebrew/bin"),
                                   QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin")});
    return found;
}

QProcessEnvironment ghEnvironment() {
    auto environment = tool_locations::processEnvironment();
    environment.remove(QStringLiteral("GH_DEBUG"));
    environment.remove(QStringLiteral("GH_FORCE_TTY"));
    environment.insert(QStringLiteral("GH_PROMPT_DISABLED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GH_NO_UPDATE_NOTIFIER"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return environment;
}

namespace {

// Nothing in `timedOut` when it answered, even with an error; set when it did not answer.
teams::PullRequestFact askOne(const QString& directory, const QString& program, const QString& url,
                              const int timeoutMs, const std::atomic_bool* cancelled,
                              bool* timedOut, const bool monitored, QJsonArray* checks = nullptr) {
    QProcess process;
    if (!directory.isEmpty())
        process.setWorkingDirectory(directory);
    process.setProcessEnvironment(ghEnvironment());
    process.start(
        program,
        {QStringLiteral("pr"), QStringLiteral("view"), url, QStringLiteral("--json"),
         monitored
             ? QStringLiteral(
                   "state,title,isDraft,mergeCommit,headRefOid,headRefName,baseRefName,url,"
                   "statusCheckRollup")
             : QStringLiteral(
                   "state,title,isDraft,mergeCommit,headRefOid,headRefName,baseRefName,url")});
    if (!process.waitForStarted(5000))
        return failure(QStringLiteral("gh could not be started."));
    // In short steps, so a daemon that stops does not wait for the network.
    QElapsedTimer clock;
    clock.start();
    bool finished = false;
    while (!(finished = process.waitForFinished(200)) && clock.elapsed() < timeoutMs &&
           !(cancelled && cancelled->load()))
        ;
    if (!finished) {
        process.kill();
        process.waitForFinished(1000);
        *timedOut = true;
        return failure(QStringLiteral("gh did not answer in time."));
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return failure(QStringLiteral("gh could not read the pull request."));
    const auto body = process.readAllStandardOutput();
    if (checks)
        *checks = QJsonDocument::fromJson(body).object().value("statusCheckRollup").toArray();
    return parse(body);
}

bool validHead(const QString& head) {
    static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-f]{40}\z)"));
    return sha.match(head).hasMatch();
}

QJsonObject workflowRun(const QJsonObject& run, const QString& slug) {
    const QString head = run.value("head_sha").toString();
    if (!validHead(head) ||
        run.value("repository").toObject().value("full_name").toString().toLower() != slug)
        return {};
    const qint64 id = run.value("id").toInteger();
    const int attempt = run.value("run_attempt").toInt();
    const QString status = run.value("status").toString();
    const QString conclusion = run.value("conclusion").toString();
    static const QSet<QString> statuses{"requested", "waiting",     "pending",
                                        "queued",    "in_progress", "completed"};
    static const QSet<QString> conclusions{"success",         "failure", "cancelled",
                                           "neutral",         "skipped", "timed_out",
                                           "action_required", "stale",   "startup_failure"};
    const QDateTime updated =
        QDateTime::fromString(run.value("updated_at").toString(), Qt::ISODate);
    if (id <= 0 || attempt <= 0 || !statuses.contains(status) || !updated.isValid())
        return {};
    return {{"run_id", QString::number(id)},
            {"attempt", attempt},
            {"head_commit", head},
            {"status", status},
            {"conclusion", conclusions.contains(conclusion) ? conclusion : QString{}},
            {"updated_at", updated.toUTC().toString(Qt::ISODateWithMs)}};
}

QJsonArray readWorkflowRuns(const QString& program, const QString& route, const QString& head,
                            int timeoutMs, const std::atomic_bool* cancelled) {
    if (!validHead(head))
        return {};
    const QString slug = route.section(u'/', 3, 4);
    const qint64 number = route.section(u'/', -1).toLongLong();
    const auto runs =
        readGitHub(program, QStringLiteral("github.com"),
                   QStringLiteral("repos/%1/actions/runs?head_sha=%2&per_page=100").arg(slug, head),
                   timeoutMs, cancelled)
            .object()
            .value("workflow_runs")
            .toArray();
    QJsonArray result;
    for (const auto& value : runs) {
        const auto source = value.toObject();
        auto run = workflowRun(source, slug);
        if (run.value("head_commit") != head)
            continue;
        // Keep head-level observations for the monitor and qualify PR badge evidence.
        const auto pulls = source.value("pull_requests").toArray();
        if (number > 0 && std::any_of(pulls.cbegin(), pulls.cend(), [number](const auto& pull) {
                return pull.toObject().value("number").toInteger() == number;
            }))
            run.insert("pull_request_number", number);
        result.append(run);
    }
    return result;
}

} // namespace

teams::PullRequestFact parse(const QByteArray& json) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("gh gave an answer that could not be read."));
    const QJsonObject object = document.object();
    const QString state = object.value(QStringLiteral("state")).toString().toLower();
    if (state != QStringLiteral("open") && state != QStringLiteral("merged") &&
        state != QStringLiteral("closed"))
        return failure(QStringLiteral("gh gave no known state."));
    // A squash or rebase merge has a merge commit too: the one on the base branch.
    const QString commit = object.value(QStringLiteral("mergeCommit"))
                               .toObject()
                               .value(QStringLiteral("oid"))
                               .toString();
    return {.state = state,
            .title = object.value(QStringLiteral("title")).toString(),
            .draft = object.value(QStringLiteral("isDraft")).toBool(),
            .mergeCommit = state == QStringLiteral("merged") ? commit : QString{},
            .error = {},
            .headCommit = object.value(QStringLiteral("headRefOid")).toString(),
            .headBranch = object.value(QStringLiteral("headRefName")).toString(),
            .baseBranch = object.value(QStringLiteral("baseRefName")).toString(),
            .url = object.value(QStringLiteral("url")).toString(),
            .repositoryId = teams::completion::repositoryId(object.value("url").toString()),
            .checkRollup = summarizeChecks(object.value("statusCheckRollup"))};
}

QHash<QString, teams::PullRequestFact> ask(const QString& directory, const QStringList& urls,
                                           const QString& program, const Limits limits,
                                           const std::atomic_bool* cancelled,
                                           const MonitoredBranches& branches) {
    QHash<QString, teams::PullRequestFact> facts;
    const QString tool = program.isEmpty() ? findGh() : program;
    QElapsedTimer clock;
    clock.start();
    // Once the batch stops, the rest is left out: unknown, not an error, asked next time.
    bool stopped = false;
    for (const QString& url : urls) {
        if (facts.contains(url))
            continue;
        if (tool.isEmpty()) {
            facts.insert(url, failure(QStringLiteral("The GitHub command line tool (gh) is not "
                                                     "installed.")));
            continue;
        }
        const qint64 left = limits.batchMs - clock.elapsed();
        stopped = stopped || left <= 0 || (cancelled && cancelled->load());
        if (stopped)
            break;
        bool timedOut = false;
        const QString route = TeamPullRequestStreams::route(url);
        const auto scopes = branches.values(route);
        auto fact =
            askOne(directory, tool, url, static_cast<int>(std::min<qint64>(limits.requestMs, left)),
                   cancelled, &timedOut, false);
        const auto matchesScope = [&](const teams::PullRequestFact& candidate) {
            return !route.isEmpty() && TeamPullRequestStreams::route(candidate.url) == route &&
                   std::any_of(scopes.cbegin(), scopes.cend(), [&](const auto& scope) {
                       return candidate.headBranch == scope.branch &&
                              candidate.baseBranch == scope.integration;
                   });
        };
        if (matchesScope(fact)) {
            const qint64 checkBudget = limits.batchMs - clock.elapsed();
            if (checkBudget > 0 && !(cancelled && cancelled->load())) {
                bool checksTimedOut = false;
                auto checked =
                    askOne(directory, tool, route,
                           static_cast<int>(std::min<qint64>(limits.requestMs, checkBudget)),
                           cancelled, &checksTimedOut, true);
                if (TeamPullRequestStreams::route(checked.url) == route &&
                    validHead(checked.headCommit))
                    fact = std::move(checked);
            }
            if (matchesScope(fact))
                fact.workflowRuns = readWorkflowRuns(
                    tool, route, fact.headCommit,
                    static_cast<int>(std::min<qint64>(5000, limits.batchMs - clock.elapsed())),
                    cancelled);
        }
        if (!matchesScope(fact))
            fact.checkRollup = {};
        facts.insert(url, std::move(fact));
        stopped = timedOut;
    }
    return facts;
}

QJsonObject pinnedRepository(const QString& directory) {
    auto origin =
        team_git::output(directory, {"remote", "get-url", "origin"}).value_or(QString{}).trimmed();
    if (teams::completion::repositoryId(origin).isEmpty())
        return {};
    if (origin.startsWith("git@") && !origin.contains("://"))
        origin = QStringLiteral("ssh://") + origin.replace(u':', u'/');
    const QUrl url(origin);
    const auto parts = url.path().split(u'/', Qt::SkipEmptyParts);
    static const QRegularExpression hostPattern(QStringLiteral(R"(\A[a-zA-Z0-9][a-zA-Z0-9.-]*\z)"));
    if (parts.size() != 2 || !hostPattern.match(url.host()).hasMatch())
        return {};
    QString name = parts[1];
    if (name.endsWith(".git"))
        name.chop(4);
    return {{"host", url.host().toLower()}, {"repository", (parts[0] + u'/' + name).toLower()}};
}

QString jobPullRequest(const QJsonObject& execution) {
    if (!execution.contains("pull_request"))
        return {};
    return QStringLiteral("https://%1/%2/pull/%3")
        .arg(execution.value("host").toString(), execution.value("repository").toString(),
             QString::number(execution.value("pull_request").toInteger()));
}

QJsonObject readJob(const QJsonObject& execution, const QString& tool,
                    const std::atomic_bool* cancelled) {
    const QString program = tool.isEmpty() ? findGh() : tool;
    if (program.isEmpty() || (cancelled && cancelled->load()))
        return {};
    const QString host = execution.value("host").toString();
    const QString slug = execution.value("repository").toString();
    const QString route = jobPullRequest(execution);
    if (!route.isEmpty()) {
        QElapsedTimer budget;
        budget.start();
        bool timedOut = false;
        QJsonArray checks;
        const auto fact = askOne(execution.value("cwd").toString(), program, route, 7000, cancelled,
                                 &timedOut, true, &checks);
        if (fact.url.compare(route, Qt::CaseInsensitive) != 0 || !validHead(fact.headCommit) ||
            fact.checkRollup.isEmpty())
            return {};
        QJsonObject result{{"host", host},
                           {"repository", slug},
                           {"pull_request", execution.value("pull_request")},
                           {"head_commit", fact.headCommit},
                           {"pr_state", fact.state},
                           {"checks", fact.checkRollup}};
        if (fact.headCommit != execution.value("head_commit")) {
            result.insert("outcome", "head_changed");
        } else if (fact.checkRollup.value("pending").toInt() == 0 &&
                   fact.checkRollup.value("unknown").toInt() == 0 && fact.state == "open") {
            QJsonObject required;
            if (!checkRequirements(program, host, slug, execution.value("pull_request").toInteger(),
                                   fact, checks, budget, cancelled, required))
                return {};
            if (!required.isEmpty())
                result.insert("required_checks", required);
        }
        return result;
    }
    const QString id = execution.value("run_id").toString();
    const int attempt = execution.value("attempt").toInt();
    QString endpoint = QStringLiteral("repos/%1/actions/runs/%2").arg(slug, id);
    if (attempt > 0)
        endpoint += QStringLiteral("/attempts/%1").arg(attempt);
    auto run = workflowRun(readGitHub(program, host, endpoint, 7000, cancelled).object(), slug);
    if (run.value("run_id") != id || (attempt > 0 && run.value("attempt") != attempt))
        return {};
    run.insert("host", host);
    run.insert("repository", slug);
    return run;
}

QString parseLink(const QByteArray& json) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isArray())
        return {};
    // Only a pull request that is open now: a closed or merged one may come from an earlier
    // use of the same branch name, and must not be recorded as the task's.
    QString best;
    QString bestAt;
    for (const QJsonValue& value : document.array()) {
        const QJsonObject object = value.toObject();
        const QString url = object.value(QStringLiteral("url")).toString();
        if (!url.startsWith(QStringLiteral("http")) ||
            object.value(QStringLiteral("state")).toString().toLower() != QStringLiteral("open"))
            continue;
        const QString at = object.value(QStringLiteral("createdAt")).toString();
        if (best.isEmpty() || at > bestAt) {
            best = url;
            bestAt = at;
        }
    }
    return best;
}

QHash<QString, QString> findLinks(const QList<Lookup>& lookups, const QString& program,
                                  const Limits limits, const std::atomic_bool* cancelled) {
    QHash<QString, QString> links;
    const QString tool = program.isEmpty() ? findGh() : program;
    if (tool.isEmpty())
        return links;
    QElapsedTimer clock;
    clock.start();
    for (const Lookup& lookup : lookups) {
        const qint64 left = limits.batchMs - clock.elapsed();
        if (left <= 0 || (cancelled && cancelled->load()))
            break;
        if (lookup.branch.isEmpty())
            continue;
        QProcess process;
        if (!lookup.directory.isEmpty())
            process.setWorkingDirectory(lookup.directory);
        QProcessEnvironment environment = tool_locations::processEnvironment();
        environment.insert(QStringLiteral("GH_PROMPT_DISABLED"), QStringLiteral("1"));
        environment.insert(QStringLiteral("GH_NO_UPDATE_NOTIFIER"), QStringLiteral("1"));
        environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
        process.setProcessEnvironment(environment);
        process.start(tool, {QStringLiteral("pr"), QStringLiteral("list"), QStringLiteral("--head"),
                             lookup.branch, QStringLiteral("--state"), QStringLiteral("all"),
                             QStringLiteral("--json"), QStringLiteral("url,state,createdAt")});
        if (!process.waitForStarted(5000))
            break;
        const qint64 limit = std::min<qint64>(limits.requestMs, left);
        QElapsedTimer request;
        request.start();
        bool finished = false;
        while (!(finished = process.waitForFinished(200)) && request.elapsed() < limit &&
               !(cancelled && cancelled->load()))
            ;
        if (!finished) {
            process.kill();
            process.waitForFinished(1000);
            break; // the network is likely gone: the rest waits for the next check
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
            continue;
        const QString url = parseLink(process.readAllStandardOutput());
        if (!url.isEmpty())
            links.insert(lookup.taskId, url);
    }
    return links;
}

QString commentUrl(const QByteArray& output) {
    const QStringList lines = QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts);
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        const QString line = it->trimmed();
        if (line.startsWith(QStringLiteral("https://")) && line.contains(u'#') &&
            !line.contains(u' '))
            return line;
    }
    return {};
}

teams::ReviewComment comment(const QString& directory, const QString& url, const QString& body,
                             const QString& program, const int timeoutMs,
                             const std::atomic_bool* cancelled) {
    const auto failed = [](const QString& error) {
        return teams::ReviewComment{.url = {}, .error = error};
    };
    const QString tool = program.isEmpty() ? findGh() : program;
    if (tool.isEmpty())
        return failed(QStringLiteral("The GitHub command line tool (gh) is not installed."));
    QProcess process;
    if (!directory.isEmpty())
        process.setWorkingDirectory(directory);
    QProcessEnvironment environment = tool_locations::processEnvironment();
    environment.insert(QStringLiteral("GH_PROMPT_DISABLED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GH_NO_UPDATE_NOTIFIER"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    process.setProcessEnvironment(environment);
    process.start(tool, {QStringLiteral("pr"), QStringLiteral("comment"), url,
                         QStringLiteral("--body-file"), QStringLiteral("-")});
    if (!process.waitForStarted(5000))
        return failed(QStringLiteral("gh could not be started."));
    process.write(body.toUtf8());
    process.closeWriteChannel();
    QElapsedTimer clock;
    clock.start();
    bool finished = false;
    while (!(finished = process.waitForFinished(200)) && clock.elapsed() < timeoutMs &&
           !(cancelled && cancelled->load()))
        ;
    if (!finished) {
        process.kill();
        process.waitForFinished(1000);
        return failed(QStringLiteral("gh did not answer in time."));
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const QString message =
            QString::fromUtf8(process.readAllStandardError()).trimmed().section(u'\n', 0, 0);
        return failed(message.isEmpty() ? QStringLiteral("gh failed.") : message.left(200));
    }
    const QString link = commentUrl(process.readAllStandardOutput());
    return link.isEmpty() ? failed(QStringLiteral("gh posted the comment but gave no link."))
                          : teams::ReviewComment{.url = link, .error = {}};
}

} // namespace faifocode::daemon::team_pull_requests
