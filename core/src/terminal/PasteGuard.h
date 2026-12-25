#pragma once

#include <QString>

class QSettings;

namespace faifocode {

// When to ask before a paste. Each application keeps its own values.
struct PasteGuardSettings final {
    static constexpr int minimumLineLimit = 1;
    static constexpr int maximumLineLimit = 10000;

    bool ask{true};
    // A paste with more lines than this asks even when the program marks pasted text.
    int lineLimit{100};

    [[nodiscard]] PasteGuardSettings normalized() const;
    [[nodiscard]] static PasteGuardSettings load();
    [[nodiscard]] static PasteGuardSettings load(const QSettings& settings);
    void save() const;
    void save(QSettings& settings) const;

    bool operator==(const PasteGuardSettings&) const = default;
};

// What makes a paste risky for the program that would receive it.
struct PasteReview final {
    int lines{0};
    int controlCharacters{0};
    // Characters that are not seen or change the order text is shown in. The joiners that emoji
    // and scripts such as Arabic or Devanagari are written with do not count.
    int hiddenCharacters{0};
    // Characters past the end of the preview.
    qsizetype unshownCharacters{0};
    // The text has a line break and the program has not enabled bracketed paste, so the break
    // arrives as if Return was pressed.
    bool runsLines{false};
    // Set to the limit when the text is longer, else 0.
    int exceededLimit{0};

    [[nodiscard]] bool risky() const noexcept {
        return runsLines || controlCharacters > 0 || hiddenCharacters > 0 || exceededLimit > 0;
    }
};

namespace paste_guard {

[[nodiscard]] PasteReview review(const QString& text, bool bracketedPaste, int lineLimit);
// The text without its control characters, except tab and line breaks. ESC and the C1 controls
// can spell the end of a bracketed paste; the terminal driver turns others (Ctrl+C, Ctrl+D,
// Ctrl+Z and whatever stty sets) into signals that end it as well.
[[nodiscard]] QString withoutControlCharacters(const QString& text);
// The lines joined with single spaces, without blank lines or a shell's line continuations.
[[nodiscard]] QString asOneLine(const QString& text);
[[nodiscard]] bool hasLineBreak(const QString& text);
// The start of the text for display, with a visible symbol for each control character and
// \u{...}, the Unicode number, for each hidden one.
[[nodiscard]] QString preview(const QString& text);

} // namespace paste_guard
} // namespace faifocode
