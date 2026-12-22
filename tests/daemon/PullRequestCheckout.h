// SPDX-License-Identifier: MPL-2.0
// A checkout whose pull requests a scripted `gh` answers for.
#pragma once

#include "runtime/TeamPullRequests.h"
#include "runtime/WorkspacePullRequests.h"
#include "teams/TeamCoordinator.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

namespace faifocode::daemon::fixtures {

inline QJsonObject comment(const QString& at, const bool own = false) {
    return {{"createdAt", at}, {"viewerDidAuthor", own}};
}

inline QJsonObject nodes(const QJsonArray& values) { return {{"nodes", values}}; }

#ifndef Q_OS_WIN
// A checkout of branch `work` and a `gh` that answers from files: the pull requests of the
// branch, each one's state and checks, and the batch with reviews, conflicts and comments. A file
// that is missing is a request that failed.
class Checkout final {
  public:
    Checkout() {
        git({"init", "-q", "-b", "work"});
        git({"remote", "add", "origin", "https://github.com/octo/widgets.git"});
        commit();
        QFile gh(directory_.filePath("gh"));
        if (!gh.open(QIODevice::WriteOnly))
            return;
        gh.write(R"sh(#!/bin/sh
dir="$(dirname "$0")"
if [ -f "$dir/refusal" ]; then
  cat "$dir/refusal" >&2
  exit "$(cat "$dir/refusal-code")"
fi
case "$1 $2" in
  'pr list') cat "$dir/list.json" ;;
  'pr view') cat "$dir/view-${3##*/}.json" ;;
  'api graphql') cat "$dir/graphql.json" ;;
  *) echo '{"workflow_runs":[]}' ;;
esac
)sh");
        gh.close();
        gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    void commit() {
        git({"commit", "-q", "--allow-empty", "-m", "Work"});
        head = git({"rev-parse", "HEAD"}).trimmed();
    }

    // The branch's pull requests at its present commit; `failing` ones cannot be read.
    void list(const QList<int>& numbers, const QList<int>& failing = {}) {
        QJsonArray found;
        for (const int number : numbers) {
            auto info = facts(number, head);
            info.insert("isCrossRepository", false);
            found.append(info);
            auto view = facts(number, head);
            view.insert("statusCheckRollup", QJsonArray{QJsonObject{{"status", "COMPLETED"},
                                                                    {"conclusion", "SUCCESS"}}});
            const QString file = QStringLiteral("view-%1.json").arg(number);
            if (failing.contains(number))
                QFile::remove(directory_.filePath(file));
            else
                write(file, QJsonDocument(view));
        }
        write("list.json", QJsonDocument(found));
    }

    // GitHub does not say which pull requests the branch has.
    void unlist() { QFile::remove(directory_.filePath("list.json")); }

    // gh answers nothing and exits with `code`, saying `text`; 0 lets it answer again.
    void refuse(const int code, const QByteArray& text = {}) {
        QFile::remove(directory_.filePath("refusal"));
        if (code == 0)
            return;
        for (const auto& [name, bytes] :
             {std::pair{"refusal-code", QByteArray::number(code)}, std::pair{"refusal", text}}) {
            QFile file(directory_.filePath(name));
            if (file.open(QIODevice::WriteOnly))
                file.write(bytes);
        }
    }

    // The machine no longer has gh.
    void uninstall() { QFile::remove(directory_.filePath("gh")); }

    // What the batch says of #4 at a commit.
    void review(const QString& commit, const QString& mergeable,
                const QString& decision = QStringLiteral("CHANGES_REQUESTED")) {
        auto node = facts(4, commit);
        node.insert("reviewDecision", decision);
        node.insert("mergeable", mergeable);
        node.insert("comments", nodes({comment("2026-12-20T10:00:00Z")}));
        write("graphql.json",
              QJsonDocument(
                  QJsonObject{{"data", QJsonObject{{"repository", QJsonObject{{"p0", node}}}}}}));
    }

    // The batch fails; the state and checks can still be read.
    void unreview() { QFile::remove(directory_.filePath("graphql.json")); }

    [[nodiscard]] QJsonObject read() const {
        return workspace_pull_requests::read(directory_.path(), {}, nullptr,
                                             directory_.filePath("gh"));
    }

    // The same pull requests as a team's tasks record them.
    [[nodiscard]] QList<workspace_pull_requests::Link> teamLinks(const QList<int>& numbers) const {
        QList<workspace_pull_requests::Link> links;
        for (const int number : numbers)
            links.append(
                {.url = QStringLiteral("https://github.com/octo/widgets/pull/%1").arg(number),
                 .repository = directory_.path(),
                 .branch = "work",
                 .base = "main",
                 .taskId = QStringLiteral("T-%1").arg(number)});
        return links;
    }
    [[nodiscard]] QJsonObject readTeam(const QList<int>& numbers) const {
        return workspace_pull_requests::read({}, teamLinks(numbers), nullptr,
                                             directory_.filePath("gh"));
    }
    // `snapshot` after the team monitor read all of them: their state and checks alone.
    [[nodiscard]] QJsonObject monitorTeam(const QJsonObject& snapshot,
                                          const QList<int>& numbers) const {
        const auto links = teamLinks(numbers);
        QStringList urls;
        team_pull_requests::MonitoredBranches branches;
        for (const auto& link : links) {
            urls.append(link.url);
            branches.insert(link.url, {.branch = link.branch, .integration = link.base});
        }
        const auto readAt = QDateTime::currentDateTimeUtc();
        const auto facts = team_pull_requests::ask(
            directory_.path(), urls, directory_.filePath("gh"), {}, nullptr, branches);
        return workspace_pull_requests::mergeTeamMonitor(
            snapshot, links, urls,
            workspace_pull_requests::project(workspace_pull_requests::pinLinks(links), facts,
                                             readAt));
    }

    QString head;

  private:
    static QJsonObject facts(const int number, const QString& commit) {
        return {{"url", QStringLiteral("https://github.com/octo/widgets/pull/%1").arg(number)},
                {"state", "OPEN"},
                {"title", "Work"},
                {"isDraft", false},
                {"headRefName", "work"},
                {"headRefOid", commit},
                {"baseRefName", "main"}};
    }
    void write(const QString& name, const QJsonDocument& document) const {
        QFile file(directory_.filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(document.toJson());
    }
    QString git(const QStringList& arguments) const {
        QProcess process;
        process.start("git", QStringList{"-C", directory_.path(), "-c", "user.name=Test", "-c",
                                         "user.email=test@example.com"} +
                                 arguments);
        process.waitForFinished();
        return QString::fromUtf8(process.readAllStandardOutput());
    }

    QTemporaryDir directory_;
};

inline QList<int> numbersOf(const QJsonObject& snapshot) {
    QList<int> numbers;
    for (const auto& row : snapshot.value("rows").toArray())
        numbers.append(row.toObject().value("number").toInt());
    return numbers;
}
#endif

} // namespace faifocode::daemon::fixtures
