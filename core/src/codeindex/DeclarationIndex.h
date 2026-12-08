#pragma once

#include "codeindex/DeclarationStore.h"
#include "codeindex/ModuleResolver.h"

#include <faifocode/syntax/SyntaxTree.h>

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QString>

#include <optional>

namespace faifocode::codeindex {

// A declaration another file exports, as written there.
struct Declaration final {
    QString name;
    ketplus::syntax::LocalKind kind = ketplus::syntax::LocalKind::variable;
    QString signature;
    QString comment;
    QString filePath;      // the file that declares it
    bool isModule = false; // a namespace import: the module itself
};

// Answers "what does this import name" from the declaration store (ADR 0138). Modules are read
// when asked for: a file is hashed, and parsed only when the store has no module with that
// content yet, so answers always match the files on disk and nothing runs in the background.
// One owner thread.
class DeclarationIndex final {
  public:
    struct Limits final {
        qint64 maxFileBytes = 4 * 1024 * 1024;
        int maxReexportDepth = 8;
    };
    struct Counters final {
        qint64 parsed = 0; // modules read and stored
        qint64 reused = 0; // modules found in the store by content
        qint64 cached = 0; // files unchanged since this index last hashed them
    };

    explicit DeclarationIndex(QString storePath);
    DeclarationIndex(QString storePath, Limits limits);
    // The index of this process, in the per-user cache directory (FAIFOCODE_DECLARATION_STORE
    // names another file).
    [[nodiscard]] static DeclarationIndex& shared();
    [[nodiscard]] static QString defaultStorePath();
    // Git's blob id of `content`: sha1("blob <size>\0" + content).
    [[nodiscard]] static QByteArray blobId(const QByteArray& content);

    // The declaration `import` names when `fromFile` imports it, following re-exports.
    [[nodiscard]] std::optional<Declaration> lookup(const QString& fromFile,
                                                    const ketplus::syntax::ModuleImport& import);
    // The stored module for a file, read and stored first if needed.
    std::optional<qint64> moduleFor(const QString& filePath);

    [[nodiscard]] DeclarationStore& store() noexcept { return store_; }
    [[nodiscard]] ModuleResolver& resolver() noexcept { return resolver_; }
    [[nodiscard]] const Counters& counters() const noexcept { return counters_; }

  private:
    struct FileState final {
        QDateTime modified;
        qint64 size = 0;
        qint64 module = 0;
    };

    std::optional<Declaration> find(const QString& filePath, const QString& name, int depth,
                                    QSet<QString>& visited);

    Limits limits_;
    DeclarationStore store_;
    ModuleResolver resolver_;
    QHash<QString, FileState> files_;
    Counters counters_;
    bool opened_ = false;
};

} // namespace faifocode::codeindex
