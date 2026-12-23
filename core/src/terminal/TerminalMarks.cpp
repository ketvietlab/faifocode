#include "terminal/TerminalMarks.h"

#include "terminal/TerminalLineMap.h"

#include <QJsonObject>

#include <algorithm>
#include <array>
#include <utility>

namespace faifocode {
namespace {

constexpr std::array<std::pair<const char*, TerminalMarkOrigin>, 3> originNames{{
    {"user", TerminalMarkOrigin::User},
    {"prompt", TerminalMarkOrigin::Prompt},
    {"command", TerminalMarkOrigin::Command},
}};

bool before(const TerminalMark& left, const TerminalMark& right) {
    return std::pair(left.line, left.kind) < std::pair(right.line, right.kind);
}

bool lineBefore(const TerminalMark& mark, const qint64 line) { return mark.line < line; }

} // namespace

std::optional<qint64> TerminalMarks::previous(const TerminalMarkKind kind,
                                              const qint64 line) const {
    auto mark = std::lower_bound(marks_.cbegin(), marks_.cend(), line, lineBefore);
    while (mark != marks_.cbegin())
        if ((--mark)->kind == kind)
            return mark->line;
    return std::nullopt;
}

std::optional<qint64> TerminalMarks::next(const TerminalMarkKind kind, const qint64 line) const {
    auto mark = std::lower_bound(marks_.cbegin(), marks_.cend(), line + 1, lineBefore);
    for (; mark != marks_.cend(); ++mark)
        if (mark->kind == kind)
            return mark->line;
    return std::nullopt;
}

bool TerminalMarks::insert(TerminalMark mark) {
    mark.name = mark.kind == TerminalMarkKind::Bookmark
                    ? mark.name.simplified().left(maximumNameLength)
                    : QString();
    const auto place = std::lower_bound(marks_.begin(), marks_.end(), mark, before);
    if (place == marks_.end() || before(mark, *place)) {
        marks_.insert(place, std::move(mark));
        return true;
    }
    if (*place == mark ||
        (mark.kind == TerminalMarkKind::Mark ? mark.origin == TerminalMarkOrigin::Prompt
                                             : mark.name.isEmpty()))
        return false;
    *place = std::move(mark);
    return true;
}

void TerminalMarks::add(TerminalMark mark) {
    if (insert(std::move(mark)))
        emit changed();
}

void TerminalMarks::addCommand(const qint64 line, const qint64 first, const qint64 end) {
    const auto removed = marks_.removeIf([first, end](const TerminalMark& mark) {
        return mark.kind == TerminalMarkKind::Mark && mark.origin == TerminalMarkOrigin::Prompt &&
               mark.line >= first && mark.line < end;
    });
    const bool added = insert({line, TerminalMarkKind::Mark, TerminalMarkOrigin::Command, {}});
    if (added || removed > 0)
        emit changed();
}

void TerminalMarks::remove(const qint64 first, const qint64 last) {
    const auto from = std::lower_bound(marks_.begin(), marks_.end(), first, lineBefore);
    const auto to = std::lower_bound(from, marks_.end(), last + 1, lineBefore);
    if (from == to)
        return;
    marks_.erase(from, to);
    emit changed();
}

void TerminalMarks::clear() {
    if (marks_.isEmpty())
        return;
    marks_.clear();
    emit changed();
}

void TerminalMarks::dropBefore(const qint64 line) {
    if (marks_.isEmpty() || marks_.constFirst().line >= line)
        return;
    marks_.erase(marks_.begin(), std::lower_bound(marks_.begin(), marks_.end(), line, lineBefore));
    emit changed();
}

void TerminalMarks::moveLines(const TerminalLineMap& map) {
    if (marks_.isEmpty())
        return;
    const QList<TerminalMark> old = std::exchange(marks_, {});
    for (TerminalMark mark : old) {
        mark.line = map.map(mark.line);
        if (mark.line >= 0)
            insert(std::move(mark));
    }
    if (marks_ != old)
        emit changed();
}

QJsonArray TerminalMarks::toJson(const qint64 firstLine) const {
    QJsonArray saved;
    for (const TerminalMark& mark : marks_) {
        if (mark.line < firstLine)
            continue;
        QJsonObject entry{{QStringLiteral("row"), mark.line - firstLine}};
        if (mark.kind == TerminalMarkKind::Bookmark) {
            entry.insert(QStringLiteral("bookmark"), true);
            if (!mark.name.isEmpty())
                entry.insert(QStringLiteral("name"), mark.name);
        }
        for (const auto& [name, origin] : originNames)
            if (origin == mark.origin && origin != TerminalMarkOrigin::User)
                entry.insert(QStringLiteral("origin"), QString::fromLatin1(name));
        saved.append(entry);
    }
    return saved;
}

void TerminalMarks::restore(const QJsonArray& saved, const qint64 firstLine, const int rows) {
    marks_.clear();
    for (const QJsonValue& value : saved) {
        const QJsonObject entry = value.toObject();
        const qint64 row = entry.value(QStringLiteral("row")).toInteger(-1);
        if (row < 0 || row >= rows)
            continue;
        TerminalMark mark;
        mark.line = firstLine + row;
        if (entry.value(QStringLiteral("bookmark")).toBool())
            mark.kind = TerminalMarkKind::Bookmark;
        mark.name = entry.value(QStringLiteral("name")).toString();
        const QString saidOrigin = entry.value(QStringLiteral("origin")).toString();
        for (const auto& [name, origin] : originNames)
            if (saidOrigin == QLatin1StringView(name))
                mark.origin = origin;
        insert(std::move(mark));
    }
    emit changed();
}

} // namespace faifocode
