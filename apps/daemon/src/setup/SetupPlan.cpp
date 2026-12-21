#include "setup/SetupPlan.h"

#include "setup/SetupCommand.h"
#include "setup/SetupFolders.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumFiles = 128;
constexpr int maximumEvidence = 2048;
constexpr int maximumUnsent = 256;
constexpr qint64 maximumFileBytes = 16 * 1024 * 1024;
constexpr qint64 maximumTotalBytes = 64 * 1024 * 1024;

QString digestOf(const QJsonObject& facts) {
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(facts).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

bool inside(const QString& root, const QString& path) {
    return path == root || path.startsWith(root + u'/');
}

QString joined(const QString& directory, const QString& path) {
    return QDir::cleanPath(directory == u"." ? path : directory + u'/' + path);
}

// A program installed on the machine, such as /usr/bin/env: the command shows it, and it is no
// script of the repository's.
bool isInstalledTool(const QString& path) {
    static const QStringList places{"/bin/",          "/sbin/",          "/usr/",    "/opt/",
                                    "/nix/",          "/snap/",          "/System/", "/Library/",
                                    "/Applications/", "/home/linuxbrew/"};
    static const QStringList folders{"bin", "sbin", "libexec"};
    return folders.contains(path.section(u'/', -2, -2)) &&
           std::any_of(places.cbegin(), places.cend(),
                       [&](const QString& place) { return path.startsWith(place); });
}

bool hasControlCharacter(const QString& path) {
    return std::any_of(path.cbegin(), path.cend(),
                       [](const QChar c) { return c.category() == QChar::Other_Control; });
}

// The name of `path` as its folder lists it. A file system that ignores case finds one Makefile
// under two names, and a Runner's may not.
QString listedName(const QString& path) {
    const QFileInfo file(path);
    const QStringList names =
        file.dir().entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name);
    if (names.contains(file.fileName()))
        return file.fileName();
    for (const QString& name : names)
        if (name.compare(file.fileName(), Qt::CaseInsensitive) == 0)
            return name;
    return file.fileName();
}

// The files a tool reads its commands from when the command does not name them.
QStringList impliedFiles(const QString& word) {
    if (word == u"make" || word == u"gmake")
        return {QStringLiteral("GNUmakefile"), QStringLiteral("makefile"),
                QStringLiteral("Makefile")};
    if (word == u"npm" || word == u"pnpm" || word == u"yarn" || word == u"bun")
        return {QStringLiteral("package.json")};
    if (word == u"just")
        return {QStringLiteral("justfile"), QStringLiteral("Justfile")};
    return {};
}

class Planner final {
  public:
    explicit Planner(const SetupRequest& request) : request_(request) {}

    SetupPlan build() {
        plan_.labels = request_.labels;
        plan_.build = request_.build;
        plan_.test = request_.test;
        const auto worktree = readWorktree(request_.worktree);
        if (!worktree)
            return refuse(QStringLiteral("not_a_worktree"),
                          QStringLiteral("This folder is not the root of a Git worktree."));
        plan_.worktree = *worktree;
        paths_.emplace(plan_.worktree);
        if (!readConfig() || !collectSteps() || !collectFiles())
            return plan_;
        seal();
        return plan_;
    }

  private:
    SetupPlan refuse(const QString& code, const QString& message, const int line = 0) {
        plan_.errorCode = code;
        plan_.error = message;
        plan_.errorLine = line;
        return plan_;
    }
    bool refused(const QString& code, const QString& message, const int line = 0) {
        refuse(code, message, line);
        return false;
    }

