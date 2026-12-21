#include "setup/SetupPlan.h"

#include "setup/SetupCommand.h"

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
constexpr int maximumDirectories = 32;
constexpr int maximumEvidence = 2048;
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
            if (!inside(root, directory) || insideGit(directory))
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

    [[nodiscard]] bool insideGit(const QString& path) const {
        const QString relative = QDir(plan_.worktree.root).relativeFilePath(path);
        return relative == u".git" || relative.startsWith(u".git/") ||
               inside(plan_.worktree.gitDirectory, path) || inside(plan_.worktree.repository, path);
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
        if (plan_.files.size() > maximumFiles || evidence > maximumEvidence)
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

    // `path` below the root when `text` is used in `directory`; empty when it is not below it.
    [[nodiscard]] QString below(const QString& directory, const QString& text) const {
        const QString& root = plan_.worktree.root;
        QString path = joined(directory, text);
        if (QDir::isAbsolutePath(text)) {
            path = QDir::cleanPath(text);
            // The same place written another way, such as /tmp and /private/tmp.
            if (const QString real = QFileInfo(path).canonicalFilePath();
                !inside(root, path) && !real.isEmpty() && inside(root, real))
                path = real;
            if (!inside(root, path))
                return {};
            path = QDir(root).relativeFilePath(path);
        }
        return path == u".." || path.startsWith(u"../") ? QString() : path;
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

    // Where the system finds `text` from `folder`, below the root: `..` after a linked folder leads
    // to the parent of the folder it links to. Empty when nothing is there.
    [[nodiscard]] QString realPath(const QString& folder, const QString& text) const {
        const QString path =
            QDir::isAbsolutePath(text) ? text : plan_.worktree.root + u'/' + folder + u'/' + text;
        const QString real = QFileInfo(path).canonicalFilePath();
        return real.isEmpty() ? QString() : QDir(plan_.worktree.root).relativeFilePath(real);
    }

    [[nodiscard]] bool allowedInside(const QString& path) const {
        const QString full = QDir::cleanPath(QDir(plan_.worktree.root).filePath(path));
        return inside(plan_.worktree.root, full) && !insideGit(full);
    }

    // The step's folder and every folder its command changes to.
    std::optional<QStringList> foldersOf(const int step, const QList<CommandWord>& words) {
        QStringList folders{plan_.directories.at(step)};
        for (const CommandWord& word : words) {
            if (!word.directory)
                continue;
            QStringList found;
            for (const QString& folder : std::as_const(folders)) {
                const QString path = below(folder, word.text);
                if (path.isEmpty())
                    continue;
                found.append(path);
                for (const QString& real :
                     {realPath(folder, word.text), realPath(QStringLiteral("."), path)}) {
                    if (real.isEmpty())
                        continue;
                    if (!allowedInside(real)) {
                        leadsOut(step, word.text);
                        return std::nullopt;
                    }
                    found.append(real);
                }
            }
            if (found.isEmpty()) {
                leadsOut(step, word.text);
                return std::nullopt;
            }
            for (const QString& path : std::as_const(found))
                if (!folders.contains(path))
                    folders.append(path);
            if (folders.size() > maximumDirectories) {
                refuse(QStringLiteral("too_many_files"),
                       QStringLiteral("“%1” changes folder too often to check. Move it to a "
                                      "script in this worktree.")
                           .arg(plan_.steps.at(step).name),
                       plan_.steps.at(step).line);
                return std::nullopt;
            }
        }
        return folders;
    }

    // Everything the step's command names: it is found from the step's folder and from every
    // folder the command changes to.
    bool collectWords(const int step) {
        const QDir root(plan_.worktree.root);
        const bool setup = step < plan_.setupSteps();
        QList<CommandWord> words = commandWords(plan_.steps.at(step).run);
        for (CommandWord& word : words)
            if (word.text == u"~" || word.text.startsWith(QStringLiteral("~/")))
                word.text.replace(0, 1, QDir::homePath());
        const auto changes = foldersOf(step, words);
        if (!changes)
            return false;
        const QStringList& folders = *changes;
        QStringList evidence;
        const auto remember = [&](const QString& path) {
            if (setup && !evidence.contains(path) && !hasControlCharacter(path))
                evidence.append(path);
        };
        for (const CommandWord& word : std::as_const(words)) {
            if (word.directory)
                continue;
            if (QDir::isAbsolutePath(word.text) &&
                below(QStringLiteral("."), word.text).isEmpty()) {
                if (!mayUseOutside(word, QDir::cleanPath(word.text)))
                    return leadsOut(step, word.text);
                continue;
            }
            bool there = false;
            const bool canStay =
                std::any_of(folders.cbegin(), folders.cend(), [&](const QString& folder) {
                    return !below(folder, word.text).isEmpty();
                });
            for (const QString& folder : std::as_const(folders)) {
                const QString path = below(folder, word.text);
                if (path.isEmpty()) {
                    // From one folder it stays in the worktree, from this one it does not.
                    const QFileInfo outside(root.filePath(joined(folder, word.text)));
                    const bool used =
                        outside.isDir() ? !canStay
                        : outside.exists() || outside.isSymLink()
                            ? true
                            : !canStay && (word.written ||
                                           (plan_.remote() && (word.command || word.script)));
                    if (used)
                        return leadsOut(step, word.text);
                    continue;
                }
                const QFileInfo target(root.filePath(path));
                if (word.written) {
                    // Written, not read: it only has to stay in the worktree.
                    const QString real =
                        QFileInfo(target.exists() || target.isSymLink() ? target.filePath()
                                                                        : target.path())
                            .canonicalFilePath();
                    if ((target.isSymLink() && real.isEmpty()) ||
                        (!real.isEmpty() &&
                         (!inside(plan_.worktree.root, real) || insideGit(real))))
                        return leadsOut(step, word.text);
                    continue;
                }
                for (const QString& implied : impliedFiles(word.text.section(u'/', -1))) {
                    const QString read = joined(folder, implied);
                    remember(read);
                    if (QFileInfo(root.filePath(read)).isFile())
                        name(read, step);
                }
                remember(path);
                if (word.text.contains(QStringLiteral(".."))) {
                    const QString real = realPath(folder, word.text);
                    if (!real.isEmpty() && real != path && root.exists(real) &&
                        !QFileInfo(root.filePath(real)).isDir()) {
                        if (!allowedInside(real))
                            return leadsOut(step, word.text);
                        remember(real);
                        name(real, step);
                        there = true;
                    }
                }
                if (target.isDir() || (!target.exists() && !target.isSymLink()))
                    continue;
                there = true;
                name(path, step);
            }
            // A bare word is a file only when it is there; a path is one either way.
            if (const QString path = below(folders.constFirst(), word.text);
                !there && !word.written && !path.isEmpty() &&
                word.text.startsWith(QStringLiteral("./")) && !hasSpace(word.text) &&
                !QFileInfo(root.filePath(path)).isDir())
                name(path, step);
        }
        if (setup)
            plan_.evidence.append(evidence);
        return true;
    }

    static bool hasSpace(const QString& text) {
        return std::any_of(text.cbegin(), text.cend(), [](const QChar c) { return c.isSpace(); });
    }

    void name(const QString& path, const int step) {
        PlanFile& file = fileAt(path);
        if (!file.steps.contains(step))
            file.steps.append(step);
    }

    bool readFiles() {
        const QString& root = plan_.worktree.root;
        QStringList paths;
        for (const PlanFile& file : std::as_const(plan_.files))
            paths.append(file.path);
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
            if (!canonical.isEmpty() && (!inside(root, canonical) || insideGit(canonical)))
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 leads out of this worktree.").arg(file.path));
            const bool unsent = plan_.remote() && ignored->contains(file.path);
            const auto& outputs = plan_.config.outputs;
            file.product = !file.input &&
                           (ignored->contains(file.path) ||
                            std::any_of(outputs.cbegin(), outputs.cend(),
                                        [&](const QString& o) { return inside(o, file.path); }));
            if (unsent)
                file.state = PlanFile::State::Ignored;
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
    QHash<QString, qsizetype> index_;
};

} // namespace

SetupPlan buildPlan(const SetupRequest& request) { return Planner(request).build(); }

} // namespace faifocode::daemon::setup
