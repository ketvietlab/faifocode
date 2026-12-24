#include "FolderMounts.h"

#include <QFile>
#include <QFileInfo>
#include <QList>

#ifdef Q_OS_MACOS
#include <sys/mount.h>
#include <sys/param.h>

#include <vector>
#endif

namespace faifocode::git {
namespace {

#ifdef Q_OS_MACOS
constexpr auto letters = Qt::CaseInsensitive; // As most disks are; it can only keep more.
#else
constexpr auto letters = Qt::CaseSensitive;
#endif

bool isWithin(const QString& path, const QString& folder) {
    return path.compare(folder, letters) == 0 ||
           path.startsWith(folder + QLatin1Char('/'), letters);
}

#ifdef Q_OS_MACOS
// The system shows the folders of its data disk at two paths.
QString onDataDisk(const QString& path) {
    const QString data = QStringLiteral("/System/Volumes/Data/");
    return path.startsWith(data) ? path.mid(data.size() - 1) : path;
}
#endif

} // namespace

QString mountIn(const QByteArray& mountinfo, const QString& folder) {
    for (const QByteArray& mount : mountinfo.split('\n')) {
        const QList<QByteArray> fields = mount.split(' ');
        if (fields.size() < 5)
            continue;
        // Spaces, tabs, line breaks and backslashes are written as octal numbers.
        QByteArray name;
        const QByteArray& written = fields.at(4);
        for (qsizetype at = 0; at < written.size(); ++at) {
            bool octal = false;
            const int code = written.at(at) == '\\' ? written.mid(at + 1, 3).toInt(&octal, 8) : 0;
            name.append(octal ? static_cast<char>(code) : written.at(at));
            at += octal ? 3 : 0;
        }
        if (const QString path = QFile::decodeName(name); isWithin(path, folder))
            return path;
    }
    return {};
}

QString mountRefusal(const QString& folder) {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    const QString real = QFileInfo(folder).canonicalFilePath();
    const QString unchecked =
        QStringLiteral("What is mounted in %1 could not be checked.").arg(folder);
    if (real.isEmpty())
        return unchecked;
    QString mount;
#ifdef Q_OS_LINUX
    QFile table(QStringLiteral("/proc/self/mountinfo"));
    const QByteArray mounts = table.open(QIODevice::ReadOnly) ? table.readAll() : QByteArray{};
    if (mounts.isEmpty())
        return unchecked;
    mount = mountIn(mounts, real);
#else
    const int expected = ::getfsstat(nullptr, 0, MNT_NOWAIT);
    if (expected <= 0)
        return unchecked;
    // With room for what is mounted meanwhile.
    std::vector<struct statfs> mounts(static_cast<size_t>(expected) + 16);
    const int count = ::getfsstat(
        mounts.data(), static_cast<int>(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
    if (count <= 0 || static_cast<size_t>(count) == mounts.size())
        return unchecked;
    mounts.resize(static_cast<size_t>(count));
    for (const auto& entry : mounts)
        if (const QString path = QFile::decodeName(entry.f_mntonname);
            isWithin(onDataDisk(path), onDataDisk(real)))
            mount = path;
#endif
    return mount.isEmpty() ? QString{}
                           : QStringLiteral("Another folder or disk is mounted at %1.").arg(mount);
#else
    Q_UNUSED(folder);
    return {};
#endif
}

} // namespace faifocode::git
