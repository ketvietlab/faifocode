// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionModel.h"

#include "attention/AttentionMemory.h"
#include "attention/AttentionQuestions.h"
#include "workspace/SidebarRepositoryListDetail.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <functional>
#include <optional>
#include <tuple>

namespace faifocode::attention {
namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(faifocode::attention)
};

// The daemon keeps 32 snapshots for every client; the pull request pane needs a few.
constexpr int maximumTeams = 12;
constexpr int maximumCheckouts = 12;

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

// The daemon's documents carry UTC times without always saying so.
qint64 timeOf(const QString& iso) {
    auto at = QDateTime::fromString(iso, Qt::ISODate);
    if (at.isValid() && at.timeSpec() == Qt::LocalTime)
        at.setTimeZone(QTimeZone::UTC);
    return at.isValid() ? at.toMSecsSinceEpoch() : 0;
}

bool isLost(const QVariantMap& conversation) {
    return conversation.value(QStringLiteral("status"))
        .toString()
        .contains(QStringLiteral("disconnect"), Qt::CaseInsensitive);
}

// Collects the entries of one machine and finds them again by daemon session.
class Projection final {
  public:
    Projection(const Source& source, const Memory& memory) : source_(source), memory_(memory) {}

    QList<Entry> run(const QList<PullRequestScope>& pullRequests) {
        for (const SidebarRepository& repository : source_.repositories) {
            for (const SidebarTeam& team : repository.teams) {
                addConversations(repository, team.members, &team);
                addDecisions(repository, team);
            }
            addConversations(repository, repository.conversations, nullptr);
        }
        addPullRequests(pullRequests);
        QList<Entry> waiting;
        for (Entry& entry : entries_) {
            entry.facts.removeIf([&entry](const Fact& fact) {
                return fact.kind == Kind::Reply && !fact.reference.isEmpty() &&
                       std::any_of(entry.facts.cbegin(), entry.facts.cend(),
                                   [&fact](const Fact& other) {
                                       return other.kind == Kind::Decision &&
                                              other.reference == fact.reference;
                                   });
            });
            if (entry.facts.isEmpty())
                continue;
            std::stable_sort(entry.facts.begin(), entry.facts.end(),
                             [](const Fact& a, const Fact& b) {
                                 return a.kind != b.kind ? a.kind < b.kind : a.at > b.at;
                             });
            waiting.append(std::move(entry));
        }
        std::sort(waiting.begin(), waiting.end(), [](const Entry& a, const Entry& b) {
            if (a.group() != b.group())
                return a.group() < b.group();
            return a.at() != b.at() ? a.at() > b.at() : a.key < b.key;
        });
        return waiting;
    }

  private:
    Entry& entryFor(const QString& key, const SidebarRepository& repository) {
        const auto known = index_.constFind(key);
        if (known != index_.cend())
            return entries_[*known];
        index_.insert(key, entries_.size());
        entries_.append(Entry{.key = source_.machineId + u'/' + key,
                              .machineId = source_.machineId,
                              .machineName = source_.machineName,
                              .repository = repository.path,
                              .repositoryName = repository.name});
        return entries_.last();
    }

    void addConversations(const SidebarRepository& repository, const QVariantList& conversations,
                          const SidebarTeam* team) {
        sidebar_list::forEachListed(conversations, [&](const QVariantMap& conversation) {
            const QString session = conversation.value(QStringLiteral("sessionId")).toString();
            // A conversation listed twice, or not started yet, adds nothing.
            if (session.isEmpty() || index_.contains(session))
                return;
            Entry& entry = entryFor(session, repository);
            entry.sessionId = session;
            entry.title = conversation.value(QStringLiteral("title")).toString();
            entry.number = conversation.value(QStringLiteral("number")).toString();
            if (team != nullptr) {
                entry.teamId = team->id;
                entry.teamName = team->name;
            }
            checkouts_[conversation.value(QStringLiteral("executionPath")).toString()].append(
                conversation);
            addConversationFacts(entry, conversation);
        });
    }

