#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

// .faifocode/worktree.yaml, version 1 (docs/worktree-setup.md). Reading it runs nothing.
namespace faifocode::daemon::setup {

inline constexpr char configPath[] = ".faifocode/worktree.yaml";
inline constexpr int maximumConfigBytes = 64 * 1024;
inline constexpr int maximumSteps = 32;
inline constexpr int maximumCommandBytes = 8 * 1024;
inline constexpr int defaultTimeoutMinutes = 120;

struct SetupStep final {
    QString section; // setup, build or test
    QString name;
    QString run;       // for /bin/sh -e
    QString directory; // below the worktree's root; "." is the root
    int line{0};
    bool operator==(const SetupStep&) const = default;
};

struct SetupConfig final {
    int timeoutMinutes{defaultTimeoutMinutes};
    QList<SetupStep> setup;
    QList<SetupStep> build;
    QList<SetupStep> test;
    QStringList files;   // inputs of the setup: approved, and a change sets up again
    QStringList outputs; // what the setup makes: a missing one sets up again
};

struct SetupConfigResult final {
    SetupConfig config;
    QString error;
    int line{0};
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

[[nodiscard]] SetupConfigResult readSetupConfig(const QByteArray& bytes);

// `path` cleaned when it names something below a worktree's root: relative, without a way up and
// outside .git. Empty otherwise.
[[nodiscard]] QString worktreeRelativePath(const QString& path);

} // namespace faifocode::daemon::setup
