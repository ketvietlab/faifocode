// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "app/PullRequestsPane.h"
#include "attention/AttentionCounts.h"
#include "workspace/SidebarRepositoryList.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// What waits for the user, projected from what the sidebar, the Team Engine, the job ledger and
// the pull request reader already know. Nothing here is stored or sent: a fact leaves when its
// source says so.
namespace faifocode::attention {

class Memory;

// Most urgent first: the first fact of an entry says what the entry is about.
enum class Kind { Question, Reply, Decision, Error, PullRequest, Job, Result };

[[nodiscard]] Group groupOf(Kind kind);

struct Fact final {
    Kind kind{Kind::Result};
    // Names this fact within its entry, and what dismissing it remembers: a retried turn or
    // another job is another fact.
    QString id;
    // What to open: the decision ("D-2"), the job, or "owner/name#4".
    QString reference;
    // The team that recorded the pull request, and whose page lists it whatever its people have
    // checked out now; empty for a pull request found at a conversation's checkout.
    QString teamId;
    // The source's own words: a decision's question, a job's or a pull request's title.
    QString title;
    QString detail;
    qint64 at{0};
    // Only a failure can be put away without handling it where it happened.
    bool dismissible{false};
    // The source could not be read again; these are its last verified words.
    bool stale{false};

    friend bool operator==(const Fact&, const Fact&) = default;
};

// A conversation to pick when the source does not say which one a pull request belongs to.
struct Choice final {
    QString sessionId;
    QString label;

    friend bool operator==(const Choice&, const Choice&) = default;
};

// One conversation with everything in it that waits. Its key is the machine and the daemon
// session, never the number or the title, which two machines or repositories can share. A pull
// request no single conversation is known for, and a team whose leader is not listed, are
// entries of their own.
struct Entry final {
    QString key;
    QString machineId;
    QString machineName;
    QString repository;
    QString repositoryName;
    QString sessionId;
    QString title;
    QString number;
    QString teamId;
    QString teamName;
    QList<Choice> choices;
    // Never empty, most urgent first.
    QList<Fact> facts;

    [[nodiscard]] const Fact& primary() const { return facts.constFirst(); }
    [[nodiscard]] Group group() const { return groupOf(primary().kind); }
    [[nodiscard]] qint64 at() const;

    friend bool operator==(const Entry&, const Entry&) = default;
};

// The pull requests of one team, or of the checkout one or more conversations work in.
struct PullRequestScope final {
    QString teamId;
    QString checkout;
    QList<WorkspacePullRequest> rows;
    bool stale{false};

    friend bool operator==(const PullRequestScope&, const PullRequestScope&) = default;
};

// What one machine's window gives its sidebar.
struct Source final {
    QString machineId;
    QString machineName;
    QVector<SidebarRepository> repositories;
    // The daemon's team documents, by id.
    QHash<QString, QJsonObject> teams;

    friend bool operator==(const Source&, const Source&) = default;
};

// The entries of one machine, by group and then newest first.
[[nodiscard]] QList<Entry>
project(const Source& source, const QList<PullRequestScope>& pullRequests, const Memory& memory);

// A scope of pull_requests.get. `key` stays the same when another conversation of the checkout
// stands for it.
struct FollowedScope final {
    QString key;
    QString kind;
    QString id;
    QString checkout;

    friend bool operator==(const FollowedScope&, const FollowedScope&) = default;
};

// The teams with a recorded pull request and the checkouts conversations of no team used last,
// at most as many as the daemon keeps.
[[nodiscard]] QList<FollowedScope> followedScopes(const Source& source);

// "owner/name#4", in lower case.
[[nodiscard]] QString pullRequestKey(const WorkspacePullRequest& request);

// Gives `request` what it was read without and `known`, another reading of the same pull request,
// has: the review and the conflict of the same commit, and the comments. False when that is
// nothing.
bool fillUnread(WorkspacePullRequest& request, const WorkspacePullRequest& known);

} // namespace faifocode::attention
