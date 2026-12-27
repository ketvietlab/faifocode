// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamSteps.h"
#include "teams/sdd/SpecKitReader.h"

namespace faifocode::daemon::teams::sdd::spec_kit {
namespace {

constexpr auto groupId = "[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*";
constexpr auto pairId = "FR-[0-9]{3}/AS-[0-9]{3}";

void finishGroup(const Group& group, Feature& result) {
    if (group.tasks.isEmpty()) {
        issue(result, group.source, QStringLiteral("Add a source task to this deliverable."),
              group.id);
        return;
    }
    QList<steps::Draft> drafts;
    for (const auto& task : group.tasks) {
        if (task.covers.isEmpty() || task.acceptance.isEmpty())
            issue(result, task.source,
                  QStringLiteral("Supply Covers and Accept lines for each task."), task.id);
        drafts.append({.title = task.title, .criteria = task.acceptance});
        if (&task != &group.tasks.last() && !task.verification.isEmpty())
            issue(result, task.verificationSource,
                  QStringLiteral("Place Verify on the last task of the deliverable."), task.id);
    }
    const auto& verification = group.tasks.last().verification;
    if (!verification.isEmpty())
        drafts.append({.title = QStringLiteral("Verify"),
                       .kind = QStringLiteral("verify"),
                       .criteria = {verification}});
    if (group.title.isEmpty())
        issue(result, group.source, QStringLiteral("Supply a deliverable title."), group.id);
    else if (group.title.toUtf8().size() > 300)
        issue(result, group.source, QStringLiteral("Limit the deliverable title to 300 bytes."),
              group.id);
    if (const auto error = steps::check(drafts, 0, 0))
        issue(result, group.source, error->message, group.id);
}

void readField(Task& task, const detail::Line& line, const QString& name, const QString& value,
               Feature& result) {
    if (name == "Covers" && task.covers.isEmpty() && task.acceptance.isEmpty() &&
        task.verification.isEmpty()) {
        static const QRegularExpression covers(QRegularExpression::anchoredPattern(
            QStringLiteral("%1(?:,[ \\t]*%1)*").arg(QLatin1StringView(pairId))));
        if (covers.match(value).hasMatch()) {
            task.coverageSource = line.source;
            task.covers = value.split(u',');
            for (auto& pair : task.covers)
                pair = pair.trimmed();
            return;
        }
    } else if (name == "Accept" && !task.covers.isEmpty() && task.verification.isEmpty() &&
               !value.isEmpty()) {
        task.acceptance.append(value);
        task.acceptanceSources.append(line.source);
        return;
    } else if (name == "Verify" && !task.acceptance.isEmpty() && task.verification.isEmpty() &&
               !value.isEmpty()) {
        task.verification = value;
        task.verificationSource = line.source;
        return;
    }
    issue(
        result, line.source,
        QStringLiteral("Supply one Covers list, followed by Accept criteria and optional Verify."),
        task.id);
}

} // namespace

void parseTasks(const detail::Lines& lines, Feature& result, const QSet<QString>& lanes) {
    static const QRegularExpression annotation(QRegularExpression::anchoredPattern(
        QStringLiteral(
            R"team(<!-- team id=(%1) lane="([^"]+)" depends_on=(-|%1(?:,[ \t]*%1)*) -->)team")
            .arg(QLatin1StringView(groupId))));
    static const QRegularExpression marker(QStringLiteral(R"(<!--\s*team\b)"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression item(
        QStringLiteral(R"(^- \[[ xX]\] (T[0-9]{3}) (\[P\] )?\[(US[1-9][0-9]*)\] (\S.*)$)"));
    static const QRegularExpression itemPrefix(
        QStringLiteral(R"(^\s*[-*+] \[[^\]]*\]\s*(?:T[0-9]|\[P\]|\[US))"));
    static const QRegularExpression field(
        QStringLiteral(R"(^[ \t]*(Covers|Accept|Verify):\s*(.*)$)"));
    QSet<QString> groupIds;
    QSet<QString> taskIds;
    Group* group = nullptr;
    Task* task = nullptr;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        const auto& line = lines.at(index);
        if (line.text.startsWith(QStringLiteral("## "))) {
            group = nullptr;
            task = nullptr;
            const auto* next = index + 1 < lines.size() ? &lines.at(index + 1) : nullptr;
            const auto fields = next && next->source.line == line.source.line + 1
                                    ? annotation.match(next->text)
                                    : QRegularExpressionMatch{};
            if (!fields.hasMatch()) {
                issue(result, line.source,
                      QStringLiteral(
                          "Place the Team annotation immediately below the deliverable heading."));
                continue;
            }
            ++index;
            const auto id = fields.captured(1);
            if (id.size() > 64 || groupIds.contains(id)) {
                issue(result, next->source,
                      QStringLiteral("Use a unique deliverable ID of at most 64 characters."), id);
                continue;
            }
            groupIds.insert(id);
            Group value{.id = id,
                        .title = line.text.sliced(3).trimmed(),
                        .lane = fields.captured(2),
                        .source = next->source};
            if (!lanes.contains(value.lane))
                issue(result, next->source,
                      QStringLiteral("Use the exact name of an existing Team lane."), id);
            if (fields.captured(3) != "-") {
                value.dependencies = fields.captured(3).split(u',');
                for (auto& dependency : value.dependencies)
                    dependency = dependency.trimmed();
                value.dependencies.sort();
            }
            result.groups.append(std::move(value));
            group = &result.groups.last();
            continue;
        }
        if (marker.match(line.text).hasMatch()) {
            issue(result, line.source,
                  QStringLiteral("Use Team annotations only directly below deliverable headings."));
            continue;
        }
        const auto fields = item.match(line.text);
        if (fields.hasMatch() || itemPrefix.match(line.text).hasMatch()) {
            task = nullptr;
            const auto id = fields.captured(1);
            if (!group || !fields.hasMatch() || taskIds.contains(id)) {
                issue(result, line.source,
                      QStringLiteral("Use a unique T ID and story on a task within a deliverable."),
                      id);
                continue;
            }
            taskIds.insert(id);
            group->tasks.append({.id = id,
                                 .story = fields.captured(3),
                                 .title = fields.captured(4).trimmed(),
                                 .source = line.source,
                                 .parallel = !fields.captured(2).isEmpty()});
            task = &group->tasks.last();
            continue;
        }
        const auto metadata = field.match(line.text);
        if (metadata.hasMatch()) {
            if (!task || !line.text.startsWith(QStringLiteral("  ")))
                issue(result, line.source,
                      QStringLiteral("Indent task metadata beneath an identified task."));
            else
                readField(*task, line, metadata.captured(1), metadata.captured(2).trimmed(),
                          result);
        } else if (!line.text.startsWith(QStringLiteral("  "))) {
            task = nullptr;
        }
    }
    if (result.groups.isEmpty())
        issue(result, {lines.first().source.path},
              QStringLiteral("Declare at least one Team deliverable."));
    for (const auto& value : result.groups)
        finishGroup(value, result);
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
