#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <utility>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumFiles = 128;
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
                           QStringLiteral("The configuration has no setup steps."));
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
        for (int i = 0; i < plan_.steps.size(); ++i) {
            const QString& directory = plan_.directories.at(i);
            for (const QString& word : commandWords(plan_.steps.at(i).run)) {
                for (const QString& implied : impliedFiles(word))
                    if (QFileInfo(QDir(root).filePath(joined(directory, implied))).isFile())
                        name(joined(directory, implied), i);
                QString path = word;
                if (QDir::isAbsolutePath(word)) {
                    if (!inside(root, QDir::cleanPath(word)))
                        continue; // a tool of the machine, shown in the command itself
                    path = QDir(root).relativeFilePath(QDir::cleanPath(word));
                } else {
                    path = joined(directory, word);
                }
                const bool leaves = path == u".." || path.startsWith(u"../");
                const QFileInfo target(QDir(root).filePath(path));
                if (leaves && (target.exists() || target.isSymLink()))
                    return refused(QStringLiteral("outside_worktree"),
                                   QStringLiteral("“%1” uses %2, which is outside this worktree.")
                                       .arg(plan_.steps.at(i).name, word),
                                   plan_.steps.at(i).line);
                if (leaves || target.isDir())
                    continue;
                // A bare word is a file only when it is there; a path is one either way.
                if (target.exists() || target.isSymLink() ||
                    (word.contains(u'/') && word.startsWith(u"./")))
                    name(path, i);
            }
        }
        if (plan_.files.size() > maximumFiles)
            return refused(
                QStringLiteral("too_many_files"),
                QStringLiteral("The commands name more than %1 files.").arg(maximumFiles));
        return readFiles();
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
            const QFileInfo info(QDir(root).filePath(file.path));
            const QString canonical = info.canonicalFilePath();
            if (canonical.isEmpty() && info.isSymLink())
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 is a link that leads nowhere.").arg(file.path));
            if (!canonical.isEmpty() && (!inside(root, canonical) || insideGit(canonical)))
                return refused(QStringLiteral("outside_worktree"),
                               QStringLiteral("%1 leads out of this worktree.").arg(file.path));
            file.product = !file.input && ignored->contains(file.path);
            for (const QString& output : std::as_const(plan_.config.outputs))
                file.product = file.product || inside(output, file.path);
            if (plan_.remote() && ignored->contains(file.path)) {
                file.state = PlanFile::State::Ignored;
                continue;
            }
            if (canonical.isEmpty())
                continue; // Absent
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

QString stateName(const PlanFile::State state) {
    switch (state) {
    case PlanFile::State::Present:
        return QStringLiteral("present");
    case PlanFile::State::Ignored:
        return QStringLiteral("ignored");
    case PlanFile::State::Absent:
        break;
    }
    return QStringLiteral("absent");
}
} // namespace

QStringList commandWords(const QString& command) {
    QStringList words;
    QString word;
    const auto end = [&] {
        while (word.endsWith(u':') || word.endsWith(u','))
            word.chop(1);
        // An option's value after "=" was split off already; the option itself names nothing.
        if (!word.isEmpty() && !word.startsWith(u'-') && !word.contains(QStringLiteral("://")) &&
            word.size() <= 1024 && word != u"." && word != u".." && !words.contains(word))
            words.append(word);
        word.clear();
    };
    for (qsizetype i = 0; i < command.size(); ++i) {
        const QChar c = command.at(i);
        if (c == u'\\' && i + 1 < command.size()) {
            if (command.at(++i) != u'\n')
                word += command.at(i);
        } else if (c.isSpace() || QStringView(u";|&()<>\"'`$={}*?[]!#").contains(c)) {
            end();
        } else {
            word += c;
        }
    }
    end();
    return words;
}

SetupPlan buildPlan(const SetupRequest& request) { return Planner(request).build(); }

QString localStatePath(const WorktreeFacts& worktree) {
    return QDir(worktree.gitDirectory).filePath(QStringLiteral("faifocode-setup"));
}

