#include "workspace/LinksOnPath.h"

#include "core/PathLinks.h"

#include <QDir>
#include <QFileInfo>

namespace faifocode::daemon {

QStringList linksOnPath(const QString& path) {
    // As many as Linux follows before it gives up on a path.
    constexpr int maximumLinks = 40;
    QStringList result;
    QString current = QDir::cleanPath(path);
    qsizetype end = current.indexOf('/') + 1;
    for (int followed = 0; end > 0 && end < current.size();) {
        qsizetype slash = current.indexOf('/', end);
        if (slash < 0)
            slash = current.size();
        // The links before this name were replaced by what they lead to, so its folder is real.
        const QString entry = current.left(slash);
        if (path_links::isLink(entry)) {
            if (!result.contains(entry))
                result.append(entry);
            const QFileInfo link(entry);
            const QString target = link.isJunction() ? link.junctionTarget() : link.symLinkTarget();
            if (target.isEmpty() || ++followed > maximumLinks)
                break;
            current = QDir::cleanPath(target + current.mid(slash));
            end = current.indexOf('/') + 1;
            continue;
        }
        if (!QFileInfo::exists(entry)) {
            result.append(entry);
            break;
        }
        end = slash + 1;
    }
    return result;
}

} // namespace faifocode::daemon
