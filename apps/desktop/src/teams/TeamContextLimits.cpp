#include "teams/TeamContextLimits.h"

#include "teams/TeamDirectory.h"

#include <QCoreApplication>
#include <QLocale>
#include <QRegularExpression>

namespace faifocode::team_context {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamContextLimits", text); }

constexpr int kLeastTokens = 100000;
constexpr int kMostTokens = 1000000;
constexpr int kUsualTokens = 150000;

QString amount(const Kind kind, const int value) {
    if (value == 0)
        return sized(kind) && kind != Kind::Handover ? tr("Native") : tr("Off");
    const QString number = grouped(value);
    return kind == Kind::Turns  ? tr("%1 turns").arg(number)
           : kind == Kind::Idle ? tr("%1 minutes").arg(number)
                                : tr("%1 tokens").arg(number);
}

QString brief(const int value) {
    return value == 0         ? tr("Native")
           : value >= 1000000 ? tr("%1M").arg(QLocale::c().toString(value / 1000000.0))
                              : tr("%1k").arg(QLocale::c().toString(value / 1000.0));
}

} // namespace

const Rules& rules(const Kind kind) {
    static const QList<int> sizes{0, 100000, 150000, 200000, 300000, 500000};
    static const std::array<Rules, order.size()> all{
        Rules{QStringLiteral("leader_compact_tokens"), kUsualTokens, kUsualTokens, kLeastTokens,
              kMostTokens, sizes},
        Rules{QStringLiteral("reviewer_compact_tokens"), 0, kUsualTokens, kLeastTokens, kMostTokens,
              sizes},
        Rules{QStringLiteral("context_reset_tokens"), 0, kUsualTokens, kLeastTokens, kMostTokens,
              sizes},
        Rules{QStringLiteral("context_reset_turns"), 12, 12, 4, 100, {8, 12, 20, 40, 0}},
        Rules{QStringLiteral("context_reset_idle_minutes"), 60, 60, 5, 1440, {30, 60, 120, 240, 0}},
        Rules{QStringLiteral("leader_handover_tokens"),
              75000,
              75000,
              50000,
              kMostTokens,
              {0, 75000, 100000, 150000}},
    };
    return all[static_cast<std::size_t>(kind)];
}

bool sized(const Kind kind) { return kind != Kind::Turns && kind != Kind::Idle; }

Limits defaults() {
    Limits limits;
    for (const Kind kind : order)
        limits[kind] = rules(kind).standard;
    return limits;
}

bool supported(const QJsonObject& team, const Kind kind) {
    return team.value(rules(kind).key).isDouble();
}

// As the engine reads it: anything else is the default.
Reset reset(const QJsonObject& team) {
    const QString rule = team.value(QStringLiteral("context_reset")).toString();
    return rule == QStringLiteral("never")       ? Reset::Never
           : rule == QStringLiteral("threshold") ? Reset::Limits
                                                 : Reset::TaskAndLimits;
}

Limits of(const QJsonObject& team) {
    Limits limits;
    for (const Kind kind : order)
        limits[kind] = qMax(0, team.value(rules(kind).key).toInt(rules(kind).standard));
    return limits;
}

int applied(const QJsonObject& team, const QJsonObject& member, const bool leaderAfterPlanning) {
    const QString role = member.value(QStringLiteral("role")).toString();
    const bool leads = role == QStringLiteral("leader");
    const bool never = reset(team) == Reset::Never;
    if (role == QStringLiteral("developer"))
        return never ? 0 : of(team)[Kind::Developer];
    if (!leads && role != QStringLiteral("reviewer"))
        return 0;
    if (leads && leaderAfterPlanning && team.value(QStringLiteral("planning")).toBool())
        return 0;
    if (!leads && never &&
        member.value(QStringLiteral("unfinished_review_task")).toString().isEmpty())
        return 0;
    const Kind kind = leads ? Kind::Leader : Kind::Reviewer;
    return supported(team, kind) ? of(team)[kind] : kUsualTokens;
}

QJsonObject changes(const Limits& before, const Limits& after) {
    QJsonObject payload;
    for (const Kind kind : order)
        if (before[kind] != after[kind])
            payload.insert(rules(kind).key, after[kind]);
    return payload;
}

QString grouped(const int value) {
    // The interface is English whatever the system's language is; the C locale groups nothing.
    return QLocale(QLocale::English, QLocale::UnitedStates).toString(value);
}

int parse(const QString& text) {
    static const QRegularExpression number(
        QStringLiteral("^([0-9]{1,9}|[0-9]{1,3}([,. ][0-9]{3}){1,2})$"));
    static const QRegularExpression separators(QStringLiteral("[,. ]"));
    QString trimmed = text.trimmed();
    if (!number.match(trimmed).hasMatch())
        return -1;
    const int value = trimmed.remove(separators).toInt();
    return value > 0 ? value : -1;
}

bool valid(const Kind kind, const int value, const int saved) {
    const Rules& rule = rules(kind);
    return value == 0 || (value > 0 && value == saved) ||
           (value >= rule.least && value <= rule.most);
}

QString range(const Kind kind) {
    return tr("From %1 to %2.").arg(grouped(rules(kind).least), grouped(rules(kind).most));
}

QString error(const Kind kind) {
    return tr("Enter a whole number from %1 to %2.")
        .arg(grouped(rules(kind).least), grouped(rules(kind).most));
}

QStringList labels(const Kind kind) {
    QStringList all;
    for (const int value : rules(kind).choices)
        all.append(value == rules(kind).standard ? tr("%1 (default)").arg(amount(kind, value))
                                                 : amount(kind, value));
    all.append(tr("Custom…"));
    return all;
}

QString summary(const QJsonObject& team) {
    if (!supported(team, Kind::Leader) || !supported(team, Kind::Reviewer))
        return supported(team, Kind::Developer) ? tr("Developers only on this FaifoEngine")
                                                : tr("Needs a newer FaifoEngine");
    const Limits limits = of(team);
    const int leader = limits[Kind::Leader];
    const int developer = limits[Kind::Developer];
    const int reviewer = limits[Kind::Reviewer];
    const bool reviewed = TeamDirectory::count(team, QStringLiteral("reviewer")) > 0;
    const bool others = !reviewed || developer == reviewer;
    if (others && leader == developer)
        return leader == 0 ? tr("Native for every role")
                           : tr("%1 tokens for every role").arg(grouped(leader));
    if (others && reviewed)
        return tr("Leader %1 · Others %2").arg(brief(leader), brief(developer));
    const QString text = tr("Leader %1 · Developers %2").arg(brief(leader), brief(developer));
    return reviewed ? tr("%1 · Reviewers %2").arg(text, brief(reviewer)) : text;
}

} // namespace faifocode::team_context
