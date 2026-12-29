#include "teams/TeamDirectory.h"

#include "SidebarRepository.h"
#include "teams/TeamCommands.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace faifocode {

namespace {

bool awaitsPlanningDelivery(const QJsonObject& team) {
    const auto handoff = team.value("planning_handoff").toString();
    return !team.value("paused").toBool() && (handoff == "preparing" || handoff == "held");
}

} // namespace

TeamDirectory::TeamDirectory(QObject* parent) : QObject(parent) {
    connect(this, &TeamDirectory::changed, this, &TeamDirectory::checkPlanningDelivery);
}

TeamDirectory::PlanningProgress TeamDirectory::planningProgress(const QJsonObject& team) {
    const auto round = team.value("planning_round").toObject();
    if (round.value("state").toString() == "merging" &&
        !round.value("merge_recovery_available").toBool())
        return {tr("Finalizing plan…"), true};

    const auto handoff = team.value("planning_handoff").toString();
    if (handoff == "notified")
        return {tr("Plan merged. Leader notified.")};
    if (handoff == "failed")
        return {tr("Plan merged. The leader notification failed.")};
    if (handoff == "held" || (handoff == "preparing" && team.value("paused").toBool()))
        return {tr("Plan merged. The leader notification is on hold.")};
    if (handoff == "preparing")
        return {tr("Plan merged. Preparing the leader’s checkout and delivery…"), true};
    return {};
}

void TeamDirectory::checkPlanningDelivery() {
    if (!available_ || planningPollScheduled_)
        return;
    const auto pending = [this](const QJsonObject& team) {
        return awaitsPlanningDelivery(team) &&
               !planningRequests_.contains(team.value("id").toString());
    };
    if (!std::any_of(teams_.cbegin(), teams_.cend(), pending))
        return;
    planningPollScheduled_ = true;
    // Broker delivery can advance between team revisions. Read only teams waiting for it.
    QTimer::singleShot(1500, this, [this, pending] {
        planningPollScheduled_ = false;
        if (!available_)
            return;
        const auto snapshot = teams_;
        for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) {
            if (!pending(it.value()))
                continue;
            const auto id = it.key();
            planningRequests_.insert(id);
            request(
                QStringLiteral("team.get"), {{QStringLiteral("team_id"), id}},
                [alive = QPointer<TeamDirectory>(this), id](const QJsonObject&, const QString&) {
                    if (!alive)
                        return;
                    alive->planningRequests_.remove(id);
                    alive->checkPlanningDelivery();
                });
        }
    });
}

void TeamDirectory::setTransport(Transport transport) { transport_ = std::move(transport); }

void TeamDirectory::setMachine(const QString& id, const QString& name) {
    machineId_ = id;
    machineName_ = name;
}

QString TeamDirectory::unavailableReason() const {
    if (available_)
        return {};
    if (!onMachine())
        return tr("Teams need a FaifoEngine that supports them.");
    return unsupported_ ? tr("Update FaifoEngine on this machine.")
                        : tr("%1 is not connected.").arg(machineName_);
}

QString TeamDirectory::repositoryKey(const QString& path) const {
    if (!onMachine())
        return normalizedRepository(path);
    return path.isEmpty() ? QString{} : QDir::cleanPath(path);
}

QString TeamDirectory::decisionDraftsKey(const QString& teamId) const {
    const QString drafts = QStringLiteral("teams/decisionAnswers/");
    // This Mac keeps the key it always had. A machine id may hold a '/', which nests keys.
    return onMachine() ? drafts + QString::fromLatin1(QUrl::toPercentEncoding(machineId_)) +
                             QLatin1Char('/') + teamId
                       : drafts + teamId;
}

void TeamDirectory::setPlanningSupported(bool supported) {
    if (planningSupported_ == supported)
        return;
    planningSupported_ = supported;
    emit planningSupportChanged();
}

void TeamDirectory::setPlanPullRequestSupported(bool supported) {
    if (planPullRequestSupported_ == supported)
        return;
    planPullRequestSupported_ = supported;
    emit planningSupportChanged();
}

void TeamDirectory::setPlanningSddSupported(bool supported) {
    if (planningSddSupported_ == supported)
        return;
    planningSddSupported_ = supported;
    emit planningSupportChanged();
}

void TeamDirectory::setPlanningSddV2Supported(bool supported) {
    if (planningSddV2Supported_ == supported)
        return;
    planningSddV2Supported_ = supported;
    emit planningSupportChanged();
}

void TeamDirectory::setPlanningViewSupported(bool supported) {
    if (planningViewSupported_ == supported)
        return;
    planningViewSupported_ = supported;
    emit planningSupportChanged();
}

void TeamDirectory::addPlanningWorkflow(QJsonObject& payload, const QString& workflow) const {
    if (!planningSddSupported())
        return;
    payload.insert("planning_workflow", workflow);
    if (planningSddV2Supported() && workflow == "spec_driven")
        payload.insert("planning_sdd_version", 2);
}

