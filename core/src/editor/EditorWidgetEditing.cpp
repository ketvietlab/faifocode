#include "editor/EditorWidget.h"

#include <ScintillaMessages.h>

#include <QStringList>

namespace faifocode {
namespace {

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

bool isHorizontalSpace(const char character) { return character == ' ' || character == '\t'; }

struct BlockComment final {
    QByteArray open;
    QByteArray close;
};

BlockComment blockCommentForSyntax(const QString& syntax) {
    static const QStringList slashStar{
        QStringLiteral("c-cpp"),       QStringLiteral("javascript-typescript"),
        QStringLiteral("java"),        QStringLiteral("csharp"),
        QStringLiteral("go"),          QStringLiteral("swift"),
        QStringLiteral("kotlin"),      QStringLiteral("rust"),
        QStringLiteral("dart"),        QStringLiteral("php"),
        QStringLiteral("css"),         QStringLiteral("scss"),
        QStringLiteral("less"),        QStringLiteral("sql"),
        QStringLiteral("scala"),       QStringLiteral("groovy"),
        QStringLiteral("objective-c"), QStringLiteral("protobuf"),
        QStringLiteral("d"),           QStringLiteral("generic")};
    if (slashStar.contains(syntax))
        return {QByteArrayLiteral("/*"), QByteArrayLiteral("*/")};
    if (syntax == QStringLiteral("html") || syntax == QStringLiteral("xml") ||
        syntax == QStringLiteral("markdown"))
        return {QByteArrayLiteral("<!--"), QByteArrayLiteral("-->")};
    if (syntax == QStringLiteral("ocaml") || syntax == QStringLiteral("fsharp"))
        return {QByteArrayLiteral("(*"), QByteArrayLiteral("*)")};
    if (syntax == QStringLiteral("lua"))
        return {QByteArrayLiteral("--[["), QByteArrayLiteral("]]")};
    if (syntax == QStringLiteral("haskell"))
        return {QByteArrayLiteral("{-"), QByteArrayLiteral("-}")};
    return {};
}

QByteArray leadingWhitespace(const QByteArray& line) {
    qsizetype end = 0;
    while (end < line.size() && isHorizontalSpace(line.at(end)))
        ++end;
    return line.left(end);
}

} // namespace

bool EditorWidget::toggleBlockComment() {
    const BlockComment tokens = blockCommentForSyntax(syntaxName_);
    if (tokens.open.isEmpty())
        return toggleComment();

    auto start = send(message(Scintilla::Message::GetSelectionStart));
    auto end = send(message(Scintilla::Message::GetSelectionEnd));
    if (start == end) {
        // No selection: the caret's line, without its indentation.
        const auto line =
            send(message(Scintilla::Message::LineFromPosition), static_cast<uptr_t>(start));
        start = send(message(Scintilla::Message::GetLineIndentPosition), static_cast<uptr_t>(line));
        end = send(message(Scintilla::Message::GetLineEndPosition), static_cast<uptr_t>(line));
    }

    const QByteArray text = textRange(start, end);
    const QByteArray trimmed = text.trimmed();
    QByteArray replacement;
    if (trimmed.size() >= tokens.open.size() + tokens.close.size() &&
        trimmed.startsWith(tokens.open) && trimmed.endsWith(tokens.close)) {
        const qsizetype openAt = text.indexOf(tokens.open);
        const qsizetype closeAt = text.lastIndexOf(tokens.close);
        QByteArray body =
            text.mid(openAt + tokens.open.size(), closeAt - openAt - tokens.open.size());
        if (body.startsWith(' '))
            body.remove(0, 1);
        if (body.endsWith(' '))
            body.chop(1);
        replacement = text.left(openAt) + body + text.mid(closeAt + tokens.close.size());
    } else {
        replacement = tokens.open + ' ' + text + ' ' + tokens.close;
    }

    send(message(Scintilla::Message::SetTargetStart), static_cast<uptr_t>(start));
    send(message(Scintilla::Message::SetTargetEnd), static_cast<uptr_t>(end));
    sends(message(Scintilla::Message::ReplaceTarget), static_cast<uptr_t>(replacement.size()),
          replacement.constData());
    send(message(Scintilla::Message::SetSel), static_cast<uptr_t>(start),
         start + replacement.size());
    return true;
}

void EditorWidget::indentLines(const bool outdent) {
    const auto range = selectedLineRange(false);
    auto step = send(message(Scintilla::Message::GetIndent));
    if (step <= 0)
        step = send(message(Scintilla::Message::GetTabWidth));
    if (step <= 0)
        return;

    send(message(Scintilla::Message::BeginUndoAction));
    for (sptr_t line = range.first; line <= range.last; ++line) {
        const auto lineStart =
            send(message(Scintilla::Message::PositionFromLine), static_cast<uptr_t>(line));
        const auto lineEnd =
            send(message(Scintilla::Message::GetLineEndPosition), static_cast<uptr_t>(line));
        // As VS Code: an empty line in a block stays empty when it moves in.
        if (!outdent && lineStart == lineEnd && range.first != range.last)
            continue;
        const auto current =
            send(message(Scintilla::Message::GetLineIndentation), static_cast<uptr_t>(line));
        // Steps land on whole levels, so an odd indentation snaps to the next one.
        const auto target =
            outdent ? qMax<sptr_t>(0, ((current - 1) / step) * step) : (current / step + 1) * step;
        if (target != current)
            send(message(Scintilla::Message::SetLineIndentation), static_cast<uptr_t>(line),
                 target);
    }
    send(message(Scintilla::Message::EndUndoAction));
}

void EditorWidget::copyLines(const bool down) {
    const auto range = selectedLineRange(false);
    const auto anchor = send(message(Scintilla::Message::GetAnchor));
    const auto caret = send(message(Scintilla::Message::GetCurrentPos));
    const auto blockStart =
        send(message(Scintilla::Message::PositionFromLine), static_cast<uptr_t>(range.first));
    const auto blockEnd =
        send(message(Scintilla::Message::GetLineEndPosition), static_cast<uptr_t>(range.last));
    const QByteArray copy = endOfLine() + textRange(blockStart, blockEnd);

    send(message(Scintilla::Message::BeginUndoAction));
    sends(message(Scintilla::Message::InsertText), static_cast<uptr_t>(blockEnd), copy.constData());
    send(message(Scintilla::Message::EndUndoAction));
    // The copy sits below the original, so going down moves the selection by its length.
    const sptr_t offset = down ? copy.size() : 0;
    send(message(Scintilla::Message::SetSel), static_cast<uptr_t>(anchor + offset), caret + offset);
    send(message(Scintilla::Message::ScrollCaret));
}

void EditorWidget::insertLine(const bool above) {
    const auto caret = send(message(Scintilla::Message::GetCurrentPos));
    const auto line =
        send(message(Scintilla::Message::LineFromPosition), static_cast<uptr_t>(caret));
    const QByteArray indentation = leadingWhitespace(linesInRange({line, line}).first());
    const QByteArray lineBreak = endOfLine();

    sptr_t position = 0;
    QByteArray inserted;
    sptr_t newCaret = 0;
    if (above) {
        position = send(message(Scintilla::Message::PositionFromLine), static_cast<uptr_t>(line));
        inserted = indentation + lineBreak;
        newCaret = position + indentation.size();
    } else {
        position = send(message(Scintilla::Message::GetLineEndPosition), static_cast<uptr_t>(line));
        inserted = lineBreak + indentation;
        newCaret = position + inserted.size();
    }
    send(message(Scintilla::Message::BeginUndoAction));
    sends(message(Scintilla::Message::InsertText), static_cast<uptr_t>(position),
          inserted.constData());
    send(message(Scintilla::Message::EndUndoAction));
    send(message(Scintilla::Message::SetSel), static_cast<uptr_t>(newCaret), newCaret);
    send(message(Scintilla::Message::ScrollCaret));
}

void EditorWidget::prepareForSave(const bool trimTrailingWhitespace,
                                  const bool insertFinalNewline) {
    // Large files keep no undo history, so they are saved exactly as they are.
    if (largeFileMode_ || hibernated_)
        return;

    if (trimTrailingWhitespace && syntaxName_ != QStringLiteral("markdown")) {
        const auto lineCount = send(message(Scintilla::Message::GetLineCount));
        bool changed = false;
        for (sptr_t line = lineCount - 1; line >= 0; --line) {
            const auto lineStart =
                send(message(Scintilla::Message::PositionFromLine), static_cast<uptr_t>(line));
            const auto lineEnd =
                send(message(Scintilla::Message::GetLineEndPosition), static_cast<uptr_t>(line));
            auto trimmedEnd = lineEnd;
            while (trimmedEnd > lineStart &&
                   isHorizontalSpace(static_cast<char>(charAt(trimmedEnd - 1))))
                --trimmedEnd;
            if (trimmedEnd == lineEnd)
                continue;
            if (!changed) {
                send(message(Scintilla::Message::BeginUndoAction));
                changed = true;
            }
            send(message(Scintilla::Message::DeleteRange), static_cast<uptr_t>(trimmedEnd),
                 lineEnd - trimmedEnd);
        }
        if (changed)
            send(message(Scintilla::Message::EndUndoAction));
    }

    if (insertFinalNewline) {
        const auto length = send(message(Scintilla::Message::GetLength));
        if (length > 0) {
            const char last = static_cast<char>(charAt(length - 1));
            if (last != '\n' && last != '\r') {
                const QByteArray lineBreak = endOfLine();
                sends(message(Scintilla::Message::InsertText), static_cast<uptr_t>(length),
                      lineBreak.constData());
            }
        }
    }
}

std::optional<DetectedIndentation> EditorWidget::detectedIndentation() const noexcept {
    return detectedIndentation_;
}

void EditorWidget::useConfiguredIndentation() {
    detectedIndentation_.reset();
    applyViewOptions();
}

} // namespace faifocode
