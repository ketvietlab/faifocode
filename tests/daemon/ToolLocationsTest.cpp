#include "ToolLocations.h"
#include "GitIndexCopy.h"
#include "ProcessEnvironment.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

namespace tools = faifocode::tool_locations;

namespace {
bool write(const QString& path, const QByteArray& content) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// An npm global prefix: <root>/codex.cmd, <root>/node.exe and the package under node_modules.
bool makeShimTree(const QString& root, const QByteArray& packageJson,
                  const QString& script = QStringLiteral("bin/codex.js")) {
    return write(QDir(root).filePath(QStringLiteral("codex.cmd")), "@echo off\r\n") &&
           write(QDir(root).filePath(QStringLiteral("node.exe")), "") &&
           write(QDir(root).filePath(QStringLiteral("node_modules/@openai/codex/package.json")),
                 packageJson) &&
           write(QDir(root).filePath(QStringLiteral("node_modules/@openai/codex/") + script),
                 "// entry\n");
}
} // namespace

class ToolLocationsTest final : public QObject {
    Q_OBJECT

  private slots:
    void aPlainExecutableStartsAsItself() {
        const auto command =
            tools::npmCliCommand(QStringLiteral("/usr/local/bin/codex"),
                                 QStringLiteral("@openai/codex"), QStringLiteral("codex"));
        QVERIFY(command);
        QCOMPARE(command->program, QStringLiteral("/usr/local/bin/codex"));
        QVERIFY(command->leadingArguments.isEmpty());
    }

    void aShimBecomesNodeAndThePackageScript() {
        QTemporaryDir root;
        QVERIFY(makeShimTree(root.path(), R"({"bin":{"codex":"bin/codex.js"}})"));
        const auto command =
            tools::npmCliCommand(QDir(root.path()).filePath(QStringLiteral("codex.cmd")),
                                 QStringLiteral("@openai/codex"), QStringLiteral("codex"));
        QVERIFY(command);
        QCOMPARE(command->program, QDir(root.path()).filePath(QStringLiteral("node.exe")));
        QCOMPARE(command->leadingArguments,
                 QStringList{QDir::toNativeSeparators(
                     QDir(root.path())
                         .filePath(QStringLiteral("node_modules/@openai/codex/bin/codex.js")))});
    }

    void aStringBinFieldIsAccepted() {
        QTemporaryDir root;
        QVERIFY(makeShimTree(root.path(), R"({"bin":"bin/codex.js"})"));
        QVERIFY(tools::npmCliCommand(QDir(root.path()).filePath(QStringLiteral("codex.cmd")),
                                     QStringLiteral("@openai/codex"), QStringLiteral("codex")));
    }

    void aShimWithoutItsPackageIsNeverStarted() {
        QTemporaryDir root;
        QVERIFY(write(QDir(root.path()).filePath(QStringLiteral("codex.cmd")), "@echo off\r\n"));
        QVERIFY(write(QDir(root.path()).filePath(QStringLiteral("node.exe")), ""));
        QVERIFY(!tools::npmCliCommand(QDir(root.path()).filePath(QStringLiteral("codex.cmd")),
                                      QStringLiteral("@openai/codex"), QStringLiteral("codex")));
    }

    void aMissingBinEntryOrAScriptOutsideThePackageIsRejected() {
        QTemporaryDir other;
        QVERIFY(makeShimTree(other.path(), R"({"bin":{"other":"bin/codex.js"}})"));
        QVERIFY(!tools::npmCliCommand(QDir(other.path()).filePath(QStringLiteral("codex.cmd")),
                                      QStringLiteral("@openai/codex"), QStringLiteral("codex")));

        QTemporaryDir escaping;
        QVERIFY(makeShimTree(escaping.path(), R"({"bin":{"codex":"../../../escape.js"}})"));
        QVERIFY(write(QDir(escaping.path()).filePath(QStringLiteral("escape.js")), "// out\n"));
        QVERIFY(!tools::npmCliCommand(QDir(escaping.path()).filePath(QStringLiteral("codex.cmd")),
                                      QStringLiteral("@openai/codex"), QStringLiteral("codex")));
    }

