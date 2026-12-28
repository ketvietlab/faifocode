// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningDocuments.h"

#include <QMap>
#include <QRegularExpression>
#include <QSet>

namespace faifocode::daemon::teams::planning_view {

bool identifier(const QString& text) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[A-Za-z0-9][A-Za-z0-9_.-]{0,119}\z)"));
    return pattern.match(text).hasMatch();
}

bool sourceIdentifier(const QString& text) {
    static const QRegularExpression pair(QStringLiteral(R"(\AFR-[0-9]{3}/AS-[0-9]{3}\z)"));
    return identifier(text) || pair.match(text).hasMatch();
}

namespace {

bool relativePath(const QString& path) {
    if (path.isEmpty() || path.size() > 512)
        return false;
    for (const auto& part : path.split(u'/')) {
        static const QRegularExpression component(QStringLiteral(R"(\A[A-Za-z0-9_.-]+\z)"));
        if (!component.match(part).hasMatch() || part == "." || part == "..")
            return false;
    }
    return true;
}

QString documentState(const QJsonObject& value, bool optional) {
    if (value.isEmpty())
        return QStringLiteral("not_checked");
    if (optional && value.value("presence") == "missing")
        return QStringLiteral("not_used");
    if (value.value("blocked").toBool())
        return QStringLiteral("waiting");
    if (value.value("presence") == "missing")
        return QStringLiteral("missing");
    if (value.value("presence") == "unreadable")
        return QStringLiteral("unreadable");
    return value.value("valid").toBool() ? QStringLiteral("ready") : QStringLiteral("issues");
}

QString diagnosticMessage(const QJsonObject& diagnostic) {
    const auto remedy = diagnostic.value("remedy").toString();
    const QString message = remedy.isEmpty() ? diagnostic.value("message").toString() : remedy;
    // Fixed parser sentences can cross the remote boundary unchanged. Legacy
    // diagnostics can contain interpolated Markdown, paths or team lane names.
    static const QSet<QString> sentences{
        "Add a source task to this deliverable.",
        "Add an indented Accept: line.",
        "Break the prerequisite cycle blocking this deliverable.",
        "Close a multiline comment on its own line.",
        "Close the Markdown comment or code fence.",
        "Combine duplicate specification sections.",
        "Cover the scenario with a requirement in its story.",
        "Declare an FR ID, parent story and Covers list of AS IDs.",
        "Declare an SC ID and reference valid FR IDs.",
        "Declare an exact Spec Kit feature ID such as 001-team-spec-kit.",
        "Declare at least one Team deliverable.",
        "Declare at least one story, requirement and outcome.",
        "Declare this capability in the proposal or remove its delta.",
        "Describe how to test this story independently.",
        "Further diagnostics omitted.",
        "Give each declaration a unique ID.",
        "Give the story at least one acceptance scenario.",
        "Indent task metadata beneath an identified task.",
        "Limit each blob to 128 KiB and the snapshot to 1 MiB.",
        "Limit files to 4096 lines and lines to 4096 bytes.",
        "Limit the deliverable title to 300 bytes.",
        "Limit the snapshot to 1 MiB.",
        "Limit the snapshot to 256 entries.",
        "List up to 32 unique capability IDs, one per bullet.",
        "Move the declaration into its required spec section.",
        "Place Verify on the last task of the deliverable.",
        "Place WHEN and THEN inside a scenario.",
        "Place a deliverable marker after the heading.",
        "Place a named requirement under its Requirements section.",
        "Place a named scenario under its requirement.",
        "Place a uniquely identified AS scenario under its story.",
        "Place the Team annotation immediately below the deliverable heading.",
        "Place the checklist item under a marked deliverable.",
        "Place the kind=verify item last.",
        "Provide a baseline with this stable requirement ID.",
        "Provide artifact paths without linked or conflicting ancestors.",
        "Put a multiline comment on separate lines.",
        "Reduce the file to at most 128 KiB.",
        "Reference an existing user story.",
        "Remove backticks from the fence info string.",
        "Remove duplicate or case-conflicting paths.",
        "Remove the duplicate or case-conflicting path.",
        "Resolve and check the requirements quality item.",
        "Resolve the draft marker before approval.",
        "Resolve these issues and check again for further diagnostics.",
        "Save as UTF-8 without BOM or NUL bytes.",
        "Select one change using a valid change ID.",
        "Supply Covers and Accept lines for each task.",
        "Supply a completed requirements quality checklist.",
        "Supply a deliverable title.",
        "Supply a regular blob at this exact path without links.",
        "Supply a regular blob at this exact path.",
        "Supply a requirement in this section or remove it.",
        "Supply a safe path within the selected snapshot.",
        "Supply a scenario ID and one nonempty WHEN and THEN.",
        "Supply a unique deliverable ID, lane and valid prerequisite IDs.",
        "Supply a unique item ID and a step title.",
        "Supply at least one checklist item.",
        "Supply at least one marked deliverable.",
        "Supply at least one requirement with a stable ID.",
        "Supply at most 32 capability deltas.",
        "Supply one Covers list, followed by Accept criteria and optional Verify.",
        "Supply regular blobs and tree ancestors without links.",
        "Supply substantive artifact content.",
        "Supply the missing artifact.",
        "Trace the requirement to a success criterion.",
        "Use '- **WHEN** text' or '- **THEN** text'.",
        "Use ADDED, MODIFIED or REMOVED Requirements.",
        "Use ATX headings and plain Markdown outside code fences.",
        "Use LF or CRLF line endings.",
        "Use MODIFIED or REMOVED for an existing requirement ID.",
        "Use Purpose and Requirements in the baseline.",
        "Use Team annotations only directly below deliverable headings.",
        "Use a change-wide unique requirement ID.",
        "Use a marked v1 checklist item or an indented Accept: or Verify: line.",
        "Use a numbered User Story heading with a title and priority.",
        "Use a safe repository-relative artifact path.",
        "Use a supported heading or an ID marker immediately after its heading.",
        "Use a tree for each artifact ancestor.",
        "Use a unique T ID and story on a task within a deliverable.",
        "Use a unique deliverable ID of at most 64 characters.",
        "Use each required plan section once in profile order.",
        "Use each spec section once, in Scenarios, Requirements, Success Criteria order.",
        "Use named sections and keep SDD markers in specs or tasks.",
        "Use one HTML comment opening per line.",
        "Use one complete SDD marker at the end of the line.",
        "Use one exact casing for each snapshot path.",
        "Use one final kind=verify item or indented Verify: lines.",
        "Use requirement/scenario IDs in covers.",
        "Use separate HTML comments without nesting.",
        "Use specs/<capability>/spec.md for each delta.",
        "Use the exact casing of the selected artifact path.",
        "Use the exact name of an existing Team lane.",
        "Write one nonempty WHEN followed by one nonempty THEN.",
    };
    if (sentences.contains(message))
        return message;
    return QStringLiteral("Review this part of the Planning document.");
}

} // namespace

