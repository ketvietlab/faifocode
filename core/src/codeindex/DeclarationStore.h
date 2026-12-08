#pragma once

#include <faifocode/syntax/SyntaxTree.h>

#include <QByteArray>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>

#include <optional>
#include <vector>

namespace faifocode::codeindex {

// What modules export, in a SQLite file (ADR 0138). A module is keyed by the Git blob id of its
// content, not by path or commit: the same file in any worktree, branch or commit is stored once,
// and a changed file is a new key, so nothing in the store goes stale. Rows hold the
// declarations as written (ketplus::syntax::ModuleSummary), never a path.
//
// One owner thread; each instance opens its own connection. Writers in other processes are
// safe (WAL journal, busy timeout).
class DeclarationStore final {
  public:
    // Bumped whenever what a summary holds changes; a store of another version is emptied.
    static constexpr int formatVersion = 1;

    struct Stats final {
        qint64 modules = 0;
        qint64 exports = 0;
        qint64 reexports = 0;
        qint64 sourceBytes = 0; // of the stored modules' content
        qint64 fileBytes = 0;   // of the database file and its WAL
    };

    explicit DeclarationStore(QString path);
    ~DeclarationStore();
    DeclarationStore(const DeclarationStore&) = delete;
    DeclarationStore& operator=(const DeclarationStore&) = delete;

    // Opens or creates the file. False when it cannot be opened or written.
    bool open(QString* error = nullptr);
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] const QString& path() const noexcept { return path_; }

    // The stored module with this blob id (20 bytes).
    [[nodiscard]] std::optional<qint64> module(const QByteArray& blobId);
    // Stores a module's summary; its id. A module already stored keeps its rows.
    std::optional<qint64> add(const QByteArray& blobId, qint64 sourceBytes,
                              const ketplus::syntax::ModuleSummary& summary);
    [[nodiscard]] std::optional<ketplus::syntax::ModuleExport> exportOf(qint64 module,
                                                                        const QString& name);
    [[nodiscard]] std::vector<ketplus::syntax::ModuleReexport> reexportsOf(qint64 module);

    // Groups writes in one transaction.
    bool begin();
    bool commit();
    // Folds the WAL into the database file.
    void checkpoint();
    [[nodiscard]] Stats stats();

  private:
    bool prepare();

    QString path_;
    QString connection_;
    bool open_ = false;
    bool inTransaction_ = false;
    QSqlQuery findModule_;
    QSqlQuery insertModule_;
    QSqlQuery insertExport_;
    QSqlQuery insertReexport_;
    QSqlQuery findExport_;
    QSqlQuery findReexports_;
};

} // namespace faifocode::codeindex
