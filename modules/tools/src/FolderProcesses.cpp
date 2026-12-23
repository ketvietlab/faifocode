#include "FolderProcesses.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace faifocode::git {
namespace {

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
void addProcess(FolderProcesses& found, const QString& name, const QByteArray& pid) {
    QString shown;
    for (const QChar character : name.left(64))
        shown += character.isPrint() ? character : QLatin1Char('?');
    found.named.append(
        QStringLiteral("%1 (PID %2)")
            .arg(shown.isEmpty() ? QStringLiteral("unknown") : shown, QString::fromLatin1(pid)));
}

bool isIn(const QString& place, const QString& folder, const FolderUse use) {
    if (place == folder || place.startsWith(folder + QLatin1Char('/')))
        return true;
    // The system names open files by their real path. Resolving each of them would touch every
    // disk and network share the account uses.
    if (use == FolderUse::Any)
        return false;
    const QString canonical = QFileInfo(place).canonicalFilePath();
    return canonical == folder || canonical.startsWith(folder + QLatin1Char('/'));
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
FolderProcesses readProcesses(const QString& path, const FolderUse use) {
    FolderProcesses found;
    const QDir proc(QStringLiteral("/proc"));
    if (!QFileInfo::exists(proc.filePath(QStringLiteral("self/cwd"))))
        return {.named = {}, .checked = false};
    const auto uses = [&](const QString& directory) {
        const auto target = [&](const QString& link) {
            return QFileInfo(directory + link).symLinkTarget();
        };
        if (const QString cwd = target(QStringLiteral("cwd"));
            !cwd.isEmpty() && isIn(cwd, path, use))
            return true;
        if (use == FolderUse::WorkingDirectory)
            return false;
        if (const QString exe = target(QStringLiteral("exe"));
            !exe.isEmpty() && isIn(exe, path, use))
            return true;
        for (const QString& file :
             QDir(directory + QStringLiteral("fd"))
                 .entryList(QDir::Files | QDir::Dirs | QDir::System | QDir::NoDotAndDotDot))
            if (const QString open = target(QStringLiteral("fd/") + file);
                open.startsWith(QLatin1Char('/')) && isIn(open, path, use))
                return true;
        const QByteArray folder = QFile::encodeName(path);
        QFile maps(directory + QStringLiteral("maps"));
        if (maps.open(QIODevice::ReadOnly) && namesFolder(maps.readAll(), folder))
            return true;
        QFile arguments(directory + QStringLiteral("cmdline"));
        return arguments.open(QIODevice::ReadOnly) && namesFolder(arguments.readAll(), folder);
    };
    for (const auto& process : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString directory = QStringLiteral("/proc/%1/").arg(process);
        if (!process.front().isDigit() || !uses(directory))
            continue;
        QFile name(directory + QStringLiteral("comm"));
        addProcess(found,
                   name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed()
                                                  : QString{},
                   process.toLatin1());
    }
    return found;
}
#elif defined(Q_OS_MACOS)
FolderProcesses readProcesses(const QString& path, const FolderUse use) {
    FolderProcesses found;
    const QString account = QString::number(::geteuid());
    QStringList arguments{QStringLiteral("-nPw"), QStringLiteral("+c"), QStringLiteral("0"),
                          QStringLiteral("-a"),   QStringLiteral("-u"), account};
    if (use == FolderUse::WorkingDirectory)
        arguments << QStringLiteral("-d") << QStringLiteral("cwd");
    arguments << QStringLiteral("-F0pcn");
    QProcess process;
    process.start(QStringLiteral("/usr/sbin/lsof"), arguments);
    if (!process.waitForFinished(use == FolderUse::Any ? 30000 : 10000) ||
        process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        process.kill();
        process.waitForFinished(1000);
        return {.named = {}, .checked = false};
    }
    QByteArray pid;
    QHash<QByteArray, QString> names;
    QList<QByteArray> users;
    const auto add = [&](const QByteArray& user) {
        if (!users.contains(user))
            users.append(user);
    };
    // One file is open in many processes: each path is resolved once.
    QHash<QByteArray, bool> known;
    for (QByteArray field : process.readAllStandardOutput().split('\0')) {
        if (field.startsWith('\n')) // Ends the set of fields before it.
            field.remove(0, 1);
        if (field.startsWith('p')) {
            pid = field.mid(1);
        } else if (field.startsWith('c')) {
            names.insert(pid, QString::fromUtf8(field.mid(1)));
        } else if (field.startsWith("n/")) {
            const QByteArray place = field.mid(1);
            auto it = known.find(place);
            if (it == known.end())
                it = known.insert(place, isIn(QFile::decodeName(place), path, use));
            if (it.value())
                add(pid);
        }
    }
    if (use == FolderUse::Any) {
        QProcess listing;
        listing.start(QStringLiteral("/bin/ps"), {QStringLiteral("-axww"), QStringLiteral("-o"),
                                                  QStringLiteral("pid=,uid=,args=")});
        if (!listing.waitForFinished(10000) || listing.exitStatus() != QProcess::NormalExit ||
            listing.exitCode() != 0) {
            listing.kill();
            listing.waitForFinished(1000);
            return {.named = {}, .checked = false};
        }
        const QByteArray folder = QFile::encodeName(path);
        for (const QByteArray& line : listing.readAllStandardOutput().split('\n')) {
            const QList<QByteArray> fields = line.simplified().split(' ');
            if (fields.size() >= 3 && fields.at(1) == account.toLatin1() &&
                namesFolder(line, folder))
                add(fields.at(0));
        }
    }
    for (const QByteArray& user : std::as_const(users))
        addProcess(found, names.value(user), user);
    return found;
}
#endif

} // namespace

FolderProcesses processesUsing(const QString& path, const FolderUse use) {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return readProcesses(path, use);
#else
    Q_UNUSED(path);
    Q_UNUSED(use);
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