    bool readConfig() {
        plan_.candidates = baseRefs(plan_.worktree);
        if (request_.baseRef.isEmpty()) {
            if (!plan_.candidates.isEmpty())
                plan_.base = plan_.candidates.constFirst();
        } else {
            for (const BaseRef& candidate : std::as_const(plan_.candidates))
                if (candidate.ref == request_.baseRef)
                    plan_.base = candidate;
            if (!plan_.base)
                plan_.base =
                    resolveBaseRef(plan_.worktree, request_.baseRef, QStringLiteral("chosen"));
        }
        if (!plan_.base)
            return refused(QStringLiteral("base_unavailable"),
                           QStringLiteral("The branch this worktree starts from was not found."));
        const ConfigFile file = readConfigFile(plan_.worktree, *plan_.base);
        plan_.configState = file.state;
        plan_.configBlob = file.blob;
        const QString name = QString::fromLatin1(configPath);
        if (file.state == ConfigFile::State::Missing)
            return refused(QStringLiteral("config_missing"),
                           QStringLiteral("%1 has no %2.").arg(plan_.base->label, name));
        if (file.state == ConfigFile::State::Refused)
            return refused(QStringLiteral("config_invalid"), file.error);
        const SetupConfigResult read = readSetupConfig(file.bytes);
        if (!read.ok())
            return refused(QStringLiteral("config_invalid"), read.error, read.line);
        plan_.config = read.config;
        return true;
    }

