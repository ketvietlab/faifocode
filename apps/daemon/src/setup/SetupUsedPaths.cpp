#include "setup/SetupUsedPaths.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::setup {

bool isInside(const QString& folder, const QString& path) {
    return path == folder || path.startsWith(folder + u'/');
}

QString joinedPath(const QString& directory, const QString& path) {
    return QDir::cleanPath(directory == u"." ? path : directory + u'/' + path);
}

bool hasControlCharacter(const QString& path) {
    return std::any_of(path.cbegin(), path.cend(),
                       [](const QChar c) { return c.category() == QChar::Other_Control; });
}

void UsedPaths::use(const QString& path, const int step) {
    if (path.isEmpty() || hasControlCharacter(path))
        return;
    if (!used_.contains(path))
        used_.append(path);
    for (const PathPlace& place : paths_.places(path)) {
        if (!place.link)
            continue;
        auto link = std::find_if(plan_.links.begin(), plan_.links.end(),
                                 [&](const PlanLink& l) { return l.path == place.path; });
        if (link == plan_.links.end())
            link = plan_.links.insert(plan_.links.end(), PlanLink{place.path, {}, {}});
        if (step < 0)
            link->input = true;
        else if (!link->steps.contains(step))
            link->steps.append(step);
    }
}

void UsedPaths::miss(const QString& path) {
    if (plan_.remote() && !missing_.contains(path) && !hasControlCharacter(path))
        missing_.append(path);
}

// Git takes no path through a linked folder, only the one it leads to.
QString UsedPaths::asGitNames(const QString& path) const {
    const auto folder = paths_.real(QStringLiteral("."), path.section(u'/', 0, -2));
    return folder && paths_.holds(*folder)
               ? joinedPath(paths_.relative(*folder), path.section(u'/', -1))
               : path;
}

bool UsedPaths::readIgnored() {
    QStringList paths;
    for (const PlanFile& file : std::as_const(plan_.files))
        paths.append(asGitNames(file.path));
    for (const PlanLink& link : std::as_const(plan_.links)) {
        paths.append(link.path);
        if (const auto real = paths_.real(QStringLiteral("."), link.path);
            real && paths_.holds(*real) && *real != plan_.worktree.root)
            paths.append(paths_.relative(*real));
    }
    paths.removeDuplicates();
    const auto ignored = ignoredPaths(plan_.worktree, paths);
    if (!ignored)
        return false;
    ignored_ = *ignored;
    for (const QString& path : std::as_const(missing_))
        leaveOut(path);
    return true;
}

bool UsedPaths::isProduct(const QString& path) const {
    const auto& outputs = plan_.config.outputs;
    return ignored_.contains(asGitNames(path)) ||
           std::any_of(outputs.cbegin(), outputs.cend(),
                       [&](const QString& output) { return isInside(output, path); });
}

bool UsedPaths::isSent(const QString& path) const {
    const QList<PathPlace> places = paths_.places(path);
    return !places.isEmpty() && !ignored_.contains(places.constLast().path) &&
           std::none_of(places.cbegin(), places.cend(), [&](const PathPlace& place) {
               return place.link && ignored_.contains(place.path);
           });
}

// A path as a Runner finds it when only the snapshot is there: a link Git ignores is not.
QList<PathPlace> UsedPaths::placesThere(const QString& path) const {
    return paths_.places(path, [&](const QString& link) { return !ignored_.contains(link); });
}

QString UsedPaths::leaveOut(const QString& path) {
    const QList<PathPlace> places = placesThere(path);
    if (places.isEmpty())
        return {};
    const QString place = places.constLast().path;
    if (!plan_.unsent.contains(place))
        plan_.unsent.append(place);
    return place;
}

bool UsedPaths::finish() {
    if (!readLinks())
        return false;
    if (!plan_.remote())
        return true;
    for (const QString& path : used_ + plan_.directories)
        for (const PathPlace& place : placesThere(path))
            if (!place.link && !plan_.crossed.contains(place.path))
                plan_.crossed.append(place.path);
    return readOutputs();
}

// The outputs that hold what no snapshot replaces, and nothing else.
bool UsedPaths::readOutputs() {
    for (const QString& name : std::as_const(plan_.config.outputs)) {
        const QList<PathPlace> places = placesThere(name);
        if (places.isEmpty())
            continue;
        const QString output = places.constLast().path;
        if (std::none_of(plan_.unsent.cbegin(), plan_.unsent.cend(), [&](const QString& path) {
                return path != output && isInside(output, path);
            }))
            continue;
        const auto own = hasOwnFiles(plan_.worktree, output);
        if (!own)
            return false;
        if (!*own && !plan_.unsentOutputs.contains(output))
            plan_.unsentOutputs.append(output);
    }
    return true;
}

bool UsedPaths::readLinks() {
    for (PlanLink& link : plan_.links) {
        const auto real = paths_.real(QStringLiteral("."), link.path);
        const bool here = real && paths_.holds(*real);
        if (real) // an output may lead nowhere until the setup made it again
            link.real = here ? paths_.relative(*real) : *real;
        link.product = isProduct(link.path);
        link.sent = here && (!plan_.remote() || isSent(link.path));
        // The snapshot has no folder that holds nothing of its own.
        if (link.sent && plan_.remote() && QFileInfo(*real).isDir()) {
            const auto own = hasOwnFiles(plan_.worktree, link.real);
            if (!own)
                return false;
            link.sent = *own;
        }
    }
    return true;
}

} // namespace faifocode::daemon::setup
