#include "terminal/TerminalStream.h"

#include <QList>

namespace faifocode::daemon::terminal {
namespace {

constexpr uchar escapeByte = 0x1b;
constexpr uchar cancel = 0x18;
constexpr uchar substitute = 0x1a;
constexpr uchar bell = 0x07;
// Longer parameters belong to no mode this follows; the sequence is still read to its end.
constexpr qsizetype maximumParameters = 128;
// A longer title or directory is not kept.
constexpr qsizetype maximumString = 4 * 1024;

} // namespace

void StreamState::consume(const char character) {
    const auto byte = static_cast<uchar>(character);
    if (state_ == State::Utf8) {
        if ((byte & 0xc0U) == 0x80U) {
            if (--utf8Left_ == 0)
                state_ = State::Ground;
            return;
        }
        state_ = State::Ground; // A broken character: this byte starts the next one.
    }
    if (state_ == State::Ground) {
        ground(byte);
        return;
    }
    if (byte == cancel || byte == substitute) {
        state_ = State::Ground;
        return;
    }
    if (state_ == State::StringEscape) {
        if (byte == '\\') {
            finishString();
            return;
        }
        state_ = State::Escape; // Anything else after ESC ends the string and starts anew.
    }
    if (byte == escapeByte) {
        state_ = state_ == State::String ? State::StringEscape : State::Escape;
        return;
    }
    switch (state_) {
    case State::Escape:
        escape(byte);
        break;
    case State::EscapeIntermediate:
        if (byte >= 0x30)
            state_ = State::Ground;
        break;
    case State::Csi:
        csi(byte);
        break;
    case State::String:
        if (bellEnds_ && byte == bell)
            finishString();
        else if (bellEnds_ && byte >= 0x20 && string_.size() <= maximumString)
            string_.append(character);
        break;
    case State::Ground:
    case State::Utf8:
    case State::StringEscape:
        break;
    }
}

void StreamState::ground(const uchar byte) {
    if (byte == escapeByte)
        state_ = State::Escape;
    else if (byte >= 0xc2 && byte <= 0xf4) {
        utf8Left_ = byte >= 0xf0 ? 3 : byte >= 0xe0 ? 2 : 1;
        state_ = State::Utf8;
    }
}

void StreamState::escape(const uchar byte) {
    state_ = State::Ground;
    switch (byte) {
    case '[':
        parameters_.clear();
        state_ = State::Csi;
        return;
    case ']':
        bellEnds_ = true;
        string_.clear();
        state_ = State::String;
        return;
    case 'P':
    case 'X':
    case '^':
    case '_':
        bellEnds_ = false;
        state_ = State::String;
        return;
    case 'c':
        reset();
        return;
    case '=':
        applicationKeypad_ = true;
        return;
    case '>':
        applicationKeypad_ = false;
        return;
    default:
        // A control character acts at once and leaves the sequence open.
        if (byte < 0x20)
            state_ = State::Escape;
        else if (byte < 0x30)
            state_ = State::EscapeIntermediate;
    }
}

void StreamState::csi(const uchar byte) {
    if (byte < 0x20 || byte == 0x7f)
        return;
    if (byte < 0x40) {
        if (parameters_.size() <= maximumParameters)
            parameters_.append(static_cast<char>(byte));
        return;
    }
    state_ = State::Ground;
    if (byte < 0x7f)
        finishCsi(byte);
}

void StreamState::finishCsi(const uchar final) {
    if (final == 'p' && parameters_ == "!") {
        // DECSTR, the soft reset. The desktop's parser clears all of these and keeps the screen.
        const int alternateScreen = alternateScreen_;
        reset();
        alternateScreen_ = alternateScreen;
        return;
    }
    if (final == 'q' && parameters_.endsWith(' ')) {
        bool valid = false;
        const QByteArray style = parameters_.chopped(1);
        const int number = style.isEmpty() ? 0 : style.toInt(&valid);
        if (style.isEmpty() || (valid && number >= 0 && number <= 6))
            cursorStyle_ = number;
        return;
    }
    if ((final != 'h' && final != 'l') || !parameters_.startsWith('?') ||
        parameters_.size() > maximumParameters)
        return;
    const QList<QByteArray> numbers = parameters_.mid(1).split(';');
    for (const QByteArray& number : numbers)
        setPrivateMode(number.toInt(), final == 'h');
}

void StreamState::setPrivateMode(const int number, const bool on) {
    switch (number) {
    case 47:
    case 1047:
    case 1049:
        alternateScreen_ = on ? number : 0;
        return;
    case 9:
    case 1000:
    case 1002:
    case 1003:
        mouse_ = on ? number : 0;
        return;
    default:
        for (Mode& mode : modes_)
            if (mode.number == number)
                mode.set = on;
    }
}

void StreamState::finishString() {
    state_ = State::Ground;
    if (!bellEnds_)
        return;
    const qsizetype separator = string_.indexOf(';');
    const QByteArray command = string_.first(qMax(separator, qsizetype(0)));
    const QByteArray value =
        string_.size() > maximumString ? QByteArray{} : string_.mid(separator + 1);
    if (command == "0" || command == "2")
        title_ = value;
    else if (command == "7")
        directory_ = value;
}

// The title and the directory outlive a reset.
void StreamState::reset() {
    modes_ = initialModes;
    alternateScreen_ = 0;
    mouse_ = 0;
    applicationKeypad_ = false;
    cursorStyle_ = 0;
}

QByteArray StreamState::prologue() const {
    QByteArray result;
    const auto add = [&result](const int number, const bool on) {
        result += "\x1b[?" + QByteArray::number(number) + (on ? 'h' : 'l');
    };
    if (alternateScreen_ != 0)
        add(alternateScreen_, true);
    for (const Mode& mode : modes_)
        if (mode.set != mode.initial)
            add(mode.number, mode.set);
    if (mouse_ != 0)
        add(mouse_, true);
    if (applicationKeypad_)
        result += "\x1b=";
    if (cursorStyle_ != 0)
        result += "\x1b[" + QByteArray::number(cursorStyle_) + " q";
    if (!title_.isEmpty())
        result += "\x1b]2;" + title_ + "\x1b\\";
    if (!directory_.isEmpty())
        result += "\x1b]7;" + directory_ + "\x1b\\";
    return result;
}

} // namespace faifocode::daemon::terminal