void TeamDirectory::setContextLimitsSupported(const bool supported) {
    if (contextLimitsSupported_ == supported)
        return;
    contextLimitsSupported_ = supported;
    emit contextLimitsSupportChanged();
}

void TeamDirectory::setHandoverLimitSupported(const bool supported) {
    if (handoverLimitSupported_ == supported)
        return;
    handoverLimitSupported_ = supported;
    emit contextLimitsSupportChanged();
}

void TeamDirectory::setLeaderAfterPlanningSupported(const bool supported) {
    if (leaderAfterPlanningSupported_ == supported)
        return;
    leaderAfterPlanningSupported_ = supported;
    emit contextLimitsSupportChanged();
}

void TeamDirectory::setReviewUnlimitedSupported(const bool supported) {
    if (reviewUnlimitedSupported_ == supported)
        return;
    reviewUnlimitedSupported_ = supported;
    emit reviewUnlimitedSupportChanged();
}

void TeamDirectory::setPlanDocumentSupported(bool supported) {
    if (planDocumentSupported_ == supported)
        return;
    planDocumentSupported_ = supported;
    emit planningSupportChanged();
}

TeamCommands* TeamDirectory::commands() {
    if (commands_ == nullptr)
        commands_ = new TeamCommands(this);
    return commands_;
}

void TeamDirectory::setAvailable(const bool available) {
    unsupported_ = !available;
    if (available_ == available && !stale_)
        return;
    available_ = available;
    stale_ = false;
    listed_ = false;
    if (!available_) {
        teams_.clear();
        emit changed();
        return;
    }
    refresh();
}

void TeamDirectory::setDisconnected() {
    unsupported_ = false;
    sddFollowUpSupported_ = false;
    if (!available_)
        return;
    available_ = false;
    listed_ = false;
    stale_ = !teams_.isEmpty();
    ++listRequest_; // an answer still on its way is dropped
    emit changed();
}

void TeamDirectory::refresh() {
    if (!available_ || !transport_)
        return;
    const QPointer<TeamDirectory> alive(this);
    // Only the newest request counts: an older one that fails must not start a second retry.
    const int request = ++listRequest_;
    transport_(QStringLiteral("team.list"), {},
               [alive, request](const QJsonObject& result, const QString& error) {
                   if (!alive || !alive->available_ || request != alive->listRequest_)
                       return;
                   if (!error.isEmpty()) {
                       const int delay = alive->retryDelayMs_;
                       alive->retryDelayMs_ = qMin(delay * 2, longestRetryMs);
                       QTimer::singleShot(delay, alive.data(), [alive, request] {
                           if (alive && request == alive->listRequest_)
                               alive->refresh();
                       });
                       return;
                   }
                   alive->retryDelayMs_ = alive->firstRetry_;
                   alive->teams_.clear();
                   alive->listed_ = true;
                   for (const auto& value : result.value(QStringLiteral("teams")).toArray()) {
                       const QJsonObject team = value.toObject();
                       alive->teams_.insert(team.value(QStringLiteral("id")).toString(), team);
                   }
                   emit alive->changed();
               });
}

bool TeamDirectory::leaderHandoverUnderWay(const QString& state) {
    return state == QStringLiteral("requested") || state == QStringLiteral("writing") ||
           state == QStringLiteral("drafted") || state == QStringLiteral("ready");
}

void TeamDirectory::store(const QJsonObject& received) {
    const QString id = received.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return;
    // ADR 0115: team.list and team.changed carry no tasks or decisions. The ones a page read
    // with team.get stay until it reads them again.
    QJsonObject team = received;
    if (received.value(QStringLiteral("directory")).toBool())
        if (const auto known = teams_.constFind(id); known != teams_.cend())
            for (const QString key : {QStringLiteral("tasks"), QStringLiteral("decisions"),
                                      QStringLiteral("decisions_total")})
                if (known->contains(key))
                    team.insert(key, known->value(key));
    // Events and answers can arrive in either order; the higher revision wins.
    // An answer that repeats what is known changes nothing (a page re-reads on every change),
    // nor does the directory's form of it: that only marks itself and counts the tasks (T-6).
    const auto content = [](QJsonObject json) {
        json.remove(QStringLiteral("directory"));
        json.remove(QStringLiteral("tasks_total"));
        return json;
    };
    if (const auto it = teams_.constFind(id);
        it != teams_.cend() &&
        (content(*it) == content(team) || it->value(QStringLiteral("revision")).toInteger() >
                                              team.value(QStringLiteral("revision")).toInteger()))
        return;
    // Said once, as it happens: a failure already there when the team is first read is not news.
    const auto state = [](const QJsonObject& json) {
        return json.value(QStringLiteral("leader_handover"))
            .toObject()
            .value(QStringLiteral("state"))
            .toString();
    };
    const bool failed =
        leaderHandoverUnderWay(state(teams_.value(id))) &&
        state(team) == QStringLiteral("failed") &&
        // A refresh draft says so in its own dialog.
        team.value(QStringLiteral("leader_handover")).toObject().value(QStringLiteral("source")) !=
            QStringLiteral("refresh_draft");
    teams_.insert(id, team);
    emit changed();
    if (failed)
        emit leaderHandoverFailed(team.value(QStringLiteral("name")).toString(),
                                  team.value(QStringLiteral("leader_handover"))
                                      .toObject()
                                      .value(QStringLiteral("error"))
                                      .toString());
}

