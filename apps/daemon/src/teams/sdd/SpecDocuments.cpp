#include "teams/sdd/ArtifactReader.h"

#include <optional>
#include <utility>

namespace faifocode::daemon::teams::sdd::detail {

bool parseSections(const Lines& lines, QMap<QString, Section>& sections, const QStringList& names,
                   const QString& path, Artifacts& result) {
    Section* current = nullptr;
    bool valid = true;
    for (const auto& line : lines) {
        const auto heading = match(QStringLiteral("## +(.+)"), line.text);
        if (heading.hasMatch()) {
            current = nullptr;
            const auto name = heading.captured(1).trimmed();
            if (names.contains(name)) {
                if (sections.contains(name)) {
                    report(result, line.source,
                           QStringLiteral("Keep only one %1 section.").arg(name));
                    valid = false;
                } else {
                    current = &sections[name];
                    current->source = line.source;
                }
            }
            continue;
        }
        if (hasMarker(line.text) ||
            (current && match(QStringLiteral(R"(\s*#(?:\s.*)?)"), line.text).hasMatch())) {
            report(result, line.source,
                   QStringLiteral("Use named sections and keep SDD markers in specs or tasks."));
            valid = false;
        }
        if (current) {
            if (!current->text.isEmpty())
                current->text += u'\n';
            current->text += line.text;
        }
    }
    for (const auto& name : names) {
        if (!sections.contains(name) || sections.value(name).text.trimmed().isEmpty()) {
            report(result, sections.value(name, {{path}, {}}).source,
                   QStringLiteral("Supply a nonempty '## %1' section.").arg(name));
            valid = false;
        }
    }
    return valid;
}

namespace {

class SpecReader {
  public:
    SpecReader(bool baseline, Artifacts& result, QList<Requirement>& requirements)
        : baseline(baseline), result(result), requirements(requirements) {}

    bool read(const Lines& lines, const QString& path) {
        for (const auto& line : lines)
            readLine(line);
        finishSection();
        if (requirements.isEmpty())
            error({path}, QStringLiteral("Supply at least one requirement with a stable ID."));
        return valid;
    }

  private:
    void error(const Source& source, const QString& message) {
        valid = false;
        report(result, source, message);
    }

    void finishScenario() {
        if (scenario &&
            (scenario->id.isEmpty() || scenario->when.isEmpty() || scenario->then.isEmpty()))
            error(scenario->source,
                  QStringLiteral("Supply a scenario ID and one nonempty WHEN and THEN."));
        scenario = nullptr;
    }

    void finishRequirement() {
        finishScenario();
        if (requirement &&
            (requirement->id.isEmpty() || requirement->scenarios.isEmpty() || !requirementBody)) {
            const auto body = requirement->operation == Operation::Remove
                                  ? QStringLiteral("a Reason: line")
                                  : QStringLiteral("a SHALL or MUST statement");
            error(
                requirement->source,
                QStringLiteral("Supply a requirement ID, %1 and at least one scenario.").arg(body));
        }
        requirement = nullptr;
        requirementBody = false;
        scenarioStarted = false;
        scenarioIds.clear();
    }

    void finishSection() {
        finishRequirement();
        if (operation && sectionStart == requirements.size())
            error(sectionSource,
                  QStringLiteral("Supply a requirement in this section or remove it."));
    }

    void beginSection(const Line& line, const QString& title) {
        finishSection();
        sectionSource = line.source;
        sectionStart = requirements.size();
        marker.clear();
        const QMap<QString, Operation> deltaOperations{
            {QStringLiteral("ADDED Requirements"), Operation::Add},
            {QStringLiteral("MODIFIED Requirements"), Operation::Modify},
            {QStringLiteral("REMOVED Requirements"), Operation::Remove}};
        operation.reset();
        if (baseline) {
            if (title == QStringLiteral("Requirements"))
                operation = Operation::Add;
            else if (title != QStringLiteral("Purpose"))
                error(line.source, QStringLiteral("Use Purpose and Requirements in the baseline."));
        } else if (deltaOperations.contains(title)) {
            operation = deltaOperations.value(title);
        } else {
            error(line.source, QStringLiteral("Use ADDED, MODIFIED or REMOVED Requirements."));
        }
        if (sections.contains(title))
            error(line.source, QStringLiteral("Combine duplicate specification sections."));
        sections.insert(title);
    }

