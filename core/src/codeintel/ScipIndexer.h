#pragma once

#include "codeintel/CodeIndexStore.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QString>
#include <QStringList>

#include <optional>

class QProcess;
class QTimer;

namespace ketplus::codeintel {

// How to start an indexer: Node and the package's script, never a shell or a `.cmd` shim.
struct IndexerCommand final {
    QString node;
    QString script;
    QString version; // from the package's package.json
};

// Finds scip-typescript: KETPLUS_SCIP_TYPESCRIPT (its bin or its package directory), then PATH
// and the usual global npm locations. Nothing when it or Node is missing.
[[nodiscard]] std::optional<IndexerCommand> locateScipTypeScript();

// The package script a bin link or a Windows npm shim starts, for a package named `package`.
[[nodiscard]] std::optional<QString> resolvePackageScript(const QString& bin,
                                                          const QString& package);

// What one run did, for the caller and for measuring.
struct IndexerRun final {
    bool ok{false};
    QString message;   // the failure, for the user
    QString directory; // where the index went
    qint64 wallMs{0};
    qint64 peakRssKiB{0}; // 0 where the platform does not report it
    qint64 cpuMs{0};
    qint64 indexBytes{0};
    int documents{0};
};

// Runs SCIP indexers into the store (ADR 0137): one run at a time for the whole app, at low
// priority, with a time limit and a memory limit for Node. A request for a project that is
// already queued or running is ignored. The index goes to a temporary directory and is renamed
// into place when complete, with a manifest of the blob id of each indexed file.
class ScipIndexer final : public QObject {
    Q_OBJECT
  public:
    struct Options final {
        QString storeRoot = CodeIndexStore::defaultRoot();
        int timeoutMs = 10 * 60 * 1000;
        int nodeHeapMiB = 2048;
        qint64 storeLimitBytes = 1024LL * 1024 * 1024;
        std::optional<IndexerCommand> command; // located when not given
    };

    explicit ScipIndexer(QObject* parent = nullptr);
    ScipIndexer(Options options, QObject* parent = nullptr);
    ~ScipIndexer() override;

    // The process-wide instance editors share.
    [[nodiscard]] static ScipIndexer& shared();

    // Whether an indexer for the file's language can be started.
    [[nodiscard]] bool available(const QString& filePath);
    // Queues indexing the project of `filePath` at its HEAD. False when it cannot start.
    bool request(const QString& filePath, QString* error = nullptr);
    [[nodiscard]] bool busy() const noexcept;
    [[nodiscard]] bool isQueued(const QString& filePath) const;

  signals:
    void started(const QString& projectRoot);
    void finished(const QString& projectRoot, const ketplus::codeintel::IndexerRun& run);

  private:
    struct Job final {
        RepositoryState repository;
        QString projectRoot;
        QString project; // relative to the worktree root, empty for the root
        QString language;
    };

    struct ManifestInput final {
        Job job;
        QString temporary;
        QString indexerVersion;
        QDateTime started;
    };

    void startNext();
    void complete(bool ok, const QString& message);
    // Runs on a worker thread.
    [[nodiscard]] static bool writeManifest(const ManifestInput& input, IndexerRun& run);

    Options options_;
    QQueue<Job> queue_;
    std::optional<Job> running_;
    QPointer<QProcess> process_;
    QTimer* timeout_;
    QString temporary_;
    QDateTime startedAt_;
    QElapsedTimer wall_;
};

} // namespace ketplus::codeintel
