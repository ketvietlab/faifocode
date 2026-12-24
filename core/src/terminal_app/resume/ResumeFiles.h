#pragma once

#include "terminal/TerminalText.h"
#include "terminal_app/groups/TerminalWindowLayout.h"

#include <QByteArray>
#include <QLockFile>
#include <QSet>
#include <QString>

namespace faifocode {

// The files of Resume (#613), in a folder that only the user can open: windows.json with the
// arrangement, and one file for each terminal's text and marks, named by a UUID that the
// arrangement holds. Text may contain secrets, so every file is private before its first byte is
// written, no copy is kept, and a name that is not a UUID never becomes a path. The format is
// described in docs/decisions/2026-12-23-terminal-resume-storage.md.
class ResumeFiles final {
  public:
    static constexpr qsizetype maximumLayoutBytes = 8 * 1024 * 1024;
    static constexpr qsizetype maximumTextBytes = 1024 * 1024;       // Of one terminal.
    static constexpr qsizetype maximumTotalBytes = 32 * 1024 * 1024; // Of all texts.

    enum class Result { Missing, Read, Damaged, Newer };

    struct Layout final {
        Result result{Result::Missing};
        TerminalArrangement arrangement;
        bool incomplete{false}; // Some of its windows could not be read.
    };

    explicit ResumeFiles(const QString& directory = defaultDirectory());
    [[nodiscard]] static QString defaultDirectory();
    [[nodiscard]] static QString newId();
    // The share of one of `terminals` texts.
    [[nodiscard]] static qsizetype textLimit(qsizetype terminals);

    // Only the process that has the lock restores and saves. It keeps it until it ends; a crash
    // leaves it free.
    bool lock();
    [[nodiscard]] const QString& directory() const { return directory_; }

    // A text is named by one pane only: ids that are not valid or used before are left out.
    [[nodiscard]] Layout readLayout() const;
    [[nodiscard]] static QByteArray layoutContent(const TerminalArrangement& arrangement);
    // Another process, or the user, may have deleted what this one wrote.
    [[nodiscard]] bool hasLayout() const;
    [[nodiscard]] bool hasText(const QString& id) const;
    // These return false when it did not work; a file that was there before then stays as it was.
    bool writeLayout(const QByteArray& content);
    [[nodiscard]] Result readText(const QString& id, TerminalText& text) const;
    bool writeText(const QString& id, const TerminalText& text);

    // These return false when something is left.
    bool removeText(const QString& id);
    // Everything but the layout and these texts, such as what a crash left half written.
    bool removeOthers(const QSet<QString>& ids);
    bool removeAll();

    // Around opening the saved windows, so that a start that never got to the end is noticed.
    void beginRestoring();
    void endRestoring();
    [[nodiscard]] bool restoringWasCutShort() const;

  private:
    [[nodiscard]] QString path(const QString& name) const;
    [[nodiscard]] QString textPath(const QString& id) const; // Empty for an id that is not valid.
    [[nodiscard]] bool prepareDirectory() const;
    [[nodiscard]] bool write(const QString& path, const QByteArray& content) const;

    QString directory_;
    QLockFile lock_;
};

} // namespace faifocode
