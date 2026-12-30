// The page's sections that are lists of rows: what waits for the user, the members, the updates.
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcon.h"
#include "FaifoTokens.h"
#include "agent/ProviderDisplay.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDecisionView.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamLeaderUpdates.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QSet>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

constexpr int kUpdateLines = 3;
faifo::BadgeTone roleTone(const QString& role) {
    return role == QStringLiteral("leader")     ? faifo::BadgeTone::Accent
           : role == QStringLiteral("reviewer") ? faifo::BadgeTone::Info
                                                : faifo::BadgeTone::Neutral;
}

faifo::Icon* glyph(const QString& name, const QStringView tone, QWidget* parent) {
    auto* icon = new faifo::Icon(name, 14, parent);
    icon->setColor(faifo::Tokens::color(tone, faifo::Appearance::instance().theme()));
    return icon;
}

// Two lines of a member's or an update's row.
QVBoxLayout* pair(QWidget* first, QWidget* second) {
    auto* lines = new QVBoxLayout;
    lines->setContentsMargins(0, 0, 0, 0);
    lines->setSpacing(px(5));
    lines->addWidget(first);
    if (second)
        lines->addWidget(second);
    return lines;
}

} // namespace

void TeamPage::buildMembers(const QJsonObject& team) {
    const int developers = TeamDirectory::count(team, QStringLiteral("developer"));
    const int reviewers = TeamDirectory::count(team, QStringLiteral("reviewer"));
    addSection(tr("Members"),
               tr("1 leader · %1 · %2")
                   .arg(developers == 1 ? tr("1 developer") : tr("%1 developers").arg(developers),
                        reviewers > 1    ? tr("%1 reviewers").arg(reviewers)
                        : reviewers == 1 ? tr("1 reviewer")
                                         : tr("no reviewer, the leader reviews")),
               "teamMembersHeading");
    auto* panel = new team_page::Panel(column_);
    panel->setObjectName(QStringLiteral("teamMembersPanel"));
    auto* rows = new QVBoxLayout(panel);
    rows->setContentsMargins(1, 1, 1, 1);
    rows->setSpacing(0);
    bool first = true;
    for (const auto& value : team.value(QStringLiteral("members")).toArray()) {
        const QJsonObject member = value.toObject();
        const QString session = member.value(QStringLiteral("session_id")).toString();
        const QString role = member.value(QStringLiteral("role")).toString();
        const QString number = member.value(QStringLiteral("number")).toString();
        auto* row = new team_page::Row(panel, !first);
        first = false;
        row->setObjectName(QStringLiteral("teamMember_") + session);
        row->setMinimumHeight(px(64));
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(px(18), px(10), px(12), px(10));
        line->setSpacing(px(16));

        // Who: the conversation's name, then its number and what runs it.
        auto* name =
            new Text(member.value(QStringLiteral("name")).toString(), row, Text::Fit::Elide);
        name->setObjectName(QStringLiteral("teamMemberName"));
        name->setType(14, QFont::Medium);
        auto* badge = new faifo::Badge(team_roles::label(role), roleTone(role), row);
        badge->setObjectName(QStringLiteral("teamMemberRole"));
        auto* titled = new QHBoxLayout;
        titled->setSpacing(px(8));
        titled->addWidget(name);
        // A narrow page has no role column: the role sits beside the name.
        if (!roomy_)
            titled->addWidget(badge);
        titled->addStretch(1);
        auto* identity = new QHBoxLayout;
        identity->setSpacing(px(8));
        if (!number.isEmpty()) {
            auto* reference = new Text(QStringLiteral("#") + number, row, Text::Fit::Elide);
            reference->setTone(QStringLiteral("text-secondary"));
            reference->setType(12, QFont::Medium, true);
            identity->addWidget(reference);
        }
        // T-3: the provider's short name, and the one a pending switch moves it to.
        QString runs = provider_display::name(member.value(QStringLiteral("provider")).toString());
        if (const QString next = member.value(QStringLiteral("pending_switch"))
                                     .toObject()
                                     .value(QStringLiteral("provider"))
                                     .toString();
            !next.isEmpty())
            runs = tr("%1 → %2 at its next turn").arg(runs, provider_display::name(next));
        auto* provider = new Text(runs, row, Text::Fit::Elide);
        provider->setObjectName(QStringLiteral("teamMemberProvider"));
        provider->setTone(QStringLiteral("text-muted"));
        provider->setType(12);
        identity->addWidget(provider, 1);
        auto* who = new QVBoxLayout;
        who->setSpacing(px(5));
        who->addLayout(titled);
        who->addLayout(identity);
        line->addLayout(who, 4);

        if (roomy_) {
            auto* slot = new QHBoxLayout;
            slot->addWidget(badge);
            slot->addStretch(1);
            auto* holder = new QWidget(row);
            holder->setLayout(slot);
            slot->setContentsMargins(0, 0, 0, 0);
            holder->setFixedWidth(px(104));
            line->addWidget(holder);
        }

        // What it holds: a developer's lane, or what the role does.
        const bool developer = role == QStringLiteral("developer");
        const QString lane = member.value(QStringLiteral("lane")).toString();
        auto* holds =
            new Text(developer ? (lane.isEmpty() ? tr("No lane yet") : lane)
                     : role == QStringLiteral("reviewer") ? tr("Reviews every lane")
                                                          : tr("Assigns tasks, orders the merges"),
                     row, Text::Fit::Elide);
        holds->setObjectName(QStringLiteral("teamMemberLane"));
        holds->setTone(developer && !lane.isEmpty() ? QStringLiteral("text-main")
                                                    : QStringLiteral("text-secondary"));
        line->addLayout(pair(holds, nullptr), compact_ ? 0 : 6);
        // The narrowest page keeps who and the actions; the lane stays one hover away.
        holds->setVisible(!compact_);
        if (compact_)
            row->setToolTip(holds->text());

        // What it does now.
        QString doing = tr("Idle");
        QString waiting;
        bool busy = false;
        for (const auto& task : team.value(QStringLiteral("tasks")).toArray())
            if (task.toObject().value(QStringLiteral("owner")).toString() == session &&
                task.toObject().value(QStringLiteral("state")).toString() ==
                    QStringLiteral("in_progress")) {
                doing = tr("On %1").arg(task.toObject().value(QStringLiteral("id")).toString());
                busy = true;
            }
        if (role == QStringLiteral("reviewer")) {
            // T-23: each reviewer has its own review in flight and queue ("reviews"); a
            // daemon from before has one, "reviewing".
            QString reviewing;
            int queued = 0;
            if (team.contains(QStringLiteral("reviews"))) {
                for (const auto& value : team.value(QStringLiteral("reviews")).toArray())
                    if (value.toObject().value(QStringLiteral("reviewer")).toString() == session) {
                        reviewing = value.toObject().value(QStringLiteral("reviewing")).toString();
                        queued = static_cast<int>(
                            value.toObject().value(QStringLiteral("queue")).toArray().size());
                    }
            } else {
                reviewing = team.value(QStringLiteral("reviewing")).toString();
            }
            // The status column is narrow: "+n" counts what waits, the tooltip says it.
            if (!reviewing.isEmpty()) {
                doing = queued > 0 ? tr("Reviewing %1 +%2").arg(reviewing).arg(queued)
                                   : tr("Reviewing %1").arg(reviewing);
                busy = true;
            } else if (queued > 0) {
                doing = tr("%1 waiting").arg(queued);
            } else {
                doing = tr("Nothing queued"); // the mock's words for an idle reviewer
            }
            if (queued > 0)
                waiting = queued == 1 ? tr("1 more task waits for this reviewer.")
                                      : tr("%1 more tasks wait for this reviewer.").arg(queued);
        }
        // ADR 2026-12-30: an idle leader whose next turn is held for more says so.
        const LeaderGathering gathering =
            role == QStringLiteral("leader") ? leaderGathering(team) : LeaderGathering{};
        if (gathering.count > 0) {
            doing = gathering.title();
            waiting = gathering.explanation();
        }
        auto* status = new Text(doing, row, Text::Fit::Elide);
        status->setObjectName(QStringLiteral("teamMemberStatus"));
        status->setTone(busy                  ? QStringLiteral("accent-text")
                        : gathering.count > 0 ? QStringLiteral("text-secondary")
                                              : QStringLiteral("text-muted"));
        status->setType(13, busy ? QFont::Medium : QFont::Normal);
        status->setFixedWidth(px(140));
        status->setToolTip(waiting);
        // The status column goes on a narrow page; the row still says it to a screen reader.
        status->setVisible(roomy_);
        line->addWidget(status);
        row->setAccessibleName(QStringLiteral("%1, %2, %3")
                                   .arg(memberName(team, session), team_roles::label(role), doing));

        auto* open = new faifo::Button(tr("Open"), faifo::ButtonVariant::Ghost, row);
        open->setObjectName(QStringLiteral("teamMemberOpen"));
        open->setAccessibleName(tr("Open %1").arg(memberName(team, session)));
        connect(open, &QAbstractButton::clicked, this,
                [this, session] { emit conversationRequested(session); });
        line->addWidget(open);
        // A developer leaves a team, and one of several reviewers (T-23); the others keep the
        // column so Open stays aligned.
        auto* remove = new faifo::Button(tr("Remove…"), faifo::ButtonVariant::GhostDanger, row);
        if (developer || (role == QStringLiteral("reviewer") && reviewers > 1)) {
            remove->setObjectName(QStringLiteral("teamMemberRemove"));
            remove->setAccessibleName(tr("Remove %1…").arg(memberName(team, session)));
            const QString refusal = leaveRefusal(team, session);
            remove->setEnabled(refusal.isEmpty());
            remove->setToolTip(refusal);
            teams_->commands()->bind(remove,
                                     commandKey(QStringLiteral("member/%1/remove").arg(session)));
            connect(remove, &QAbstractButton::clicked, this,
                    [this, session] { emit removeMemberRequested(teamId_, session); });
            line->addWidget(remove);
        } else {
            line->addSpacing(remove->sizeHint().width() + line->spacing());
            delete remove;
        }
        rows->addWidget(row);
    }
    layout_->addWidget(panel);
}

