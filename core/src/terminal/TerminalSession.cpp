#include "terminal/TerminalSession.h"

#include "terminal/PasteGuard.h"

#include <QDir>
#include <QTimer>

#include <algorithm>
#include <cstring>
#include <utility>

namespace faifocode {
namespace {

// libvterm's chars[0] for the right half of a double-width character. It is no codepoint: read
// as one it becomes U+FFFD.
constexpr uint32_t rightHalfMark = static_cast<uint32_t>(-1);
// The lowest codepoint libvterm gives two columns.
constexpr uint32_t firstWideCodepoint = 0x1100;

} // namespace

TerminalSession::TerminalSession(QObject* parent, std::unique_ptr<PtyBackend> backend)
    : QObject(parent), process_(nullptr, std::move(backend)), terminal_(vterm_new(24, 80)),
      screen_(vterm_obtain_screen(terminal_)), synchronizedOutputTimer_(new QTimer(this)) {
    static const VTermScreenCallbacks callbacks = {
        &TerminalSession::damageCallback,
        &TerminalSession::moveRectCallback,
        &TerminalSession::cursorCallback,
        &TerminalSession::propertyCallback,
        &TerminalSession::bellCallback,
        &TerminalSession::resizeCallback,
        &TerminalSession::scrollbackPushCallback,
        &TerminalSession::scrollbackPopCallback,
        &TerminalSession::scrollbackClearCallback,
    };
    static const VTermStateFallbacks fallbacks = {
        nullptr, nullptr, &TerminalSession::oscCallback, nullptr, nullptr, nullptr, nullptr,
    };

    vterm_set_utf8(terminal_, 1);
    vterm_output_set_callback(terminal_, &TerminalSession::outputCallback, this);
    vterm_screen_set_callbacks(screen_, &callbacks, this);
    vterm_screen_set_unrecognised_fallbacks(screen_, &fallbacks, this);
    vterm_screen_set_damage_merge(screen_, VTERM_DAMAGE_ROW);
    vterm_screen_enable_altscreen(screen_, 1);
    vterm_screen_enable_reflow(screen_, true);
    vterm_screen_reset(screen_, 1);

    synchronizedOutputTimer_->setSingleShot(true);
    synchronizedOutputTimer_->setInterval(120);
    connect(synchronizedOutputTimer_, &QTimer::timeout, this, [this] {
        synchronizedOutput_ = false;
        synchronizedOutputScan_.clear();
        emitContentChangedWhenReady();
    });

    connect(&marks_, &TerminalMarks::changed, this, [this] { ++textRevision_; });
    connect(&process_, &PtyProcess::outputReceived, this, [this](const QByteArray& bytes) {
        emit outputReceived(bytes);
        feedOutput(bytes);
    });
    connect(&process_, &PtyProcess::replayReceived, this, &TerminalSession::readReplay);
    connect(&process_, &PtyProcess::replayEnded, this, [this] {
        const bool bell = replay_ && replay_->bell;
        endReplay();
        if (bell)
            emit bellRequested();
    });
    connect(&process_, &PtyProcess::errorOccurred, this, &TerminalSession::statusMessageRequested);
    connect(&process_, &PtyProcess::messageRequested, this,
            &TerminalSession::statusMessageRequested);
    connect(&process_, &PtyProcess::opening, this, &TerminalSession::opening);
    connect(&process_, &PtyProcess::failed, this, [this](const QString& message) {
        endReplay();
        abandonRunningCommand();
        emit failed(message);
    });
    connect(&process_, &PtyProcess::connectionLost, this, [this] {
        connected_ = false;
        emit connectionLost();
    });
    connect(&process_, &PtyProcess::connectionRestored, this, [this] {
        connected_ = true;
        emit connectionRestored();
    });
    connect(&process_, &PtyProcess::started, this, [this] {
        connected_ = true;
        emit started();
    });
    connect(&process_, &PtyProcess::exited, this, [this](const int exitCode) {
        endReplay();
        emit statusMessageRequested(
            QStringLiteral("Terminal process exited with code %1").arg(exitCode));
        closeRunningCommand();
        emit exited(exitCode);
        emit contentChanged();
    });
}

TerminalSession::~TerminalSession() {
    if (terminal_ != nullptr) {
        vterm_free(terminal_);
    }
}

bool TerminalSession::isRunning() const noexcept { return process_.isRunning(); }

bool TerminalSession::isOpening() const noexcept { return process_.isOpening(); }

bool TerminalSession::takesInput() const noexcept { return isRunning() && connected_ && !replay_; }

QString TerminalSession::shellPath() const { return process_.shellPath(); }

QString TerminalSession::machineName() const { return process_.machineName(); }
QString TerminalSession::terminalDevice() const { return process_.terminalDevice(); }

int TerminalSession::rows() const noexcept { return rows_; }

int TerminalSession::columns() const noexcept { return columns_; }

int TerminalSession::historyLineCount() const noexcept { return history_.size(); }

int TerminalSession::contentLineCount() const noexcept {
    return alternateScreen_ ? rows_ : history_.size() + rows_;
}

bool TerminalSession::alternateScreen() const noexcept { return alternateScreen_; }

bool TerminalSession::synchronizedOutput() const noexcept { return synchronizedOutput_; }

bool TerminalSession::mouseTrackingEnabled() const noexcept {
    return mouseMode_ != VTERM_PROP_MOUSE_NONE;
}

VTermPos TerminalSession::cursorPosition() const noexcept { return cursor_; }

bool TerminalSession::cursorVisible() const noexcept { return cursorVisible_; }

void TerminalSession::setLaunch(const TerminalLaunch& launch) { process_.setLaunch(launch); }

void TerminalSession::setScrollbackLimit(const int lines) {
    scrollbackLimit_ = std::max(0, lines);
    if (history_.size() > scrollbackLimit_) {
        trimHistory();
        emitMarkChanges();
        emit contentChanged();
    }
}

void TerminalSession::trimHistory() {
    const int removed = static_cast<int>(history_.size()) - scrollbackLimit_;
    if (removed <= 0)
        return;
    history_.remove(0, removed);
    firstLine_ += removed;
    emit historyTrimmed(removed);
}

bool TerminalSession::start(const QString& workingDirectory) {
    workingDirectory_ =
        QDir::cleanPath(workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory);
    emitMarkChanges();
    return process_.start(workingDirectory_, rows_, columns_);
}

bool TerminalSession::restart() {
    if (workingDirectory_.isEmpty()) {
        return false;
    }
    stop();
    reset();
    return process_.start(workingDirectory_, rows_, columns_);
}

void TerminalSession::stop() {
    process_.stop();
    endReplay();
}

void TerminalSession::detach() { process_.detach(); }

void TerminalSession::resizeTerminal(const int rows, const int columns) {
    const int nextRows = std::max(2, rows);
    const int nextColumns = std::max(2, columns);
    if (replay_) {
        // The program gets the size now, the parser once it has read the old output.
        if (nextRows != replay_->rows || nextColumns != replay_->columns) {
            replay_->rows = nextRows;
            replay_->columns = nextColumns;
            process_.resizeTerminal(nextRows, nextColumns);
        }
        return;
    }
    if (nextRows == rows_ && nextColumns == columns_) {
        return;
    }
    rows_ = nextRows;
    columns_ = nextColumns;
    resizeScreen();
    process_.resizeTerminal(rows_, columns_);
    emit sizeChanged(rows_, columns_);
    emit contentChanged();
}

void TerminalSession::reset() {
    clearTerminal();
    emit contentChanged();
}

void TerminalSession::clearTerminal() {
    synchronizedOutputTimer_->stop();
    synchronizedOutput_ = false;
    contentChangePending_ = false;
    synchronizedOutputScan_.clear();
    forgetHistory();
    pendingTitle_.clear();
    cursor_ = VTermPos{0, 0};
    cursorVisible_ = true;
    alternateScreen_ = false;
    mouseMode_ = VTERM_PROP_MOUSE_NONE;
    vterm_screen_reset(screen_, 1);
    resetMarks();
}

void TerminalSession::clearScrollback() {
    forgetHistory();
    emitMarkChanges();
    emit contentChanged();
}

void TerminalSession::sendKey(const VTermKey key, const VTermModifier modifiers) {
    vterm_keyboard_key(terminal_, key, modifiers);
}

void TerminalSession::sendCodepoint(const uint character, const VTermModifier modifiers) {
    vterm_keyboard_unichar(terminal_, character, modifiers);
}

void TerminalSession::sendBytes(const QByteArray& bytes) {
    if (bytes.isEmpty()) {
        return;
    }
    emit inputGenerated(bytes);
    process_.send(bytes);
}

void TerminalSession::sendPaste(const QString& text) {
    const QString safe = paste_guard::withoutControlCharacters(text);
    if (safe.isEmpty()) {
        return;
    }
    // One write, which a backend takes or refuses whole. Without its end marker, the shell would
    // take every later key as pasted text.
    QByteArray paste;
    QByteArray* const captured = std::exchange(capturedOutput_, &paste);
    vterm_keyboard_start_paste(terminal_);
    paste += safe.toUtf8();
    vterm_keyboard_end_paste(terminal_);
    capturedOutput_ = captured;
    sendBytes(paste);
}

bool TerminalSession::bracketedPasteEnabled() {
    // libvterm keeps the mode to itself, but opens a paste with a marker only when it is on.
    QByteArray marker;
    QByteArray* const captured = std::exchange(capturedOutput_, &marker);
    vterm_keyboard_start_paste(terminal_);
    capturedOutput_ = captured;
    return !marker.isEmpty();
}

void TerminalSession::sendMouseMove(const int row, const int column,
                                    const VTermModifier modifiers) {
    if (mouseTrackingEnabled()) {
        vterm_mouse_move(terminal_, std::clamp(row, 0, rows_ - 1),
                         std::clamp(column, 0, columns_ - 1), modifiers);
    }
}

void TerminalSession::sendMouseButton(const int button, const bool pressed,
                                      const VTermModifier modifiers) {
    if (mouseTrackingEnabled()) {
        vterm_mouse_button(terminal_, button, pressed, modifiers);
    }
}

void TerminalSession::setFocused(const bool focused) {
    if (focused) {
        vterm_state_focus_in(vterm_obtain_state(terminal_));
    } else {
        vterm_state_focus_out(vterm_obtain_state(terminal_));
    }
}

void TerminalSession::feedOutput(const QByteArray& bytes) {
    if (bytes.isEmpty()) {
        return;
    }
    ++textRevision_;
    trackSynchronizedOutput(bytes);
    // Nobody waits for the parser's answers to old output any more. Only they are held back: what
    // the user types meanwhile is sent.
    QByteArray unsent;
    QByteArray* const captured =
        std::exchange(capturedOutput_, replay_ ? &unsent : capturedOutput_);
    vterm_input_write(terminal_, bytes.constData(), static_cast<size_t>(bytes.size()));
    capturedOutput_ = captured;
    vterm_screen_flush_damage(screen_);
    emitMarkChanges();
    contentChangePending_ = true;
    emitContentChangedWhenReady();
}

VTermScreenCell TerminalSession::cellAt(const int absoluteRow, const int column) const {
    VTermScreenCell cell{};
    cell.fg.type = VTERM_COLOR_DEFAULT_FG;
    cell.bg.type = VTERM_COLOR_DEFAULT_BG;
    if (absoluteRow < 0 || column < 0 || column >= columns_) {
        return cell;
    }
    if (!alternateScreen_ && absoluteRow < history_.size()) {
        const QVector<VTermScreenCell>& line = history_.at(absoluteRow);
        return column < line.size() ? line.at(column) : cell;
    }
    const int screenRow = alternateScreen_ ? absoluteRow : absoluteRow - history_.size();
    if (screenRow >= 0 && screenRow < rows_) {
        vterm_screen_get_cell(screen_, VTermPos{screenRow, column}, &cell);
    }
    return cell;
}

QString TerminalSession::textForCell(const VTermScreenCell& cell) const {
    if (cell.chars[0] == rightHalfMark) {
        return {};
    }
    int length = 0;
    while (length < VTERM_MAX_CHARS_PER_CELL && cell.chars[length] != 0U) {
        ++length;
    }
    return length == 0 ? QString()
                       : QString::fromUcs4(reinterpret_cast<const char32_t*>(cell.chars), length);
}

bool TerminalSession::isWide(const VTermScreenCell& cell) noexcept {
    // libvterm reports the width from the mark in the next cell, and leaves that mark behind when
    // only the left half is overwritten or erased; the right cell is then a blank.
    return cell.width == 2 && cell.chars[0] >= firstWideCodepoint && cell.chars[0] != rightHalfMark;
}

QString TerminalSession::textInColumns(const int absoluteRow, const int firstColumn,
                                       const int lastColumn, QVector<int>* columns) const {
    if (columns != nullptr) {
        columns->clear();
    }
    int column = std::max(0, firstColumn);
    if (column > 0 && isWide(cellAt(absoluteRow, column - 1))) {
        --column;
    }
    QString text;
    const int end = std::min(lastColumn, columns_ - 1);
    while (column <= end) {
        const VTermScreenCell cell = cellAt(absoluteRow, column);
        const QString cellText = textForCell(cell);
        text.append(cellText.isEmpty() ? QStringLiteral(" ") : cellText);
        if (columns != nullptr) {
            columns->resize(text.size(), column);
        }
        column += isWide(cell) ? 2 : 1;
    }
    return text;
}

QString TerminalSession::lineText(const int absoluteRow, const bool trimTrailing) const {
    QString line = textInColumns(absoluteRow, 0, columns_ - 1);
    if (trimTrailing) {
        while (line.endsWith(QLatin1Char(' '))) {
            line.chop(1);
        }
    }
    return line;
}

void TerminalSession::setDefaultColors(const int foregroundRed, const int foregroundGreen,
                                       const int foregroundBlue, const int backgroundRed,
                                       const int backgroundGreen, const int backgroundBlue) {
    VTermColor foreground;
    VTermColor background;
    vterm_color_rgb(&foreground, static_cast<uint8_t>(foregroundRed),
                    static_cast<uint8_t>(foregroundGreen), static_cast<uint8_t>(foregroundBlue));
    vterm_color_rgb(&background, static_cast<uint8_t>(backgroundRed),
                    static_cast<uint8_t>(backgroundGreen), static_cast<uint8_t>(backgroundBlue));
    vterm_screen_set_default_colors(screen_, &foreground, &background);
    emit contentChanged();
}

void TerminalSession::setAnsiColor(const int index, const int red, const int green,
                                   const int blue) {
    if (index < 0 || index > 15) {
        return;
    }
    VTermColor color;
    vterm_color_rgb(&color, static_cast<uint8_t>(red), static_cast<uint8_t>(green),
                    static_cast<uint8_t>(blue));
    vterm_state_set_palette_color(vterm_obtain_state(terminal_), index, &color);
}

void TerminalSession::convertColorToRgb(VTermColor& color) const {
    vterm_screen_convert_color_to_rgb(screen_, &color);
}

void TerminalSession::outputCallback(const char* bytes, const size_t length, void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (session->capturedOutput_ != nullptr) {
        session->capturedOutput_->append(bytes, static_cast<qsizetype>(length));
        return;
    }
    const QByteArray output(bytes, static_cast<qsizetype>(length));
    emit session->inputGenerated(output);
    session->process_.send(output);
}

int TerminalSession::damageCallback(const VTermRect rect, void* user) {
    static_cast<TerminalSession*>(user)->noteErasedScreen(rect);
    return 1;
}

int TerminalSession::cursorCallback(const VTermPos position, VTermPos, const int visible,
                                    void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    session->cursor_ = position;
    session->cursorVisible_ = visible != 0;
    return 1;
}

int TerminalSession::propertyCallback(const VTermProp property, VTermValue* value, void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (property == VTERM_PROP_ALTSCREEN) {
        const bool enabled = value->boolean != 0;
        if (session->alternateScreen_ != enabled) {
            session->alternateScreen_ = enabled;
            emit session->alternateScreenChanged(enabled);
        }
    } else if (property == VTERM_PROP_CURSORVISIBLE) {
        session->cursorVisible_ = value->boolean != 0;
    } else if (property == VTERM_PROP_MOUSE) {
        session->mouseMode_ = value->number;
    } else if (property == VTERM_PROP_TITLE) {
        const VTermStringFragment fragment = value->string;
        if (fragment.initial) {
            session->pendingTitle_.clear();
        }
        session->pendingTitle_.append(
            QString::fromUtf8(fragment.str, static_cast<qsizetype>(fragment.len)));
        if (fragment.final) {
            emit session->titleChanged(session->pendingTitle_);
        }
    }
    return 1;
}

int TerminalSession::bellCallback(void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    // Missed output may have rung many times; it rings once, when it was read.
    if (!session->replay_)
        emit session->bellRequested();
    else if (!session->replay_->fromStart)
        session->replay_->bell = true;
    return 1;
}

int TerminalSession::resizeCallback(int, int, void*) { return 1; }

int TerminalSession::scrollbackPushCallback(const int columns, const VTermScreenCell* cells,
                                            void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (!session->keepScrolledRows_) {
        return 1;
    }
    QVector<VTermScreenCell> line(columns);
    std::memcpy(line.data(), cells, static_cast<size_t>(columns) * sizeof(VTermScreenCell));
    session->history_.append(std::move(line));
    ++session->pushedRows_;
    session->trimHistory();
    return 1;
}

int TerminalSession::scrollbackPopCallback(const int columns, VTermScreenCell* cells, void* user) {
    auto* session = static_cast<TerminalSession*>(user);
    if (session->history_.isEmpty()) {
        return 0;
    }
    const QVector<VTermScreenCell> line = session->history_.takeLast();
    ++session->poppedRows_;
    const int kept = std::min(columns, static_cast<int>(line.size()));
    std::memset(cells, 0, static_cast<size_t>(columns) * sizeof(VTermScreenCell));
    std::memcpy(cells, line.constData(), static_cast<size_t>(kept) * sizeof(VTermScreenCell));
    // libvterm steps over the row by cell width; a width of 0 would never reach its end.
    for (int column = kept; column < columns; ++column) {
        cells[column].width = 1;
        cells[column].fg.type = VTERM_COLOR_DEFAULT_FG;
        cells[column].bg.type = VTERM_COLOR_DEFAULT_BG;
    }
    return 1;
}

int TerminalSession::scrollbackClearCallback(void* user) {
    static_cast<TerminalSession*>(user)->forgetHistory();
    return 1;
}

void TerminalSession::trackSynchronizedOutput(const QByteArray& bytes) {
    static const QByteArray beginSequence("\x1b[?2026h");
    static const QByteArray endSequence("\x1b[?2026l");
    const qsizetype maximumSequenceLength = std::max(beginSequence.size(), endSequence.size());

    for (const char byte : bytes) {
        synchronizedOutputScan_.append(byte);
        if (synchronizedOutputScan_.endsWith(beginSequence)) {
            synchronizedOutput_ = true;
            synchronizedOutputScan_.clear();
            synchronizedOutputTimer_->start();
            continue;
        }
        if (synchronizedOutputScan_.endsWith(endSequence)) {
            synchronizedOutput_ = false;
            synchronizedOutputScan_.clear();
            synchronizedOutputTimer_->stop();
            continue;
        }
        if (synchronizedOutputScan_.size() > maximumSequenceLength) {
            synchronizedOutputScan_.remove(0,
                                           synchronizedOutputScan_.size() - maximumSequenceLength);
        }
    }
    if (synchronizedOutput_) {
        synchronizedOutputTimer_->start();
    }
}

void TerminalSession::emitContentChangedWhenReady() {
    // A replay shows once, when all of it was read and the grid is the view's again.
    if (!synchronizedOutput_ && !replay_ && contentChangePending_) {
        contentChangePending_ = false;
        emit contentChanged();
    }
}

} // namespace faifocode
