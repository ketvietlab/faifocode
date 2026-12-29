#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <array>

namespace faifocode::team_context {

// How much context a team's members carry on with (ADR 0114). With a limit, the leader and the
// reviewers compact after a successful turn that ends above it, and a developer starts a new
// context on a later wake; a developer also does that by turns and by rest.
//
// 0 is a role's Native: the team sets no limit, and each conversation's own Auto-compact, as its
// provider runs it, is the only one. For turns, rest and the handover 0 is Off.
//
// Handover (ADR 2026-12-29) is the leader's second size: after a compaction that leaves more than
// it, the leader continues in a new context. It is below the leader's limit when both are on.
enum class Kind { Leader, Reviewer, Developer, Turns, Idle, Handover };
inline constexpr std::array order{Kind::Leader, Kind::Reviewer, Kind::Developer,
                                  Kind::Turns,  Kind::Idle,     Kind::Handover};

struct Rules {
    // The field of team.create, team.update and the team's read model.
    QString key;
    int standard{0};
    // Where a typed number starts when the team has none.
    int suggested{0};
    int least{0};
    int most{0};
    QList<int> choices;
};
[[nodiscard]] const Rules& rules(Kind kind);
// A context size, not a count of turns or minutes.
[[nodiscard]] bool sized(Kind kind);

struct Limits {
    std::array<int, order.size()> values{};

    [[nodiscard]] int& operator[](Kind kind) { return values[static_cast<std::size_t>(kind)]; }
    [[nodiscard]] int operator[](Kind kind) const { return values[static_cast<std::size_t>(kind)]; }
    [[nodiscard]] bool operator==(const Limits&) const = default;
};
// A new team's limits.
[[nodiscard]] Limits defaults();
// What starts a developer's new context when the team wakes them: the team's `context_reset`, which
// no setting of the app changes. A reviewer keeps a context for each task under all but Never.
enum class Reset { TaskAndLimits, Limits, Never };
[[nodiscard]] Reset reset(const QJsonObject& team);
// The limits of a team's read model. An engine older than a field does not send it, and would
// ignore it in team.update: such a field is not supported and reads as its default.
[[nodiscard]] bool supported(const QJsonObject& team, Kind kind);
[[nodiscard]] Limits of(const QJsonObject& team);
// The limit the engine holds `member` of `team` to, 0 for none: what the usage card names. Under
// Never it starts no new context for a developer, and compacts a reviewer only while its context
// is still that of an unfinished task, which the engine names in the member's
// `unfinished_review_task`. An engine older than the leader's and the reviewers' fields compacts
// both above the usual 150,000 (ADR 0139). With `leaderAfterPlanning`
// (teams.leader_limit_after_planning/1) the leader has none while the team is planning.
[[nodiscard]] int applied(const QJsonObject& team, const QJsonObject& member,
                          bool leaderAfterPlanning = false);
// What team.update sends to go from `before` to `after`: only what changed.
[[nodiscard]] QJsonObject changes(const Limits& before, const Limits& after);

[[nodiscard]] QString grouped(int value);
// A whole number, plain or grouped by thousands ("175000", "175,000", "175.000"); else -1. A
// typed 0 is also -1: Native and Off are choices of their own.
[[nodiscard]] int parse(const QString& text);
// `saved` is what the team has now: a value set elsewhere stays valid until it is changed here.
[[nodiscard]] bool valid(Kind kind, int value, int saved);

[[nodiscard]] QString range(Kind kind);
[[nodiscard]] QString error(Kind kind);
// The choices as the closed control shows them, the default marked, then Custom….
[[nodiscard]] QStringList labels(Kind kind);
// The second line of the team menu's Context… item.
[[nodiscard]] QString summary(const QJsonObject& team);

} // namespace faifocode::team_context