    void scriptWrappersAreNotPrograms() {
        for (const char* path : {"C:/x/node.cmd", "C:/x/node.BAT", "/x/tool.ps1"})
            QVERIFY(tools::isScriptWrapper(QString::fromLatin1(path)));
        for (const char* path : {"C:/x/node.exe", "/usr/bin/node", "/x/codex"})
            QVERIFY(!tools::isScriptWrapper(QString::fromLatin1(path)));
    }

#if defined(Q_OS_WIN)
    void aNodeCmdOnPathIsNotNode() {
        QTemporaryDir root;
        QVERIFY(makeShimTree(root.path(), R"({"bin":{"codex":"bin/codex.js"}})"));
        QVERIFY(QFile::remove(QDir(root.path()).filePath(QStringLiteral("node.exe"))));
        QTemporaryDir onPath;
        QVERIFY(write(QDir(onPath.path()).filePath(QStringLiteral("node.cmd")), "@echo off\r\n"));
        const QByteArray previousPath = qgetenv("PATH");
        const QByteArray previousProgramFiles = qgetenv("ProgramFiles");
        const QByteArray previousProgramFilesX86 = qgetenv("ProgramFiles(x86)");
        qputenv("PATH", QDir::toNativeSeparators(onPath.path()).toLocal8Bit());
        qputenv("ProgramFiles", QByteArray());
        qputenv("ProgramFiles(x86)", QByteArray());
        const auto command =
            tools::npmCliCommand(QDir(root.path()).filePath(QStringLiteral("codex.cmd")),
                                 QStringLiteral("@openai/codex"), QStringLiteral("codex"));
        qputenv("PATH", previousPath);
        qputenv("ProgramFiles", previousProgramFiles);
        qputenv("ProgramFiles(x86)", previousProgramFilesX86);
        QVERIFY(!command);
    }
#endif

#if !defined(Q_OS_WIN)
    void nodeVersionManagersBinDirectoriesAreFound() {
        QTemporaryDir home;
        const QDir root(home.path());
        for (const char* version : {"v20.1.0", "v24.14.1", "v24.9.0", "v26.13.1"})
            QVERIFY(root.mkpath(
                QStringLiteral(".nvm/versions/node/%1/bin").arg(QLatin1String(version))));
        // The default alias names a major version; the newest 24 is v24.14.1, not v24.9.0.
        QVERIFY(write(root.filePath(QStringLiteral(".nvm/alias/default")), "24\n"));
        QVERIFY(root.mkpath(QStringLiteral(".volta/bin")));
        QVERIFY(root.mkpath(QStringLiteral("npm-prefix/bin")));
        QVERIFY(
            write(root.filePath(QStringLiteral(".npmrc")), "color=false\nprefix = ~/npm-prefix\n"));
        QVERIFY(root.mkpath(QStringLiteral(".local/share/fnm/aliases/default/bin")));
        QVERIFY(
            root.mkpath(QStringLiteral(".local/share/fnm/node-versions/v22.0.0/installation/bin")));

        const auto bin = [&](const QString& relative) {
            return QDir::cleanPath(root.filePath(relative));
        };
        const QStringList expected{
            bin(QStringLiteral(".nvm/versions/node/v24.14.1/bin")),
            bin(QStringLiteral(".local/share/fnm/aliases/default/bin")),
            bin(QStringLiteral(".volta/bin")),
            bin(QStringLiteral("npm-prefix/bin")),
            bin(QStringLiteral(".nvm/versions/node/v26.13.1/bin")),
            bin(QStringLiteral(".nvm/versions/node/v24.9.0/bin")),
            bin(QStringLiteral(".nvm/versions/node/v20.1.0/bin")),
            bin(QStringLiteral(".local/share/fnm/node-versions/v22.0.0/installation/bin"))};
        QCOMPARE(tools::nodeToolDirectories(home.path(), QProcessEnvironment()), expected);
    }

    void nvmAliasesAreFollowed() {
        QTemporaryDir home;
        const QDir root(home.path());
        for (const char* version : {"v22.11.0", "v24.14.1"})
            QVERIFY(root.mkpath(
                QStringLiteral("nvm/versions/node/%1/bin").arg(QLatin1String(version))));
        QVERIFY(write(root.filePath(QStringLiteral("nvm/alias/default")), "lts/*"));
        QVERIFY(write(root.filePath(QStringLiteral("nvm/alias/lts/*")), "lts/jod"));
        QVERIFY(write(root.filePath(QStringLiteral("nvm/alias/lts/jod")), "v22.11.0"));
        QProcessEnvironment environment;
        environment.insert(QStringLiteral("NVM_DIR"), root.filePath(QStringLiteral("nvm")));
        const QStringList directories = tools::nodeToolDirectories(home.path(), environment);
        QVERIFY(!directories.isEmpty());
        QCOMPARE(directories.first(),
                 QDir::cleanPath(root.filePath(QStringLiteral("nvm/versions/node/v22.11.0/bin"))));

        // An alias that leaves the alias directory is ignored; every version stays listed.
        QVERIFY(write(root.filePath(QStringLiteral("nvm/alias/default")), "../../etc"));
        QCOMPARE(tools::nodeToolDirectories(home.path(), environment).size(), 2);
    }

