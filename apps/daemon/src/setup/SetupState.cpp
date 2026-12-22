// Which setup steps finished here and still count: the C++ side of the file SetupDriver writes.
#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace faifocode::daemon::setup {
namespace {
// As the driver's `inputs`: a line for every path of setup.files with its content, there or not.
QString inputsDigest(const SetupPlan& plan) {
    const QDir root(plan.worktree.root);
    QCryptographicHash all(QCryptographicHash::Sha256);
    for (const QString& path : plan.config.files) {
        QByteArray found("-");
        QFile file(root.filePath(path));
        QCryptographicHash content(QCryptographicHash::Sha256);
        if (QFileInfo(file).isFile() && file.open(QIODevice::ReadOnly) && content.addData(&file))
            found = content.result().toHex();
        all.addData(found + ' ' + path.toUtf8() + '\n');
    }
    return QString::fromLatin1(all.result().toHex());
}
} // namespace

QString localStatePath(const WorktreeFacts& worktree) {
    return QDir(worktree.gitDirectory).filePath(QStringLiteral("faifocode-setup"));
}

// The lines SetupDriver writes: v6, the key, the machine, the finished steps, the digest of
// setup.files when the setup began, then "output " and every output that was there.
SetupState localState(const SetupPlan& plan) {
    SetupState state{0, plan.setupSteps()};
    if (!plan.ok() || plan.remote())
        return state;
    QFile file(localStatePath(plan.worktree));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        return state;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
    if (lines.size() < 6 || lines.at(0) != u"v6" || lines.at(1) != plan.setupKey() ||
        lines.at(4) != inputsDigest(plan))
        return state;
    const QString output = QStringLiteral("output ");
    const QDir root(plan.worktree.root);
    for (const QString& line : lines.sliced(5))
        if (line.startsWith(output) &&
            !holds(plan.worktree, root.filePath(line.sliced(output.size()))))
            return state;
    bool number = false;
    const int completed = lines.at(3).toInt(&number);
    if (number && completed > 0 && completed <= state.total)
        state.completed = completed;
    return state;
}

} // namespace faifocode::daemon::setup
