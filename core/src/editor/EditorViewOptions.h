#pragma once

class QSettings;

namespace faifocode {

struct EditorViewOptions final {
    static constexpr int minimumTabWidth = 1;
    static constexpr int maximumTabWidth = 16;
    static constexpr int minimumRulerColumn = 1;
    static constexpr int maximumRulerColumn = 400;
    static constexpr int minimumZoom = -10;
    static constexpr int maximumZoom = 20;

    bool wordWrap{false};
    bool showWhitespace{false};
    bool indentGuides{true};
    bool showRuler{false};
    int rulerColumn{100};
    bool codeFolding{true};
    bool autoCloseBrackets{true};
    bool autoIndent{true};
    bool wordCompletion{true};
    bool highlightSelectionMatches{true};
    // Before a manual save; an automatic save leaves the text as typed.
    bool trimTrailingWhitespaceOnSave{false};
    bool insertFinalNewline{false};
    // Saves titled files a moment after the last edit.
    bool autoSave{false};
    // Quitting keeps unsaved tabs, untitled ones too, and reopens them with their changes.
    bool hotExit{true};
    // A file opened from the Explorer with one click replaces the last one until edited.
    bool previewTabs{true};
    bool useTabs{false};
    int tabWidth{4};
    int zoom{0};

    [[nodiscard]] static EditorViewOptions load();
    [[nodiscard]] static EditorViewOptions load(const QSettings& settings);
    void save() const;
    void save(QSettings& settings) const;

    [[nodiscard]] EditorViewOptions normalized() const;

    bool operator==(const EditorViewOptions&) const = default;
};

} // namespace faifocode
