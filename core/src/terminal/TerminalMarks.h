#pragma once

#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode {

// Where a line went when the terminal moved or erased it: its new number, or -1 when it is gone.
using TerminalLineMap = std::function<qint64(qint64)>;

enum class TerminalMarkKind { Mark, Bookmark };

// What placed a mark: the user, a Return at a prompt, or a command that shell integration
// reported.
enum class TerminalMarkOrigin { User, Prompt, Command };

struct TerminalMark final {
    // A line number of TerminalSession (firstLine), which stays the same while output scrolls.
    qint64 line{0};
    TerminalMarkKind kind{TerminalMarkKind::Mark};
    TerminalMarkOrigin origin{TerminalMarkOrigin::User};
    QString name; // Bookmarks only, and often empty.

    bool operator==(const TerminalMark&) const = default;
};

// The marks and bookmarks of one terminal, in line order. A line has at most one of each kind.
class TerminalMarks final : public QObject {
    Q_OBJECT

  public:
    static constexpr int maximumNameLength = 80;

    using QObject::QObject;

    [[nodiscard]] const QList<TerminalMark>& all() const noexcept { return marks_; }
    // The nearest line with a mark of `kind` before or after `line`.
    [[nodiscard]] std::optional<qint64> previous(TerminalMarkKind kind, qint64 line) const;
    [[nodiscard]] std::optional<qint64> next(TerminalMarkKind kind, qint64 line) const;

    // Adding to a line that has this kind keeps one: a bookmark takes a new name, and a mark from
    // a command or the user replaces the origin of an automatic one.
    void add(TerminalMark mark);
    // Removes marks and bookmarks from `first` to `last`, both included.
    void remove(qint64 first, qint64 last);
    void clear();

    // The terminal's own changes: lines before `line` are gone, or lines moved.
    void dropBefore(qint64 line);
    void moveLines(const TerminalLineMap& map);

    // For saving a tab's text: rows count from `firstLine`, the first line that is saved with
    // them. Restoring replaces every mark, and skips entries that are damaged or outside `rows`.
    [[nodiscard]] QJsonArray toJson(qint64 firstLine) const;
    void restore(const QJsonArray& saved, qint64 firstLine, int rows);

  signals:
    void changed();

  private:
    bool insert(TerminalMark mark);

    QList<TerminalMark> marks_;
};

} // namespace faifocode
