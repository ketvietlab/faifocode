#pragma once

#include "providers/downloads/ToolList.h"

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <memory>

class QLockFile;

// `agent-tools/` beside the daemon's journal (docs/decisions/2026-12-25-agent-tool-downloads.md):
//
//   state.json                      consent, current and previous copy per agent
//   <agent>/<version>-<platform>/   one extracted copy and its file record (.record.json)
//   <agent>.lock                    held by whoever installs, switches or removes
//   staging/                        partial downloads and extractions
namespace faifocode::daemon::downloads {

// One archive of a copy and where it unpacks under the copy's directory.
struct Part final {
    QString directory; // empty: the copy's directory itself
    Package package;
};

// What a release is made of on one platform. Empty parts: the release has no entry for it.
struct Layout final {
    QString agent;
    QString version;        // the agent's version, what `--version` prints
    QString packageVersion; // names the directory: the SDK's version for Claude
    QList<Part> parts;
    [[nodiscard]] bool isValid() const { return !parts.isEmpty(); }
    // Relative to the copy's directory.
    [[nodiscard]] QString executable() const;
};

[[nodiscard]] Layout layoutOf(const QString& agent, const Release& release, const Host& host);

struct Copy final {
    QString directory; // relative to the store, empty when there is none
    QString version;
    QString packageVersion;
    [[nodiscard]] bool isValid() const { return !directory.isEmpty(); }
};

struct AgentState final {
    bool consented{false};
    Copy current;
    Copy previous;
    // Set by "use previous version": the list's version that was rolled back. The choice holds
    // until the list names another.
    QString rolledBackFrom;
    // The list's version whose files were refused, and why: it is not fetched again by itself.
    QString failedVersion;
    QString failure;
    QString failureMessage;
};

class ToolStore final {
  public:
    explicit ToolStore(const QString& root);
    ~ToolStore();

    // Creates the directories, readable by the owner only.
    [[nodiscard]] bool prepare(QString* error) const;
    [[nodiscard]] QString root() const { return root_; }
    [[nodiscard]] QString stagingPath() const;
    [[nodiscard]] QString absolute(const Copy& copy) const;

    [[nodiscard]] AgentState state(const QString& agent) const;
    // Replaces state.json whole, so it always names the old copy or the new one.
    [[nodiscard]] bool save(const QString& agent, const AgentState& state, QString* error);

    // The per-agent lock between processes; null when another holds it.
    [[nodiscard]] std::unique_ptr<QLockFile> tryLock(const QString& agent) const;

    // Keeps a copy from being removed while the returned object lives, in this process and for
    // any other that shares the folder.
    [[nodiscard]] std::shared_ptr<void> lease(const Copy& copy);
    [[nodiscard]] bool inUse(const QString& directory) const;

    // A directory name for a new copy that no other holds: <agent>/<version>-<platform>[-n].
    [[nodiscard]] QString freeDirectory(const QString& agent, const QString& packageVersion,
                                        const QString& platform) const;

    // The record of every file, written before the copy is moved into place.
    [[nodiscard]] static bool writeRecord(const QString& copyDirectory, QString* error);

    // The check before each start: the executable, pinned files and trees against the list
    // (`layout` valid), else against the copy's record (a previous version the list no longer
    // names). The result is reused while no file's size or times changed. Thread safe.
    [[nodiscard]] bool verify(const QString& copyDirectory, const Layout& layout,
                              QString* error) const;

    // Under the agent's lock: removes copies that state.json does not name and nothing runs from,
    // and staging older than a day.
    void removeOldCopies(const QString& agent);
    // Under the agent's lock: removes the previous copy, or everything and the consent.
    [[nodiscard]] bool remove(const QString& agent, bool previousOnly, QString* error);

    [[nodiscard]] qint64 bytesUsed() const;

  private:
    [[nodiscard]] bool removeDirectory(const QString& relative);

    QString root_;
    mutable QMutex mutex_;
    mutable QHash<QString, QByteArray> verified_;
    QHash<QString, std::weak_ptr<void>> leases_;
};

} // namespace faifocode::daemon::downloads
