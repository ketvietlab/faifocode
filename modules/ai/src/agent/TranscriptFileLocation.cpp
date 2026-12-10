#include "agent/TranscriptFileLocation.h"

#include <QDir>
#include <QRegularExpression>
#include <QUrl>

#include <utility>

namespace faifocode::agent_message {

QString unquoteShellToken(QString value) {
    value = value.trimmed();
    while (value.size() >= 2 && ((value.startsWith(u'\'') && value.endsWith(u'\'')) ||
                                 (value.startsWith(u'"') && value.endsWith(u'"'))))
        value = value.mid(1, value.size() - 2).trimmed();
    return value;
}

QString pathOperand(QString value) {
    value = unquoteShellToken(std::move(value));
    while (value.endsWith(u',') || value.endsWith(u')') || value.endsWith(u'\'') ||
           value.endsWith(u'"'))
        value.chop(1);
    return value;
}

namespace {

QString expandHome(const QString& path) {
    return path.startsWith(QStringLiteral("~/")) ? QDir::home().filePath(path.mid(2)) : path;
}

} // namespace

QString fileLocation(const QString& path, const int line, const QString& command,
                     const QString& cwd) {
    if (path.isEmpty())
        return {};
    QString absolute = expandHome(path);
    if (QDir::isRelativePath(absolute)) {
        static const QRegularExpression leadingCd(
            R"((?:^|-[a-z]*c\s+["']?)\s*cd\s+((?:"[^"]+")|(?:'[^']+')|[^\s&;]+)\s*&&)");
        const auto match = leadingCd.match(command);
        QString base = expandHome(match.hasMatch() ? unquoteShellToken(match.captured(1)) : cwd);
        if (QDir::isRelativePath(base))
            base = cwd.isEmpty() || base.isEmpty() ? QString{} : QDir(cwd).filePath(base);
        if (base.isEmpty())
            return {};
        absolute = QDir(base).filePath(absolute);
    }
    absolute = QDir::cleanPath(absolute);
    // Preserve an absolute Windows drive prefix, but encode colons in file names
    // so a trailing number cannot be mistaken for a line suffix.
    const int drivePrefix =
        absolute.size() > 2 && absolute.at(1) == u':' && absolute.at(2) == u'/' ? 2 : 0;
    const auto encoded =
        absolute.left(drivePrefix) +
        QString::fromLatin1(QUrl::toPercentEncoding(absolute.mid(drivePrefix), "/"));
    return line > 1 ? QStringLiteral("%1:%2").arg(encoded).arg(line) : encoded;
}

} // namespace faifocode::agent_message
