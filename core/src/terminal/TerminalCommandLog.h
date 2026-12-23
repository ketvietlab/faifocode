#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

#include <deque>
#include <optional>

namespace faifocode {

class TerminalLineMap;

// A command as the terminal shows it now. Rows count like TerminalSession::cellAt's and change
// with scrolling; `id` stays. Everything here comes from marks in the output, which any program
// can print: show it, but never run, open or send something only because a record says so.
struct TerminalCommand final {
    quint64 id{0};
    int promptRow{-1};    // -1 when the prompt is no longer kept
    int outputRow{-1};    // First row of output; equals outputEndRow when there is none
    int outputEndRow{-1}; // Row after the last one of output
    QString command;
    bool commandIsExact{false};  // False when it was read from the screen or cut
    std::optional<int> exitCode; // Unset while running, and when the shell did not say
    // Invalid when not known: the command started while nobody read its terminal, on another
    // machine. finishedAt then only tells that it ended, and there is no duration.
    QDateTime startedAt;
    QDateTime finishedAt; // Invalid while running

    [[nodiscard]] bool isRunning() const { return !finishedAt.isValid(); }
};

// The commands between the marks of a session, by line id. Marks may repeat, be missing or come
// in any order: a repeated one changes nothing, so a shell that marks itself twice is recorded
// once.
class TerminalCommandLog final {
  public:
    static constexpr std::size_t maximumRecords = 1000;

    struct Position final {
        qint64 line{-1};
        int column{0};
    };
    struct Record final {
        quint64 id{0};
        qint64 promptLine{-1}; // -1 when erased
        qint64 outputLine{0};
        qint64 outputEndLine{0};
        QString command;
        bool commandIsExact{false};
        std::optional<int> exitCode;
        QDateTime startedAt;
        QDateTime finishedAt;
    };

    void promptStarted(Position at);
    void inputStarted(Position at);
    // Where the text of the command starts, when the marks said so and nothing runs yet.
    [[nodiscard]] std::optional<Position> input() const;
    void outputStarted(Position at, const QString& command, bool commandIsExact,
                       const QDateTime& startedAt = QDateTime::currentDateTimeUtc());
    void finished(Position at, std::optional<int> exitCode);

    void moveLines(const TerminalLineMap& map);
    // Forgets commands that ended above `line`, the oldest one still kept.
    void dropBefore(qint64 line);
    void clear();

    [[nodiscard]] bool isRunning() const noexcept { return running_; }
    [[nodiscard]] const std::deque<Record>& records() const noexcept { return records_; }
    // Whether anything changed, and the commands that ended, since the last call.
    [[nodiscard]] bool takeChanged();
    [[nodiscard]] QVector<Record> takeFinished();

  private:
    std::deque<Record> records_; // Only the last one can be running.
    QVector<Record> finished_;
    std::optional<Position> prompt_;
    std::optional<Position> input_;
    quint64 nextId_{1};
    bool running_{false};
    bool changed_{false};
};

} // namespace faifocode
