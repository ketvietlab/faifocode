#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QString>

#include <filesystem>
#include <system_error>

namespace faifocode::test {

// QFile::link creates Windows shortcuts, which do not exercise filesystem links.
inline QString createSymlink(const QString& target, const QString& link,
                             const bool directory = false) {
    std::error_code error;
    const auto targetPath = QFile(target).filesystemFileName();
    const auto linkPath = QFile(link).filesystemFileName();
    if (directory)
        std::filesystem::create_directory_symlink(targetPath, linkPath, error);
    else
        std::filesystem::create_symlink(targetPath, linkPath, error);
    if (error)
        return QString::fromStdString(error.message());
    if (!QFileInfo(link).isSymbolicLink())
        return QStringLiteral("Fixture is not a filesystem symbolic link");
    return {};
}

// A folder link that needs no privilege: an NTFS junction on Windows, a symlink elsewhere.
inline QString createFolderLink(const QString& target, const QString& link) {
#ifdef Q_OS_WIN
    QProcess process;
    process.start(QStringLiteral("cmd.exe"),
                  {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                   QDir::toNativeSeparators(link), QDir::toNativeSeparators(target)});
    if (!process.waitForFinished(10'000) || process.exitCode() != 0)
        return QStringLiteral("Unable to create a junction: ") +
               QString::fromLocal8Bit(process.readAllStandardError());
    return {};
#else
    return createSymlink(target, link, true);
#endif
}

} // namespace faifocode::test