    void addConversationFacts(Entry& entry, QVariantMap conversation) const {
        using Status = faifo::ConversationStatus;
        const qint64 at = conversation.value(QStringLiteral("lastTurnStartedAt")).toLongLong();
        const bool lost = isLost(conversation);
        // The sidebar marks a team's leader as waiting for the team's decisions, which are
        // facts of their own here.
        if (conversation.value(QStringLiteral("teamDecision")).toBool())
            conversation.insert(QStringLiteral("needsInput"), false);
        switch (sidebar_list::conversationStatus(conversation)) {
        case Status::NeedsInput:
            entry.facts.append({.kind = Kind::Question,
                                .id = QStringLiteral("question"),
                                .title = Text::tr("Waits for your answer"),
                                .at = at});
            break;
        case Status::AwaitingReply:
            entry.facts.append(replyFact(conversation, at));
            break;
        case Status::Error: {
            // A connection that dropped is the machine's state, not the conversation's failure.
            const QString id = QStringLiteral("error@%1").arg(at);
            if (!lost && !memory_.dismissed(entry.key + u'/' + id))
                entry.facts.append(
                    {.kind = Kind::Error,
                     .id = id,
                     .title = Text::tr("The last turn failed"),
                     .detail = conversation.value(QStringLiteral("status")).toString(),
                     .at = at,
                     .dismissible = true});
            break;
        }
        case Status::Completed:
            // A machine that does not say what was read lists no results rather than all.
            if (conversation.contains(QStringLiteral("seen")) &&
                !conversation.value(QStringLiteral("seen")).toBool() &&
                !sidebarConversationViewed(conversation))
                entry.facts.append({.kind = Kind::Result,
                                    .id = QStringLiteral("result"),
                                    .title = Text::tr("Finished"),
                                    .at = at});
            break;
        default:
            break;
        }
        for (const QVariant& value : conversation.value(QStringLiteral("failedJobs")).toList())
            addJob(entry, value.toMap());
    }

    void addJob(Entry& entry, const QVariantMap& job) const {
        const QString task = job.value(QStringLiteral("taskId")).toString();
        const QString id = QStringLiteral("job/") + task;
        const qint64 ended = job.value(QStringLiteral("endedAt")).toLongLong();
        if (task.isEmpty() || ended < memory_.since() || memory_.dismissed(entry.key + u'/' + id))
            return;
        const QString state = job.value(QStringLiteral("state")).toString();
        QStringList detail{state == QStringLiteral("timed_out")     ? Text::tr("Timed out")
                           : state == QStringLiteral("interrupted") ? Text::tr("Interrupted")
                           : job.contains(QStringLiteral("exitCode"))
                               ? Text::tr("Failed with exit code %1")
                                     .arg(job.value(QStringLiteral("exitCode")).toInt())
                               : Text::tr("Failed")};
        if (const QString reason = job.value(QStringLiteral("detail")).toString();
            !reason.isEmpty() && reason != state)
            detail.append(reasonSentence(reason));
        const QString title = job.value(QStringLiteral("title")).toString();
        entry.facts.append({.kind = Kind::Job,
                            .id = id,
                            .reference = task,
                            .title = title.isEmpty() ? Text::tr("Background job") : title,
                            .detail = detail.join(QStringLiteral(" · ")),
                            .at = ended,
                            .dismissible = true});
    }

    [[nodiscard]] QString leaderOf(const QString& teamId) const {
        for (const auto& value :
             source_.teams.value(teamId).value(QStringLiteral("members")).toArray()) {
            const QJsonObject member = value.toObject();
            if (text(member, "role") == QStringLiteral("leader"))
                return text(member, "session_id");
        }
        return {};
    }

    // The leader's conversation stands for its team; the team itself does while the leader is
    // not listed.
    Entry& teamEntry(const SidebarRepository& repository, const SidebarTeam& team) {
        const QString leader = leaderOf(team.id);
        if (!leader.isEmpty() && index_.contains(leader))
            return entries_[index_.value(leader)];
        Entry& entry = entryFor(QStringLiteral("team/") + team.id, repository);
        entry.teamId = team.id;
        entry.teamName = team.name;
        entry.title = team.name;
        return entry;
    }