// The lines SetupDriver writes: v1, the key, the machine, the finished steps, then every output
// that was there.
SetupState localState(const SetupPlan& plan) {
    SetupState state{0, plan.setupSteps()};
    if (!plan.ok() || plan.remote())
        return state;
    QFile file(localStatePath(plan.worktree));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        return state;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    if (lines.size() < 5 || lines.at(0) != u"v1" || lines.at(1) != plan.setupKey)
        return state;
    const QDir root(plan.worktree.root);
    for (const QString& path : lines.sliced(4))
        if (!path.isEmpty() && !QFileInfo::exists(root.filePath(path)))
            return state;
    bool number = false;
    const int completed = lines.at(3).toInt(&number);
    if (number && completed >= 0 && completed <= state.total)
        state.completed = completed;
    return state;
}

QJsonObject planJson(const SetupPlan& plan) {
    const auto baseJson = [](const BaseRef& base) {
        return QJsonObject{{QStringLiteral("ref"), base.ref},
                           {QStringLiteral("label"), base.label},
                           {QStringLiteral("reason"), base.reason},
                           {QStringLiteral("commit"), base.commit}};
    };
    QJsonObject config{{QStringLiteral("path"), QString::fromLatin1(configPath)}};
    config.insert(QStringLiteral("state"), plan.configState == ConfigFile::State::Found &&
                                                   plan.errorCode != u"config_invalid"
                                               ? QStringLiteral("ready")
                                           : plan.configState == ConfigFile::State::Missing
                                               ? QStringLiteral("missing")
                                               : QStringLiteral("invalid"));
    if (plan.base)
        config.insert(QStringLiteral("base"), baseJson(*plan.base));
    QJsonArray candidates;
    for (const BaseRef& base : plan.candidates)
        candidates.append(baseJson(base));
    QJsonArray steps;
    for (int i = 0; i < plan.steps.size() && i < plan.directories.size(); ++i)
        steps.append(QJsonObject{{QStringLiteral("section"), plan.steps.at(i).section},
                                 {QStringLiteral("name"), plan.steps.at(i).name},
                                 {QStringLiteral("command"), plan.steps.at(i).run},
                                 {QStringLiteral("directory"), plan.directories.at(i)}});
    QJsonArray files;
    for (const PlanFile& file : plan.files) {
        QJsonArray used;
        for (const int step : file.steps)
            used.append(step);
        files.append(QJsonObject{{QStringLiteral("path"), file.path},
                                 {QStringLiteral("state"), stateName(file.state)},
                                 {QStringLiteral("sha256"), file.sha256},
                                 {QStringLiteral("steps"), used},
                                 {QStringLiteral("input"), file.input}});
    }
    QJsonObject result{
        {QStringLiteral("worktree_path"), plan.worktree.root},
        {QStringLiteral("branch"), plan.worktree.branch},
        {QStringLiteral("config"), config},
        {QStringLiteral("base_candidates"), candidates},
        {QStringLiteral("has_setup"), !plan.config.setup.isEmpty()},
        {QStringLiteral("has_build"), !plan.config.build.isEmpty()},
        {QStringLiteral("has_test"), !plan.config.test.isEmpty()},
        {QStringLiteral("build"), plan.build},
        {QStringLiteral("test"), plan.test},
        {QStringLiteral("timeout_minutes"), plan.config.timeoutMinutes},
        {QStringLiteral("runs_on"),
         plan.labels ? QJsonValue(QJsonArray::fromStringList(*plan.labels)) : QJsonValue()},
        {QStringLiteral("steps"), steps},
        {QStringLiteral("files"), files},
        {QStringLiteral("digest"), plan.digest}};
    if (!plan.ok())
        result.insert(QStringLiteral("problem"),
                      QJsonObject{{QStringLiteral("code"), plan.errorCode},
                                  {QStringLiteral("message"), plan.error},
                                  {QStringLiteral("line"), plan.errorLine}});
    return result;
}

} // namespace faifocode::daemon::setup
