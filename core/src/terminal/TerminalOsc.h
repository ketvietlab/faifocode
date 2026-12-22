#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

#include <vterm.h>

namespace faifocode {

// The sequences a shell uses to describe itself: OSC 133 (prompt, command, output, exit code) and
// OSC 7 (directory). They are program output, so any program can print them. Parsing never
// touches the file system, and what does not parse is dropped.

// Joins the pieces libvterm delivers a sequence in.
class TerminalOscReader final {
  public:
    static constexpr qsizetype maximumBytes = 16 * 1024;

    // True when `text()` holds a complete sequence. The part over maximumBytes is not kept.
    bool append(const VTermStringFragment& fragment);
    [[nodiscard]] const QByteArray& text() const noexcept { return text_; }
    [[nodiscard]] bool truncated() const noexcept { return truncated_; }

  private:
    QByteArray text_;
    bool truncated_{false};
};

struct TerminalPromptMark final {
    enum class Kind { Prompt, Input, Output, Finished };

    Kind kind{Kind::Prompt};
    std::optional<int> exitCode; // Finished
    QString command;             // Output: what the shell says it runs; empty when it does not.
    bool commandIsExact{false};
};

inline constexpr qsizetype maximumTerminalCommandLength = 4096;

[[nodiscard]] std::optional<TerminalPromptMark> parsePromptMark(const QByteArray& text,
                                                                bool truncated);

// The directory of an OSC 7 sequence: empty when it is on another computer (a shell in ssh), and
// nullopt when the sequence is not usable.
[[nodiscard]] std::optional<QString> parseWorkingDirectory(const QByteArray& text, bool truncated,
                                                           const QString& localHostName);

} // namespace faifocode
