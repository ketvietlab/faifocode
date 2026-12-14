#include "agent/TranscriptSyntax.h"
#include "ui/theme/SchemeDocumentSyntax.h"

#include <QRegularExpression>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
namespace faifocode {
namespace {

// Programs and shell words that start a line of a shell script or session.
bool startsShellLine(const QString& line) {
    static const QSet<QString> words{
        "alias",  "apt",   "apt-get", "aws",       "awk",    "bash",    "break",     "brew",
        "cargo",  "case",  "cat",     "cd",        "chmod",  "chown",   "cmake",     "continue",
        "cp",     "ctest", "curl",    "do",        "docker", "done",    "echo",      "elif",
        "else",   "env",   "esac",    "eval",      "exec",   "exit",    "export",    "fi",
        "find",   "for",   "gcloud",  "gh",        "git",    "go",      "grep",      "head",
        "helm",   "if",    "kill",    "kubectl",   "ln",     "ls",      "make",      "mkdir",
        "mv",     "ninja", "node",    "npm",       "npx",    "open",    "pip",       "pip3",
        "pkill",  "pnpm",  "podman",  "printf",    "python", "python3", "read",      "return",
        "rm",     "rsync", "scp",     "sed",       "set",    "sh",      "shift",     "sleep",
        "source", "ssh",   "sudo",    "systemctl", "tail",   "tar",     "terraform", "test",
        "then",   "touch", "trap",    "unset",     "until",  "wait",    "wget",      "while",
        "xargs",  "yarn",  "zsh"};
    static const QRegularExpression assignment(QStringLiteral(R"(^[A-Za-z_][A-Za-z0-9_]*=)"));
    if (line.startsWith(QStringLiteral("$ ")) || line.startsWith(QStringLiteral("./")) ||
        line.startsWith(u'[') || assignment.match(line).hasMatch())
        return true;
    const auto word = line.section(u' ', 0, 0).section(u';', 0, 0);
    return words.contains(word);
}

// Whether an untagged code block reads as shell: most lines start a command or continue one.
bool looksLikeShell(const QStringList& lines) {
    int commands = 0;
    int counted = 0;
    bool continued = false;
    for (const auto& raw : lines) {
        const auto line = raw.trimmed();
        const bool continues = continued;
        continued = line.endsWith(u'\\');
        if (line.isEmpty() || line.startsWith(u'#'))
            continue;
        ++counted;
        if (continues || startsShellLine(line))
            ++commands;
    }
    return commands > 0 && commands * 5 >= counted * 4;
}

// A fenced block without a language that reads as shell is highlighted as shell. Agents often
// leave the language off a command listing.
QList<QTextBlock> markUntaggedShellBlocks(QTextDocument* document) {
    const auto untagged = [](const QTextBlock& block) {
        const auto format = block.blockFormat();
        return format.hasProperty(QTextFormat::BlockCodeLanguage) &&
               format.property(QTextFormat::BlockCodeLanguage).toString().trimmed().isEmpty();
    };
    QTextCursor edit(document);
    bool editing = false;
    QList<QTextBlock> marked;
    for (auto block = document->begin(); block.isValid();) {
        if (!untagged(block)) {
            block = block.next();
            continue;
        }
        QList<QTextBlock> code;
        QStringList lines;
        const auto fence = block.blockFormat().property(QTextFormat::BlockCodeFence);
        for (; block.isValid() && untagged(block) &&
               block.blockFormat().property(QTextFormat::BlockCodeFence) == fence;
             block = block.next()) {
            code.append(block);
            lines.append(block.text());
        }
        if (!looksLikeShell(lines))
            continue;
        if (!editing) {
            edit.beginEditBlock();
            editing = true;
        }
        for (const auto& line : code) {
            auto format = line.blockFormat();
            format.setProperty(QTextFormat::BlockCodeLanguage, QStringLiteral("shell"));
            QTextCursor(line).setBlockFormat(format);
            marked.append(line);
        }
    }
    if (editing)
        edit.endEditBlock();
    return marked;
}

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
    const auto shell = markUntaggedShellBlocks(document);
    static const auto light = resolveColorScheme(builtinColorScheme(SchemeKind::Light));
    static const auto dark = resolveColorScheme(builtinColorScheme(SchemeKind::Dark));
    applySchemeDocumentSyntax(document, resolved                      ? *resolved
                                        : theme == faifo::Theme::Dark ? dark
                                                                      : light);
    rehighlight(document, shell);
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
