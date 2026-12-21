#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

// A repository with a linked worktree, made with the system git and nothing of the machine's own
// configuration. The setup configuration is committed on main; the worktree is on feature.
namespace worktree_setup_test {

inline bool git(const QString& directory, const QStringList& arguments, QByteArray* out = nullptr) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                              "-c", "commit.gpgsign=false", "-c", "init.defaultBranch=main"} +
                      arguments);
    const bool ok = process.waitForFinished(20000) &&
                    process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (out)
        *out = process.readAllStandardOutput();
    if (!ok)
        qWarning() << arguments << process.readAllStandardError();
    return ok;
}

inline bool write(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

inline QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Two setup steps that leave a line each in runs.txt, a build and a test. As every step writes
// to it, runs.txt is an output: any other file that changes means setting up again.
inline constexpr char configuration[] = R"(version: 1
timeout_minutes: 5
setup:
  files:
    - lock.txt
  outputs:
    - made
    - runs.txt
  steps:
    - name: Prepare
      run: sh scripts/prepare.sh
    - name: Install
      run: |
        echo install >> "$PWD/runs.txt"
        mkdir -p made
build:
  steps:
    - name: Compile
      run: echo build >> runs.txt
test:
  steps:
    - name: Check
      run: echo test >> runs.txt
)";

struct Fixture {
    QTemporaryDir directory;
    QString root;
    QString repository;
    QString worktree;

    explicit Fixture(const QByteArray& config = configuration) {
        root = QFileInfo(directory.path()).canonicalFilePath();
        repository = root + "/repo";
        worktree = root + "/tree";
        QDir().mkpath(repository);
        bool ok = git(repository, {"init", "-q"}) &&
                  write(repository + "/scripts/prepare.sh", "echo prepare >> runs.txt\n") &&
                  write(repository + "/lock.txt", "one\n") &&
                  write(repository + "/.gitignore", "made\nruns.txt\ngo\n");
        if (!config.isEmpty())
            ok = ok && write(repository + "/.faifocode/worktree.yaml", config);
        ok = ok && git(repository, {"add", "-A"}) && git(repository, {"commit", "-qm", "base"}) &&
             git(repository, {"worktree", "add", "-q", "-b", "feature", worktree, "main"});
        if (!ok)
            qFatal("worktree fixture");
    }
    bool configure(const QByteArray& config) const {
        return write(repository + "/.faifocode/worktree.yaml", config) &&
               git(repository, {"commit", "-qam", "configure"});
    }
    [[nodiscard]] QStringList runs() const {
        return QString::fromUtf8(read(worktree + "/runs.txt")).split('\n', Qt::SkipEmptyParts);
    }
};

} // namespace worktree_setup_test
