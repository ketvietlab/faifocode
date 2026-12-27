#include "GitIndexCopy.h"

#include <QFile>
#include <QFileInfo>
#include <QTimeZone>

namespace faifocode::git {

bool copyGitIndex(const QString& source, const QString& target,
                  const SetModificationTime& setTime) {
    // Read before copying: should Git replace the index in between, this time is the older one,
    // which only makes Git read more files again. Qt drops what is below a millisecond, which
    // also rounds towards older.
    const QDateTime written = QFileInfo(source).lastModified(QTimeZone::UTC);
    if (!written.isValid() || !QFile::copy(source, target))
        return false;
    bool kept = QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner);
    if (kept) {
        QFile copy(target);
        kept = copy.open(QIODevice::ReadWrite) &&
               (setTime ? setTime(copy, written)
                        : copy.setFileTime(written, QFileDevice::FileModificationTime));
    }
    // Asked again, because a file system may accept the time and store another one.
    const QDateTime stored = QFileInfo(target).lastModified(QTimeZone::UTC);
    if (kept && stored.isValid() && stored <= written)
        return true;
    QFile::remove(target);
    return false;
}

} // namespace faifocode::git
