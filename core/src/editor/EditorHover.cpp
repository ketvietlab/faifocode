#include "editor/EditorHover.h"

#include "codeintel/ScipIndexer.h"
#include "codeintel/ScipLookup.h"
#include "editor/EditorWidget.h"

#include "FaifoAppearance.h"
#include "FaifoHoverCard.h"
#include "FaifoRecipes.h"

#include <ketplus/syntax/Lexers.h>
#include <ketplus/syntax/SyntaxTree.h>

#include <Scintilla.h>
#include <ScintillaMessages.h>

#include <QApplication>
#include <QFutureWatcher>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

namespace ketplus {
namespace {

using codeintel::HoverContent;
using codeintel::LocalHoverInput;

constexpr auto indexLink = "ketplus-codeindex:index";

unsigned int message(Scintilla::Message value) { return static_cast<unsigned int>(value); }

QString slice(const std::string_view text, const syntax::ByteRange range) {
    if (range.empty() || range.end > text.size())
        return {};
    return QString::fromUtf8(text.data() + range.begin, qsizetype(range.end - range.begin));
}

LocalHoverInput::Kind kindOf(syntax::LocalKind kind) {
    switch (kind) {
    case syntax::LocalKind::parameter:
        return LocalHoverInput::Kind::parameter;
    case syntax::LocalKind::variable:
        return LocalHoverInput::Kind::variable;
    case syntax::LocalKind::function:
        return LocalHoverInput::Kind::function;
    case syntax::LocalKind::classType:
        return LocalHoverInput::Kind::classType;
    case syntax::LocalKind::type:
        return LocalHoverInput::Kind::type;
    case syntax::LocalKind::import:
        return LocalHoverInput::Kind::import;
    }
    return LocalHoverInput::Kind::variable;
}

QString codeLanguageFor(const QString& filePath) {
    const std::string path = filePath.toStdString();
    return syntax::treeGrammarForPath(path) == "javascript" ? QStringLiteral("javascript")
                                                            : QStringLiteral("typescript");
}

} // namespace

EditorHover::EditorHover(EditorWidget* editor) : QObject(editor), editor_(editor) {
    const int delay = faifo::hoverCardRecipe(faifo::Appearance::instance().theme()).delayMs;
    editor_->send(message(Scintilla::Message::SetMouseDwellTime),
                  static_cast<uptr_t>(delay > 0 ? delay : 500));
    connect(editor_, &ScintillaEditBase::dwellStart, this, &EditorHover::dwellStart);
    connect(editor_, &ScintillaEditBase::dwellEnd, this, [this](int, int) {
        // A lookup still running for the old position is no longer wanted.
        if (!card_ || !card_->isVisible())
            ++generation_;
    });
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

EditorHover::Pending EditorHover::localAt(qint64 position) const {
    Pending pending;
    pending.start = editor_->send(message(Scintilla::Message::WordStartPosition),
                                  static_cast<uptr_t>(position), 1);
    pending.end = editor_->send(message(Scintilla::Message::WordEndPosition),
                                static_cast<uptr_t>(position), 1);
    if (pending.end <= pending.start)
        return pending;
    auto* tree = reinterpret_cast<syntax::SyntaxTree*>(editor_->send(
        message(Scintilla::Message::PrivateLexerCall), syntax::syntaxTreePrivateCall, 0));
    if (tree == nullptr)
        return pending;
    // The lexer reparses when it styles; hover may come first after an edit.
    const QByteArray text = editor_->text();
    if (!tree->update(std::string_view(text.constData(), std::size_t(text.size()))))
        return pending;
    const auto definition = tree->definitionAt(std::size_t(position));
    if (!definition)
        return pending;
    const std::string_view source = tree->text();
    LocalHoverInput input;
    input.kind = kindOf(definition->kind);
    input.name = slice(source, definition->name);
    input.signature = slice(source, definition->signature);
    input.comment = slice(source, definition->comment);
    input.language = codeLanguageFor(editor_->document().filePath());
    if (input.kind == LocalHoverInput::Kind::import) {
        pending.import = true;
        pending.importStatement = input.signature;
        return pending;
    }
    pending.local = codeintel::localHover(input);
    pending.combineType =
        definition->type.empty() && (input.kind == LocalHoverInput::Kind::variable ||
                                     input.kind == LocalHoverInput::Kind::parameter);
    return pending;
}

std::optional<HoverContent> EditorHover::localContentAt(qint64 position) const {
    return localAt(position).local;
}

void EditorHover::hoverAt(qint64 position) {
    ++generation_;
    Pending pending = localAt(position);
    if (pending.end <= pending.start)
        return;
    if (pending.local && !pending.combineType) {
        ++answers_;
        show(*pending.local, pending.start, pending.end);
        emit answered();
        return;
    }
    if (pending.local)
        show(*pending.local, pending.start, pending.end);
    lookUpIndex(pending);
}

void EditorHover::lookUpIndex(const Pending& pending) {
    const QString filePath = editor_->document().filePath();
    if (filePath.isEmpty() || codeintel::ScipLookup::languageFor(filePath).isEmpty()) {
        ++answers_;
        emit answered();
        return;
    }
    const quint64 generation = generation_;
    const QByteArray buffer = editor_->text();
    const auto line = editor_->send(message(Scintilla::Message::LineFromPosition),
                                    static_cast<uptr_t>(pending.start));
    const auto lineStart =
        editor_->send(message(Scintilla::Message::PositionFromLine), static_cast<uptr_t>(line));
    const auto column =
        editor_->send(message(Scintilla::Message::CountCodeUnits), static_cast<uptr_t>(lineStart),
                      static_cast<sptr_t>(pending.start));
    auto* watcher = new QFutureWatcher<codeintel::ScipHoverResult>(this);
    connect(watcher, &QFutureWatcher<codeintel::ScipHoverResult>::finished, this,
            [this, watcher, generation, pending, filePath] {
                watcher->deleteLater();
                const codeintel::ScipHoverResult result = watcher->result();
                ++answers_;
                if (generation != generation_ || editor_->document().filePath() != filePath) {
                    emit answered();
                    return;
                }
                using Status = codeintel::ScipHoverResult::Status;
                if (result.status == Status::found) {
                    HoverContent content = result.content;
                    if (pending.local) {
                        // The file's own text for what it says, the index for the type.
                        if (content.markdown.isEmpty())
                            content.markdown = pending.local->markdown;
                    }
                    show(content, pending.start, pending.end);
                } else if (pending.import) {
                    HoverContent content;
                    content.code = codeintel::trimCode(pending.importStatement);
                    content.language = codeLanguageFor(filePath);
                    if (result.status == Status::noIndex &&
                        codeintel::ScipIndexer::shared().available(filePath)) {
                        content.footer =
                            codeintel::ScipIndexer::shared().isQueued(filePath)
                                ? QStringLiteral("Indexing the project…")
                                : QStringLiteral("No index for this project. [Index it now](%1)")
                                      .arg(QString::fromLatin1(indexLink));
                    }
                    show(content, pending.start, pending.end);
                }
                emit answered();
            });
    watcher->setFuture(QtConcurrent::run([filePath, buffer, line, column] {
        return codeintel::ScipLookup::shared().hoverAt(filePath, buffer, int(line), int(column));
    }));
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
        connect(card_, &faifo::HoverCard::linkActivated, this, &EditorHover::handleLink);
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

void EditorHover::handleLink(const QUrl& url) {
    if (url.toString() != QString::fromLatin1(indexLink))
        return;
    const QString filePath = editor_->document().filePath();
    QString error;
    auto& indexer = codeintel::ScipIndexer::shared();
    const bool queued = indexer.request(filePath, &error);
    if (card_ && card_->isVisible())
        card_->setFooter(queued ? QStringLiteral("Indexing the project…") : error);
}

void EditorHover::dismiss() {
    ++generation_;
    if (card_)
        card_->dismiss();
}

} // namespace ketplus
