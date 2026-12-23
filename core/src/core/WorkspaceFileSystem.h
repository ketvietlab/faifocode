#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace faifocode {

// ADR 0144 phase 3: the files of a window whose folders are on another machine. A window
// without one reads and writes This Mac's disk directly (QFile, QSaveFile, QFileSystemModel), as
// Lite always does.
//
// Listing a folder never waits. Reading, writing and changing entries wait for the machine with
// user input held back, so saving stays one step, as it is on This Mac.
class WorkspaceFileSystem : public QObject {
    Q_OBJECT

  public:
    struct Entry final {
        QString name;
        bool directory{false};
        qint64 size{0};
    };
    struct Listing final {
        bool ok{false};
        QString error;
        QList<Entry> entries;
    };
    struct Status final {
        bool ok{false};
        QString error;
        bool exists{false};
        bool directory{false};
        qint64 size{0};
        // SHA-256 of the content in lowercase hex; empty for a folder or a file too large to read.
        QByteArray sha256;
    };
    struct ReadResult final {
        bool ok{false};
        QString error;
        QByteArray bytes;
        QByteArray sha256;
    };
    struct Result final {
        bool ok{false};
        QString error;
        // After a write: SHA-256 of what is on the machine now.
        QByteArray sha256;
    };
    using ListCallback = std::function<void(const Listing&)>;

    using QObject::QObject;

    // The machine's name, for messages.
    [[nodiscard]] virtual QString machineName() const = 0;
    // Larger files do not open or save.
    [[nodiscard]] virtual qint64 maximumFileBytes() const = 0;
    // `callback` runs later, and never once `context` is gone.
    virtual void list(const QString& directory, QObject* context, ListCallback callback) = 0;
    [[nodiscard]] virtual Status stat(const QString& path) = 0;
    [[nodiscard]] virtual ReadResult read(const QString& path) = 0;
    // Replaces `path` atomically. A non-empty `expectedSha256` names the content being replaced,
    // and the write fails when the file holds anything else; `createOnly` fails when it exists.
    [[nodiscard]] virtual Result write(const QString& path, const QByteArray& bytes,
                                       const QByteArray& expectedSha256, bool createOnly) = 0;
    [[nodiscard]] virtual Result rename(const QString& from, const QString& to) = 0;
    [[nodiscard]] virtual Result moveToTrash(const QString& path) = 0;
    [[nodiscard]] virtual Result makeDirectory(const QString& path) = 0;
    // The folders whose entries the Explorer holds now, each time that set may have changed. An
    // implementation that can watch them reports their changes with the signals below.
    virtual void showDirectories(const QStringList& directories) { Q_UNUSED(directories) }

  signals:
    // An entry of `directory` was created, renamed, removed or written, by this window or by
    // anything else on the machine, so the Explorer lists it again.
    void directoryChanged(const QString& directory);
    // Changes may have been missed, for example while the machine was disconnected: everything
    // shown is read again.
    void contentsUnknown();
};

} // namespace faifocode
