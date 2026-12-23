// The part of TerminalSession that saves what it shows as text and prints it again (#613).
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace faifocode {
namespace {

// Text that a program printed as hidden (SGR 8) must not become readable once its attributes are
// gone, so it counts as blank.
bool isBlank(const VTermScreenCell& cell) {
    constexpr auto rightHalf = static_cast<uint32_t>(-1);
    return cell.chars[0] == 0U || cell.chars[0] == U' ' || cell.chars[0] == rightHalf ||
           cell.attrs.conceal != 0;
}

QString rowText(const QVector<VTermScreenCell>& cells) {
    qsizetype end = cells.size();
    while (end > 0 && isBlank(cells.at(end - 1)))
        --end;
    QString text;
    text.reserve(end);
    for (qsizetype column = 0; column < end;) {
        const VTermScreenCell& cell = cells.at(column);
        if (isBlank(cell)) {
            text.append(QLatin1Char(' '));
        } else {
            int length = 0;
            while (length < VTERM_MAX_CHARS_PER_CELL && cell.chars[length] != 0U)
                ++length;
            text.append(QString::fromUcs4(reinterpret_cast<const char32_t*>(cell.chars), length));
        }
        column += TerminalSession::isWide(cell) ? 2 : 1;
    }
    return text;
}

// The file may have been edited: a control character in it must not reach the terminal's parser.
QByteArray printable(const QString& line) {
    QString text = line;
    text.removeIf(
        [](const QChar character) { return character.category() == QChar::Other_Control; });
    return text.toUtf8();
}

// What a line takes in a JSON array: quotes, a comma, and a backslash before some characters.
qsizetype jsonSize(const QString& line) {
    return line.toUtf8().size() + line.count(QLatin1Char('"')) + line.count(QLatin1Char('\\')) + 3;
}

} // namespace

TerminalText TerminalSession::savedText(const qsizetype maximumBytes) const {
    const int history = static_cast<int>(history_.size());
    QVector<VTermScreenCell> cells(columns_);
    const auto row = [&](const int index) {
        if (index < history)
            return rowText(history_.at(index).cells);
        for (int column = 0; column < columns_; ++column)
            faifocode_vterm_primary_cell(screen_, VTermPos{index - history, column},
                                         &cells[column]);
        return rowText(cells);
    };

    const qsizetype marksRoom = maximumBytes / 4;
    qsizetype room = maximumBytes - marksRoom;
    TerminalText saved;
    int first = history + rows_;
    while (first > 0) {
        QString line = row(first - 1);
        if (saved.lines.isEmpty() && line.isEmpty()) { // Below the last text.
            --first;
            continue;
        }
        room -= jsonSize(line);
        if (room < 0)
            break;
        saved.lines.append(std::move(line));
        --first;
    }
    std::reverse(saved.lines.begin(), saved.lines.end());
    if (saved.lines.isEmpty())
        return saved;
    saved.marks = marks_.toJson(firstLine_ + first);
    while (!saved.marks.isEmpty() &&
           QJsonDocument(saved.marks).toJson(QJsonDocument::Compact).size() > marksRoom) {
        const qsizetype dropped = saved.marks.size() / 4 + 1; // The oldest ones.
        QJsonArray newer;
        for (qsizetype index = dropped; index < saved.marks.size(); ++index)
            newer.append(saved.marks.at(index));
        saved.marks = newer;
    }
    return saved;
}

void TerminalSession::restoreText(const TerminalText& saved, const QString& divider) {
    if (saved.lines.isEmpty())
        return;
    const auto print = [this](const QByteArray& bytes) {
        vterm_input_write(terminal_, bytes.constData(), static_cast<size_t>(bytes.size()));
    };
    QVector<qint64> lines; // The id each saved line starts at; one that wraps takes several.
    lines.reserve(saved.lines.size());
    for (const QString& line : saved.lines) {
        lines.append(cursorLine().line);
        print(printable(line) + "\r\n");
    }
    const qint64 end = cursorLine().line;
    print("\x1b[90m" + printable(divider) + "\x1b[0m\r\n");
    vterm_screen_flush_damage(screen_);

    QJsonArray marks;
    for (const QJsonValue& value : saved.marks) {
        QJsonObject mark = value.toObject();
        const qint64 row = mark.value(QStringLiteral("row")).toInteger(-1);
        if (row < 0 || row >= lines.size())
            continue;
        mark.insert(QStringLiteral("row"), lines.at(row) - lines.constFirst());
        marks.append(mark);
    }
    marks_.restore(marks, lines.constFirst(), static_cast<int>(end - lines.constFirst()));
    ++textRevision_;
    emitMarkChanges();
    emit contentChanged();
}

} // namespace faifocode
