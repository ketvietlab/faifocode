#include "setup/SetupPlan.h"

#include "setup/SetupCommand.h"
#include "setup/SetupFolders.h"
#include "setup/SetupUsedPaths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumFiles = 128;
constexpr int maximumEvidence = 2048;
constexpr int maximumUnsent = 256;
constexpr int maximumCrossed = 512;
constexpr qint64 maximumFileBytes = 16 * 1024 * 1024;
constexpr qint64 maximumTotalBytes = 64 * 1024 * 1024;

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
        used_.emplace(plan_, *paths_);
        if (!readConfig() || !collectSteps() || !collectFiles() || !readContent())
            return plan_;
        sealPlan(plan_);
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
        plan_.files.append(PlanFile{path, PlanFile::State::Absent, {}, {}, false, false, {}});
        return plan_.files.last();
    }

    bool collectFiles() {
        for (const QString& path : std::as_const(plan_.config.files))
            fileAt(path).input = true;
        for (int i = 0; i < plan_.steps.size(); ++i)
            if (!collectWords(i))
                return false;
        qsizetype evidence = 0;
        for (const QStringList& paths : std::as_const(plan_.evidence))
            evidence += paths.size();
        for (const QString& path : std::as_const(plan_.config.files))
            used_->use(path, -1);
        for (const QString& output : std::as_const(plan_.config.outputs))
            used_->use(output, -1);
        if (plan_.files.size() > maximumFiles || plan_.links.size() > maximumFiles ||
            evidence > maximumEvidence)
            return tooManyFiles();
        if (!used_->readIgnored())
            return gitFailed();
        if (!readFiles())
            return false;
        if (!used_->finish())
            return gitFailed();
        return (plan_.unsent.size() <= maximumUnsent && plan_.crossed.size() <= maximumCrossed) ||
               tooManyFiles();
    }
    // Every file Git does not ignore, whoever names it: what a tool finds by itself is approved
    // too.
    bool readContent() {
        const WorktreeContent content = worktreeContent(plan_.worktree, plan_.config.outputs);
        if (!content.error.isEmpty())
            return refused(QStringLiteral("worktree_unconfirmed"), content.error);
        plan_.content = content.digest;
        plan_.inputs = content.inputs;
        return true;
    }
    bool tooManyFiles() {
        return refused(QStringLiteral("too_many_files"),
                       QStringLiteral("The commands name more than %1 files.").arg(maximumFiles));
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
        for (const CommandWord& word : std::as_const(words))
            if (word.unknown)
                return refused(
                    QStringLiteral("unconfirmed_path"),
                    QStringLiteral("“%1” uses %2, which a variable, a pattern or another command "
                                   "decides only when it runs, so it cannot be checked to stay in "
                                   "this worktree. Write the path out, or give the step a "
                                   "“directory”.")
                        .arg(plan_.steps.at(step).name, word.text),
                    plan_.steps.at(step).line);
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
        kept_.clear();
        for (const QString& folder : folders.all) {
            if (hasControlCharacter(folder))
                return unsupportedName();
            remember(folder, step);
            keep(folder);
        }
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
        plan_.kept.append(kept_);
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
            // A name in the worktree that a link takes out of it reads as if it stayed.
            if (const QString named = paths_->named(folder, word.text); !named.isEmpty())
                if (const auto real = paths_->real(folder, word.text);
                    real && real->compare(QDir(plan_.worktree.root).filePath(named),
                                          Qt::CaseInsensitive) != 0)
                    return leadsOut(step, word.text);
            const QFileInfo place(paths_->real(folder, word.text).value_or(QString()));
            // A folder, or nothing, may be a mere argument.
            const bool mere = place.isDir()
                                  ? canStay || !paths_->named(folder, word.text).isEmpty()
                                  : !place.filePath().isEmpty() && !place.exists() &&
                                        !(plan_.remote() && (word.command || word.script));
            if (word.written || !mere)
                return leadsOut(step, word.text);
            if (place.isDir())
                used_->use(paths_->named(folder, word.text), step);
        }
        for (const QString& folder : used) {
            if (!staysFrom(folder))
                continue;
            // Any word may be where a command writes, such as the target of cp: a link an earlier
            // step made there must not take it out of the worktree.
            const QString path = paths_->named(folder, word.text);
            if (path.contains(u'/'))
                keep(path.section(u'/', 0, -2));
            // A program made by an earlier step may be a link to an installed one.
            if (!word.command)
                keep(path);
            if (word.written || word.command || word.script)
                used_->use(path, step);
        }
        if (word.written)
            return true; // not read: it only has to stay in the worktree

        bool there = false;
        for (const QString& folder : folders) {
            if (!staysFrom(folder))
                continue;
            for (const QString& implied : impliedFiles(word.text.section(u'/', -1))) {
                const QString read = joinedPath(folder, implied);
                remember(read, step);
                const QFileInfo file(root.filePath(read));
                const QString listed = file.isFile() ? listedName(file.filePath()) : QString();
                if (!listed.isEmpty())
                    name(joinedPath(folder, listed), step);
                if (listed != implied)
                    used_->miss(read);
            }
            const QString path = paths_->named(folder, word.text);
            remember(path, step);
            if (word.text.contains(QStringLiteral("..")))
                // After a linked folder the name says another place than the system finds.
                if (const QString real = paths_->relative(*paths_->real(folder, word.text));
                    real != path) {
                    remember(real, step);
                    if (QFileInfo(root.filePath(real)).isFile()) {
                        name(real, step);
                        there = true;
                    } else if (!root.exists(real)) {
                        used_->miss(real);
                    }
                }
            const QFileInfo target(root.filePath(path));
            if (target.isDir())
                continue;
            if (target.exists() || target.isSymLink()) {
                there = true;
                name(path, step);
            } else if (word.script || word.text.contains(u'/') || word.text.contains(u'.')) {
                used_->miss(path);
            }
        }
        if (word.manifest)
            for (const CommandWord& entry : entriesOf(word, folders))
                if (!collectWord(entry, used, folders, step))
                    return false;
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

    // What node or bun runs from a folder's package.json: its "main", or bun's "module", as a file
    // or as a folder of its own. Without one they run index.js, which is named already.
    [[nodiscard]] QList<CommandWord> entriesOf(const CommandWord& manifest,
                                               const QStringList& folders) const {
        const QDir root(plan_.worktree.root);
        const QString package = manifest.text.section(u'/', 0, -2);
        QStringList mains;
        for (const QString& folder : folders) {
            const QString path = paths_->named(folder, manifest.text);
            QFile file(QFileInfo(root.filePath(path)).canonicalFilePath());
            if (path.isEmpty() || file.fileName().isEmpty() || !paths_->holds(file.fileName()) ||
                !QFileInfo(file).isFile() || file.size() > maximumFileBytes ||
                !file.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject fields = QJsonDocument::fromJson(file.readAll()).object();
            for (const QLatin1StringView key :
                 {QLatin1StringView("main"), QLatin1StringView("module")})
                if (const QString main = fields.value(key).toString();
                    !main.isEmpty() && !mains.contains(main))
                    mains.append(main);
        }
        static const QStringList endings{"",           ".js",        ".mjs",      ".cjs",
                                         ".ts",        ".json",      ".node",     "/index.js",
                                         "/index.mjs", "/index.cjs", "/index.ts", "/index.json",
                                         "/index.node"};
        QList<CommandWord> entries;
        for (const QString& main : std::as_const(mains))
            for (const QString& ending : endings) {
                CommandWord entry;
                entry.text = (QDir::isAbsolutePath(main) ? main : package + u'/' + main) + ending;
                entry.script = true;
                if (!hasControlCharacter(entry.text))
                    entries.append(std::move(entry));
            }
        return entries;
    }

    void remember(const QString& path, const int step) {
        if (evidence_.contains(path) || hasControlCharacter(path))
            return;
        evidence_.append(path);
        used_->use(path, step);
    }
    void keep(const QString& path) {
        if (path != u"." && !kept_.contains(path) && !hasControlCharacter(path))
            kept_.append(path);
    }
    static bool hasSpace(const QString& text) {
        return std::any_of(text.cbegin(), text.cend(), [](const QChar c) { return c.isSpace(); });
    }

    void name(const QString& path, const int step) {
        PlanFile& file = fileAt(path);
        if (!file.steps.contains(step))
            file.steps.append(step);
    }

    bool unsupportedName() {
        return refused(QStringLiteral("unsupported_name"),
                       QStringLiteral("A file the commands use has a line break or another "
                                      "control character in its name."));
    }
    bool gitFailed() {
        return refused(QStringLiteral("git_unavailable"),
                       QStringLiteral("Git could not check this worktree's files."));
    }

    bool readFiles() {
        const QString& root = plan_.worktree.root;
        qint64 total = 0;
        for (PlanFile& file : plan_.files) {
            if (hasControlCharacter(file.path))
                return unsupportedName();
            const QFileInfo info(QDir(root).filePath(file.path));
            const QString canonical = info.canonicalFilePath();
            if (canonical.isEmpty() && info.isSymLink())
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 is a link that leads nowhere.").arg(file.path));
            if (!canonical.isEmpty() && !paths_->holds(canonical))
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 leads out of this worktree.").arg(file.path));
            const bool unsent = plan_.remote() && !used_->isSent(file.path);
            file.product = !file.input && used_->isProduct(file.path);
            if (unsent)
                file.state = PlanFile::State::Ignored;
            if (plan_.remote() && (unsent || canonical.isEmpty()))
                file.there = used_->leaveOut(file.path);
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
        return true;
    }

    const SetupRequest& request_;
    SetupPlan plan_;
    std::optional<WorktreePaths> paths_;
    std::optional<UsedPaths> used_;
    QStringList evidence_; // of the step being read
    QStringList kept_;     // as well
    QHash<QString, qsizetype> index_;
};

} // namespace

SetupPlan buildPlan(const SetupRequest& request) { return Planner(request).build(); }

} // namespace faifocode::daemon::setup