    bool collectSteps() {
        const SetupConfig& config = plan_.config;
        if (request_.build && config.build.isEmpty())
            return refused(QStringLiteral("no_build"),
                           QStringLiteral("The configuration has no build steps."));
        if (request_.test && config.test.isEmpty())
            return refused(QStringLiteral("no_test"),
                           QStringLiteral("The configuration has no test steps."));
        plan_.steps = config.setup;
        if (request_.build)
            plan_.steps += config.build;
        if (request_.test)
            plan_.steps += config.test;
        if (plan_.steps.isEmpty())
            return refused(QStringLiteral("no_setup"),
                           QStringLiteral("There is no setup: choose build or test."));
        const QString& root = plan_.worktree.root;
        for (const SetupStep& step : std::as_const(plan_.steps)) {
            const QString directory =
                QFileInfo(QDir(root).filePath(step.directory)).canonicalFilePath();
            if (directory.isEmpty() || !QFileInfo(directory).isDir())
                return refused(QStringLiteral("directory_missing"),
                               QStringLiteral("“%1” runs in %2, which is not in this worktree.")
                                   .arg(step.name, step.directory),
                               step.line);
            if (!paths_->holds(directory))
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("“%1” runs in %2, which leads out of this worktree.")
                                   .arg(step.name, step.directory),
                               step.line);
            const QString relative = QDir(root).relativeFilePath(directory);
            plan_.directories.append(relative.isEmpty() ? QStringLiteral(".") : relative);
        }
        if (plan_.remote()) {
            // The Runner's progress file is FaifoCode's own: nothing of the worktree is there.
            const QFileInfo folder(QDir(root).filePath(QStringLiteral(".faifocode")));
            const QFileInfo state(QDir(root).filePath(QString::fromLatin1(remoteStatePath)));
            if (folder.isSymLink() || state.exists() || state.isSymLink() ||
                (folder.exists() && !folder.isDir()))
                return refused(QStringLiteral("state_path_taken"),
                               QStringLiteral("Remove %1 from this worktree: a Runner keeps the "
                                              "setup's progress there.")
                                   .arg(folder.isSymLink() || !folder.isDir()
                                            ? QStringLiteral(".faifocode")
                                            : QString::fromLatin1(remoteStatePath)));
        }
        return true;
    }

    PlanFile& fileAt(const QString& path) {
        const auto found = index_.constFind(path);
        if (found != index_.cend())
            return plan_.files[*found];
        index_.insert(path, plan_.files.size());
        plan_.files.append(PlanFile{path, PlanFile::State::Absent, {}, {}, false, false});
        return plan_.files.last();
    }

    bool collectFiles() {
        const QString& root = plan_.worktree.root;
        for (const QString& path : std::as_const(plan_.config.files))
            fileAt(path).input = true;
        for (int i = 0; i < plan_.steps.size(); ++i)
            if (!collectWords(i))
                return false;
        qsizetype evidence = 0;
        for (const QStringList& paths : std::as_const(plan_.evidence))
            evidence += paths.size();
        if (plan_.files.size() > maximumFiles || evidence > maximumEvidence ||
            plan_.unsent.size() + plan_.files.size() > maximumUnsent)
            return refused(
                QStringLiteral("too_many_files"),
                QStringLiteral("The commands name more than %1 files.").arg(maximumFiles));
        return readFiles();
    }

    bool leadsOut(const int step, const QString& word) {
        return refused(QStringLiteral("outside_worktree"),
                       QStringLiteral("“%1” uses %2, which is outside this worktree.")
                           .arg(plan_.steps.at(step).name, word),
                       plan_.steps.at(step).line);
    }

    // Whether a command may use this path outside the worktree. A script, a program that is not an
    // installed tool, and a file would run or count without being part of the approval.
    [[nodiscard]] bool mayUseOutside(const CommandWord& word, const QString& path) const {
        if (path.startsWith(QStringLiteral("/dev/")))
            return true;
        if (word.written)
            return false;
        if (isInstalledTool(path) && !word.script)
            return true;
        const QFileInfo target(path);
        if (word.command || word.script)
            // What is on a Runner cannot be seen from here.
            return !plan_.remote() && !target.exists() && !target.isSymLink();
        return target.isDir() || (!target.exists() && !target.isSymLink());
    }

    // Everything the step's command names, looked up in every folder the command changes to.
    bool collectWords(const int step) {
        QList<CommandWord> words = commandWords(plan_.steps.at(step).run);
        for (CommandWord& word : words) {
            if (word.text == u"~" || word.text.startsWith(QStringLiteral("~/")))
                word.text.replace(0, 1, QDir::homePath());
            // On a Runner an absolute path is another place, also when it is in this worktree here.
            if (plan_.remote() && word.directory && QDir::isAbsolutePath(word.text))
                return leadsOut(step, word.text);
        }
        const CommandFolders folders = foldersOf(*paths_, plan_.directories.at(step), words);
        if (!folders.outside.isEmpty())
            return refused(
                QStringLiteral("outside_worktree"),
                QStringLiteral("“%1” may leave this worktree with %2. Give the step a “directory”, "
                               "or move the command to a script in this worktree.")
                    .arg(plan_.steps.at(step).name, folders.outside),
                plan_.steps.at(step).line);
        if (folders.tooMany)
            return refused(QStringLiteral("too_many_files"),
                           QStringLiteral("“%1” changes folder too often to check. Move it to a "
                                          "script in this worktree.")
                               .arg(plan_.steps.at(step).name),
                           plan_.steps.at(step).line);
        evidence_.clear();
        QList<std::pair<CommandWord, QStringList>> seen;
        for (qsizetype i = 0; i < words.size(); ++i) {
            const CommandWord& word = words.at(i);
            if (word.mark != CommandWord::Mark::Word || word.directory ||
                seen.contains(std::pair(word, folders.of.at(i))))
                continue;
            seen.append({word, folders.of.at(i)});
            if (!collectWord(word, folders.of.at(i), folders.all, step))
                return false;
        }
        if (step < plan_.setupSteps())
            plan_.evidence.append(evidence_);
        return true;
    }

    // `used` are the folders the word can be used in, `folders` all of the command's.
    bool collectWord(const CommandWord& word, const QStringList& used, const QStringList& folders,
                     const int step) {
        const QDir root(plan_.worktree.root);
        if (QDir::isAbsolutePath(word.text) &&
            (plan_.remote() || paths_->named(QStringLiteral("."), word.text).isEmpty())) {
            // Without `..` it is what it says, such as a tool that is a link to its version.
            const QString path =
                word.text.contains(QStringLiteral(".."))
                    ? paths_->real(QStringLiteral("."), word.text).value_or(word.text)
                    : QDir::cleanPath(word.text);
            return mayUseOutside(word, path) || leadsOut(step, word.text);
        }
        const auto staysFrom = [&](const QString& folder) {
            const auto place = paths_->real(folder, word.text);
            return place && paths_->holds(*place) && !paths_->named(folder, word.text).isEmpty();
        };
        const bool canStay = std::any_of(used.cbegin(), used.cend(), staysFrom);
        for (const QString& folder : used) {
            if (staysFrom(folder))
                continue;
            const QFileInfo place(paths_->real(folder, word.text).value_or(QString()));
            // A folder, or nothing, may be a mere argument.
            const bool mere = place.isDir()
                                  ? canStay || !paths_->named(folder, word.text).isEmpty()
                                  : !place.filePath().isEmpty() && !place.exists() &&
                                        !(plan_.remote() && (word.command || word.script));
            if (word.written || !mere)
                return leadsOut(step, word.text);
        }
        if (word.written)
            return true; // not read: it only has to stay in the worktree

        bool there = false;
        for (const QString& folder : folders) {
            if (!staysFrom(folder))
                continue;
            for (const QString& implied : impliedFiles(word.text.section(u'/', -1))) {
                const QString read = joined(folder, implied);
                remember(read);
                const QFileInfo file(root.filePath(read));
                const QString listed = file.isFile() ? listedName(file.filePath()) : QString();
                if (!listed.isEmpty())
                    name(joined(folder, listed), step);
                if (listed != implied)
                    miss(read);
            }
            const QString path = paths_->named(folder, word.text);
            remember(path);
            if (word.text.contains(QStringLiteral("..")))
                // After a linked folder the name says another place than the system finds.
                if (const QString real = paths_->relative(*paths_->real(folder, word.text));
                    real != path) {
                    remember(real);
                    if (QFileInfo(root.filePath(real)).isFile()) {
                        name(real, step);
                        there = true;
                    } else if (!root.exists(real)) {
                        miss(real);
                    }
                }
            const QFileInfo target(root.filePath(path));
            if (target.isDir())
                continue;
            if (target.exists() || target.isSymLink()) {
                there = true;
                name(path, step);
            } else if (word.script || word.text.contains(u'/') || word.text.contains(u'.')) {
                miss(path);
            }
        }
        // A bare word is a file only when it is there; a path is one either way.
        if (there || !word.text.startsWith(QStringLiteral("./")) || hasSpace(word.text))
            return true;
        for (const QString& folder : used)
            if (const QString path = paths_->named(folder, word.text);
                !path.isEmpty() && !QFileInfo(root.filePath(path)).isDir()) {
                name(path, step);
                break;
            }
        return true;
    }

    void remember(const QString& path) {
        if (!evidence_.contains(path) && !hasControlCharacter(path))
            evidence_.append(path);
    }
    // Not here, but a Runner may have one from an earlier run.
    void miss(const QString& path) {
        if (plan_.remote() && !plan_.unsent.contains(path) && !hasControlCharacter(path))
            plan_.unsent.append(path);
    }

    static bool hasSpace(const QString& text) {
        return std::any_of(text.cbegin(), text.cend(), [](const QChar c) { return c.isSpace(); });
    }

    void name(const QString& path, const int step) {
        PlanFile& file = fileAt(path);
        if (!file.steps.contains(step))
            file.steps.append(step);
    }

    // Git takes no path through a linked folder, only the one it leads to.
    [[nodiscard]] QString asGitNames(const QString& path) const {
        const auto folder = paths_->real(QStringLiteral("."), path.section(u'/', 0, -2));
        return folder && paths_->holds(*folder)
                   ? joined(paths_->relative(*folder), path.section(u'/', -1))
                   : path;
    }

    bool readFiles() {
        const QString& root = plan_.worktree.root;
        QStringList paths;
        for (const PlanFile& file : std::as_const(plan_.files))
            paths.append(asGitNames(file.path));
        const auto ignored = ignoredPaths(plan_.worktree, paths);
        if (!ignored)
            return refused(QStringLiteral("git_unavailable"),
                           QStringLiteral("Git could not check this worktree's files."));
        qint64 total = 0;
        for (PlanFile& file : plan_.files) {
            if (hasControlCharacter(file.path))
                return refused(QStringLiteral("unsupported_name"),
                               QStringLiteral("A file the commands use has a line break or another "
                                              "control character in its name."));
            const QFileInfo info(QDir(root).filePath(file.path));
            const QString canonical = info.canonicalFilePath();
            if (canonical.isEmpty() && info.isSymLink())
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 is a link that leads nowhere.").arg(file.path));
            if (!canonical.isEmpty() && !paths_->holds(canonical))
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 leads out of this worktree.").arg(file.path));
            const bool ignoredByGit = ignored->contains(asGitNames(file.path));
            const bool unsent = plan_.remote() && ignoredByGit;
            const auto& outputs = plan_.config.outputs;
            file.product = !file.input &&
                           (ignoredByGit ||
                            std::any_of(outputs.cbegin(), outputs.cend(),
                                        [&](const QString& o) { return inside(o, file.path); }));
            if (unsent)
                file.state = PlanFile::State::Ignored;
            if (unsent || canonical.isEmpty())
                miss(file.path);
            // A listed input still decides whether an approval and a finished setup hold.
            if (canonical.isEmpty() || (unsent && !file.input))
                continue;
            if (!QFileInfo(canonical).isFile())
                return refused(QStringLiteral("not_a_file"),
                               QStringLiteral("%1 is not a file.").arg(file.path));
            QFile content(canonical);
            const qint64 size = QFileInfo(canonical).size();
            total += size;
            if (size > maximumFileBytes || total > maximumTotalBytes)
                return refused(
                    QStringLiteral("file_too_large"),
                    QStringLiteral("%1 is too large to check before every run.").arg(file.path));
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (!content.open(QIODevice::ReadOnly) || !hash.addData(&content))
                return refused(QStringLiteral("file_unreadable"),
                               QStringLiteral("%1 could not be read.").arg(file.path));
            if (!unsent)
                file.state = PlanFile::State::Present;
            file.sha256 = QString::fromLatin1(hash.result().toHex());
        }
        for (const QString& output : plan_.config.outputs) {
            if (std::none_of(plan_.unsent.cbegin(), plan_.unsent.cend(), [&](const QString& path) {
                    return path != output && inside(output, path);
                }))
                continue;
            const auto own = hasOwnFiles(plan_.worktree, asGitNames(output));
            if (!own)
                return refused(QStringLiteral("git_unavailable"),
                               QStringLiteral("Git could not check this worktree's files."));
            if (!*own)
                plan_.unsentOutputs.append(output);
        }
        return true;
    }

    [[nodiscard]] QJsonObject stepFacts(const int i) const {
        const SetupStep& step = plan_.steps.at(i);
        return {{QStringLiteral("section"), step.section},
                {QStringLiteral("name"), step.name},
                {QStringLiteral("run"), step.run},
                {QStringLiteral("directory"), plan_.directories.at(i)}};
    }

    void seal() {
        QJsonArray steps;
        QJsonArray setupSteps;
        for (int i = 0; i < plan_.steps.size(); ++i) {
            steps.append(stepFacts(i));
            if (i < plan_.setupSteps())
                setupSteps.append(stepFacts(i));
        }
        QJsonArray files;
        QJsonArray setupFiles;
        for (const PlanFile& file : std::as_const(plan_.files)) {
            const QJsonObject facts{{QStringLiteral("path"), file.path},
                                    {QStringLiteral("state"), static_cast<int>(file.state)},
                                    {QStringLiteral("sha256"), file.sha256}};
            files.append(facts);
            bool ofSetup = file.input;
            for (const int step : file.steps)
                ofSetup = ofSetup || step < plan_.setupSteps();
            if (ofSetup && !file.product)
                setupFiles.append(facts);
        }
        const QJsonArray outputs = QJsonArray::fromStringList(plan_.config.outputs);
        plan_.setupKey = digestOf({{QStringLiteral("format"), 1},
                                   {QStringLiteral("identity"), plan_.worktree.identity},
                                   {QStringLiteral("steps"), setupSteps},
                                   {QStringLiteral("files"), setupFiles},
                                   {QStringLiteral("outputs"), outputs}});
        plan_.digest =
            digestOf({{QStringLiteral("format"), 1},
                      {QStringLiteral("repository"), plan_.worktree.repository},
                      {QStringLiteral("worktree"), plan_.worktree.root},
                      {QStringLiteral("identity"), plan_.worktree.identity},
                      {QStringLiteral("ref"), plan_.base->ref},
                      {QStringLiteral("config"), plan_.configBlob},
                      {QStringLiteral("timeout"), plan_.config.timeoutMinutes},
                      {QStringLiteral("steps"), steps},
                      {QStringLiteral("files"), files},
                      {QStringLiteral("outputs"), outputs},
                      {QStringLiteral("runner"),
                       plan_.labels ? QJsonValue(QJsonArray::fromStringList(*plan_.labels))
                                    : QJsonValue(false)}});
    }

    const SetupRequest& request_;
    SetupPlan plan_;
    std::optional<WorktreePaths> paths_;
    QStringList evidence_; // of the step being read
    QHash<QString, qsizetype> index_;
};

} // namespace

SetupPlan buildPlan(const SetupRequest& request) { return Planner(request).build(); }

} // namespace faifocode::daemon::setup
