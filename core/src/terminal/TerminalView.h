#pragma once

#include "terminal/TerminalMarks.h"
#include "ui/Theme.h"

#include <QAbstractScrollArea>
#include <QColor>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QVector>

#include <vterm.h>

#include <optional>
#include <utility>

class QContextMenuEvent;
class QFocusEvent;
class QInputMethodEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QPainter;
class QPaintEvent;
class QPainter;
class QResizeEvent;
class QTimer;
class QWheelEvent;
class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

class TerminalLinkPointer;
class TerminalSession;
struct ColorScheme;
enum class TerminalCursorShape;

class TerminalView final : public QAbstractScrollArea {
    Q_OBJECT

  public:
    explicit TerminalView(TerminalSession& session, QWidget* parent = nullptr);
    ~TerminalView() override;

    void applyTheme(const ThemePalette& palette);
    void applyColorScheme(const ColorScheme& scheme);
    // An empty family, or one this system does not have, uses the platform's fixed-pitch font.
    // The grid and the PTY take the new cell size at once.
    void setTypography(int fontSizePixels, int lineHeightPixels, const QString& fontFamily = {});
    // A blinking block until this is called.
    void setCursorStyle(TerminalCursorShape shape, bool blink);
    void start(const QString& workingDirectory);
    bool restart();
    // Pastes the clipboard, after a question when the text is risky (PasteGuard).
    void pasteClipboard();
    void copySelection();
    void selectAll();
    void clearSelection();
    void clearScrollback();
    void openSearch();

    // Marks and bookmarks (TerminalViewMarks.cpp). They act on the selected lines, else on the
    // line the context menu was opened on, the one last jumped to, or the cursor's. The
    // alternate screen has none.
    void markLine();
    void unmarkLine();
    void insertBookmark(const QString& name = {});
    void insertNamedBookmark();
    void jumpToMark(TerminalMarkKind kind, bool backwards);
    void jumpToLine(qint64 line);
    void selectBetweenMarks();
    void clearToPreviousMark();
    [[nodiscard]] QList<TerminalMark> bookmarks() const;
    // The bookmark's name, else the text of its line.
    [[nodiscard]] QString bookmarkTitle(const TerminalMark& bookmark) const;
    // Whether Return marks the line it is pressed on: one saved setting for every terminal.
    [[nodiscard]] static bool automaticallyMarksPromptLines();
    static void setAutomaticallyMarksPromptLines(bool automatic);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QString visibleText() const;
    [[nodiscard]] QString selectedText() const;
    [[nodiscard]] bool hasSelection() const noexcept;

  signals:
    void titleChanged(const QString& title);
    void statusMessageRequested(const QString& message);
    // A click on a link to a file that may open. `line` and `column` are 0 when it names none.
    void fileLinkActivated(const QString& path, int line, int column);

  protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    // Tab and Shift+Tab belong to the shell (completion, reverse menus), not to focus
    // navigation; only the search bar moves focus with them.
    bool focusNextPrevChild(bool next) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

  private:
    struct CellPosition final {
        int row{0};
        int column{0};
    };

    struct SearchMatch final {
        int row{0};
        int firstColumn{0};
        int lastColumn{0};
    };

    void setUpSearch();
    void setUpLinks();
    void requestRender();
    void updateGeometryFromViewport();
    void updateScrollBar(bool preserveBottom);
    // Blinks only a cursor that can be seen, so an idle terminal without focus never repaints.
    void updateCursorBlink();
    void paintCursor(QPainter& painter, const QRect& cell) const;
    void updateSearchGeometry();
    void rebuildSearchMatches();
    void activateSearchMatch(int index);
    void findNext(bool backwards);
    void closeSearch();
    void markPromptLine();
    void addMark(const TerminalMark& mark);
    void paintMarks(QPainter& painter) const;
    void paintBookmark(QPainter& painter, const TerminalMark& bookmark, const QRectF& line) const;
    [[nodiscard]] qint64 topLine() const;
    [[nodiscard]] bool jumpedLineIsCurrent() const;
    [[nodiscard]] std::pair<qint64, qint64> linesToMark() const;
    void adjustSelectionForTrimmedHistory(int lineCount);
    [[nodiscard]] VTermModifier modifiersFor(QKeyEvent* event) const;
    [[nodiscard]] VTermModifier modifiersFor(Qt::KeyboardModifiers modifiers) const;
    [[nodiscard]] QColor colorFor(VTermColor color, bool foreground) const;
    [[nodiscard]] VTermScreenCell cellAtVisiblePosition(int displayRow, int column) const;
    [[nodiscard]] int historyOffset() const;
    // The row of the viewport the shell's cursor is on, which scrolling back moves past the end.
    [[nodiscard]] int cursorDisplayRow() const;
    [[nodiscard]] bool cursorInView() const;
    [[nodiscard]] CellPosition positionForPoint(const QPoint& point) const;
    [[nodiscard]] CellPosition viewportPositionForPoint(const QPoint& point) const;
    [[nodiscard]] bool cellIsSelected(int absoluteRow, int column) const;
    [[nodiscard]] int searchMatchAt(int absoluteRow, int column) const;
    [[nodiscard]] static bool positionLess(CellPosition left, CellPosition right) noexcept;
    // A key, click or paste that may move the shell cursor ends the text an IME may rewrite.
    void forgetTypedText();
    void paste(const QString& text);
    void askThenPaste(const QString& text, bool runsLines, int lineLimit);

    TerminalSession& session_;
    int cellWidth_{8};
    int cellHeight_{17};
    int lineHeightPixels_{20};
    int leftPadding_{10};
    int topPadding_{8};
    TerminalCursorShape cursorShape_;
    bool cursorBlink_{true};
    bool cursorBlinkOn_{true};
    QColor foreground_;
    QColor background_;
    QColor cursorColor_;
    QColor selectionColor_;
    QColor searchColor_;
    QColor currentSearchColor_;
    QString preeditText_;
    int preeditCursor_{0};
    // Text typed since the last key that may move the shell's cursor. Input methods read it as
    // the text before the cursor and replace part of it (Vietnamese tone marks rewrite the
    // current word), which the view turns into backspaces followed by the new text.
    QString typedText_;
    QTimer* cursorTimer_{nullptr};
    QTimer* renderTimer_{nullptr};
    QTimer* searchTimer_{nullptr};
    bool renderPending_{false};
    bool selecting_{false};
    bool selectionActive_{false};
    CellPosition selectionAnchor_;
    CellPosition selectionHead_;
    // The line last jumped to, which stays the current one until the view scrolls or the user
    // types, and the first line the view showed then.
    std::optional<qint64> jumpedLine_;
    qint64 jumpedTopLine_{0};
    std::optional<qint64> contextLine_;
    QPointer<faifo::Dialog> pasteQuestion_;
    TerminalLinkPointer* links_{nullptr};
    QWidget* searchBar_{nullptr};
    QLineEdit* searchEdit_{nullptr};
    QLabel* searchStatus_{nullptr};
    QVector<SearchMatch> searchMatches_;
    int currentSearchMatch_{-1};
};

} // namespace faifocode