void TeamPage::buildUpdates() {
    QList<QJsonObject> updates;
    QSet<qint64> seen;
    for (const QJsonArray* page : {&updates_, &olderUpdates_})
        for (const auto& value : *page) {
            const QJsonObject update = value.toObject();
            if (!seen.contains(update.value(QStringLiteral("id")).toInteger())) {
                seen.insert(update.value(QStringLiteral("id")).toInteger());
                updates.append(update);
            }
        }
    std::sort(updates.begin(), updates.end(),
              [](const QJsonObject& left, const QJsonObject& right) {
                  return left.value(QStringLiteral("id")).toInteger() >
                         right.value(QStringLiteral("id")).toInteger();
              });
    addSection(tr("Updates"), {}, "teamUpdatesHeading");
    auto* panel = new team_page::Panel(column_);
    panel->setObjectName(QStringLiteral("teamUpdatesPanel"));
    auto* rows = new QVBoxLayout(panel);
    rows->setContentsMargins(1, 1, 1, 1);
    rows->setSpacing(0);
    if (updates.isEmpty()) {
        auto* nothing = new Text(tr("Nothing yet."), panel);
        nothing->setObjectName(QStringLiteral("teamUpdatesEmpty"));
        nothing->setTone(QStringLiteral("text-secondary"));
        nothing->setContentsMargins(px(18), px(16), px(18), px(16));
        rows->addWidget(nothing);
    }
    const auto found = teams_->team(teamId_);
    const QJsonObject team = found ? *found : QJsonObject{};
    for (qsizetype index = 0; index < updates.size(); ++index) {
        const QJsonObject& update = updates.at(index);
        const QString kind = update.value(QStringLiteral("kind")).toString();
        // T-10 removed the lane check; an Update it wrote before still shows as a warning.
        const bool warning = kind == QStringLiteral("outside_lane") ||
                             kind == QStringLiteral("review_interrupted") ||
                             kind == QStringLiteral("review_tampered");
        auto* row = new team_page::Row(panel, index > 0);
        row->setObjectName(QStringLiteral("teamUpdateRow"));
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(px(18), px(11), px(18), px(11));
        line->setSpacing(px(12));
        // Not colour alone: a flagged update carries the warning icon.
        line->addWidget(glyph(warning ? QStringLiteral("warning")
                              : kind.startsWith(QStringLiteral("decision"))
                                  ? QStringLiteral("clock")
                              : kind == QStringLiteral("met") ? QStringLiteral("check")
                                                              : QStringLiteral("info"),
                              warning ? u"warning" : u"text-secondary", row),
                        0, Qt::AlignTop);
        // A report is a paragraph: three lines, and the rest on request.
        auto* text = new Text(TeamDecisionView::eventText(update), row);
        text->setObjectName(QStringLiteral("teamUpdate"));
        QStringList from{TeamDecisionView::actorName(team, update.value("actor"))};
        if (const QString task = update.value(QStringLiteral("task_id")).toString();
            !task.isEmpty())
            from.append(task);
        auto* detail = new Text(from.join(QStringLiteral(" · ")), row, Text::Fit::Elide);
        detail->setTone(QStringLiteral("text-muted"));
        detail->setType(12);
        auto* more = new faifo::Button(tr("Show more"), faifo::ButtonVariant::Ghost, row);
        more->setObjectName(QStringLiteral("teamUpdateMore"));
        more->setControlSize(faifo::ControlSize::Small);
        more->setVisible(false);
        connect(text, &Text::truncatedChanged, more, [more, text](const bool cut) {
            // Stays while expanded, to fold the text again.
            more->setVisible(cut || more->property("expanded").toBool());
        });
        connect(more, &QAbstractButton::clicked, text, [more, text] {
            const bool expand = !more->property("expanded").toBool();
            more->setProperty("expanded", expand);
            more->setText(expand ? tr("Show less") : tr("Show more"));
            text->setMaximumLines(expand ? 0 : kUpdateLines);
        });
        // After the connection, so the button follows the first measure too.
        text->setMaximumLines(kUpdateLines);
        auto* under = new QHBoxLayout;
        under->setSpacing(px(10));
        under->addWidget(detail);
        under->addWidget(more);
        under->addStretch(1);
        auto* body = new QVBoxLayout;
        body->setSpacing(px(4));
        body->addWidget(text);
        body->addLayout(under);
        line->addLayout(body, 1);
        auto* at = new Text(team_page::shortDateTime(update.value(QStringLiteral("at")).toString()),
                            row, Text::Fit::Elide);
        at->setTone(QStringLiteral("text-muted"));
        at->setType(12);
        line->addWidget(at, 0, Qt::AlignTop);
        rows->addWidget(row);
    }
    // ADR 0115: older Updates come a page at a time.
    if (olderUpdates_.isEmpty() ? newestHaveMore_ : olderHaveMore_) {
        auto* older = new faifo::Button(tr("Show older"), faifo::ButtonVariant::Ghost, panel);
        older->setObjectName(QStringLiteral("teamUpdatesOlder"));
        older->setControlSize(faifo::ControlSize::Small);
        auto* line = new QHBoxLayout;
        line->setContentsMargins(px(18), px(8), px(18), px(10));
        line->addWidget(older);
        line->addStretch(1);
        rows->addLayout(line);
        connect(older, &QAbstractButton::clicked, this, [this] { readOlderUpdates(); });
    }
    layout_->addWidget(panel);
}

} // namespace faifocode
