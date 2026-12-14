#include "agent/TranscriptSyntax.h"
#include "ui/theme/SchemeDocumentSyntax.h"

#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
namespace faifocode {
namespace {

void rehighlight(QTextDocument* document, const QList<QTextBlock>& blocks) {
    // The highlighter does not always follow a change to block formats alone.
    if (auto* highlighter = document->findChild<QSyntaxHighlighter*>(
            QStringLiteral("ketSchemeDocumentSyntax"), Qt::FindDirectChildrenOnly))
        for (const QTextBlock& block : blocks)
            highlighter->rehighlightBlock(block);
}

} // namespace

void applyTranscriptSyntax(QTextDocument* document, faifo::Theme theme,
                           const ColorScheme* resolved) {
    if (!document)
        return;
    markUntaggedShellBlocks(document);
    static const auto light = resolveColorScheme(builtinColorScheme(SchemeKind::Light));
    static const auto dark = resolveColorScheme(builtinColorScheme(SchemeKind::Dark));
    applySchemeDocumentSyntax(document, resolved                      ? *resolved
                                        : theme == faifo::Theme::Dark ? dark
                                                                      : light);
}

void applyShellCommandSyntax(QTextDocument* document, const QString& command,
                             const faifo::Theme theme, const ColorScheme* resolved) {
    if (document == nullptr)
        return;
    // The highlighter first: the block formats below then restyle the lines they touch.
    applyTranscriptSyntax(document, theme, resolved);
    const qsizetype start = command.isEmpty() ? -1 : document->toPlainText().indexOf(command);
    const qsizetype end = start < 0 ? -1 : start + command.size();
    const QString shell = QStringLiteral("shell");
    QTextCursor edit(document);
    bool editing = false;
    QList<QTextBlock> changed;
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const bool inCommand =
            start >= 0 && block.position() < end && block.position() + block.length() > start;
        auto format = block.blockFormat();
        const bool marked = format.property(QTextFormat::BlockCodeLanguage).toString() == shell;
        if (inCommand == marked)
            continue;
        if (!editing) {
            edit.beginEditBlock();
            editing = true;
        }
        if (inCommand)
            format.setProperty(QTextFormat::BlockCodeLanguage, shell);
        else
            format.clearProperty(QTextFormat::BlockCodeLanguage);
        QTextCursor(block).setBlockFormat(format);
        changed.append(block);
    }
    if (editing)
        edit.endEditBlock();
    rehighlight(document, changed);
}
} // namespace faifocode
