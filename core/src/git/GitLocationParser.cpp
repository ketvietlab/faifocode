#include "git/GitLocationParser.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace faifocode::git_parser {
namespace {

// The repository's name from its shared Git directory: the folder around `.git` (or `.bare`), or
// a bare repository's own name without its suffix.
QString repositoryName(const QString& commonDirectory) {
    const QString name = QFileInfo(commonDirectory).fileName();
    if (name.startsWith(QLatin1Char('.')))
        return QFileInfo(QFileInfo(commonDirectory).path()).fileName();
    return name.endsWith(QStringLiteral(".git")) ? name.chopped(4) : name;
}

} // namespace

std::optional<Checkout> parseCheckout(const QByteArray& output) {
    QList<QByteArray> lines = output.split('\n');
    if (!lines.isEmpty() && lines.constLast().isEmpty())
        lines.removeLast();
    if (lines.size() != 4)
        return std::nullopt;
    Checkout checkout{.root = QFile::decodeName(lines.at(0)),
                      .gitDirectory = QFile::decodeName(lines.at(1)),
                      .prefix = QFile::decodeName(lines.at(3))};
    if (!QDir::isAbsolutePath(checkout.root) || !QDir::isAbsolutePath(checkout.gitDirectory))
        return std::nullopt;
    const QString folder = QFileInfo(checkout.root).fileName();
    // A linked worktree names the shared directory by its absolute path. The main checkout shares
    // its own, which Git prints relative to the folder.
    const QString common = QFile::decodeName(lines.at(2));
    if (QDir::isAbsolutePath(common) && common != checkout.gitDirectory) {
        checkout.repository = repositoryName(common);
        checkout.worktree = folder;
    } else {
        checkout.repository = folder;
    }
    return checkout;
}

QString rootWithin(const QString& path, const QString& prefix) {
    if (prefix.isEmpty())
        return path;
    const QString inside = QLatin1Char('/') + prefix.chopped(1);
    return path.endsWith(inside) ? path.chopped(inside.size()) : QString();
}

} // namespace faifocode::git_parser
