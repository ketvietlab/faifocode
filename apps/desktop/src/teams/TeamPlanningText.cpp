// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningText.h"

#include "teams/TeamPage.h"

#include <QJsonArray>

namespace faifocode::team_planning {
namespace {

using Tr = TeamPage;

QJsonObject stepOf(const QJsonObject& view, const QString& id) {
    for (const auto& value : view.value(QStringLiteral("steps")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == id)
            return value.toObject();
    return {};
}

int count(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toInt();
}

QString requirements(int number) {
    return number == 1 ? Tr::tr("1 requirement") : Tr::tr("%1 requirements").arg(number);
}

QString tasksWord(int number) {
    return number == 1 ? Tr::tr("1 task") : Tr::tr("%1 tasks").arg(number);
}

int documentsWithIssues(const QJsonObject& view) {
    int number = 0;
    for (const auto& value : view.value(QStringLiteral("documents")).toArray())
        if (value.toObject().value(QStringLiteral("state")) == QStringLiteral("issues"))
            ++number;
    return number;
}

int issuePlaces(const QJsonObject& view) {
    int number = 0;
    for (const auto& value : view.value(QStringLiteral("document_issues")).toArray())
        number += value.toObject().value(QStringLiteral("places")).toArray().size();
    return number;
}

int gapCount(const QJsonObject& view) {
    const int listed = view.value(QStringLiteral("gaps")).toArray().size();
    return listed > 0 ? listed : count(stepOf(view, QStringLiteral("delivery")), "issues");
}

QString mergedIn(const QJsonObject& view) {
    const int number =
        view.value(QStringLiteral("pull_request")).toObject().value("number").toInt();
    return number > 0 ? Tr::tr("Merged in #%1").arg(number) : Tr::tr("Approved");
}

QString documentsCaption(const QJsonObject& view, const QJsonObject& step, const QString& stage) {
    const auto state = step.value(QStringLiteral("state")).toString();
    if (state == QStringLiteral("done")) {
        const auto summary = documentsSummary(view);
        return summary.isEmpty() ? Tr::tr("Complete") : summary;
    }
    if (state == QStringLiteral("problem")) {
        if (stage == QStringLiteral("needs_check"))
            return Tr::tr("Changed since the check");
        const int places = issuePlaces(view) > 0 ? issuePlaces(view) : count(step, "issues");
        const int documents = documentsWithIssues(view);
        if (places <= 0)
            return Tr::tr("Needs attention");
        const auto issues = places == 1 ? Tr::tr("1 issue") : Tr::tr("%1 issues").arg(places);
        if (documents <= 0)
            return issues;
        return documents == 1 ? Tr::tr("%1 in 1 document").arg(issues)
                              : Tr::tr("%1 in %2 documents").arg(issues).arg(documents);
    }
    if (state == QStringLiteral("now"))
        return Tr::tr("Leader is writing");
    return Tr::tr("Not started");
}

} // namespace

bool closed(const QString& stage) {
    return stage == QStringLiteral("delivered") || stage == QStringLiteral("ended") ||
           stage == QStringLiteral("archived");
}

QString stageLabel(const QString& stage, const QJsonObject& view) {
    if (stage == QStringLiteral("writing"))
        return Tr::tr("Writing");
    if (stage == QStringLiteral("needs_changes"))
        return Tr::tr("Needs changes");
    if (stage == QStringLiteral("waiting_owner"))
        return Tr::tr("Waiting for you");
    if (stage == QStringLiteral("needs_check"))
        return Tr::tr("Needs another check");
    if (stage == QStringLiteral("in_progress"))
        return Tr::tr("In progress");
    if (stage == QStringLiteral("gaps")) {
        const int gaps = gapCount(view);
        if (gaps > 0)
            return gaps == 1 ? Tr::tr("1 gap") : Tr::tr("%1 gaps").arg(gaps);
        return Tr::tr("Delivery gaps");
    }
    if (stage == QStringLiteral("delivered"))
        return Tr::tr("Delivered");
    if (stage == QStringLiteral("ended"))
        return Tr::tr("Ended");
    if (stage == QStringLiteral("archived"))
        return Tr::tr("Archived");
    // A stage a newer engine adds is never shown as its code.
    return Tr::tr("Planning");
}

faifo::BadgeTone stageTone(const QString& stage) {
    if (stage == QStringLiteral("needs_changes") || stage == QStringLiteral("needs_check") ||
        stage == QStringLiteral("gaps"))
        return faifo::BadgeTone::Warning;
    if (stage == QStringLiteral("waiting_owner") || stage == QStringLiteral("in_progress"))
        return faifo::BadgeTone::Accent;
    if (stage == QStringLiteral("delivered"))
        return faifo::BadgeTone::Success;
    return faifo::BadgeTone::Neutral;
}

QList<Step> steps(const QJsonObject& view) {
    const auto stage = view.value(QStringLiteral("stage")).toString();
    QList<Step> result;
    for (const auto& value : view.value(QStringLiteral("steps")).toArray()) {
        const auto step = value.toObject();
        const auto id = step.value(QStringLiteral("id")).toString();
        const auto state = step.value(QStringLiteral("state")).toString();
        QString title;
        QString caption = state == QStringLiteral("waiting") ? Tr::tr("Not started") : QString{};
        const bool done = state == QStringLiteral("done");
        const int total = count(step, "total");
        if (id == QStringLiteral("documents")) {
            title = Tr::tr("Documents");
            caption = documentsCaption(view, step, stage);
        } else if (id == QStringLiteral("approval")) {
            title = Tr::tr("Approval");
            if (done)
                caption = mergedIn(view);
            else if (stage == QStringLiteral("needs_check"))
                caption = Tr::tr("On hold");
            else if (stage == QStringLiteral("waiting_owner"))
                caption = Tr::tr("Waiting for you");
            else if (state == QStringLiteral("now"))
                caption = Tr::tr("Leader is writing");
            else if (state == QStringLiteral("problem"))
                caption = Tr::tr("Needs attention");
        } else if (id == QStringLiteral("tasks")) {
            title = Tr::tr("Tasks");
            if (done)
                caption =
                    total > 0 ? Tr::tr("%1 created").arg(tasksWord(total)) : Tr::tr("Created");
            else if (state == QStringLiteral("now"))
                caption = Tr::tr("Being created");
            else if (state == QStringLiteral("problem"))
                caption = Tr::tr("Needs attention");
        } else if (id == QStringLiteral("delivery")) {
            title = Tr::tr("Delivery");
            if (done)
                caption = Tr::tr("Complete");
            else if (state == QStringLiteral("now"))
                caption = total > 0 && step.contains("done")
                              ? Tr::tr("%1 of %2 delivered").arg(count(step, "done")).arg(total)
                              : Tr::tr("In progress");
            else if (state == QStringLiteral("problem"))
                caption = gapCount(view) > 0
                              ? Tr::tr("%1 not proven").arg(requirements(gapCount(view)))
                              : Tr::tr("Needs attention");
        } else {
            continue;
        }
        result.append({title, caption, state});
    }
    return result;
}

NextLine nextLine(const QJsonObject& view, const QString& integrationBranch) {
    const auto next = view.value(QStringLiteral("next")).toObject();
    const auto code = next.value(QStringLiteral("code")).toString();
    const bool owner = next.value(QStringLiteral("who")).toString() == QStringLiteral("owner");
    const auto idle = Tr::tr("You do not need to do anything yet.");
    if (code == QStringLiteral("write_plan"))
        return {Tr::tr("The leader is writing the plan"),
                Tr::tr("Answer questions in the leader's conversation. New tasks wait until the "
                       "plan is merged."),
                owner, false};
    if (code == QStringLiteral("fix_documents")) {
        const int places = issuePlaces(view);
        return {places > 1    ? Tr::tr("The leader fixes %1 issues, then checks again").arg(places)
                : places == 1 ? Tr::tr("The leader fixes 1 issue, then checks again")
                              : Tr::tr("The leader fixes the documents, then checks again"),
                idle, owner, false};
    }
    if (code == QStringLiteral("review_plan"))
        return {integrationBranch.isEmpty()
                    ? Tr::tr("Review the plan and merge its pull request")
                    : Tr::tr("Review the plan and merge it into %1").arg(integrationBranch),
                Tr::tr("Merging is your approval. The leader then splits the plan into tasks."),
                owner, false};
    if (code == QStringLiteral("check_pr_head"))
        return {Tr::tr("The plan changed after it was checked"),
                Tr::tr("The pull request has a newer commit. The leader must check it before the "
                       "merge can count as approval."),
                owner, true};
    if (code == QStringLiteral("create_tasks"))
        return {Tr::tr("The leader creates the tasks from the approved plan"), idle, owner, false};
    if (code == QStringLiteral("complete_tasks")) {
        const auto tasks = view.value(QStringLiteral("tasks")).toObject();
        QStringList parts;
        const auto add = [&parts, &tasks](const char* key, const QString& label) {
            if (const int number = tasks.value(QLatin1String(key)).toInt(); number > 0)
                parts.append(label.arg(number));
        };
        add("in_progress", Tr::tr("%1 in progress"));
        add("in_review", Tr::tr("%1 in review"));
        add("ready", Tr::tr("%1 ready"));
        add("todo", Tr::tr("%1 to do"));
        add("blocked", Tr::tr("%1 blocked"));
        const auto rest = Tr::tr("Nothing needs you right now.");
        return {Tr::tr("The team is working on this plan"),
                parts.isEmpty() ? rest
                                : Tr::tr("%1. %2").arg(parts.join(QStringLiteral(", ")), rest),
                owner, false};
    }
    if (code == QStringLiteral("close_gaps")) {
        const int gaps = gapCount(view);
        return {gaps == 1  ? Tr::tr("1 requirement is not proven yet")
                : gaps > 1 ? Tr::tr("%1 requirements are not proven yet").arg(gaps)
                           : Tr::tr("Some requirements are not proven yet"),
                Tr::tr("Ask the leader to finish them, or plan the rest as a new round. The "
                       "approved plan stays unchanged."),
                owner, true};
    }
    return {stageLabel(view.value(QStringLiteral("stage")).toString(), view), {}, owner, false};
}

QString closedTitle(const QJsonObject& view) {
    const auto round = view.value(QStringLiteral("round")).toInteger();
    const auto stage = view.value(QStringLiteral("stage")).toString();
    if (stage == QStringLiteral("delivered"))
        return Tr::tr("Round %1 delivered").arg(round);
    if (stage == QStringLiteral("archived"))
        return Tr::tr("Round %1 archived").arg(round);
    return Tr::tr("Round %1 ended without approval").arg(round);
}

QString closedDetail(const QJsonObject& view) {
    const auto stage = view.value(QStringLiteral("stage")).toString();
    const auto tasks = view.value(QStringLiteral("tasks")).toObject();
    const int total = count(tasks, "total");
    QString sentence;
    if (stage == QStringLiteral("ended")) {
        // Counts the engine does not know are left out rather than read as none.
        if (view.contains(QStringLiteral("tasks")) && total == 0)
            sentence = Tr::tr("No tasks were created from this plan.");
    } else if (total > 0) {
        sentence = stage == QStringLiteral("delivered") &&
                           view.value(QStringLiteral("workflow")) == QStringLiteral("spec_driven")
                       ? Tr::tr("%1 merged, every requirement has evidence.").arg(tasksWord(total))
                       : Tr::tr("%1 merged.").arg(tasksWord(total));
    }
    QStringList parts;
    if (const auto feature = view.value(QStringLiteral("feature")).toString(); !feature.isEmpty())
        parts.append(feature);
    if (!sentence.isEmpty())
        parts.append(sentence);
    return parts.join(QStringLiteral(" · "));
}

QString historySentence(const QJsonObject& view) {
    const auto stage = view.value(QStringLiteral("stage")).toString();
    const auto tasks = view.value(QStringLiteral("tasks")).toObject();
    const int total = count(tasks, "total");
    const bool known = view.contains(QStringLiteral("tasks"));
    const int pr = view.value(QStringLiteral("pull_request")).toObject().value("number").toInt();
    const auto approved = pr > 0 ? Tr::tr("Approved in #%1").arg(pr) : Tr::tr("Approved");
    if (stage == QStringLiteral("writing"))
        return Tr::tr("The leader is writing the plan.");
    if (stage == QStringLiteral("needs_changes"))
        return Tr::tr("The leader fixes the document issues and checks again.");
    if (stage == QStringLiteral("waiting_owner"))
        return Tr::tr("Waiting for you to merge the plan.");
    if (stage == QStringLiteral("needs_check"))
        return Tr::tr("The plan changed after it was checked.");
    if (stage == QStringLiteral("in_progress"))
        return known && total > 0 ? Tr::tr("%1 · %2 of %3 delivered.")
                                        .arg(approved)
                                        .arg(count(tasks, "done"))
                                        .arg(tasksWord(total))
                                  : Tr::tr("%1.").arg(approved);
    if (stage == QStringLiteral("gaps"))
        return Tr::tr("%1 · %2 not proven.").arg(approved, requirements(gapCount(view)));
    if (stage == QStringLiteral("delivered"))
        return total > 0 ? Tr::tr("%1 · %2 delivered.").arg(approved, tasksWord(total))
                         : Tr::tr("%1.").arg(approved);
    if (stage == QStringLiteral("archived")) {
        const auto sentence = Tr::tr("%1 · archived.").arg(approved);
        return view.value(QStringLiteral("format")).toInt() == 1
                   ? Tr::tr("%1 Uses the earlier document format.").arg(sentence)
                   : sentence;
    }
    if (stage == QStringLiteral("ended"))
        return known && total == 0 ? Tr::tr("Ended without approval. No tasks were created.")
                                   : Tr::tr("Ended without approval.");
    return {};
}

QString documentName(const QString& id) {
    if (id == QStringLiteral("constitution"))
        return Tr::tr("Constitution");
    if (id == QStringLiteral("specify"))
        return Tr::tr("Specification");
    if (id == QStringLiteral("plan"))
        return Tr::tr("Technical plan");
    if (id == QStringLiteral("checklist"))
        return Tr::tr("Requirements checklist");
    if (id == QStringLiteral("tasks"))
        return Tr::tr("Task list");
    if (id == QStringLiteral("analyze"))
        return Tr::tr("Cross-check");
    if (id == QStringLiteral("agents"))
        return Tr::tr("Project instructions");
    if (id == QStringLiteral("proposal"))
        return Tr::tr("Proposal");
    if (id == QStringLiteral("specs"))
        return Tr::tr("Specifications");
    if (id == QStringLiteral("design"))
        return Tr::tr("Design");
    return Tr::tr("Document");
}

QString documentStateLabel(const QString& state) {
    if (state == QStringLiteral("ready"))
        return Tr::tr("Ready");
    if (state == QStringLiteral("issues"))
        return Tr::tr("Needs changes");
    if (state == QStringLiteral("waiting"))
        return Tr::tr("Waiting for another document");
    if (state == QStringLiteral("not_used"))
        return Tr::tr("Not used");
    if (state == QStringLiteral("missing"))
        return Tr::tr("Missing");
    if (state == QStringLiteral("unreadable"))
        return Tr::tr("Unreadable");
    return Tr::tr("Not checked");
}

QString documentsSummary(const QJsonObject& view) {
    const auto step = stepOf(view, QStringLiteral("documents"));
    if (step.contains("done") && step.contains("total"))
        return Tr::tr("%1 of %2 ready").arg(count(step, "done")).arg(count(step, "total"));
    // An earlier check carries its documents but no steps.
    int ready = 0;
    int total = 0;
    for (const auto& value : view.value(QStringLiteral("documents")).toArray()) {
        const auto state = value.toObject().value(QStringLiteral("state")).toString();
        if (state == QStringLiteral("not_used"))
            continue;
        if (state == QStringLiteral("not_checked"))
            return {};
        ++total;
        ready += state == QStringLiteral("ready") ? 1 : 0;
    }
    return total > 0 ? Tr::tr("%1 of %2 ready").arg(ready).arg(total) : QString{};
}

QUrl pullRequestUrl(const QString& text) {
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty() &&
                   url.userInfo().isEmpty()
               ? url
               : QUrl{};
}

} // namespace faifocode::team_planning
