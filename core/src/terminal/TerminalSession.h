#pragma once

#include "terminal/PtyProcess.h"
#include "terminal/TerminalCommandBlock.h"
#include "terminal/TerminalCommandLog.h"
#include "terminal/TerminalHyperlinks.h"
#include "terminal/TerminalLineMap.h"
#include "terminal/TerminalLinkFinder.h"
#include "terminal/TerminalMarks.h"
#include "terminal/TerminalOsc.h"
#include "terminal/TerminalText.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

#include <memory>
#include <optional>

#include <vterm.h>

class QTimer;

namespace faifocode {

// A line as it was printed, joined from the rows it wraps over, with the cell of each UTF-16 unit.
struct TerminalWrappedLine final {
    QString text;
    QVector<int> rows;
    QVector<int> columns;
    QVector<qsizetype> rowStarts; // Where each row begins in the text.

    // The unit shown at a cell; -1 when there is none.
    [[nodiscard]] qsizetype indexAt(int row, int column) const;
};

// Text that a program linked with OSC 8.
struct TerminalHyperlink final {
    QString target;
    bool printedHere{true}; // Not while the shell was on another computer.
    QVector<TerminalCellRange> cells;
};

// Widgets-independent terminal state. It owns the PTY and the VT parser while
// widgets remain responsible only for presentation and user interaction.
class TerminalSession final : public QObject {
    Q_OBJECT

  public:
    // Without a backend, a shell of this computer.
    explicit TerminalSession(QObject* parent = nullptr, std::unique_ptr<PtyBackend> backend = {});
    ~TerminalSession() override;

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] bool isOpening() const noexcept;
    // Whether what is typed now reaches a program that has shown all of its output: the terminal
    // runs, is connected and is not reading old output. The same as isRunning() for a terminal of
    // this computer.
    [[nodiscard]] bool takesInput() const noexcept;
    [[nodiscard]] QString shellPath() const;
    // The other machine the shell runs on; empty for this computer. While it is set, no path or
    // process the terminal names may be used here (PtyBackend::machineName).
    [[nodiscard]] QString machineName() const;
    // The device the shell runs on, such as /dev/ttys012; empty when no shell runs.
    [[nodiscard]] QString terminalDevice() const;
    [[nodiscard]] int rows() const noexcept;
    [[nodiscard]] int columns() const noexcept;
    [[nodiscard]] int historyLineCount() const noexcept;
    [[nodiscard]] int contentLineCount() const noexcept;
    [[nodiscard]] bool alternateScreen() const noexcept;
    [[nodiscard]] bool synchronizedOutput() const noexcept;
    // Output was read that contentChanged has not announced yet, so the grid and the cursor are
    // ahead of what a view shows.
    [[nodiscard]] bool hasUnannouncedOutput() const noexcept { return contentChangePending_; }
    [[nodiscard]] bool mouseTrackingEnabled() const noexcept;
    [[nodiscard]] VTermPos cursorPosition() const noexcept;
    [[nodiscard]] bool cursorVisible() const noexcept;

    // What the next start() or restart() runs.
    void setLaunch(const TerminalLaunch& launch);
    // How many lines are kept above the screen. Lowering it drops the oldest lines at once.
    void setScrollbackLimit(int lines);
    bool start(const QString& workingDirectory);
    bool restart();
    void stop();
    // The widget goes away; see PtyBackend::detach.
    void detach();
    void resizeTerminal(int rows, int columns);
    void reset();
    void clearScrollback();

    void sendKey(VTermKey key, VTermModifier modifiers);
    void sendCodepoint(uint character, VTermModifier modifiers);
    void sendBytes(const QByteArray& bytes);
    // Sends the text as a paste, always without its control characters (PasteGuard). It does not
    // ask; TerminalView does that for text the user pastes.
    void sendPaste(const QString& text);
    // Whether the program has enabled bracketed paste (DECSET 2004).
    [[nodiscard]] bool bracketedPasteEnabled();
    void sendMouseMove(int row, int column, VTermModifier modifiers);
    void sendMouseButton(int button, bool pressed, VTermModifier modifiers);
    void setFocused(bool focused);

