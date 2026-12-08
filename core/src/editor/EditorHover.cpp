#include "editor/EditorHover.h"

#include "editor/EditorWidget.h"

#include "codeindex/DeclarationIndex.h"

#include "FaifoAppearance.h"
#include "FaifoHoverCard.h"
#include "FaifoRecipes.h"

#include <faifocode/syntax/Lexers.h>
#include <faifocode/syntax/SyntaxTree.h>

#include <Scintilla.h>
#include <ScintillaMessages.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>

namespace faifocode {
namespace {

unsigned int message(Scintilla::Message value) { return static_cast<unsigned int>(value); }

QString slice(const std::string_view text, const ketplus::syntax::ByteRange range) {
    if (range.empty() || range.end > text.size())
        return {};
    return QString::fromUtf8(text.data() + range.begin, qsizetype(range.end - range.begin));
}

LocalHoverInput::Kind kindOf(ketplus::syntax::LocalKind kind) {
    switch (kind) {
    case ketplus::syntax::LocalKind::parameter:
        return LocalHoverInput::Kind::parameter;
    case ketplus::syntax::LocalKind::variable:
        return LocalHoverInput::Kind::variable;
    case ketplus::syntax::LocalKind::function:
        return LocalHoverInput::Kind::function;
    case ketplus::syntax::LocalKind::classType:
        return LocalHoverInput::Kind::classType;
    case ketplus::syntax::LocalKind::type:
        return LocalHoverInput::Kind::type;
    case ketplus::syntax::LocalKind::import:
        return LocalHoverInput::Kind::import;
    }
    return LocalHoverInput::Kind::variable;
}

// What an import names, from the declaration store; nothing when it cannot be resolved.
std::optional<HoverContent> importedContent(const ketplus::syntax::SyntaxTree& tree,
                                            const qint64 position, const QString& filePath,
                                            const QString& language) {
    if (filePath.isEmpty())
        return std::nullopt;
    const auto imported = tree.importAt(std::size_t(position));
    if (!imported)
        return std::nullopt;
    const auto declaration = codeindex::DeclarationIndex::shared().lookup(filePath, *imported);
    if (!declaration)
        return std::nullopt;
    const QString source =
        QDir(QFileInfo(filePath).canonicalPath()).relativeFilePath(declaration->filePath);
    if (declaration->isModule)
        return moduleHover(QString::fromStdString(imported->specifier), source);
    LocalHoverInput input;
    input.kind = kindOf(declaration->kind);
    input.signature = declaration->signature;
    input.comment = declaration->comment;
    input.language = language;
    return importedHover(input, source);
}

QString codeLanguageFor(const QString& filePath) {
    const std::string path = filePath.toStdString();
    return ketplus::syntax::treeGrammarForPath(path) == "javascript" ? QStringLiteral("javascript")
                                                                     : QStringLiteral("typescript");
}

} // namespace

EditorHover::EditorHover(EditorWidget* editor) : QObject(editor), editor_(editor) {
    const int delay = faifo::hoverCardRecipe(faifo::Appearance::instance().theme()).delayMs;
    editor_->send(message(Scintilla::Message::SetMouseDwellTime),
                  static_cast<uptr_t>(delay > 0 ? delay : 500));
    connect(editor_, &ScintillaEditBase::dwellStart, this, &EditorHover::dwellStart);
}

EditorHover::~EditorHover() {
    if (card_)
        card_->deleteLater();
}

faifo::HoverCard* EditorHover::card() const { return card_.data(); }

void EditorHover::dwellStart(int x, int y) {
    if (QApplication::mouseButtons() != Qt::NoButton)
        return;
    const auto position = editor_->send(message(Scintilla::Message::PositionFromPointClose),
                                        static_cast<uptr_t>(x), static_cast<sptr_t>(y));
    if (position < 0)
        return;
    hoverAt(position);
}

EditorHover::Answer EditorHover::answerAt(qint64 position) const {
    Answer answer;
    answer.start = editor_->send(message(Scintilla::Message::WordStartPosition),
                                 static_cast<uptr_t>(position), 1);
    answer.end = editor_->send(message(Scintilla::Message::WordEndPosition),
                               static_cast<uptr_t>(position), 1);
    if (answer.end <= answer.start)
        return answer;
    auto* tree = reinterpret_cast<ketplus::syntax::SyntaxTree*>(editor_->send(
        message(Scintilla::Message::PrivateLexerCall), ketplus::syntax::syntaxTreePrivateCall, 0));
    if (tree == nullptr)
        return answer;
    // The lexer reparses when it styles; hover may come first after an edit.
    const QByteArray text = editor_->text();
    if (!tree->update(std::string_view(text.constData(), std::size_t(text.size()))))
        return answer;
    const QString filePath = editor_->document().filePath();
    const QString language = codeLanguageFor(filePath);
    const auto definition = tree->definitionAt(std::size_t(position));
    // An imported name, or a member of a namespace import, shows what the other file declares,
    // and nothing when that cannot be found: the import statement is already on screen.
    if (!definition || definition->kind == ketplus::syntax::LocalKind::import) {
        answer.content = importedContent(*tree, position, filePath, language);
        return answer;
    }
    const std::string_view source = tree->text();
    LocalHoverInput input;
    input.kind = kindOf(definition->kind);
    input.name = slice(source, definition->name);
    input.signature = slice(source, definition->signature);
    input.comment = slice(source, definition->comment);
    input.language = language;
    answer.content = localHover(input);
    return answer;
}

std::optional<HoverContent> EditorHover::contentAt(qint64 position) const {
    return answerAt(position).content;
}

void EditorHover::hoverAt(qint64 position) {
    const Answer answer = answerAt(position);
    if (answer.content)
        show(*answer.content, answer.start, answer.end);
}

QRect EditorHover::targetRect(qint64 start, qint64 end) const {
    const auto x1 = editor_->send(message(Scintilla::Message::PointXFromPosition), 0,
                                  static_cast<sptr_t>(start));
    const auto x2 =
        editor_->send(message(Scintilla::Message::PointXFromPosition), 0, static_cast<sptr_t>(end));
    const auto y = editor_->send(message(Scintilla::Message::PointYFromPosition), 0,
                                 static_cast<sptr_t>(start));
    const auto line =
        editor_->send(message(Scintilla::Message::LineFromPosition), static_cast<uptr_t>(start));
    const auto height =
        editor_->send(message(Scintilla::Message::TextHeight), static_cast<uptr_t>(line));
    return QRect(int(x1), int(y), std::max(1, int(x2 - x1)), int(height));
}

void EditorHover::show(const HoverContent& content, qint64 start, qint64 end) {
    if (content.isEmpty())
        return;
    if (!card_) {
        card_ = new faifo::HoverCard(editor_);
        card_->hide();
    }
    card_->clear();
    if (!content.code.isEmpty())
        card_->setCode(content.code, content.language);
    if (!content.markdown.isEmpty())
        card_->setMarkdown(content.markdown);
    if (!content.footer.isEmpty())
        card_->setFooter(content.footer);
    card_->showFor(editor_->viewport(), targetRect(start, end));
}

} // namespace faifocode
