// Which setup steps finished here and still count: the C++ side of the file SetupDriver writes.
#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

#ifndef Q_OS_WIN
#include <sys/utsname.h>
#endif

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

// As the driver's `host` on this machine, which is `uname -sm`.
QString hostName() {
#ifndef Q_OS_WIN
    utsname name{};
    if (::uname(&name) == 0)
        return QString::fromLocal8Bit(name.sysname) + u' ' + QString::fromLocal8Bit(name.machine);
#endif
    return {};
}

// The lines of a whole record before its last one, which holds their digest; none otherwise.
QStringList recordLines(const QByteArray& record) {
    if (!record.endsWith('\n'))
        return {};
    const auto last = record.lastIndexOf('\n', record.size() - 2) + 1;
    const QByteArray body = record.first(last);
    if (record.sliced(last) !=
        "end " + QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex() + '\n')
        return {};
    // An empty line counts as one: the driver refuses it too.
    return QString::fromUtf8(body.chopped(body.isEmpty() ? 0 : 1)).split(u'\n');
}
} // namespace

QString localStatePath(const WorktreeFacts& worktree) {
    return QDir(worktree.gitDirectory).filePath(QStringLiteral("faifocode-setup"));
}

// The lines SetupDriver writes: v7, the key, the machine, the finished steps, the digest of
// setup.files when the setup began, then for every output "output " or "absent " and its path. The
// last one closes the record. Only a whole record that still holds counts, as for the driver.
SetupState localState(const SetupPlan& plan) {
    SetupState state{0, plan.setupSteps()};
    if (!plan.ok() || plan.remote())
        return state;
    QFile file(localStatePath(plan.worktree));
    if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
        return state;
    const QStringList lines = recordLines(file.readAll());
    const QStringList& outputs = plan.config.outputs;
    if (lines.size() != 5 + outputs.size() || lines.at(0) != u"v7" ||
        lines.at(1) != plan.setupKey() || lines.at(2) != hostName() ||
        lines.at(4) != inputsDigest(plan))
        return state;
    // Digits only, as for the driver: toInt() alone also takes a sign and spaces.
    const QString& count = lines.at(3);
    bool number = std::all_of(count.cbegin(), count.cend(),
                              [](const QChar c) { return c >= u'0' && c <= u'9'; });
    const int completed = number ? count.toInt(&number) : 0;
    if (!number || completed <= 0 || completed > state.total)
        return state;
    const QDir root(plan.worktree.root);
    for (qsizetype i = 0; i < outputs.size(); ++i) {
        const QString& line = lines.at(5 + i);
        // An output may be absent only while a later step was to make it.
        const bool absent = line == QStringLiteral("absent ") + outputs.at(i);
        if (absent ? completed == state.total
                   : line != QStringLiteral("output ") + outputs.at(i) ||
                         !holds(plan.worktree, root.filePath(outputs.at(i))))
            return state;
    }
    state.completed = completed;
    return state;
}

} // namespace faifocode::daemon::setup