Documents documents(const QJsonObject& record, int format) {
    Documents result;
    const auto validation = record.value("validation").toObject();
    const auto feature = record.value(format == 2 ? "feature_id" : "change_id").toString();
    const QString prefix =
        !identifier(feature) || (format == 1 && record.value("state") == "archived")
            ? QString{}
            : (format == 2 ? "specs/" : "openspec/changes/") + feature + u'/';
    const auto append = [&](const QString& id, const QString& path) {
        const auto state = documentState(validation.value(id).toObject(), id == "agents");
        QJsonObject row{{"id", id}, {"state", state}};
        if (relativePath(path))
            row.insert("path", path);
        result.rows.append(row);
        result.ready += state == "ready";
        result.total += id != "agents" || state != "not_used";
    };
    const auto inFeature = [&prefix](const QString& file) {
        return prefix.isEmpty() ? QString{} : prefix + file;
    };
    if (format == 2) {
        append("constitution", ".specify/memory/constitution.md");
        append("specify", inFeature("spec.md"));
        append("plan", inFeature("plan.md"));
        append("checklist", inFeature("checklists/requirements.md"));
        append("tasks", inFeature("tasks.md"));
        append("analyze", {});
        append("agents", "AGENTS.md");
    } else {
        append("proposal", inFeature("proposal.md"));
        append("specs", inFeature("specs"));
        append("design", inFeature("design.md"));
        append("tasks", inFeature("tasks.md"));
    }
    QMap<QString, QJsonArray> groups;
    for (const auto& item : validation.value("diagnostics").toArray()) {
        const auto entry = item.toObject();
        const auto id = entry.value("id").toString();
        const auto path = entry.value("path").toString();
        QJsonObject place{{"id", sourceIdentifier(id) ? id : QString{}},
                          {"line", qMax(0, entry.value("line").toInt())}};
        if (relativePath(path))
            place.insert("path", path);
        auto& places = groups[diagnosticMessage(entry)];
        if (!places.contains(place)) {
            places.append(place);
            ++result.issues;
        }
    }
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        result.groups.append(QJsonObject{{"message", it.key()}, {"places", it.value()}});
    if (!validation.isEmpty())
        result.state = result.ready == result.total && result.issues == 0 ? "ready" : "issues";
    return result;
}

} // namespace faifocode::daemon::teams::planning_view