    // Accepting terminal output is public so a future host can feed replayed or
    // remote bytes without putting transport concerns in the widgets layer.
    void feedOutput(const QByteArray& bytes);

    [[nodiscard]] VTermScreenCell cellAt(int absoluteRow, int column) const;
    // Empty for a blank cell and for the right half of a double-width character.
    [[nodiscard]] QString textForCell(const VTermScreenCell& cell) const;
    // Whether the character in cell also takes the next cell.
    [[nodiscard]] static bool isWide(const VTermScreenCell& cell) noexcept;
    // The text of a range of cells, both ends included, with a space for each blank one. A range
    // that starts on the right half of a double-width character includes that character. columns,
    // when given, receives the column each UTF-16 unit of the text came from.
    [[nodiscard]] QString textInColumns(int absoluteRow, int firstColumn, int lastColumn,
                                        QVector<int>* columns = nullptr) const;
    [[nodiscard]] QString lineText(int absoluteRow, bool trimTrailing = true) const;
    // The text of rows as it was printed: a line that wraps over several rows is one line, spaces
    // at the end of lines are left out, and a row of the scrollback that is wider than the window
    // is read to its end. Both ends are included; a negative lastColumn is the end of the row.
    [[nodiscard]] QString printedText(int firstRow, int firstColumn, int lastRow,
                                      int lastColumn) const;
    // Whether the row continues the wrapped line above it.
    [[nodiscard]] bool rowContinues(int absoluteRow) const;

    [[nodiscard]] TerminalWrappedLine wrappedLineAt(int absoluteRow) const;
    // The target is program output: open one only through TerminalLinkPolicy.
    [[nodiscard]] std::optional<TerminalHyperlink> hyperlinkAt(int absoluteRow, int column) const;

    // What the shell's marks (OSC 133 and OSC 7) say; see docs/architecture.md. They are program
    // output: show them, but never run, open or send something only because of them.
    //
    // The shell's directory: the one it was started in until it names one, and empty while it is
    // on another computer. The path is not checked.
    [[nodiscard]] QString currentDirectory() const;
    // The commands still in the scrollback, oldest first. Empty when the shell prints no marks.
    [[nodiscard]] QVector<TerminalCommand> commands() const;
    // TerminalSessionCommands.cpp. Each finds nothing while the alternate screen shows.
    [[nodiscard]] QVector<TerminalCommand> commandsInRows(int firstRow, int lastRow) const;
    // The last command that starts at `line` or above it.
    [[nodiscard]] std::optional<TerminalCommand> commandBefore(qint64 line) const;
    // The command whose prompt or output has `line`; the later one when two share it.
    [[nodiscard]] std::optional<TerminalCommand> commandAtLine(qint64 line) const;
    // Empty once the command left the scrollback.
    [[nodiscard]] std::optional<TerminalCommand> command(quint64 id) const;
    // A command with the text of its output, for the clipboard or a host.
    [[nodiscard]] std::optional<TerminalCommandBlock> commandBlock(quint64 id) const;
    [[nodiscard]] bool commandIsRunning() const noexcept { return commands_.isRunning(); }
    // Whether the shell reads line breaks in a paste as text. False when bracketed paste is off,
    // and when it was on before the prompt: then a program turned it on, not the shell.
    [[nodiscard]] bool promptKeepsLineBreaks();

    // A line keeps its id while output scrolls it, until linesMoved says otherwise. Remember ids
    // instead of rows, and apply the map of every linesMoved to them. Both return -1 for a line
    // that is not kept, and for every line while the alternate screen shows.
    [[nodiscard]] qint64 lineAt(int absoluteRow) const;
    [[nodiscard]] int rowOfLine(qint64 line) const;
    // The line the cursor is on, from its first row when it wraps. Empty on the alternate screen.
    [[nodiscard]] std::optional<qint64> currentLine() const;
    // Removes `line` and what follows it up to the cursor's line, which moves up to its place.
    bool removeLinesBeforeCursor(qint64 line);
    // The user's marks and bookmarks. The session keeps their lines up to date.
    [[nodiscard]] TerminalMarks& marks() noexcept;

