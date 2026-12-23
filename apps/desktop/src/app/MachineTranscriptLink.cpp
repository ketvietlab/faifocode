#include "app/MachineTranscriptLink.h"

#include "app/TranscriptFileType.h"

#include <QCoreApplication>
#include <QDir>

namespace faifocode {
namespace {

QString text(const char* source) {
    return QCoreApplication::translate("faifocode::MachineTranscriptLink", source);
}

MachineTranscriptLink refused(const QString& reason) {
    MachineTranscriptLink result;
    result.reason = reason;
    return result;
}

} // namespace

QString machineWorktreeOf(const QString& path, const QStringList& worktrees) {
    QString found;
    for (const QString& candidate : worktrees) {
        if (!candidate.startsWith(u'/'))
            continue;
        const QString root = QDir::cleanPath(candidate);
        const QString prefix = root.endsWith(u'/') ? root : root + u'/';
        if ((path == root || path.startsWith(prefix)) && root.size() > found.size())
            found = root;
    }
    return found;
}

MachineTranscriptLink resolveMachineTranscriptLink(const QString& link,
                                                   const QString& executionRoot,
                                                   const QStringList& worktrees,
                                                   const QString& machineName) {
    const auto location = transcriptFileLocation(link);
    if (isRemoteFileLink(link) || isRemoteFileLink(location.path))
        return refused(text("Refused a link to a network location: %1").arg(link));
    if (location.path.isEmpty()) {
        MachineTranscriptLink url;
        url.kind = MachineTranscriptLink::Kind::Url;
        return url;
    }
    // The home folder is the machine's, and it is not a worktree.
    if (location.path == QLatin1String("~") || location.path.startsWith(QLatin1String("~/")))
        return refused(
            text("This file is outside the worktrees on %1: %2").arg(machineName, location.path));
    QString path = location.path;
    if (!path.startsWith(u'/')) {
        if (!executionRoot.startsWith(u'/'))
            return refused(text("This conversation has no worktree on %1.").arg(machineName));
        path = executionRoot + u'/' + path;
    }
    path = QDir::cleanPath(path);
    const QString worktree = machineWorktreeOf(path, QStringList(worktrees) << executionRoot);
    if (worktree.isEmpty())
        return refused(text("This file is outside the worktrees on %1: %2").arg(machineName, path));
    MachineTranscriptLink file;
    file.kind = MachineTranscriptLink::Kind::File;
    file.path = path;
    file.line = location.line;
    file.worktree = worktree;
    return file;
}

} // namespace faifocode
