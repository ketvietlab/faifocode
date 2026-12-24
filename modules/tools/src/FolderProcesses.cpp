#include "FolderProcesses.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>
#include <functional>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace faifocode::git {
namespace {

bool isIn(const QString& place, const QString& folder) {
    return place == folder || place.startsWith(folder + QLatin1Char('/'));
}

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
QString processNamed(const QString& name, const QByteArray& pid) {
    QString shown;
    for (const QChar character : name.left(64))
        shown += character.isPrint() ? character : QLatin1Char('?');
    return QStringLiteral("%1 (PID %2)")
        .arg(shown.isEmpty() ? QStringLiteral("unknown") : shown, QString::fromLatin1(pid));
}

// A folder that is gone keeps the name the system gives it.
QString resolved(const QString& folder) {
    const QString canonical = QFileInfo(folder).canonicalFilePath();
    return canonical.isEmpty() ? folder : canonical;
}

// Whether the arguments name the folder or something in it. Only compared, never told.
bool namesFolder(const QByteArray& arguments, const QByteArray& folder) {
    for (qsizetype at = arguments.indexOf(folder); at >= 0;
         at = arguments.indexOf(folder, at + 1)) {
        const qsizetype end = at + folder.size();
        if (end >= arguments.size())
            return true;
        const char next = arguments.at(end);
        // Another folder can start with the same name, as "place-logs" does with "place".
        const bool sameName = (next >= '0' && next <= '9') || (next >= 'A' && next <= 'Z') ||
                              (next >= 'a' && next <= 'z') || next == '-' || next == '_' ||
                              next == '.' || static_cast<unsigned char>(next) >= 0x80;
        if (!sameName)
            return true;
    }
    return false;
}
#endif

#if defined(Q_OS_LINUX)
QString commandName(const QString& directory) {
    QFile name(directory + QStringLiteral("comm"));
    return name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed() : QString{};
}

// The process directories, or nothing when /proc cannot be read.
QStringList processIds() {
    const QDir proc(QStringLiteral("/proc"));
    if (!QFileInfo::exists(proc.filePath(QStringLiteral("self/cwd"))))
        return {};
    return proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)
        .filter(QRegularExpression(QStringLiteral("^[0-9]")));
}

ProcessFolders readFolders() {
    ProcessFolders found;
    const QStringList ids = processIds();
    for (const auto& id : ids) {
        const QString directory = QStringLiteral("/proc/%1/").arg(id);
        if (const QString cwd = QFileInfo(directory + QStringLiteral("cwd")).symLinkTarget();
            !cwd.isEmpty())
            found.processes.append(
                {resolved(cwd), processNamed(commandName(directory), id.toLatin1())});
    }
    found.readable = !ids.isEmpty();
    return found;
}

// The system names open files by their real path, so none of them is resolved: that would touch
// every disk and network share the account uses.
FolderProcesses readUsers(const QString& path) {
    FolderProcesses found;
    const auto uses = [&](const QString& directory) {
        const auto target = [&](const QString& link) {
            return QFileInfo(directory + link).symLinkTarget();
        };
        if (isIn(target(QStringLiteral("cwd")), path) || isIn(target(QStringLiteral("exe")), path))
            return true;
        for (const QString& file :
             QDir(directory + QStringLiteral("fd"))
                 .entryList(QDir::Files | QDir::Dirs | QDir::System | QDir::NoDotAndDotDot))
            if (const QString open = target(QStringLiteral("fd/") + file);
                open.startsWith(QLatin1Char('/')) && isIn(open, path))
                return true;
        const QByteArray folder = QFile::encodeName(path);
        QFile maps(directory + QStringLiteral("maps"));
        if (maps.open(QIODevice::ReadOnly) && namesFolder(maps.readAll(), folder))
            return true;
        QFile arguments(directory + QStringLiteral("cmdline"));
        return arguments.open(QIODevice::ReadOnly) && namesFolder(arguments.readAll(), folder);
    };
    const QStringList ids = processIds();
    for (const auto& id : ids)
        if (const QString directory = QStringLiteral("/proc/%1/").arg(id); uses(directory))
            found.named.append(processNamed(commandName(directory), id.toLatin1()));
    found.checked = !ids.isEmpty();
    return found;
}
#elif defined(Q_OS_MACOS)
// Runs lsof over the account's processes and gives each place it names, with who is there.
bool eachPlace(const QStringList& only, const int timeoutMs,
               const std::function<void(const QByteArray& pid, const QString& name,
                                        const QByteArray& place)>& give) {
    QProcess process;
    process.start(QStringLiteral("/usr/sbin/lsof"),
                  QStringList{QStringLiteral("-nPw"), QStringLiteral("+c"), QStringLiteral("0"),
                              QStringLiteral("-a"), QStringLiteral("-u"),
                              QString::number(::geteuid())} +
                      only + QStringList{QStringLiteral("-F0pcn")});
    if (!process.waitForFinished(timeoutMs) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        process.kill();
        process.waitForFinished(1000);
        return false;
    }
    QByteArray pid;
    QString name;
    for (QByteArray field : process.readAllStandardOutput().split('\0')) {
        if (field.startsWith('\n')) // Ends the set of fields before it.
            field.remove(0, 1);
        if (field.startsWith('p')) {
            pid = field.mid(1);
            name.clear();
        } else if (field.startsWith('c')) {
            name = QString::fromUtf8(field.mid(1));
        } else if (field.startsWith("n/")) {
            give(pid, name, field.mid(1));
        }
    }
    return true;
}