    // The scrollback and the primary screen, also while a full-screen program shows the other one.
    // The oldest lines are left out so that it takes at most about `maximumBytes` as JSON.
    [[nodiscard]] TerminalText savedText(qsizetype maximumBytes) const;
    // Prints saved text and `divider` below it on a new terminal, before start(). It is only text:
    // control characters are dropped and no command is recorded. A line wider than the terminal
    // wraps, and its marks follow it.
    void restoreText(const TerminalText& saved, const QString& divider);
    // Another number whenever savedText() may have changed. Output only counts it up.
    [[nodiscard]] quint64 textRevision() const noexcept { return textRevision_; }

    void setDefaultColors(int foregroundRed, int foregroundGreen, int foregroundBlue,
                          int backgroundRed, int backgroundGreen, int backgroundBlue);
    // One of the 16 ANSI colours (0-15). Cells keep the index, so the next paint of existing
    // output uses the new colour. Does not emit contentChanged; setDefaultColors does.
    void setAnsiColor(int index, int red, int green, int blue);
    void convertColorToRgb(VTermColor& color) const;

  signals:
    void inputGenerated(const QByteArray& bytes);
    void outputReceived(const QByteArray& bytes);
    void contentChanged();
    void historyTrimmed(int lineCount);
    void alternateScreenChanged(bool enabled);
    void titleChanged(const QString& title);
    void sizeChanged(int rows, int columns);
    void bellRequested();
    void statusMessageRequested(const QString& message);
    void started();
    void exited(int exitCode);
    // Only from a backend of another machine; see PtyBackend.
    void opening();
    void failed(const QString& message);
    void connectionLost();
    void connectionRestored();
    // These four come after a whole piece of output was read, so slots may use the session.
    void currentDirectoryChanged(const QString& directory);
    void commandsChanged();
    void commandFinished(const faifocode::TerminalCommand& command);
    void linesMoved(const faifocode::TerminalLineMap& map);
    // The user or a program (ED 3, as clear(1) sends it) deleted lines, so no copy may keep them.
    // Also sent when there was no scrollback to delete.
    void scrollbackCleared();

  private:
    static void outputCallback(const char* bytes, size_t length, void* user);
    static int damageCallback(VTermRect rect, void* user);
    static int moveRectCallback(VTermRect destination, VTermRect source, void* user);
    static int cursorCallback(VTermPos position, VTermPos oldPosition, int visible, void* user);
    static int propertyCallback(VTermProp property, VTermValue* value, void* user);
    static int bellCallback(void* user);
    static int resizeCallback(int rows, int columns, void* user);
    static int scrollbackPushCallback(int columns, const VTermScreenCell* cells, void* user);
    static int scrollbackPopCallback(int columns, VTermScreenCell* cells, void* user);
    static int scrollbackClearCallback(void* user);
    static int oscCallback(int command, VTermStringFragment fragment, void* user);

    // A row above the screen, as wide as the screen was then.
    struct HistoryRow final {
        QVector<VTermScreenCell> cells;
        bool wraps{false}; // The next row continues its line.
    };

    void trimHistory();
    void trackSynchronizedOutput(const QByteArray& bytes);
    void emitContentChangedWhenReady();
    // reset() without telling that the content changed.
    void clearTerminal();

    // TerminalSessionReplay.cpp
    void readReplay(const QByteArray& bytes, const faifocode::PtyReplay& piece);
    void endReplay();
    void startOver();
    void setParserGrid(int rows, int columns);
    // Whether the output is one that was read before, perhaps by another window: its bells have
    // rung, its commands were announced, and when they ran is not known.
    [[nodiscard]] bool readsFromStart() const { return replay_ && replay_->fromStart; }