    void pathGainsTheToolDirectoriesOnce() {
        QTemporaryDir home;
        const QDir root(home.path());
        QVERIFY(root.mkpath(QStringLiteral(".nvm/versions/node/v24.14.1/bin")));
        QVERIFY(root.mkpath(QStringLiteral(".nvm/versions/node/v26.13.1/bin")));
        QVERIFY(write(root.filePath(QStringLiteral(".nvm/alias/default")), "v24.14.1"));
        QVERIFY(root.mkpath(QStringLiteral(".local/bin")));
        const QString nvmDefault =
            QDir::cleanPath(root.filePath(QStringLiteral(".nvm/versions/node/v24.14.1/bin")));
        const QString newest =
            QDir::cleanPath(root.filePath(QStringLiteral(".nvm/versions/node/v26.13.1/bin")));
        const QString local = QDir::cleanPath(root.filePath(QStringLiteral(".local/bin")));

        const QString path = tools::pathWithToolDirectories(QStringLiteral("/usr/bin:/bin"),
                                                            home.path(), QProcessEnvironment());
        const QStringList entries = path.split(QLatin1Char(':'));
        QCOMPARE(entries.mid(0, 4), (QStringList{QStringLiteral("/usr/bin"), QStringLiteral("/bin"),
                                                 nvmDefault, local}));
        QCOMPARE(entries.last(), newest);
        // The default Node version comes before the others, so `env node` runs it.
        QVERIFY(entries.indexOf(nvmDefault) < entries.indexOf(newest));
        // Applying it again changes nothing, and an entry already there keeps its place.
        QCOMPARE(tools::pathWithToolDirectories(path, home.path(), QProcessEnvironment()), path);
        const QString first = newest + QStringLiteral(":/usr/bin");
        const QStringList kept =
            tools::pathWithToolDirectories(first, home.path(), QProcessEnvironment())
                .split(QLatin1Char(':'));
        QCOMPARE(kept.first(), newest);
        QCOMPARE(kept.count(newest), 1);
    }
#endif

    // The Windows rules are judged the same on every host.
    void aWindowsPathGainsTheInstallerFolders() {
        QProcessEnvironment environment;
        environment.insert(QStringLiteral("ProgramFiles"), QStringLiteral("C:\\Program Files"));
        environment.insert(QStringLiteral("APPDATA"),
                           QString::fromUtf8("C:\\Users\\Ki\u1ec1u\\AppData\\Roaming"));
        environment.insert(QStringLiteral("LOCALAPPDATA"),
                           QStringLiteral("C:\\Users\\k\\AppData\\Local\\"));
        environment.insert(QStringLiteral("USERPROFILE"), QStringLiteral("C:/Users/k"));
        const QString npm = QString::fromUtf8("C:\\Users\\Ki\u1ec1u\\AppData\\Roaming\\npm");
        const QString local = QStringLiteral("C:\\Users\\k\\AppData\\Local\\");
        const QStringList expected{
            QStringLiteral("C:\\Program Files\\Git\\cmd"),
            QStringLiteral("C:\\Program Files\\nodejs"),
            npm,
            QStringLiteral("C:\\Users\\k\\.local\\bin"),
            local + QStringLiteral("cursor-agent"),
            local + QStringLiteral("agy\\bin"),
            local + QStringLiteral("Microsoft\\WinGet\\Links"),
            local + QStringLiteral("Microsoft\\WinGet\\Packages\\"
                                   "GitHub.Copilot_Microsoft.Winget.Source_8wekyb3d8bbwe")};
        QCOMPARE(tools::windowsToolDirectories(environment), expected);

        // Already there in another spelling: not added again, and the old value is untouched.
        const QString before = QStringLiteral("C:\\Windows;\"c:\\program files\\NodeJS\\\";") +
                               npm.toUpper() + QLatin1Char(';');
        const QString after = tools::windowsPathWithToolDirectories(before, environment);
        QVERIFY(after.startsWith(before));
        const QStringList added = after.mid(before.size()).split(QLatin1Char(';'));
        QStringList missing = expected;
        missing.removeAt(2);
        missing.removeAt(1);
        QCOMPARE(added, missing);
        QCOMPARE(tools::windowsPathWithToolDirectories(after, environment), after);
    }