    void addDecisions(const SidebarRepository& repository, const SidebarTeam& team) {
        teamPlaces_.insert(team.id, {&repository, &team});
        for (const auto& value :
             source_.teams.value(team.id).value(QStringLiteral("decisions")).toArray()) {
            const QJsonObject decision = value.toObject();
            const QString id = text(decision, "id");
            if (id.isEmpty() || text(decision, "state") != QStringLiteral("open"))
                continue;
            teamEntry(repository, team)
                .facts.append(decisionFact(team.id, team.name, decision,
                                           timeOf(text(decision, "raised_at"))));
        }
    }

    // What makes an open pull request worth a look; nothing while it is only open.
    [[nodiscard]] std::optional<Fact> pullRequestFact(const WorkspacePullRequest& request,
                                                      const bool stale) const {
        if (request.state != WorkspacePullRequest::State::Open)
            return std::nullopt;
        const QString key = pullRequestKey(request);
        QStringList detail;
        QList<Tag> tags;
        const auto add = [&detail, &tags](const QString& label, const Tag::Tone tone) {
            detail.append(label);
            tags.append({label, tone});
        };
        if (request.ci == WorkspacePullRequest::Ci::Failed)
            add(Text::tr("CI failed"), Tag::Tone::Danger);
        if (request.conflict.value_or(false))
            add(Text::tr("Conflicts"), Tag::Tone::Warning);
        if (request.changesRequested.value_or(false))
            add(Text::tr("Changes requested"), Tag::Tone::Warning);
        if (const int comments = memory_.newComments(key, request.commentTimes); comments > 0)
            add(comments == 1 ? Text::tr("1 new comment")
                              : Text::tr("%1 new comments").arg(comments),
                Tag::Tone::Plain);
        if (detail.isEmpty())
            return std::nullopt;
        return Fact{.kind = Kind::PullRequest,
                    .id = QStringLiteral("pull/") + key,
                    .reference = key,
                    .title = QStringLiteral("#%1 %2").arg(request.number).arg(request.title),
                    .detail = detail.join(QStringLiteral(" · ")),
                    .at = request.commentTimes.isEmpty() ? 0
                                                         : timeOf(request.commentTimes.constLast()),
                    .stale = stale,
                    .tags = tags};
    }

    // One scope's reading of a pull request.
    struct Reading final {
        const PullRequestScope* scope{nullptr};
        const WorkspacePullRequest* request{nullptr};
    };

    // The commit is the one GitHub named last, whichever scope asked. Of the readings at that
    // commit a verified one comes first, then the latest.
    [[nodiscard]] static Reading chosen(const QList<Reading>& readings) {
        const QString head =
            std::max_element(readings.cbegin(), readings.cend(),
                             [](const Reading& left, const Reading& right) {
                                 return left.request->readAt < right.request->readAt;
                             })
                ->request->head;
        const auto rank = [&head](const Reading& reading) {
            return std::tuple(reading.request->head == head, !reading.scope->stale,
                              reading.request->readAt);
        };
        return *std::max_element(readings.cbegin(), readings.cend(),
                                 [&rank](const Reading& left, const Reading& right) {
                                     return rank(left) < rank(right);
                                 });
    }

    void addPullRequests(const QList<PullRequestScope>& scopes) {
        // Teams come first: what a team recorded says whose it is, whoever else has it.
        QStringList keys;
        QHash<QString, QList<Reading>> readings;
        for (const bool ofTeams : {true, false})
            for (const PullRequestScope& scope : scopes) {
                if (scope.teamId.isEmpty() == ofTeams)
                    continue;
                for (const WorkspacePullRequest& request : scope.rows) {
                    const QString key = pullRequestKey(request);
                    if (!readings.contains(key))
                        keys.append(key);
                    readings[key].append({&scope, &request});
                }
            }
        for (const QString& key : std::as_const(keys)) {
            const QList<Reading>& known = readings[key];
            const Reading latest = chosen(known);
            // What the chosen reading could not tell, the latest of the others that could does.
            auto others = known;
            std::ranges::stable_sort(others, std::ranges::greater{}, [](const Reading& reading) {
                return reading.request->readAt;
            });
            auto request = *latest.request;
            bool stale = latest.scope->stale;
            for (const Reading& other : std::as_const(others))
                if (fillUnread(request, *other.request))
                    stale = stale || other.scope->stale;
            auto fact = pullRequestFact(request, stale);
            if (!fact)
                continue;
            // It belongs where the chosen commit is: a checkout still at an older one has other
            // work. Of several places at that commit the first keeps it, so that reading them in
            // turn does not move the entry.
            Reading holder = known.constFirst();
            const bool ofTeam = !holder.scope->teamId.isEmpty();
            for (const Reading& reading : known)
                if (reading.scope->teamId.isEmpty() != ofTeam &&
                    reading.request->head == latest.request->head &&
                    reading.scope->stale == latest.scope->stale) {
                    holder = reading;
                    break;
                }
            if (ofTeam) {
                fact->teamId = holder.scope->teamId;
                placeTeamPullRequest(holder.scope->teamId, *holder.request, std::move(*fact));
            } else {
                placeCheckoutPullRequest(holder.scope->checkout, *holder.request, std::move(*fact));
            }
        }
    }

