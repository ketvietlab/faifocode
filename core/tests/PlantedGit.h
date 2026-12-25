#pragma once

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

namespace faifocode::test {

// Temporary repositories whose own configuration names harmless programs, each of which only
// leaves a marker file. A test first proves with plain Git that a program would run, then that
// FaifoCode does not run it. The programs are shell scripts, so Windows skips these tests.
class PlantedGit final {
  public:
    // The developer's Git configuration, and one handed down by a launcher, stay out of it.
    static void isolate() {
        const auto names = QProcessEnvironment::systemEnvironment().keys();
        for (const QString& name : names)
            if (name.startsWith(QStringLiteral("GIT_")))
                qunsetenv(name.toUtf8().constData());
        qputenv("GIT_CONFIG_GLOBAL", "/dev/null");
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
    }

    PlantedGit() {
        base_ = QFileInfo(temporary_.path()).canonicalFilePath();
        QDir().mkpath(base_ + QStringLiteral("/programs"));
        QDir().mkpath(base_ + QStringLiteral("/ran"));
    }

    [[nodiscard]] QString path(const QString& name) const { return base_ + u'/' + name; }

    // The names of the programs that ran since the last forget().
    [[nodiscard]] QStringList ran() const {
        return QDir(path(QStringLiteral("ran"))).entryList(QDir::Files, QDir::Name);
    }
    void forget() const {
        for (const QString& name : ran())
            QFile::remove(path(QStringLiteral("ran/")) + name);
    }

    static bool write(const QString& file, const QByteArray& content) {
        QFile target(file);
        return target.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
               target.write(content) == content.size();
    }
    // A shell script that notes it ran, then does `body`. Its path, or nothing.
    [[nodiscard]] QString program(const QString& name, const QByteArray& body) const {
        const QString script = path(QStringLiteral("programs/")) + name;
        return writeProgram(script, name, body) ? script : QString();
    }

    static QByteArray output(const QString& directory, const QStringList& arguments,
                             int* exitCode = nullptr) {
        QProcess process;
        process.setWorkingDirectory(directory);
        process.start(
            QStringLiteral("git"),
            QStringList{QStringLiteral("-c"), QStringLiteral("protocol.file.allow=always"),
                        QStringLiteral("-c"), QStringLiteral("user.name=Test"),
                        QStringLiteral("-c"), QStringLiteral("user.email=test@example.invalid")} +
                arguments,
            QIODevice::ReadOnly);
        const bool ended = process.waitForFinished(20000);
        if (exitCode)
            *exitCode = ended ? process.exitCode() : -1;
        return process.readAllStandardOutput();
    }
    static bool git(const QString& directory, const QStringList& arguments) {
        int exitCode = -1;
        output(directory, arguments, &exitCode);
        return exitCode == 0;
    }

    // A repository with three committed files, all with the attributes that ask for the
    // drivers named "planted".
    static bool createRepository(const QString& root) {
        return QDir().mkpath(root) && git(root, {"init", "-q", "-b", "main"}) &&
               git(root, {"config", "user.name", "Test"}) &&
               git(root, {"config", "user.email", "test@example.invalid"}) &&
               write(root + QStringLiteral("/.gitattributes"),
                     "*.txt filter=planted diff=planted\n") &&
               write(root + QStringLiteral("/edited.txt"), "one\n") &&
               write(root + QStringLiteral("/touched.txt"), "same\n") &&
               write(root + QStringLiteral("/staged.txt"), "old\n") && git(root, {"add", "."}) &&
               git(root, {"commit", "-q", "-m", "first"});
    }
    // An edit of the same size, which only the contents show, a staged edit, and a file whose
    // time alone changed, for which Git wants to write its index again.
    static bool change(const QString& root) {
        return write(root + QStringLiteral("/edited.txt"), "two\n") &&
               write(root + QStringLiteral("/staged.txt"), "new\n") &&
               git(root, {"add", "staged.txt"}) && touch(root, 1);
    }
    static bool touch(const QString& root, const int hours) {
        QFile file(root + QStringLiteral("/touched.txt"));
        return file.open(QIODevice::ReadWrite) &&
               file.setFileTime(QDateTime::currentDateTime().addSecs(-3600 * hours),
                                QFileDevice::FileModificationTime);
    }

