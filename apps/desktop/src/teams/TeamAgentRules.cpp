#include "teams/TeamAgentRules.h"

#include "agent/ProviderDisplay.h"

#include <QRegularExpression>

#include <algorithm>
#include <optional>
#include <tuple>

namespace faifocode::team_agents {
namespace {

struct Lines final {
    QStringList middle;
    QStringList below;
};

// The model lines of each provider, best first. Cursor and Copilot resell several makers'
// models; Grok Build has one line, so its developer differs by effort alone.
Lines linesOf(const QString& provider) {
    if (provider == QLatin1String("claude"))
        return {{"opus"}, {"sonnet"}};
    if (provider == QLatin1String("codex"))
        return {{"sol"}, {"terra"}};
    if (provider == QLatin1String("antigravity"))
        return {{"hydrogen"}, {"helium"}};
    if (provider == QLatin1String("cursor") || provider == QLatin1String("copilot"))
        return {{"opus", "sol", "hydrogen", "grok"}, {"sonnet", "terra", "helium", "composer"}};
    if (provider == QLatin1String("grok"))
        return {{"grok"}, {"grok"}};
    return {};
}

// A model id in its parts: "claude-opus-5-6[1m]" is claude, opus, 5, 6, 1m.
QStringList partsOf(const QString& id) {
    static const QRegularExpression separators(QStringLiteral(R"([-.\s\[\]_/:]+)"));
    return id.toLower().split(separators, Qt::SkipEmptyParts);
}

// The numbers among the parts, compared as numbers: 6.10 is above 6.9, and 5.6 above 5. A
// release date is not a version.
QList<int> versionOf(const QStringList& parts) {
    constexpr int dateLength = 6;
    QList<int> version;
    for (const QString& part : parts) {
        bool number = false;
        const int value = part.toInt(&number);
        if (number && part.size() < dateLength)
            version.append(value);
    }
    return version;
}

// The newest model of one line. A name without a version ("opus") always points at the
// newest, so it comes first; at one version the plain id beats one with a suffix.
QVariantMap newestOf(const QVariantList& models, const QString& line) {
    QVariantMap best;
    QList<int> bestVersion;
    qsizetype bestParts = 0;
    QString bestId;
    for (const QVariant& value : models) {
        const QString id = value.toMap().value(QStringLiteral("model")).toString();
        const QStringList parts = partsOf(id);
        if (!parts.contains(line))
            continue;
        const QList<int> version = versionOf(parts);
        bool better = best.isEmpty();
        if (!better && version.isEmpty() != bestVersion.isEmpty())
            better = version.isEmpty();
        else if (!better && version != bestVersion)
            better = std::lexicographical_compare(bestVersion.cbegin(), bestVersion.cend(),
                                                  version.cbegin(), version.cend());
        else if (!better)
            better = std::make_tuple(parts.size(), id.size(), id) <
                     std::make_tuple(bestParts, bestId.size(), bestId);
        if (better) {
            best = value.toMap();
            bestVersion = version;
            bestParts = parts.size();
            bestId = id;
        }
    }
    return best;
}

// Efforts from the lightest up. A "-fast" variant has no rank, so none is chosen for a role.
int effortRank(const QString& effort) {
    static const QStringList order{"none", "minimal", "low", "medium",
                                   "high", "xhigh",   "max", "ultra"};
    return order.indexOf(effort == QLatin1String("extra-high") ? QStringLiteral("xhigh") : effort);
}

// The role's effort, else the highest the model has below it, else its lowest.
QString effortFor(const QVariantMap& model, const TeamAgentRole role) {
    const int wanted = effortRank(role == TeamAgentRole::leader      ? QStringLiteral("xhigh")
                                  : role == TeamAgentRole::developer ? QStringLiteral("medium")
                                                                     : QStringLiteral("high"));
    std::optional<std::pair<int, QString>> below;
    std::optional<std::pair<int, QString>> lowest;
    for (const QVariant& value :
         model.value(QStringLiteral("supportedReasoningEfforts")).toList()) {
        const QString id = value.toMap().value(QStringLiteral("reasoningEffort")).toString();
        const int rank = effortRank(id);
        if (rank < 0)
            continue;
        if (rank <= wanted && (!below || rank > below->first))
            below = {rank, id};
        if (!lowest || rank < lowest->first)
            lowest = {rank, id};
    }
    return below ? below->second : lowest ? lowest->second : QString{};
}

QString firstReady(const QStringList& ready, const QStringList& order, const QString& besides) {
    for (const QString& provider : order)
        if (provider != besides && ready.contains(provider))
            return provider;
    return {};
}

} // namespace

QVariantList usableModels(const QVariantList& models, const QString& provider) {
    QVariantList result;
    for (const QVariant& value : models)
        if (value.toMap().value(QStringLiteral("provider")).toString() == provider &&
            !value.toMap().value(QStringLiteral("hidden")).toBool() &&
            (!provider_display::advertisesPermissions(provider) ||
             !value.toMap().value("permissions").toList().isEmpty()))
            result.append(value);
    return result;
}

TeamAgent forRole(const QVariantList& models, const QString& provider, const TeamAgentRole role) {
    const QVariantList own = usableModels(models, provider);
    if (own.isEmpty())
        return {};
    const Lines lines = linesOf(provider);
    QVariantMap chosen;
    for (const QString& line : role == TeamAgentRole::developer ? lines.below : lines.middle)
        if (chosen = newestOf(own, line); !chosen.isEmpty())
            break;
    if (chosen.isEmpty()) {
        const QString fallback = defaultFor(models, provider).model;
        for (const QVariant& value : own)
            if (value.toMap().value(QStringLiteral("model")).toString() == fallback)
                chosen = value.toMap();
    }
    return {provider, chosen.value(QStringLiteral("model")).toString(), effortFor(chosen, role)};
}

Defaults defaults(const QVariantList& models, const bool fullAccess) {
    const QStringList ready = readyProviders(models);
    Defaults result;
    result.singleProvider = ready.size() <= 1;
    const QLatin1String claude(reviewerProvider);
    QString lead =
        firstReady(ready, {claude, "codex", "antigravity", "cursor", "grok", "copilot"}, {});
    if (lead.isEmpty())
        lead = ready.value(0);
    QString develop =
        firstReady(ready, {"codex", "cursor", "copilot", "antigravity", "grok"}, lead);
    if (develop.isEmpty())
        develop = lead;
    QString review = ready.contains(claude) ? QString(claude) : QString{};
    if (review.isEmpty() && fullAccess) {
        QStringList reviewers;
        for (const QString& provider : {"codex", "antigravity", "cursor", "grok"})
            if (reviewsWithFullAccess(provider))
                reviewers.append(provider);
        review = firstReady(ready, reviewers, develop);
        if (review.isEmpty())
            review = firstReady(ready, reviewers, {});
    }
    result.leader = forRole(models, lead, TeamAgentRole::leader);
    result.developer = forRole(models, develop, TeamAgentRole::developer);
    result.reviewer = forRole(models, review, TeamAgentRole::reviewer);
    return result;
}

void follow(QHash<QString, TeamAgent>& agents, const QSet<QString>& chosen,
            const QVariantList& models, const bool fullAccess) {
    const Defaults now = defaults(models, fullAccess);
    const std::tuple<QString, TeamAgentRole, TeamAgent> roles[] = {
        {QStringLiteral("leader"), TeamAgentRole::leader, now.leader},
        {QStringLiteral("developer"), TeamAgentRole::developer, now.developer},
        {QStringLiteral("reviewer"), TeamAgentRole::reviewer, now.reviewer}};
    for (const auto& [name, role, fallback] : roles) {
        const auto agent = agents.find(name);
        if (agent == agents.end())
            continue;
        if (!chosen.contains(name) || agent->isEmpty()) {
            *agent = fallback;
            continue;
        }
        const QVariantList own = usableModels(models, agent->provider);
        if (std::any_of(own.cbegin(), own.cend(), [&](const QVariant& value) {
                return value.toMap().value(QStringLiteral("model")).toString() == agent->model;
            }))
            continue;
        const TeamAgent same = forRole(models, agent->provider, role);
        *agent = same.isEmpty() ? fallback : same;
    }
}

} // namespace faifocode::team_agents