ProcessFolders readFolders() {
    ProcessFolders found;
    // Many processes stand in one folder: each is resolved once.
    QHash<QByteArray, QString> known;
    found.readable =
        eachPlace({QStringLiteral("-d"), QStringLiteral("cwd")}, 10000,
                  [&](const QByteArray& pid, const QString& name, const QByteArray& place) {
                      auto it = known.find(place);
                      if (it == known.end())
                          it = known.insert(place, resolved(QFile::decodeName(place)));
                      found.processes.append({it.value(), processNamed(name, pid)});
                  });
    return found;
}

// The system names open files by their real path, so none of them is resolved: that would touch
// every disk and network share the account uses.
FolderProcesses readUsers(const QString& path) {
    QHash<QByteArray, QString> names;
    QList<QByteArray> users;
    const auto add = [&](const QByteArray& user) {
        if (!users.contains(user))
            users.append(user);
    };
    if (!eachPlace({}, 30000,
                   [&](const QByteArray& pid, const QString& name, const QByteArray& place) {
                       names.insert(pid, name);
                       if (isIn(QFile::decodeName(place), path))
                           add(pid);
                   }))
        return {.named = {}, .checked = false};
    QProcess listing;
    listing.start(QStringLiteral("/bin/ps"), {QStringLiteral("-axww"), QStringLiteral("-o"),
                                              QStringLiteral("pid=,uid=,args=")});
    if (!listing.waitForFinished(10000) || listing.exitStatus() != QProcess::NormalExit ||
        listing.exitCode() != 0) {
        listing.kill();
        listing.waitForFinished(1000);
        return {.named = {}, .checked = false};
    }
    const QByteArray account = QByteArray::number(::geteuid());
    const QByteArray folder = QFile::encodeName(path);
    for (const QByteArray& line : listing.readAllStandardOutput().split('\n')) {
        const QList<QByteArray> fields = line.simplified().split(' ');
        if (fields.size() >= 3 && fields.at(1) == account && namesFolder(line, folder))
            add(fields.at(0));
    }
    FolderProcesses found;
    for (const QByteArray& user : std::as_const(users))
        found.named.append(processNamed(names.value(user), user));
    return found;
}
#endif

} // namespace

ProcessFolders processFolders() {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return readFolders();
#else
    return {.readable = true, .processes = {}};
#endif
}

FolderProcesses processesIn(const QString& path, const ProcessFolders& processes) {
    FolderProcesses found{.named = {}, .checked = processes.readable};
    for (const auto& process : processes.processes)
        if (isIn(process.folder, path))
            found.named.append(process.named);
    return found;
}

FolderProcesses processesUsing(const QString& path) {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return readUsers(path);
#else
    Q_UNUSED(path);
    return {};
#endif
}

QString namedProcesses(const FolderProcesses& processes) {
    constexpr qsizetype shown = 3;
    const QStringList& all = processes.named;
    QString text = all.first(std::min(shown, all.size())).join(QStringLiteral(", "));
    if (all.size() > shown)
        text += QStringLiteral(" and %1 more").arg(all.size() - shown);
    return text;
}

} // namespace faifocode::git
