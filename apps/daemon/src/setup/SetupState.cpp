// Which setup steps finished here and still count: the C++ side of the file SetupDriver writes.
#include "setup/SetupFolders.h"
#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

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

} // namespace

QString localStatePath(const WorktreeFacts& worktree) {
    return QDir(worktree.gitDirectory).filePath(QStringLiteral("faifocode-setup"));
}

// The lines SetupDriver writes: v4, the key, the machine, the finished steps, the digest of what
// those steps' commands name, then "output " and every output that was there.
SetupState localState(const SetupPlan& plan) {
    SetupState state{0, plan.setupSteps()};
    if (!plan.ok() || plan.remote())
        return state;
    QFile file(localStatePath(plan.worktree));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        return state;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    if (lines.size() < 6 || lines.at(0) != u"v4" || lines.at(1) != plan.setupKey)
        return state;
    const WorktreePaths paths(plan.worktree);
    const QString output = QStringLiteral("output ");
    for (const QString& line : lines.sliced(5)) {
        if (!line.startsWith(output))
            continue;
        const auto place = paths.real(QStringLiteral("."), line.sliced(output.size()));
        if (!place || !QFileInfo::exists(*place) || !paths.holds(*place))
            return state;
    }
    bool number = false;
    const int completed = lines.at(3).toInt(&number);
    if (number && completed >= 0 && completed <= state.total &&
        lines.at(4) == evidenceDigest(plan, completed))
        state.completed = completed;
    return state;
}

} // namespace faifocode::daemon::setup