void TeamDirectory::applyEvent(const QString& type, const QJsonObject& payload) {
    if (!available_)
        return;
    if (type == QStringLiteral("team.changed")) {
        // ADR 0115: a team too large for one message arrives as its id; read the list again.
        if (payload.value(QStringLiteral("truncated")).toBool())
            refresh();
        else
            store(payload.value(QStringLiteral("team")).toObject());
    } else if (type == QStringLiteral("team.storage.changed")) {
        emit storageChanged(payload.value(QStringLiteral("team_id")).toString());
    } else if (type == QStringLiteral("team.removed")) {
        removeTeam(payload.value(QStringLiteral("team_id")).toString());
    }
}

void TeamDirectory::removeTeam(const QString& id) {
    if (id.isEmpty())
        return;
    QSettings().remove(decisionDraftsKey(id));
    answering_.remove(id);
    decisionRefusals_.remove(id);
    if (teams_.remove(id) > 0)
        emit changed();
}

void TeamDirectory::request(const QString& type, const QJsonObject& payload, Reply reply) {
    if (!available_ || !transport_) {
        if (reply)
            reply({}, unavailableReason());
        return;
    }
    const QPointer<TeamDirectory> alive(this);
    transport_(type, payload,
               [alive, type, payload, reply = std::move(reply)](const QJsonObject& result,
                                                                const QString& error) {
                   if (alive && error.isEmpty()) {
                       if (result.contains(QStringLiteral("team")))
                           alive->store(result.value(QStringLiteral("team")).toObject());
                       if (type == QStringLiteral("team.delete") && result.value("ok").toBool())
                           alive->removeTeam(payload.value(QStringLiteral("team_id")).toString());
                   }
                   if (reply)
                       reply(result, error);
               });
}

QList<QJsonObject> TeamDirectory::teams() const {
    QList<QJsonObject> list = teams_.values();
    std::sort(list.begin(), list.end(), [](const QJsonObject& left, const QJsonObject& right) {
        return left.value(QStringLiteral("id")).toString().toLongLong() <
               right.value(QStringLiteral("id")).toString().toLongLong();
    });
    if (!answering_.isEmpty())
        for (QJsonObject& team : list)
            team = shown(team);
    return list;
}

QList<QJsonObject> TeamDirectory::teams(const QString& repository) const {
    const QString wanted = repositoryKey(repository);
    QList<QJsonObject> list;
    for (const QJsonObject& team : teams())
        if (repositoryKey(team.value(QStringLiteral("repository")).toString()) == wanted)
            list.append(team);
    return list;
}

QList<QJsonObject> TeamDirectory::sidebarTeams(const QString& repository) const {
    return sidebarTeamsByRepository().value(onMachine() ? repositoryKey(repository)
                                                        : sidebarRepositoryKey(repository));
}

QHash<QString, QList<QJsonObject>> TeamDirectory::sidebarTeamsByRepository() const {
    QHash<QString, QList<QJsonObject>> grouped;
    for (const auto& team : teams()) {
        if (!onMachine()) {
            grouped[sidebarRepositoryKey(teamSidebarRepository(team))].append(team);
            continue;
        }
        // ADR 0144: only the machine can tell that a placement folder is gone, and says so.
        const QString placement =
            team.value(QStringLiteral("sidebar_repository"))
                .toString(team.value(QStringLiteral("repository")).toString());
        grouped[repositoryKey(
                    team.value(QStringLiteral("sidebar_repository_shown")).toString(placement))]
            .append(team);
    }
    return grouped;
}

std::optional<QJsonObject> TeamDirectory::team(const QString& teamId) const {
    const auto it = teams_.constFind(teamId);
    if (it == teams_.cend())
        return std::nullopt;
    return shown(*it);
}

std::optional<QJsonObject> TeamDirectory::teamOf(const QString& sessionId) const {
    if (sessionId.isEmpty())
        return std::nullopt;
    for (const QJsonObject& team : teams())
        if (!member(team, sessionId).isEmpty())
            return team;
    return std::nullopt;
}

QString TeamDirectory::normalizedRepository(const QString& path) {
    if (path.isEmpty())
        return {};
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    return followJunctions(
        QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical));
}

QJsonObject TeamDirectory::member(const QJsonObject& team, const QString& sessionId) {
    for (const auto& value : team.value(QStringLiteral("members")).toArray())
        if (value.toObject().value(QStringLiteral("session_id")).toString() == sessionId)
            return value.toObject();
    return {};
}

int TeamDirectory::count(const QJsonObject& team, const QString& role) {
    const QJsonArray members = team.value(QStringLiteral("members")).toArray();
    return static_cast<int>(std::count_if(members.begin(), members.end(), [&](const auto& value) {
        return value.toObject().value(QStringLiteral("role")).toString() == role;
    }));
}

} // namespace faifocode