    // Names one kind of program in the repository's configuration.
    [[nodiscard]] bool plant(const QString& root, const QString& kind) const {
        if (kind == QStringLiteral("hook")) {
            const QString hooks = root + QStringLiteral("/.git/hooks");
            return QDir().mkpath(hooks) &&
                   writeProgram(hooks + QStringLiteral("/post-index-change"), kind, "exit 0\n");
        }
        const auto config = [&](const char* key, const QByteArray& body) {
            const QString script = program(kind, body);
            return !script.isEmpty() && git(root, {"config", QString::fromLatin1(key), script});
        };
        if (kind == QStringLiteral("fsmonitor"))
            return config("core.fsmonitor", "exit 1\n");
        if (kind == QStringLiteral("filter"))
            return config("filter.planted.clean", "cat\n") &&
                   git(root, {"config", "filter.planted.required", "true"});
        if (kind == QStringLiteral("filter-process"))
            return config("filter.planted.process", "exit 1\n");
        if (kind == QStringLiteral("textconv"))
            return config("diff.planted.textconv", "cat \"$1\"\n");
        if (kind == QStringLiteral("diff-driver"))
            return config("diff.planted.command", "exit 0\n");
        if (kind == QStringLiteral("external-diff"))
            return config("diff.external", "exit 0\n");
        return false;
    }
    static QStringList kinds() {
        return {QStringLiteral("fsmonitor"),
                QStringLiteral("filter"),
                QStringLiteral("filter-process"),
                QStringLiteral("textconv"),
                QStringLiteral("diff-driver"),
                QStringLiteral("external-diff"),
                QStringLiteral("hook")};
    }

    // A filter that stores something else than the file has, as an encrypting one does: the
    // repository keeps upper case, the files have lower case.
    [[nodiscard]] bool plantStoringFilter(const QString& root) const {
        const QString clean = program(QStringLiteral("clean"), "tr a-z A-Z\n");
        const QString smudge = program(QStringLiteral("smudge"), "tr A-Z a-z\n");
        return git(root, {"config", "filter.planted.clean", clean}) &&
               git(root, {"config", "filter.planted.smudge", smudge}) &&
               git(root, {"config", "filter.planted.required", "true"});
    }

    // `root` gets the submodule "module" with a filter of its own and an uncommitted edit.
    [[nodiscard]] bool createSubmodule(const QString& root) const {
        const QString source = path(QStringLiteral("module-source"));
        const QString module = root + QStringLiteral("/module");
        return createRepository(source) &&
               git(root, {"submodule", "--quiet", "add", "--", source, "module"}) &&
               git(root, {"commit", "-q", "-m", "module"}) &&
               git(module, {"config", "filter.planted.clean",
                            program(QStringLiteral("submodule-filter"), "cat\n")}) &&
               write(module + QStringLiteral("/edited.txt"), "two\n");
    }

    // A partial clone that lacks every file's contents and would fetch them over SSH with a
    // program its configuration names.
    [[nodiscard]] bool createPartialClone(const QString& root) const {
        const QString source = path(QStringLiteral("partial-source"));
        return createRepository(source) &&
               git(source, {"config", "uploadpack.allowFilter", "true"}) &&
               git(path({}), {"clone", "-q", "--filter=blob:none", "--no-checkout",
                              QStringLiteral("file://") + source, root}) &&
               git(root, {"read-tree", "HEAD"}) &&
               QFile::copy(source + QStringLiteral("/.gitattributes"),
                           root + QStringLiteral("/.gitattributes")) &&
               write(root + QStringLiteral("/edited.txt"), "two\n") &&
               write(root + QStringLiteral("/staged.txt"), "old\n") &&
               write(root + QStringLiteral("/touched.txt"), "same\n") &&
               git(root, {"config", "remote.origin.url", "ssh://example.invalid/source"}) &&
               git(root, {"config", "core.sshCommand", program(QStringLiteral("ssh"), "exit 1\n")});
    }

    // Makes the partial clone at `root` fetch by running the program "remote" from its address.
    [[nodiscard]] bool fetchWithProgram(const QString& root) const {
        return git(root, {"config", "protocol.ext.allow", "always"}) &&
               git(root, {"config", "remote.origin.url",
                          QStringLiteral("ext::") + program(QStringLiteral("remote"), "exit 1\n")});
    }

  private:
    [[nodiscard]] bool writeProgram(const QString& script, const QString& name,
                                    const QByteArray& body) const {
        const QString marker = path(QStringLiteral("ran/")) + name;
        return write(script, "#!/bin/sh\n: > '" + marker.toUtf8() + "'\n" + body) &&
               QFile::setPermissions(script,
                                     QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    QTemporaryDir temporary_;
    QString base_; // Canonical, as Git prints it.
};

} // namespace faifocode::test
