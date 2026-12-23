#include "setup/SetupConfig.h"

#include "setup/SetupYaml.h"

#include <QDir>

#include <algorithm>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumPaths = 64;
constexpr int maximumNameChars = 100;
constexpr int maximumTimeoutMinutes = 24 * 60;

class Reader final {
  public:
    SetupConfigResult read(const YamlNode& root) {
        if (root.kind != YamlNode::Kind::Mapping) {
            fail(root.line, QStringLiteral("The file must start with “version: 1”."));
            return result_;
        }
        const YamlNode* version = root.find(QStringLiteral("version"));
        if (!version || version->scalar != u"1") {
            fail(version ? version->line : root.line,
                 version ? QStringLiteral(
                               "Version %1 is not supported. This FaifoCode reads version 1.")
                               .arg(version->scalar)
                         : QStringLiteral("Add “version: 1”."));
            return result_;
        }
        for (const auto& [key, value] : root.entries) {
            if (key == u"version")
                continue;
            if (key == u"timeout_minutes")
                timeout(value);
            else if (key == u"setup" || key == u"build" || key == u"test")
                section(key, value);
            else
                unknown(key, value.line);
        }
        SetupConfig& config = result_.config;
        const auto steps = config.setup.size() + config.build.size() + config.test.size();
        if (steps == 0)
            fail(root.line, QStringLiteral("The file has no steps. Add setup, build or test."));
        else if (steps > maximumSteps)
            fail(root.line, QStringLiteral("The file has more than %1 steps.").arg(maximumSteps));
        return result_;
    }

  private:
    void fail(const int line, const QString& error) {
        if (!result_.error.isEmpty())
            return;
        result_.error = error;
        result_.line = line;
    }
    void unknown(const QString& key, const int line) {
        fail(line, QStringLiteral("“%1” is not a setting this version knows.").arg(key));
    }
    // The text of a scalar; empty after an error.
    QString text(const YamlNode& node, const QString& what) {
        if (node.kind != YamlNode::Kind::Scalar || node.scalar.trimmed().isEmpty()) {
            fail(node.line, QStringLiteral("%1 needs a value.").arg(what));
            return {};
        }
        return node.scalar;
    }

    void timeout(const YamlNode& node) {
        bool number = false;
        const int minutes = node.scalar.toInt(&number);
        if (node.kind != YamlNode::Kind::Scalar || !number || minutes < 1 ||
            minutes > maximumTimeoutMinutes)
            fail(node.line, QStringLiteral("timeout_minutes must be a number from 1 to %1.")
                                .arg(maximumTimeoutMinutes));
        else
            result_.config.timeoutMinutes = minutes;
    }

    void section(const QString& name, const YamlNode& node) {
        if (node.kind != YamlNode::Kind::Mapping) {
            fail(node.line, QStringLiteral("“%1” needs a list of steps.").arg(name));
            return;
        }
        SetupConfig& config = result_.config;
        QList<SetupStep>& steps = name == u"setup"   ? config.setup
                                  : name == u"build" ? config.build
                                                     : config.test;
        for (const auto& [key, value] : node.entries) {
            if (key == u"steps")
                readSteps(name, value, steps);
            else if (name == u"setup" && key == u"files")
                paths(key, value, config.files);
            else if (name == u"setup" && key == u"outputs")
                paths(key, value, config.outputs);
            else
                unknown(name + u'.' + key, value.line);
        }
        if (steps.isEmpty())
            fail(node.line, QStringLiteral("“%1” needs a list of steps.").arg(name));
    }

    void readSteps(const QString& section, const YamlNode& node, QList<SetupStep>& steps) {
        if (node.kind != YamlNode::Kind::Sequence) {
            fail(node.line, QStringLiteral("“steps” must be a list, one “- run: …” per step."));
            return;
        }
        for (const YamlNode& item : node.items) {
            SetupStep step;
            step.section = section;
            step.directory = QStringLiteral(".");
            step.line = item.line;
            if (item.kind != YamlNode::Kind::Mapping) {
                fail(item.line, QStringLiteral("A step is written “- run: command”."));
                return;
            }
            for (const auto& [key, value] : item.entries) {
                if (key == u"run") {
                    step.run = text(value, QStringLiteral("“run”"));
                    while (step.run.endsWith(u'\n'))
                        step.run.chop(1);
                    if (step.run.toUtf8().size() > maximumCommandBytes)
                        fail(value.line, QStringLiteral("This command is longer than 8 KiB. Put "
                                                        "it in a script of the repository."));
                } else if (key == u"name") {
                    step.name = text(value, QStringLiteral("“name”")).simplified();
                    if (step.name.size() > maximumNameChars)
                        fail(value.line, QStringLiteral("A step's name is at most %1 characters.")
                                             .arg(maximumNameChars));
                } else if (key == u"directory") {
                    step.directory =
                        worktreeRelativePath(text(value, QStringLiteral("“directory”")));
                    if (step.directory.isEmpty())
                        fail(value.line,
                             QStringLiteral("A step's directory must stay inside the worktree."));
                } else {
                    unknown(key, value.line);
                }
            }
            if (step.run.isEmpty())
                fail(item.line, QStringLiteral("This step has no “run”."));
            if (step.name.isEmpty())
                step.name = step.run.section(u'\n', 0, 0).simplified().left(maximumNameChars);
            steps.append(step);
        }
    }

    void paths(const QString& key, const YamlNode& node, QStringList& into) {
        if (node.kind != YamlNode::Kind::Sequence) {
            fail(node.line, QStringLiteral("“%1” must be a list, one “- path” per line.").arg(key));
            return;
        }
        for (const YamlNode& item : node.items) {
            const QString path = worktreeRelativePath(text(item, QStringLiteral("A path")));
            if (path.isEmpty() || path == u".")
                fail(item.line,
                     QStringLiteral("A path in “%1” must stay inside the worktree.").arg(key));
            else if (!into.contains(path))
                into.append(path);
        }
        if (into.size() > maximumPaths)
            fail(node.line,
                 QStringLiteral("“%1” has more than %2 paths.").arg(key).arg(maximumPaths));
    }

    SetupConfigResult result_;
};
} // namespace

QString worktreeRelativePath(const QString& path) {
    if (path.isEmpty() || path.toUtf8().size() > 1024 || path.contains(u'\\') ||
        QDir::isAbsolutePath(path) || path.startsWith(u'~') ||
        std::any_of(path.cbegin(), path.cend(), [](const QChar c) { return c.unicode() < 0x20; }))
        return {};
    const QString clean = QDir::cleanPath(path);
    if (clean == u".." || clean.startsWith(u"../") || clean.isEmpty())
        return {};
    for (const QString& part : clean.split(u'/'))
        if (part.compare(u".git", Qt::CaseInsensitive) == 0)
            return {};
    return clean;
}

SetupConfigResult readSetupConfig(const QByteArray& bytes) {
    SetupConfigResult result;
    if (bytes.size() > maximumConfigBytes) {
        result.error = QStringLiteral("The file is larger than 64 KiB.");
        return result;
    }
    const YamlDocument document = parseYaml(bytes);
    if (!document.ok()) {
        result.error = document.error;
        result.line = document.line;
        return result;
    }
    return Reader().read(document.root);
}

} // namespace faifocode::daemon::setup