    void readLine(const Line& line) {
        const auto section = match(QStringLiteral("## +(.+)"), line.text);
        if (section.hasMatch()) {
            beginSection(line, section.captured(1).trimmed());
            return;
        }
        const auto req = match(QStringLiteral("### Requirement: +(.+)"), line.text);
        if (req.hasMatch()) {
            finishRequirement();
            marker.clear();
            if (!operation || req.captured(1).trimmed().isEmpty()) {
                error(line.source,
                      QStringLiteral("Place a named requirement under its Requirements section."));
                return;
            }
            Requirement entry;
            entry.title = req.captured(1).trimmed();
            entry.operation = *operation;
            entry.source = line.source;
            requirements.append(entry);
            requirement = &requirements.last();
            marker = QStringLiteral("req");
            return;
        }
        const auto sc = match(QStringLiteral("#### Scenario: +(.+)"), line.text);
        if (sc.hasMatch()) {
            finishScenario();
            marker.clear();
            if (!requirement || sc.captured(1).trimmed().isEmpty()) {
                error(line.source, QStringLiteral("Place a named scenario under its requirement."));
                return;
            }
            Scenario entry;
            entry.title = sc.captured(1).trimmed();
            entry.source = line.source;
            requirement->scenarios.append(entry);
            scenario = &requirement->scenarios.last();
            scenarioStarted = true;
            marker = QStringLiteral("scenario");
            return;
        }
        const auto expected = std::exchange(marker, {});
        if (!expected.isEmpty()) {
            const auto id =
                match(QStringLiteral("<!-- sdd %1 ([^ ]+) -->").arg(expected), line.text);
            if (id.hasMatch() && validId(id.captured(1))) {
                auto& ids = expected == QStringLiteral("req") ? requirementIds : scenarioIds;
                const auto value = id.captured(1);
                if (ids.contains(value))
                    error(line.source, QStringLiteral("Use a unique %1 ID.").arg(expected));
                ids.insert(value);
                (expected == QStringLiteral("req") ? requirement->id : scenario->id) = value;
                return;
            }
        }
        if (hasMarker(line.text) ||
            (!sections.isEmpty() &&
             match(QStringLiteral(R"(\s*#(?:\s.*)?)"), line.text).hasMatch()) ||
            match(QStringLiteral("\\s*#{2,}(?:\\s.*)?"), line.text).hasMatch()) {
            error(line.source,
                  QStringLiteral(
                      "Use a supported heading or an ID marker immediately after its heading."));
            return;
        }
        readBody(line);
    }

    void readBody(const Line& line) {
        if (requirement && !scenarioStarted) {
            static const QRegularExpression nonProse(QStringLiteral(R"(<!--.*?-->|(`+).*?\1)"));
            static const QRegularExpression normative(
                QStringLiteral(R"(\b(?:SHALL|MUST)\b[*_]*\s+\S)"));
            const auto prose = QString(line.text).remove(nonProse);
            requirementBody |=
                requirement->operation == Operation::Remove
                    ? match(QStringLiteral(R"((?:- )?Reason: +\S.*)"), prose).hasMatch()
                    : !prose.startsWith(u' ') && !prose.startsWith(u'\t') &&
                          prose.contains(normative);
        }
        const auto clause = match(QStringLiteral("- +\\*\\*(WHEN|THEN)\\*\\* +(.+)"), line.text);
        if (!clause.hasMatch()) {
            static const QRegularExpression malformedClause(
                QStringLiteral(R"(^\s*(?:(?:[-*+]|[0-9]+[.)])\s*)?\*\*(?:WHEN|THEN)\*\*)"));
            if (line.text.contains(malformedClause))
                error(line.source, QStringLiteral("Use '- **WHEN** text' or '- **THEN** text'."));
            return;
        }
        if (!scenario) {
            error(line.source, QStringLiteral("Place WHEN and THEN inside a scenario."));
            return;
        }
        const bool when = clause.captured(1) == QStringLiteral("WHEN");
        auto& value = when ? scenario->when : scenario->then;
        if (!value.isEmpty() || (when ? !scenario->then.isEmpty() : scenario->when.isEmpty()) ||
            clause.captured(2).trimmed().isEmpty()) {
            error(line.source,
                  QStringLiteral("Write one nonempty WHEN followed by one nonempty THEN."));
            return;
        }
        value = clause.captured(2).trimmed();
    }

    bool baseline;
    Artifacts& result;
    QList<Requirement>& requirements;
    bool valid = true;
    std::optional<Operation> operation;
    Source sectionSource;
    qsizetype sectionStart = 0;
    QSet<QString> sections;
    QSet<QString> requirementIds;
    QSet<QString> scenarioIds;
    Requirement* requirement = nullptr;
    Scenario* scenario = nullptr;
    QString marker;
    bool requirementBody = false;
    bool scenarioStarted = false;
};

} // namespace

bool parseRequirements(const Lines& lines, QList<Requirement>& requirements, bool baseline,
                       const QString& path, Artifacts& result) {
    return SpecReader(baseline, result, requirements).read(lines, path);
}

} // namespace faifocode::daemon::teams::sdd::detail