    // The tasks that recorded it say whose it is. Two owners, or a task among several that names
    // none or is not in the team's document: the team's page is where to pick.
    void placeTeamPullRequest(const QString& teamId, const WorkspacePullRequest& request,
                              Fact fact) {
        const auto place = teamPlaces_.value(teamId);
        if (place.team == nullptr)
            return;
        QHash<QString, QString> ownerOf;
        for (const auto& value :
             source_.teams.value(teamId).value(QStringLiteral("tasks")).toArray())
            ownerOf.insert(text(value.toObject(), "id"), text(value.toObject(), "owner"));
        // A task without a known owner counts as an owner of its own, the empty one.
        QSet<QString> owners;
        for (const QString& task : request.tasks)
            owners.insert(ownerOf.value(task));
        if (owners.size() > 1 || (request.tasks.size() > 1 && owners.contains(QString{}))) {
            Entry& entry = unplacedPullRequest(*place.repository, request, std::move(fact));
            entry.teamId = teamId;
            entry.teamName = place.team->name;
            return;
        }
        const QString owner = owners.isEmpty() ? QString{} : *owners.cbegin();
        Entry& entry = index_.contains(owner) ? entries_[index_.value(owner)]
                                              : teamEntry(*place.repository, *place.team);
        entry.facts.append(std::move(fact));
    }

    void placeCheckoutPullRequest(const QString& checkout, const WorkspacePullRequest& request,
                                  Fact fact) {
        QStringList here;
        QString owner;
        for (const QVariantMap& conversation : checkouts_.value(checkout)) {
            const QString session = conversation.value(QStringLiteral("sessionId")).toString();
            here.append(session);
            if (conversation.value(QStringLiteral("ownsWorktree")).toBool() && owner.isEmpty())
                owner = session;
        }
        // The conversation that started an agent's conversation in the same checkout speaks for
        // both.
        QStringList sessions;
        for (const QVariantMap& conversation : checkouts_.value(checkout))
            if (!here.contains(conversation.value(QStringLiteral("spawnedBy")).toString()))
                sessions.append(conversation.value(QStringLiteral("sessionId")).toString());
        if (sessions.size() == 1)
            owner = sessions.constFirst();
        if (index_.contains(owner)) {
            entries_[index_.value(owner)].facts.append(std::move(fact));
            return;
        }
        if (sessions.isEmpty())
            return;
        const Entry first = entries_.at(index_.value(sessions.constFirst()));
        Entry& entry = unplacedPullRequest({.path = first.repository, .name = first.repositoryName},
                                           request, std::move(fact));
        for (const QString& session : std::as_const(sessions)) {
            const Entry& known = entries_.at(index_.value(session));
            entry.choices.append(
                {session, known.number.isEmpty()
                              ? known.title
                              : QStringLiteral("#%1 %2").arg(known.number, known.title)});
        }
    }

    Entry& unplacedPullRequest(const SidebarRepository& repository,
                               const WorkspacePullRequest& request, Fact fact) {
        Entry& entry = entryFor(QStringLiteral("pull/") + pullRequestKey(request), repository);
        entry.title = Text::tr("Which conversation is #%1 for?").arg(request.number);
        entry.facts.append(std::move(fact));
        return entry;
    }

