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
            state_ = State::Ground;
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
            state_ = State::Ground;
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
    if (final == 'p' && parameters_ == "!") { // DECSTR, the soft reset.
        for (Mode& mode : modes_)
            if (mode.number == 1 || mode.number == 7 || mode.number == 25)
                mode.set = mode.initial;
        applicationKeypad_ = false;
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

void StreamState::reset() {
    modes_ = initialModes;
    alternateScreen_ = 0;
    mouse_ = 0;
    applicationKeypad_ = false;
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
    return result;
}

} // namespace faifocode::daemon::terminal
