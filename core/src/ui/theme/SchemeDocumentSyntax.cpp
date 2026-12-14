#include "ui/theme/SchemeDocumentSyntax.h"
#include "FaifoSyntax.h"
#include <QRegularExpression>
#include <QSet>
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
QList<QTextBlock> untaggedShellBlocks(QTextDocument* document) {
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

QString roleName(faifo::SyntaxRole role) {
    switch (role) {
    case faifo::SyntaxRole::Keyword:
        return QStringLiteral("keyword");
    case faifo::SyntaxRole::String:
        return QStringLiteral("string");
    case faifo::SyntaxRole::Number:
        return QStringLiteral("number");
    case faifo::SyntaxRole::Type:
        return QStringLiteral("type");
    case faifo::SyntaxRole::Comment:
        return QStringLiteral("comment");
    case faifo::SyntaxRole::Attribute:
        return QStringLiteral("attribute");
    }
    return {};
}
class SchemeDocumentSyntax final : public QSyntaxHighlighter {
  public:
    explicit SchemeDocumentSyntax(QTextDocument* document) : QSyntaxHighlighter(document) {
        setObjectName(QStringLiteral("ketSchemeDocumentSyntax"));
    }
    void update(const ColorScheme& scheme, bool enabled) {
        const bool plainForeground = scheme.editor.value(QStringLiteral("fg")) !=
                                     scheme.ui.value(QStringLiteral("chrome.textMain"));
        if (styles_ == scheme.syntax && foreground_ == scheme.editor.value(QStringLiteral("fg")) &&
            plainForeground_ == plainForeground && enabled_ == enabled)
            return;
        styles_ = scheme.syntax;
        // Callers may retain a mutable reference to an authored role across a
        // preview. Keep our cache independent of that reference as well.
        styles_.detach();
        foreground_ = scheme.editor.value(QStringLiteral("fg"));
        enabled_ = enabled;
        plainForeground_ = plainForeground;
        rehighlight();
    }

  protected:
    void highlightBlock(const QString& text) override {
        const auto format = currentBlock().blockFormat();
        if (!enabled_ || !format.hasProperty(QTextFormat::BlockCodeLanguage)) {
            setCurrentBlockState(0);
            return;
        }
        const auto previous = currentBlock().previous().blockFormat();
        int state = previous.property(QTextFormat::BlockCodeLanguage) ==
                            format.property(QTextFormat::BlockCodeLanguage)
                        ? qMax(0, previousBlockState())
                        : 0;
        // Preserve the legacy sparse formatting for default code blocks. A
        // full-line range is needed only for an independent editor foreground.
        if (plainForeground_)
            setFormat(0, int(text.size()), foreground_);
        const auto spans = faifo::highlightLine(
            text, format.property(QTextFormat::BlockCodeLanguage).toString(), state);
        for (const auto& span : spans) {
            const auto style = styles_.value(roleName(span.role));
            QTextCharFormat format;
            if (style.fg)
                format.setForeground(*style.fg);
            // Fresh ranges remove former overrides; unstyled built-ins retain
            // their original code-block font (including its medium weight).
            if (style.bold.value_or(false))
                format.setFontWeight(QFont::Bold);
            if (style.italic.value_or(false))
                format.setFontItalic(true);
            if (style.underline.value_or(false))
                format.setFontUnderline(true);
            setFormat(int(span.start), int(span.length), format);
        }
        setCurrentBlockState(state);
    }

  private:
    QMap<QString, SyntaxStyle> styles_;
    QColor foreground_;
    bool enabled_{false};
    bool plainForeground_{false};
};
} // namespace
void applySchemeDocumentSyntax(QTextDocument* document, const ColorScheme& scheme, bool enabled) {
    auto* highlighter = document->findChild<QSyntaxHighlighter*>(
        QStringLiteral("ketSchemeDocumentSyntax"), Qt::FindDirectChildrenOnly);
    if (!highlighter)
        highlighter = new SchemeDocumentSyntax(document);
    static_cast<SchemeDocumentSyntax*>(highlighter)->update(scheme, enabled);
}

void markUntaggedShellBlocks(QTextDocument* document) {
    if (!document)
        return;
    const auto marked = untaggedShellBlocks(document);
    // The highlighter does not always follow a change to block formats alone.
    if (auto* highlighter = document->findChild<QSyntaxHighlighter*>(
            QStringLiteral("ketSchemeDocumentSyntax"), Qt::FindDirectChildrenOnly))
        for (const QTextBlock& block : marked)
            highlighter->rehighlightBlock(block);
}
} // namespace faifocode
