#include "BundledAgentSkills.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

namespace faifocode::agent_skills {

namespace {

const char* const skillNames[] = {"ket-atlas", "enterprise-grade", "frontend-design",
                                  "faifo-design", "faifocode-tool-guides"};

QString skillsRoot(const QString& applicationDirPath) {
    if (applicationDirPath.isEmpty())
        return {};
    const QDir appDir(applicationDirPath);
    const QString name = QLatin1String(bundledSkillsDirName);
    for (const QString& candidate :
         {appDir.filePath(QStringLiteral("../Resources/") + name),
          appDir.filePath(QStringLiteral("../lib/faifocode/") + name), appDir.filePath(name)}) {
        const QFileInfo info(QDir::cleanPath(candidate));
        if (info.isDir())
            return info.canonicalFilePath();
    }
    return {};
}

} // namespace

QList<BundledSkill> bundledSkills(const QString& applicationDirPath) {
    const QString root = skillsRoot(applicationDirPath);
    if (root.isEmpty())
        return {};
    QList<BundledSkill> skills;
    for (const char* name : skillNames) {
        const QFileInfo file(
            QDir(root).filePath(QLatin1String(name) + QStringLiteral("/SKILL.md")));
        const QString canonical = file.canonicalFilePath();
        // A skill must stay inside the bundle; a link out of it is not a shipped skill.
        if (file.isFile() && canonical.startsWith(root + QLatin1Char('/')))
            skills.append({QLatin1String(name), canonical});
    }
    return skills;
}

QString defaultSkillInstructions(const QList<BundledSkill>& skills) {
    const auto when = [](const QString& name) -> QString {
        if (name == QLatin1String("ket-atlas"))
            return QStringLiteral(
                "the user asks for a mock, mockup, clickable prototype, workflow map, KetAtlas "
                "or atlas.json output, or you are asked to build or update a KetAtlas bundle "
                "(including requests from the FaifoCode Atlas screen).");
        if (name == QLatin1String("enterprise-grade"))
            return QStringLiteral("you design, implement or review UI or frontend work: screens, "
                                  "components, layouts, "
                                  "styling, mockups or visual polish.");
        if (name == QLatin1String("frontend-design"))
            return QStringLiteral(
                "you design, implement or review UI, frontend or mockup work. Follow the user's "
                "choice or inspect and reuse the project's existing design system or styles. "
                "If neither exists and the task requires choosing a visual direction, ask the "
                "user before choosing one, unless they delegated the choice.");
        if (name == QLatin1String("faifocode-tool-guides"))
            return QStringLiteral("using a real browser or computer, or drawing Mermaid. Read "
                                  "only the guide for the task.");
        return QStringLiteral(
            "the task uses Faifo Design already, or the user chooses it for the task. "
            "Use the workspace's native UI kit and layout rules on native surfaces.");
    };
    QString entries;
    for (const BundledSkill& skill : skills)
        entries +=
            QStringLiteral("\n- %1 (%2): when %3").arg(skill.name, skill.file, when(skill.name));
    if (entries.isEmpty())
        return {};
    return QStringLiteral("[FaifoCode default skills]\n"
                          "When a task matches a bundled skill, read its SKILL.md before starting. "
                          "Follow the relevant references for that task. A project or user skill "
                          "with the same name takes precedence and only needs to be loaded once.") +
           entries + QStringLiteral("\n[/FaifoCode default skills]");
}

QString defaultSkillInstructions() {
    if (!QCoreApplication::instance())
        return {};
    return defaultSkillInstructions(bundledSkills(QCoreApplication::applicationDirPath()));
}

} // namespace faifocode::agent_skills
