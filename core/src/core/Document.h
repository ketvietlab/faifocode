#pragma once

#include "core/WorkspaceFileSystem.h"

#include <QByteArray>
#include <QList>
#include <QPointer>
#include <QString>

#include <optional>

namespace faifocode {


enum class TextEncoding { Utf8, Utf8Bom, Utf16LE, Utf16BE, Latin1 };
enum class LineEnding { Lf, CrLf, Cr };

[[nodiscard]] QString textEncodingName(TextEncoding encoding);
[[nodiscard]] QList<TextEncoding> supportedTextEncodings();
[[nodiscard]] QString lineEndingName(LineEnding lineEnding);

class Document final {
  public:
    struct Result {
        bool ok{false};
        QString error;
    };

    struct LoadResult {
        bool ok{false};
        QString error;
        // Always UTF-8, whatever the file's encoding on disk.
        QByteArray content;
    };

    // Files above this are refused rather than read whole on the UI thread.
    static constexpr qint64 maximumFileBytes = 256LL * 1024 * 1024;

    // Loads and detects the encoding from a byte order mark or UTF-8 validity.
    [[nodiscard]] LoadResult load(const QString& filePath);
    // Loads and decodes with the given encoding instead of detecting it.
    [[nodiscard]] LoadResult load(const QString& filePath, TextEncoding encoding);
    // Loads the same path again, detecting the encoding unless the user picked one.
    [[nodiscard]] LoadResult reload(const QString& filePath);
    // `content` is UTF-8 and is written in the document's text encoding.
    [[nodiscard]] Result save(const QByteArray& content);
    [[nodiscard]] Result saveAs(const QString& filePath, const QByteArray& content);

    [[nodiscard]] const QString& filePath() const noexcept;
    [[nodiscard]] bool isUntitled() const noexcept;
    [[nodiscard]] bool isModified() const noexcept;
    [[nodiscard]] QString displayName() const;
    [[nodiscard]] TextEncoding textEncoding() const noexcept;
    // Whether the file differs from what was last loaded or saved: deleted, or new bytes.
    // False for untitled documents.
    [[nodiscard]] bool changedOnDisk() const;
    [[nodiscard]] bool existsOnDisk() const;

    // ADR 0144 phase 3: a document of a machine window reads and saves through the machine's
    // file system; without one it uses This Mac's disk. Copies share it.
    void setFileSystem(WorkspaceFileSystem* fileSystem);
    [[nodiscard]] WorkspaceFileSystem* fileSystem() const { return fileSystem_; }
    // On a machine, a save names the content it replaces and fails when the file holds
    // something else. After the user chose to overwrite a change on disk, the next save does not.
    void overwriteOnNextSave() noexcept { overwrite_ = true; }

    void setModified(bool modified) noexcept;
    // Follows a rename on disk; the content and modified state are unchanged.
    void setFilePath(const QString& filePath);
    // A user's choice, kept across reloads.
    void setTextEncoding(TextEncoding encoding) noexcept;

    [[nodiscard]] static TextEncoding detectEncoding(const QByteArray& raw);
    [[nodiscard]] static QByteArray decodeToUtf8(const QByteArray& raw, TextEncoding encoding);
    // Returns nothing when the text has characters the encoding cannot represent.
    [[nodiscard]] static std::optional<QByteArray> encodeFromUtf8(const QByteArray& utf8,
                                                                  TextEncoding encoding);

  private:
    [[nodiscard]] LoadResult loadWith(const QString& filePath,
                                      std::optional<TextEncoding> encoding);

    void rememberDiskState(const QByteArray& raw);

    [[nodiscard]] Result write(const QString& filePath, const QByteArray& encoded);

    QPointer<WorkspaceFileSystem> fileSystem_;
    bool overwrite_{false};
    QString filePath_;
    TextEncoding encoding_{TextEncoding::Utf8};
    bool encodingExplicit_{false};
    bool modified_{false};
    // What the file held when it was last loaded or saved.
    qint64 diskSize_{-1};
    QByteArray diskDigest_;
};

} // namespace faifocode