    struct TeamPlace final {
        const SidebarRepository* repository{nullptr};
        const SidebarTeam* team{nullptr};
    };

    const Source& source_;
    const Memory& memory_;
    QList<Entry> entries_;
    // By daemon session, "team/<id>" or "pull/<owner/name#n>".
    QHash<QString, qsizetype> index_;
    QHash<QString, QList<QVariantMap>> checkouts_;
    QHash<QString, TeamPlace> teamPlaces_;
};

} // namespace

Group groupOf(const Kind kind) {
    switch (kind) {
    case Kind::Question:
    case Kind::Reply:
    case Kind::Decision:
        return Group::NeedsReply;
    case Kind::Error:
    case Kind::PullRequest:
    case Kind::Job:
        return Group::NeedsReview;
    case Kind::Result:
        break;
    }
    return Group::Results;
}

qint64 Entry::at() const {
    qint64 latest = 0;
    for (const Fact& fact : facts)
        latest = std::max(latest, fact.at);
    return latest;
}

QString pullRequestKey(const WorkspacePullRequest& request) {
    return QStringLiteral("%1#%2").arg(request.repository.toLower()).arg(request.number);
}

bool fillUnread(WorkspacePullRequest& request, const WorkspacePullRequest& known) {
    bool filled = false;
    const auto fill = [&](std::optional<bool> WorkspacePullRequest::* fact) {
        if (request.*fact || !(known.*fact) || request.head != known.head)
            return;
        request.*fact = known.*fact;
        filled = true;
    };
    fill(&WorkspacePullRequest::conflict);
    fill(&WorkspacePullRequest::changesRequested);
    if (!request.commentsKnown && known.commentsKnown) {
        request.commentsKnown = true;
        request.commentTimes = known.commentTimes;
        filled = true;
    }
    return filled;
}

QList<Entry> project(const Source& source, const QList<PullRequestScope>& pullRequests,
                     const Memory& memory) {
    return Projection(source, memory).run(pullRequests);
}

QList<FollowedScope> followedScopes(const Source& source) {
    QList<FollowedScope> scopes;
    QSet<QString> members;
    for (const SidebarRepository& repository : source.repositories)
        for (const SidebarTeam& team : repository.teams) {
            for (const QVariant& member : team.members)
                members.insert(member.toMap().value(QStringLiteral("sessionId")).toString());
            const auto tasks = source.teams.value(team.id).value(QStringLiteral("tasks")).toArray();
            const bool recorded = std::any_of(tasks.cbegin(), tasks.cend(), [](const auto& task) {
                return !text(task.toObject(), "pull_request").trimmed().isEmpty();
            });
            if (recorded && scopes.size() < maximumTeams)
                scopes.append(
                    {QStringLiteral("team:") + team.id, QStringLiteral("team"), team.id, {}});
        }
    QList<QVariantMap> conversations;
    for (const SidebarRepository& repository : source.repositories)
        sidebar_list::forEachListed(repository.conversations, [&](const QVariantMap& conversation) {
            const QString session = conversation.value(QStringLiteral("sessionId")).toString();
            if (!session.isEmpty() && !members.contains(session) &&
                !conversation.value(QStringLiteral("executionPath")).toString().isEmpty())
                conversations.append(conversation);
        });
    std::stable_sort(conversations.begin(), conversations.end(), [](const auto& a, const auto& b) {
        const QString key = QStringLiteral("lastTurnStartedAt");
        return a.value(key).toLongLong() > b.value(key).toLongLong();
    });
    QSet<QString> checkouts;
    for (const QVariantMap& conversation : std::as_const(conversations)) {
        const QString checkout = conversation.value(QStringLiteral("executionPath")).toString();
        if (checkouts.size() >= maximumCheckouts || checkouts.contains(checkout))
            continue;
        checkouts.insert(checkout);
        scopes.append({QStringLiteral("checkout:") + checkout, QStringLiteral("conversation"),
                       conversation.value(QStringLiteral("sessionId")).toString(), checkout});
    }
    return scopes;
}

} // namespace faifocode::attention
