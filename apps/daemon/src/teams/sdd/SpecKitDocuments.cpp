// SPDX-License-Identifier: MPL-2.0
#include "teams/sdd/SpecKitReader.h"

namespace faifocode::daemon::teams::sdd::spec_kit {
namespace {

using detail::Lines;
using detail::match;

bool heading(const QString& text) { return text.startsWith(u'#'); }
bool bullet(const QString& text) { return text.startsWith(QStringLiteral("- ")); }

template <typename Value>
bool insert(QMap<QString, Value>& target, const QString& id, Value value, Feature& result) {
    if (target.contains(id)) {
        issue(result, value.source, QStringLiteral("Give each declaration a unique ID."), id);
        return false;
    }
    target.insert(id, std::move(value));
    return true;
}

QStringList references(const QString& text, const QString& prefix) {
    QStringList result;
    const QRegularExpression pattern(
        QStringLiteral(R"((?<![\w-])%1-[0-9]{3}(?![\w-]))").arg(prefix));
    auto ids = pattern.globalMatch(text);
    while (ids.hasNext())
        result.append(ids.next().captured());
    return result;
}

void addRequirement(const detail::Line& line, Feature& result) {
    const auto fields = match(
        QStringLiteral(
            R"(- (FR-[0-9]{3}) \[(US[1-9][0-9]*)\] (.+) Covers (AS-[0-9]{3}(?:, AS-[0-9]{3})*)\.)"),
        line.text);
    if (!fields.hasMatch()) {
        issue(result, line.source,
              QStringLiteral("Declare an FR ID, parent story and Covers list of AS IDs."));
        return;
    }
    insert(
        result.requirements, fields.captured(1),
        {fields.captured(3), line.source, fields.captured(2), references(fields.captured(4), "AS")},
        result);
}

void addOutcome(const detail::Line& line, Feature& result) {
    const auto fields = match(QStringLiteral(R"(- (SC-[0-9]{3}) (\S.*))"), line.text);
    const auto requirements = references(fields.captured(2), "FR");
    static const QRegularExpression requirementToken(QStringLiteral(R"((?<![\w-])FR-[\w-]*)"));
    qsizetype tokens = 0;
    auto matches = requirementToken.globalMatch(fields.captured(2));
    while (matches.hasNext()) {
        matches.next();
        ++tokens;
    }
    if (!fields.hasMatch() || requirements.isEmpty() || tokens != requirements.size()) {
        issue(result, line.source, QStringLiteral("Declare an SC ID and reference valid FR IDs."));
        return;
    }
    insert(result.outcomes, fields.captured(1), {fields.captured(2), line.source, {}, requirements},
           result);
}

} // namespace

void parseSpec(const Lines& lines, Feature& result) {
    QString section;
    QString story;
    QString storyProse;
    auto finishStory = [&] {
        if (story.isEmpty())
            return;
        const auto start =
            storyProse.indexOf(QStringLiteral("Test independently"), 0, Qt::CaseInsensitive);
        auto& record = result.stories[story];
        if (start < 0 || storyProse.sliced(start + 18).trimmed().isEmpty())
            issue(result, record.source,
                  QStringLiteral("Describe how to test this story independently."), story);
        else
            record.independentTest = storyProse.sliced(start);
        story.clear();
        storyProse.clear();
    };

    const QSet<QString> required{"User Scenarios & Testing", "Requirements", "Success Criteria"};
    QSet<QString> seen;
    qsizetype lastSection = -1;
    const QStringList order{"User Scenarios & Testing", "Requirements", "Success Criteria"};

    for (const auto& line : lines) {
        const auto text = line.text.trimmed();
        if (text.startsWith(QStringLiteral("## "))) {
            finishStory();
            section = text.sliced(3);
            if (required.contains(section)) {
                const auto position = order.indexOf(section);
                if (position <= lastSection)
                    issue(result, line.source,
                          QStringLiteral("Use each spec section once, in Scenarios, Requirements, "
                                         "Success Criteria order."));
                lastSection = qMax(lastSection, position);
                seen.insert(section);
            }
            continue;
        }
        if (section == "User Scenarios & Testing" && text.startsWith(QStringLiteral("### "))) {
            finishStory();
            if (!text.startsWith(QStringLiteral("### User Story")))
                continue;
            const auto fields =
                match(QStringLiteral(
                          R"(### User Story ([1-9][0-9]*) - (\S.*?) \(Priority: (P[1-9][0-9]*)\))"),
                      text);
            const auto id = QStringLiteral("US") + fields.captured(1);
            if (!fields.hasMatch())
                issue(
                    result, line.source,
                    QStringLiteral("Use a numbered User Story heading with a title and priority."));
            else if (insert(result.stories, id,
                            {fields.captured(2), fields.captured(3), {}, line.source}, result))
                story = id;
            continue;
        }
        if (section == "User Scenarios & Testing" && !story.isEmpty() && !heading(text) &&
            !bullet(text)) {
            storyProse += text + u' ';
            continue;
        }
        if (!bullet(text))
            continue;
        static const QRegularExpression declaration(QStringLiteral(R"(^- (AS|FR|SC)-[0-9])"));
        const auto type = declaration.match(text).captured(1);
        if ((type == "AS" && section != "User Scenarios & Testing") ||
            (type == "FR" && section != "Requirements") ||
            (type == "SC" && section != "Success Criteria")) {
            issue(result, line.source,
                  QStringLiteral("Move the declaration into its required spec section."));
            continue;
        }
        if (section == "User Scenarios & Testing") {
            if (story.isEmpty() && !text.startsWith(QStringLiteral("- AS-")))
                continue;
            const auto fields = match(QStringLiteral(R"(- (AS-[0-9]{3}) (\S.*))"), text);
            if (!fields.hasMatch() || story.isEmpty())
                issue(result, line.source,
                      QStringLiteral("Place a uniquely identified AS scenario under its story."));
            else
                insert(result.scenarios, fields.captured(1),
                       {fields.captured(2), line.source, story, {}}, result);
        } else if (section == "Requirements") {
            addRequirement({text, line.source}, result);
        } else if (section == "Success Criteria") {
            addOutcome({text, line.source}, result);
        }
    }
    finishStory();

    const Source file{lines.first().source.path};
    for (const auto& sectionName : order)
        if (!seen.contains(sectionName))
            issue(result, file, QStringLiteral("Add the %1 section.").arg(sectionName));
    if (result.stories.isEmpty() || result.requirements.isEmpty() || result.outcomes.isEmpty())
        issue(result, file, QStringLiteral("Declare at least one story, requirement and outcome."));
}

void parsePlan(const Lines& lines, Feature& result) {
    const QStringList order{"Summary", "Technical Context", "Constitution Check",
                            "Project Structure"};
    QMap<QString, bool> sections;
    QString current;
    qsizetype last = -1;
    for (const auto& line : lines) {
        if (line.text.startsWith(QStringLiteral("## "))) {
            current = line.text.sliced(3).trimmed();
            const auto position = order.indexOf(current);
            if (position >= 0) {
                if (position <= last)
                    issue(result, line.source,
                          QStringLiteral("Use each required plan section once in profile order."));
                last = qMax(position, last);
                sections.insert(current, false);
            }
        } else if (sections.contains(current) && !heading(line.text.trimmed())) {
            sections[current] = true;
        }
    }
    for (const auto& section : order)
        if (!sections.value(section))
            issue(result, {lines.first().source.path},
                  QStringLiteral("Add content to the %1 section.").arg(section));
}

void parseRequirementsChecklist(const Lines& lines, Feature& result) {
    static const QRegularExpression checkbox(QStringLiteral(R"(^\s*[-*+] \[([^\]]*)\](.*)$)"));
    bool checked = false;
    for (const auto& line : lines) {
        const auto fields = checkbox.match(line.text);
        if (!fields.hasMatch())
            continue;
        if (fields.captured(1).compare("x", Qt::CaseInsensitive) != 0 ||
            fields.captured(2).trimmed().isEmpty())
            issue(result, line.source,
                  QStringLiteral("Resolve and check the requirements quality item."));
        else
            checked = true;
    }
    if (!checked)
        issue(result, {lines.first().source.path},
              QStringLiteral("Supply a completed requirements quality checklist."));
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
