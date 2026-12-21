// Which setup steps finished here and still count: the C++ side of the file SetupDriver writes.
#include "setup/SetupFolders.h"
#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_UNIX
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>
#endif

namespace faifocode::daemon::setup {
namespace {
// As the driver's `seen`: a line for every path the first `steps` setup steps can name.
QString evidenceDigest(const SetupPlan& plan, const int steps) {
    const QDir root(plan.worktree.root);
    const WorktreePaths places(plan.worktree);
    QCryptographicHash all(QCryptographicHash::Sha256);
    for (const QStringList& paths : plan.evidence.first(steps))
        for (const QString& path : paths) {
            QByteArray found("-");
            if (const QString target = root.filePath(path); QFileInfo(target).isFile()) {
                QFile file(target);
                QCryptographicHash content(QCryptographicHash::Sha256);
                found = file.open(QIODevice::ReadOnly) && content.addData(&file)
                            ? content.result().toHex()
                            : QByteArray();
            }
            // And where it is when a link leads there.
            if (const QString place = places.settled(path);
                !place.isEmpty() && place != plan.worktree.root + u'/' + path)
                found +=
                    '=' +
                    QCryptographicHash::hash(place.toUtf8(), QCryptographicHash::Sha256).toHex();
            all.addData(found + ' ' + path.toUtf8() + '\n');
        }
    return QString::fromLatin1(all.result().toHex());
}

#ifdef Q_OS_UNIX
using Lines = std::vector<std::string>;

// As the driver's `listing`, unsorted: a line for every folder and file below the root that is no
// output, and as its `unchanged`, no link out of the root. False when that cannot be said.
bool listFiles(const SetupPlan& plan, const WorktreePaths& places, const std::string& folder,
               Lines& lines) {
    const std::string root = QFile::encodeName(plan.worktree.root).toStdString() + '/';
    DIR* open = ::opendir((root + folder).c_str());
    if (!open)
        return false;
    lines.push_back(folder);
    std::vector<std::string> folders;
    bool known = true;
    for (errno = 0; const dirent* entry = known ? ::readdir(open) : nullptr; errno = 0) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
            continue;
        const std::string path = folder + '/' + name;
        const QString relative = QFile::decodeName(path.substr(2).c_str());
        if (path == "./.git" || plan.config.outputs.contains(relative))
            continue;
        struct stat info{};
        known = name.find('\n') == std::string::npos && ::lstat((root + path).c_str(), &info) == 0;
        if (!known)
            break;
        if (S_ISDIR(info.st_mode)) {
            folders.push_back(path);
            continue;
        }
        if (S_ISLNK(info.st_mode)) {
            const QString place = places.settled(relative);
            known = !place.isEmpty() && place != plan.worktree.root && places.holds(place);
        }
#ifdef Q_OS_MACOS
        const timespec changed = info.st_ctimespec;
#else
        const timespec changed = info.st_ctim;
#endif
        char facts[96];
        std::snprintf(facts, sizeof facts, "%llu %lld %lld.%09ld ",
                      static_cast<unsigned long long>(info.st_ino),
                      static_cast<long long>(info.st_size), static_cast<long long>(changed.tv_sec),
                      static_cast<long>(changed.tv_nsec));
        lines.push_back(facts + path);
    }
    known = known && errno == 0;
    ::closedir(open);
    return known && std::all_of(folders.cbegin(), folders.cend(), [&](const std::string& path) {
               return listFiles(plan, places, path, lines);
           });
}

// Whether every file is as the finished steps left it, but for what later steps added.
bool filesUnchanged(const SetupPlan& plan, const WorktreePaths& places, const QString& proof) {
    QFile file(localStatePath(plan.worktree) + QStringLiteral(".files"));
    if (QFileInfo(file).isSymbolicLink() || file.size() > 256 * 1024 * 1024 ||
        !file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = file.readAll();
    if (QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) !=
        proof)
        return false;
    Lines recorded;
    for (qsizetype start = 0, end; (end = bytes.indexOf('\n', start)) >= 0; start = end + 1)
        if (end - start > 2)
            recorded.emplace_back(bytes.constData() + start + 2, size_t(end - start - 2));
    Lines now;
    if (!listFiles(plan, places, ".", now))
        return false;
    std::sort(recorded.begin(), recorded.end());
    std::sort(now.begin(), now.end());
    return recorded == now;
}
#else
// A setup does not run here.
bool filesUnchanged(const SetupPlan&, const WorktreePaths&, const QString&) { return false; }
#endif

} // namespace

QString localStatePath(const WorktreeFacts& worktree) {
    return QDir(worktree.gitDirectory).filePath(QStringLiteral("faifocode-setup"));
}

// The lines SetupDriver writes: v5, the key, the machine, the finished steps, the digest of what
// those steps' commands name, that of the list of files, then "output " and every output that was
// there.
SetupState localState(const SetupPlan& plan) {
    SetupState state{0, plan.setupSteps()};
    if (!plan.ok() || plan.remote())
        return state;
    QFile file(localStatePath(plan.worktree));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        return state;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    if (lines.size() < 7 || lines.at(0) != u"v5" || lines.at(1) != plan.setupKey)
        return state;
    const WorktreePaths paths(plan.worktree);
    const QString output = QStringLiteral("output ");
    for (const QString& line : lines.sliced(6)) {
        if (!line.startsWith(output))
            continue;
        const auto place = paths.real(QStringLiteral("."), line.sliced(output.size()));
        if (!place || !QFileInfo::exists(*place) || !paths.holds(*place))
            return state;
    }
    bool number = false;
    const int completed = lines.at(3).toInt(&number);
    if (number && completed > 0 && completed <= state.total &&
        lines.at(4) == evidenceDigest(plan, completed) && filesUnchanged(plan, paths, lines.at(5)))
        state.completed = completed;
    return state;
}

} // namespace faifocode::daemon::setup
