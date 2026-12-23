#include "workspace/LinksOnPath.h"

#include "core/PathLinks.h"

#include <QDir>
#include <QFileInfo>

namespace faifocode::daemon {
namespace {

QString linkTarget(const QString& link) {
    const QFileInfo entry(link);
#ifdef Q_OS_WIN
    return entry.isJunction() ? entry.junctionTarget() : entry.symLinkTarget();
#else
    // As written: symLinkTarget() drops a `..` together with the name before it, which may be a
    // link.
    return entry.readSymLink();
#endif
}

} // namespace

QStringList linksOnPath(const QString& path) {
    // As many as Linux follows before it gives up on a path.
    constexpr int maximumLinks = 40;
    QStringList result;
    // `folder` is real: the links before `rest` were replaced by what they lead to. A `..` in
    // `rest` is therefore taken from where a link led, as the system does, not from where the link
    // is.
    QString folder;
    QString rest;
    qsizetype rootLength = 0;
    const auto startAt = [&](const QString& absolute) {
        rootLength = absolute.indexOf('/') + 1;
        folder = absolute.left(rootLength);
        rest = absolute.mid(rootLength);
        return rootLength > 0;
    };
    if (!startAt(QDir::cleanPath(path)))
        return result;
    for (int followed = 0; !rest.isEmpty();) {
        const qsizetype slash = rest.indexOf('/');
        const QString name = rest.left(slash);
        rest = slash < 0 ? QString{} : rest.mid(slash + 1);
        if (name.isEmpty() || name == QStringLiteral("."))
            continue;
        if (name == QStringLiteral("..")) {
            folder.truncate(qMax(rootLength, folder.lastIndexOf('/')));
            continue;
        }
        const QString entry = folder.endsWith('/') ? folder + name : folder + '/' + name;
        if (path_links::isLink(entry)) {
            if (!result.contains(entry))
                result.append(entry);
            const QString target = linkTarget(entry);
            if (target.isEmpty() || ++followed > maximumLinks)
                break;
            const QString remaining = target + '/' + rest;
            if (!QDir::isAbsolutePath(target))
                rest = remaining;
            else if (!startAt(remaining))
                break;
            continue;
        }
        if (!QFileInfo::exists(entry)) {
            result.append(entry);
            break;
        }
        folder = entry;
    }
    return result;
}

} // namespace faifocode::daemon