    // TerminalSessionHistory.cpp
    [[nodiscard]] bool fitsScreen(const HistoryRow& row, int columns) const;
    [[nodiscard]] bool primaryRowContinues(int absoluteRow) const;
    // `columns` gets the column of each character.
    [[nodiscard]] QString printedRow(int absoluteRow, int firstColumn, int lastColumn, bool wraps,
                                     QVector<int>* columns = nullptr) const;

    // TerminalSessionCommands.cpp
    [[nodiscard]] TerminalCommandLog::Position outputEnd() const;
    void markCommands();

    // TerminalSessionLines.cpp
    void noteMovedLines(const TerminalLineMap& map);

    // TerminalSessionMarks.cpp
    void forgetHistory();
    void readPromptMark(const TerminalPromptMark& mark);
    void noteErasedScreen(const VTermRect& damage);
    void resizeScreen();
    void resetMarks();
    void closeRunningCommand();
    void abandonRunningCommand();
    void emitMarkChanges();
    [[nodiscard]] qint64 firstScreenLine() const { return firstLine_ + history_.size(); }
    [[nodiscard]] TerminalCommandLog::Position cursorLine() const;
    [[nodiscard]] TerminalLineMap::Screen primaryScreen() const;
    [[nodiscard]] QString typedCommand(TerminalCommandLog::Position end) const;
    [[nodiscard]] TerminalCommand describe(const TerminalCommandLog::Record& record) const;

    // TerminalSessionLinks.cpp
    void readHyperlink(const QByteArray& text, bool truncated);
    void endHyperlink();
    [[nodiscard]] TerminalHyperlinkLog& shownHyperlinks();
    [[nodiscard]] int rowOfHyperlinkLine(qint64 line) const;
    [[nodiscard]] QVector<TerminalCellRange>
    cellsBetween(const TerminalHyperlinkLog::Position& first,
                 const TerminalHyperlinkLog::Position& last) const;
    [[nodiscard]] QString textBetween(const TerminalHyperlinkLog::Position& first,
                                      const TerminalHyperlinkLog::Position& last) const;

    PtyProcess process_;
    VTerm* terminal_{nullptr};
    VTermScreen* screen_{nullptr};
    QVector<HistoryRow> history_;
    TerminalMarks marks_;
    bool keepScrolledRows_{true};
    int scrollbackLimit_{5000};
    int rows_{24};
    int columns_{80};
    VTermPos cursor_{0, 0};
    bool cursorVisible_{true};
    bool alternateScreen_{false};
    int mouseMode_{VTERM_PROP_MOUSE_NONE};
    QByteArray pendingTitle_;
    bool titleTooLong_{false};
    QString workingDirectory_;
    QTimer* synchronizedOutputTimer_{nullptr};
    bool synchronizedOutput_{false};
    bool contentChangePending_{false};
    QByteArray synchronizedOutputScan_;

    qint64 firstLine_{0}; // Id of row 0
    TerminalOscReader osc_;
    TerminalCommandLog commands_;
    TerminalHyperlinkLog hyperlinks_;
    TerminalHyperlinkLog alternateHyperlinks_;
    quint64 lastMarkedCommand_{0};
    bool pasteModeLeftOn_{false}; // Bracketed paste was on when the last command ended.
    std::optional<QString> reportedDirectory_;
    QString announcedDirectory_;
    QVector<TerminalLineMap> movedLines_;
    bool resizing_{false};
    QVector<bool> continuationBeforeResize_; // Of each row, during a resize
    bool scrollbackCleared_{false};          // Not announced yet.
    quint64 textRevision_{0};
    // Rows libvterm moved to and from the history since they were last read, by a resize or by
    // the move it reports next.
    int pushedRows_{0};
    QVector<bool> poppedRows_; // Whether each wraps

    struct Replay final {
        bool fromStart{false};
        // The view's size. rows_ and columns_ are those of the output being read.
        int rows{0};
        int columns{0};
        bool bell{false}; // One rang in it
    };
    std::optional<Replay> replay_; // From the first replayed piece until replayEnded
    bool connected_{true};         // False between connectionLost and connectionRestored

    // While set, what libvterm would send is stored here instead.
    QByteArray* capturedOutput_{nullptr};
};

} // namespace faifocode
