// SPDX-License-Identifier: MPL-2.0
// Pull requests on GitHub behind a scripted `gh`. Each one is described once and answered in the
// shape of every request the daemon makes for it: `gh pr view`, the batched GraphQL queries,
// `actions/runs` and `pulls?head=`. Every call is noted. No network.
#pragma once

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QTemporaryDir>

namespace faifocode::daemon::fixtures {

struct FakePullRequest final {
    QString repository{QStringLiteral("octo/widgets")};
    int number{0};
    QString state{QStringLiteral("OPEN")};
    QString branch{QStringLiteral("work")};
    QString base{QStringLiteral("integration")};
    QString head{QString(40, u'a')};
    QString mergeCommit;
    QString headOwner{QStringLiteral("octo")};
    bool draft{false};
    // As GitHub gives them: {status, conclusion} of a check run, {state} of a commit status.
    QJsonArray checks;
    // As `actions/runs` gives them, without what the fixture fills in.
    QJsonArray runs;
    // GitHub has a further page of checks behind the batch's first one.
    bool moreChecks{false};
    // The batch does not answer for it, while `gh pr view` does.
    bool missedByBatch{false};

    [[nodiscard]] QString url() const {
        return QStringLiteral("https://github.com/%1/pull/%2").arg(repository).arg(number);
    }
};

inline QJsonObject fakeRun(const qint64 id, const int attempt, const QString& status,
                           const QString& conclusion, const QString& updatedAt) {
    return {{"id", id},
            {"run_attempt", attempt},
            {"status", status},
            {"conclusion", conclusion.isEmpty() ? QJsonValue() : QJsonValue(conclusion)},
            {"updated_at", updatedAt}};
}

class FakeGitHub final {
  public:
    FakeGitHub() {
        QFile gh(tool());
        if (!gh.open(QIODevice::WriteOnly))
            return;
        gh.write(R"sh(#!/bin/sh
cd "$(dirname "$0")" || exit 1
printf '%s\n' "$*" >> calls
hold() {
  if test -f "hold-$1"; then echo $$ >> held; exec sleep 30; fi
}
file() { printf '%s' "$*" | tr '/: ' '---' | tr 'A-Z' 'a-z'; }
case "$1 $2" in
'pr view')
  hold view
  key=$(file "$(printf '%s' "$3" | sed 's|https://[^/]*/||;s|/pull/|-|')")
  hold "view-$key"
  if test -f view-offline; then echo 'error connecting to api.github.com' >&2; exit 1; fi
  if ! test -f "view-$key.json"; then
    echo "GraphQL: Could not resolve to a PullRequest with the number of ${3##*/}. (repository.pullRequest)" >&2
    exit 1
  fi
  case "$5" in
  *statusCheckRollup*) exec cat "checked-$key.json" ;;
  *) exec cat "view-$key.json" ;;
  esac ;;
'api graphql')
  hold graphql
  test ! -f graphql-offline || exit 1
  for argument in "$@"; do
    case "$argument" in
    owner=*) owner=${argument#*=} ;;
    name=*) name=${argument#*=} ;;
    query=*) query=${argument#*=} ;;
    esac
  done
  body= errors= code=0
  for pair in $(printf '%s' "$query" | grep -o 'p[0-9]*:pullRequest(number:[0-9]*' |
      sed 's/:pullRequest(number:/=/'); do
    node="node-$(file "$owner/$name-${pair#*=}").json"
    if test -f "$node"; then
      body="$body${body:+,}\"${pair%%=*}\":$(cat "$node")"
    else
      body="$body${body:+,}\"${pair%%=*}\":null"
      errors="$errors${errors:+,}{\"type\":\"NOT_FOUND\",\"path\":[\"repository\",\"${pair%%=*}\"]}"
      code=1
    fi
  done
  for argument in "$@"; do
    case "$argument" in h[0-9]*=*)
      alias=${argument%%=*}
      nodes="connection-$(file "$owner/$name-${argument#*=}").json"
      body="$body${body:+,}\"b${alias#h}\":$(cat "$nodes" 2>/dev/null ||
        echo '{"pageInfo":{"hasNextPage":false},"nodes":[]}')" ;;
    esac
  done
  printf '{"data":{"repository":{%s}}%s}\n' "$body" "${errors:+,\"errors\":[$errors]}"
  exit $code ;;
'api --hostname')
  case "$4" in
  */actions/runs\?*)
    hold runs
    slug=${4#repos/}; slug=${slug%%/actions/*}
    head=${4#*head_sha=}; head=${head%%&*}
    exec cat "runs-$(file "$slug-$head").json" ;;
  */pulls\?*)
    slug=${4#repos/}; slug=${slug%%/pulls\?*}
    branch=$(printf '%s' "${4#*%3A}" | sed 's/%2F/-/g')
    pulls="pulls-$(file "$slug-$branch").json"
    if test -f "$pulls"; then exec cat "$pulls"; fi
    echo '[]'; exit 0 ;;
  esac ;;
esac
exit 1
)sh");
        gh.close();
        gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    [[nodiscard]] QString path() const { return directory_.path(); }
    [[nodiscard]] QString tool() const { return directory_.filePath("gh"); }

    // What GitHub says from now on of one pull request.
    void set(const FakePullRequest& pull) {
        const QString key = pull.repository + u'-' + QString::number(pull.number);
        const bool fork = pull.headOwner != pull.repository.section(u'/', 0, 0);
        const QJsonValue mergeCommit =
            pull.mergeCommit.isEmpty() ? QJsonValue() : QJsonObject{{"oid", pull.mergeCommit}};
        QJsonObject view{
            {"state", pull.state},      {"title", QStringLiteral("Work %1").arg(pull.number)},
            {"isDraft", pull.draft},    {"mergeCommit", mergeCommit},
            {"headRefOid", pull.head},  {"headRefName", pull.branch},
            {"baseRefName", pull.base}, {"url", pull.url()},
            {"isCrossRepository", fork}};
        write("view-" + key, view);
        auto node = view;
        view.insert("statusCheckRollup", pull.checks);
        write("checked-" + key, view);

        QJsonArray suites{QJsonObject{
            {"status", "QUEUED"}, {"conclusion", {}}, {"workflowRun", {}}}}; // another app's
        QJsonArray runs;
        for (const auto& value : pull.runs) {
            auto run = value.toObject();
            suites.append(QJsonObject{
                {"status", run.value("status").toString().toUpper()},
                {"conclusion", run.value("conclusion").isString()
                                   ? QJsonValue(run.value("conclusion").toString().toUpper())
                                   : QJsonValue()},
                {"workflowRun", QJsonObject{{"databaseId", run.value("id")},
                                            {"updatedAt", run.value("updated_at")}}}});
            run.insert("head_sha", pull.head);
            run.insert("repository", QJsonObject{{"full_name", pull.repository}});
            run.insert("pull_requests", QJsonArray{QJsonObject{{"number", pull.number}}});
            runs.append(run);
        }
        write("runs-" + pull.repository + u'-' + pull.head, QJsonObject{{"workflow_runs", runs}});
        const QJsonObject onePage{{"hasNextPage", false}};
        const QJsonValue rollup =
            pull.checks.isEmpty()
                ? QJsonValue()
                : QJsonObject{
                      {"contexts",
                       QJsonObject{{"pageInfo", QJsonObject{{"hasNextPage", pull.moreChecks}}},
                                   {"nodes", pull.moreChecks ? QJsonArray{pull.checks.first()}
                                                             : pull.checks}}}};
        const QJsonObject commit{
            {"statusCheckRollup", rollup},
            {"checkSuites", QJsonObject{{"pageInfo", onePage}, {"nodes", suites}}}};
        node.insert("commits", QJsonObject{{"nodes", QJsonArray{QJsonObject{{"commit", commit}}}}});
        node.insert("reviewDecision", "APPROVED");
        node.insert("mergeable", "MERGEABLE");
        node.insert("comments", QJsonObject{{"nodes", QJsonArray{}}});
        if (pull.missedByBatch)
            QFile::remove(file("node-" + key));
        else
            write("node-" + key, node);

        pulls_[pull.url()] = pull;
        branches(pull.repository, pull.branch);
    }

    // GitHub no longer has it.
    void remove(const FakePullRequest& pull) const {
        const QString key = pull.repository + u'-' + QString::number(pull.number);
        for (const auto* kind : {"view-", "checked-", "node-"})
            QFile::remove(file(kind + key));
    }

    // More open pull requests from forks' branches of that name than one page has.
    void crowd(const QString& repository, const QString& branch) const {
        write(
            "connection-" + repository + u'-' + branch,
            QJsonObject{{"pageInfo", QJsonObject{{"hasNextPage", true}}}, {"nodes", QJsonArray{}}});
    }

    // "graphql-offline" and "view-offline" refuse the batched and the single reads; "hold-graphql",
    // "hold-view", "hold-runs" and "hold-view-<owner>-<name>-<number>" never answer.
    void mark(const QString& name, const bool on = true) const {
        if (on) {
            QFile marker(directory_.filePath(name));
            if (marker.open(QIODevice::WriteOnly))
                marker.close();
        } else {
            QFile::remove(directory_.filePath(name));
        }
    }

    [[nodiscard]] QStringList lines(const QString& name) const {
        QFile log(directory_.filePath(name));
        return log.open(QIODevice::ReadOnly)
                   ? QString::fromUtf8(log.readAll()).split(u'\n', Qt::SkipEmptyParts)
                   : QStringList{};
    }

    // The calls since the last time, by the place in the code that makes them.
    [[nodiscard]] QMap<QString, int> takeCalls() const {
        QMap<QString, int> counts;
        for (const auto& call : lines("calls")) {
            if (call.startsWith("pr view"))
                ++counts[call.contains("statusCheckRollup") ? "view with checks" : "view"];
            else if (call.startsWith("api graphql"))
                ++counts[call.contains("pullRequests(") ? "batched links"
                                                        : "batched pull requests"];
            else if (call.contains("/actions/runs?"))
                ++counts["runs"];
            else if (call.contains("/pulls?"))
                ++counts["links"];
            else
                ++counts["other"];
        }
        QFile::remove(directory_.filePath("calls"));
        return counts;
    }

  private:
    void branches(const QString& repository, const QString& branch) const {
        QJsonArray nodes;
        QJsonArray entries;
        for (const auto& pull : pulls_) {
            if (pull.repository != repository || pull.branch != branch || pull.state != "OPEN")
                continue;
            const QString name = repository.section(u'/', 1, 1);
            const QString source = pull.headOwner + u'/' + name;
            nodes.append(
                QJsonObject{{"url", pull.url()},
                            {"state", pull.state},
                            {"headRefName", pull.branch},
                            {"headRefOid", pull.head},
                            {"baseRefName", pull.base},
                            {"headRepository", QJsonObject{{"nameWithOwner", source}}},
                            {"headRepositoryOwner", QJsonObject{{"login", pull.headOwner}}},
                            {"baseRepository", QJsonObject{{"nameWithOwner", repository}}}});
            // The request names the owner of the branch.
            if (pull.headOwner != repository.section(u'/', 0, 0))
                continue;
            const auto side = [](const QString& ref, const QString& slug) {
                return QJsonObject{{"ref", ref}, {"repo", QJsonObject{{"full_name", slug}}}};
            };
            auto head = side(pull.branch, source);
            head.insert("sha", pull.head);
            entries.append(QJsonObject{{"html_url", pull.url()},
                                       {"state", "open"},
                                       {"head", head},
                                       {"base", side(pull.base, repository)}});
        }
        write("connection-" + repository + u'-' + branch,
              QJsonObject{{"pageInfo", QJsonObject{{"hasNextPage", false}}}, {"nodes", nodes}});
        write("pulls-" + repository + u'-' + branch, entries);
    }
    [[nodiscard]] QString file(QString name) const {
        name.replace(u'/', u'-');
        return directory_.filePath(name.toLower() + ".json");
    }
    template <typename Json> void write(const QString& name, const Json& json) const {
        QFile target(file(name));
        if (target.open(QIODevice::WriteOnly))
            target.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
    }

    QTemporaryDir directory_;
    QMap<QString, FakePullRequest> pulls_;
};

// Runs git in a checkout; its output, or nothing when it failed.
inline QString fakeGit(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    return process.waitForFinished(15000) && process.exitCode() == 0
               ? QString::fromUtf8(process.readAllStandardOutput()).trimmed()
               : QString{};
}

// A checkout at `path` whose origin is `slug` on GitHub, with one commit on `branches`.
inline bool fakeCheckout(const QString& path, const QString& slug, const QStringList& branches) {
    if (!QDir().mkpath(path))
        return false;
    fakeGit(path, {"init", "-q", "-b", "integration"});
    fakeGit(path, {"remote", "add", "origin", "https://github.com/" + slug + ".git"});
    fakeGit(path, {"commit", "-q", "--allow-empty", "-m", "Start"});
    for (const auto& branch : branches)
        fakeGit(path, {"branch", branch});
    return fakeGit(path, {"rev-parse", "HEAD"}).size() == 40;
}

} // namespace faifocode::daemon::fixtures
