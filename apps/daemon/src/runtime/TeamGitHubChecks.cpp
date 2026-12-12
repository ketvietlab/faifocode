#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPullRequests.h"

#include <QProcess>
#include <QUrl>

#include <optional>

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
// No admin-scoped endpoints are needed to read classic and ruleset status requirements.
std::optional<QHash<QString, QSet<qint64>>>
requiredChecks(const QString& program, const QString& host, const QString& slug,
               const QString& base, QElapsedTimer& budget, const std::atomic_bool* cancelled) {
    if (base.isEmpty())
        return std::nullopt;
    const QString branch = QString::fromLatin1(QUrl::toPercentEncoding(base));
    const auto branchInfo =
        readGitHub(program, host, QStringLiteral("repos/%1/branches/%2").arg(slug, branch),
                   7000 - budget.elapsed(), cancelled)
            .object();
    if (branchInfo.value("name").toString() != base)
        return std::nullopt;
    const auto protection = branchInfo.value("protection").toObject();
    const auto classic = protection.value("required_status_checks").toObject();
    if (branchInfo.value("protected").toBool() && !protection.contains("required_status_checks"))
        return std::nullopt;
    QHash<QString, QSet<qint64>> required;
    if (classic.value("enforcement_level") != "off") {
        for (const auto& value : classic.value("checks").toArray()) {
            const auto check = value.toObject();
            required[check.value("context").toString()].insert(check.value("app_id").toInteger());
        }
        for (const auto& value : classic.value("contexts").toArray()) {
            if (!required.contains(value.toString()))
                required[value.toString()].insert(0);
        }
    }
    for (int page = 1;; ++page) {
        const auto active =
            readGitHub(program, host,
                       QStringLiteral("repos/%1/rules/branches/%2?per_page=100&page=%3")
                           .arg(slug, branch, QString::number(page)),
                       7000 - budget.elapsed(), cancelled);
        if (!active.isArray())
            return std::nullopt;
        const auto rules = active.array();
        for (const auto& value : rules) {
            const auto rule = value.toObject();
            if (rule.value("type") != "required_status_checks")
                continue;
            const auto checks = rule.value("parameters").toObject().value("required_status_checks");
            if (!checks.isArray())
                return std::nullopt;
            for (const auto& entry : checks.toArray()) {
                const auto check = entry.toObject();
                required[check.value("context").toString()].insert(
                    check.value("integration_id").toInteger());
            }
        }
        if (rules.size() < 100)
            return required;
    }
}

} // namespace

bool checkRequirements(const QString& program, const QString& host, const QString& slug,
                       const teams::PullRequestFact& fact, const QJsonArray& checks,
                       QElapsedTimer& budget, const std::atomic_bool* cancelled,
                       QJsonObject& counts) {
    const auto required = requiredChecks(program, host, slug, fact.baseBranch, budget, cancelled);
    if (!required)
        return false;
    QSet<QString> reported;
    for (const auto& value : checks) {
        const auto check = value.toObject();
        reported.insert(check.value("name").toString(check.value("context").toString()));
    }
    for (auto entry = required->cbegin(); entry != required->cend(); ++entry) {
        if (!reported.contains(entry.key())) {
            counts.insert("pending", counts.value("pending").toInt() + 1);
            continue;
        }
        for (const qint64 app : entry.value()) {
            if (app <= 0)
                continue;
            const QString name = QString::fromLatin1(QUrl::toPercentEncoding(entry.key()));
            const auto response =
                readGitHub(
                    program, host,
                    QStringLiteral("repos/%1/commits/%2/check-runs?check_name=%3&per_page=100")
                        .arg(slug, fact.headCommit, name),
                    7000 - budget.elapsed(), cancelled)
                    .object();
            if (!response.value("check_runs").isArray())
                return false;
            QJsonArray authored;
            for (const auto& value : response.value("check_runs").toArray()) {
                const auto check = value.toObject();
                if (check.value("app").toObject().value("id").toInteger() == app &&
                    check.value("head_sha") == fact.headCommit &&
                    check.value("name") == entry.key())
                    authored.append(QJsonObject{
                        {"status", check.value("status").toString().toUpper()},
                        {"conclusion", check.value("conclusion").toString().toUpper()}});
            }
            const auto appCounts = summarizeChecks(authored);
            for (const auto* state : {"pending", "unknown", "failed", "cancelled"})
                counts.insert(state, counts.value(state).toInt() + appCounts.value(state).toInt());
            if (authored.isEmpty())
                counts.insert("pending", counts.value("pending").toInt() + 1);
        }
    }
    return true;
}

} // namespace faifocode::daemon::team_pull_requests
