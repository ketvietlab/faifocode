#pragma once

#include "providers/claude/ClaudePairList.h"

#include <QDateTime>
#include <QMutex>
#include <QStringList>

#include <memory>

// What is in the folders the user installs Claude into. FaifoCode only reads them.
namespace faifocode::daemon::claude {

enum class State { Ready, ReadyOlder, Missing, Incomplete, Outdated, Mismatch, Unsupported };

[[nodiscard]] QString stateName(State state);

// A pair whose folder is complete and matches its digests.
struct Install final {
    QString folder;
    QString program;
    QString sdk;
    QString claudeCode;
    [[nodiscard]] bool isValid() const { return !folder.isEmpty(); }
    bool operator==(const Install&) const = default;
};

struct Inspection final {
    State state{State::Missing};
    // Where the current pair belongs, whether it is there or not.
    QString folder;
    QString sdk;
    QString claudeCode;
    // Every usable pair, newest first: the first one is what runs.
    QList<Install> usable;
    // Why the current pair, or for Incomplete and Mismatch the one found, cannot run.
    QString detail;
    // The folder `detail` is about, when a repair there helps.
    QString brokenFolder;
    // Folders no listed pair uses.
    QStringList unusedFolders;

    [[nodiscard]] Install selected() const { return usable.value(0); }
    // The usable install in `installFolder`, or an invalid one.
    [[nodiscard]] Install at(const QString& installFolder) const;
};

// SHA-256 of files, kept while path, size and modification time are those of the last read.
class DigestCache final {
  public:
    [[nodiscard]] QByteArray digest(const QString& path);
    // How many files were read; for tests.
    [[nodiscard]] int reads() const;

  private:
    struct Entry final {
        qint64 size{0};
        QDateTime modified;
        QByteArray sha256;
    };
    mutable QMutex mutex_;
    QHash<QString, Entry> entries_;
    int reads_{0};
};

// The platform package suffix of this FaifoEngine, such as `darwin-arm64` or `linux-x64-musl`.
[[nodiscard]] QString hostPlatform();
// `<home>/.faifocode/claude`
[[nodiscard]] QString installRoot(const QString& home);
// SHA-256 over every file's relative path, size and digest; empty on a link or a read error.
[[nodiscard]] QByteArray treeDigest(const QString& directory);
// The program of `platform` inside a pair folder.
[[nodiscard]] QString programPath(const QString& folder, const QString& platform);

// Reads the folders; blocking (the program is hashed on the first look).
[[nodiscard]] Inspection inspect(const PairList& list, const QString& home, const QString& platform,
                                 DigestCache& digests);

// The commands FaifoCode shows; it never runs them.
[[nodiscard]] QString installCommand(const QString& folder, const QString& sdk, bool windows);
[[nodiscard]] QString repairCommand(const QString& folder, const QString& sdk, bool windows);
[[nodiscard]] QString loginCommand(const QString& program, bool windows);

} // namespace faifocode::daemon::claude
