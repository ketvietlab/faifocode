#pragma once

#include <QList>
#include <QString>
#include <QStringView>

namespace faifocode::agent_skills {

// The directory name below Contents/Resources (macOS) or next to the executable.
inline constexpr char bundledSkillsDirName[] = "agent-skills";

struct BundledSkill {
    QString name;
    QString file; // Canonical path of the skill's SKILL.md.
};

// Skills FaifoCode ships for every workspace, in policy order. Missing skills are omitted.
// applicationDirPath may be the desktop's Contents/MacOS or the daemon's Contents/Helpers.
[[nodiscard]] QList<BundledSkill> bundledSkills(const QString& applicationDirPath);

// When agents read the bundled skills without the user mentioning them. Empty when the
// application ships none.
[[nodiscard]] QString defaultSkillInstructions(const QList<BundledSkill>& skills,
                                               QStringView teamRole = {});

// defaultSkillInstructions for the running application.
[[nodiscard]] QString defaultSkillInstructions(QStringView teamRole = {});

} // namespace faifocode::agent_skills