    void unsetOrRelativeWindowsVariablesAddNothing() {
        QProcessEnvironment environment;
        environment.insert(QStringLiteral("APPDATA"), QString());
        environment.insert(QStringLiteral("LOCALAPPDATA"), QStringLiteral("AppData\\Local"));
        environment.insert(QStringLiteral("USERPROFILE"), QStringLiteral("."));
        QVERIFY(tools::windowsToolDirectories(environment).isEmpty());
        QCOMPARE(tools::windowsPathWithToolDirectories(QStringLiteral("C:\\Windows"), environment),
                 QStringLiteral("C:\\Windows"));
    }

#if defined(Q_OS_WIN)
    // A CLI installed after the process started is found: its folder is on PATH already.
    void thisProcessFindsACliInstalledLater() {
        QTemporaryDir profile;
        const QString appData = profile.filePath(QString::fromUtf8("Ki\u1ec1u"));
        const QString previousPath = qEnvironmentVariable("PATH");
        const QString previousAppData = qEnvironmentVariable("APPDATA");
        const auto restore = qScopeGuard([&] {
            _wputenv_s(L"PATH", reinterpret_cast<const wchar_t*>(previousPath.utf16()));
            _wputenv_s(L"APPDATA", reinterpret_cast<const wchar_t*>(previousAppData.utf16()));
        });
        _wputenv_s(L"APPDATA", reinterpret_cast<const wchar_t*>(appData.utf16()));
        _wputenv_s(L"PATH", L"C:\\Windows\\System32");
        tools::addToolDirectoriesToPath();
        QVERIFY(!QDir(appData).exists());
        // npm writes a shell script without an extension beside the shim Windows runs.
        QVERIFY(
            write(QDir(appData).filePath(QStringLiteral("npm/faifocode-later")), "#!/bin/sh\n"));
        QVERIFY(write(QDir(appData).filePath(QStringLiteral("npm/faifocode-later.cmd")),
                      "@echo off\r\n"));
        const QString found = QStandardPaths::findExecutable(QStringLiteral("faifocode-later"));
        QCOMPARE(QFileInfo(found).suffix().toLower(), QStringLiteral("cmd"));
        QCOMPARE(QFileInfo(found).canonicalFilePath(),
                 QFileInfo(QDir(appData).filePath(QStringLiteral("npm/faifocode-later.cmd")))
                     .canonicalFilePath());
    }
#endif

    void findToolSearchesPathThenTheCommonDirectories() {
        QVERIFY(tools::findTool(QStringLiteral("faifocode-no-such-tool-for-test")).isEmpty());
#if !defined(Q_OS_WIN)
        QVERIFY(tools::commonToolDirectories().contains(QStringLiteral("/usr/local/bin")));
        QVERIFY(!tools::findTool(QStringLiteral("sh")).isEmpty());
#endif
    }

    void processEnvironmentIsReadAnew() {
        const auto name = QStringLiteral("FAIFOCODE_TEST_PROCESS_ENVIRONMENT");
        const auto cleanup = qScopeGuard([&] { qunsetenv(name.toLatin1()); });
        qputenv(name.toLatin1(), "one");
        QCOMPARE(tools::processEnvironment().value(name), QStringLiteral("one"));
        qputenv(name.toLatin1(), "two");
        QCOMPARE(tools::processEnvironment().value(name), QStringLiteral("two"));
        qunsetenv(name.toLatin1());
        QVERIFY(!tools::processEnvironment().contains(name));
        QCOMPARE(tools::processEnvironment(), QProcessEnvironment::systemEnvironment());
    }

    void aCopiedGitIndexIsNeverNewerThanItsSource() {
        QTemporaryDir directory;
        const QString source = directory.filePath("index");
        const QString target = directory.filePath("copy");
        const QDateTime written = QDateTime::fromMSecsSinceEpoch(1700000000123, QTimeZone::UTC);
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("DIRC") == 4 && file.flush());
        QVERIFY(file.setFileTime(written, QFileDevice::FileModificationTime));
        file.close();

        QVERIFY(faifocode::git::copyGitIndex(source, target));
        QVERIFY(QFileInfo(target).lastModified(QTimeZone::UTC) <= written);
        QCOMPARE(QFileInfo(source).lastModified(QTimeZone::UTC), written);
    }

    // A copy that would look newer than the index hides changes from Git, so none is left.
    void aGitIndexCopyThatCannotKeepItsTimeFails_data() {
        QTest::addColumn<bool>("claimsSuccess");
        QTest::newRow("refused") << false;
        QTest::newRow("ignored by the file system") << true;
    }
    void aGitIndexCopyThatCannotKeepItsTimeFails() {
        QFETCH(bool, claimsSuccess);
        QTemporaryDir directory;
        const QString source = directory.filePath("index");
        const QString target = directory.filePath("copy");
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("DIRC") == 4 && file.flush());
        QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1700000000000, QTimeZone::UTC),
                                 QFileDevice::FileModificationTime));
        file.close();

        QVERIFY(!faifocode::git::copyGitIndex(
            source, target, [claimsSuccess](QFile& copy, const QDateTime&) {
                return copy.setFileTime(QDateTime::currentDateTimeUtc(),
                                        QFileDevice::FileModificationTime) &&
                       claimsSuccess;
            }));
        QVERIFY(!QFile::exists(target));
    }
};

QTEST_GUILESS_MAIN(ToolLocationsTest)
#include "ToolLocationsTest.moc"
