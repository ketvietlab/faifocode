#include "codeindex/DeclarationIndex.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace faifocode::codeindex {
namespace {

// Parses of modules for the store get more time than a parse on the UI thread while typing.
constexpr std::uint64_t moduleParseBudgetMicros = 2'000'000;

QString toQString(const std::string& text) {
    return QString::fromUtf8(text.data(), qsizetype(text.size()));
}

Declaration declarationOf(const ketplus::syntax::ModuleExport& item, const QString& filePath) {
    Declaration result;
    result.name = toQString(item.name);
    result.kind = item.kind;
    // An ambient declaration (`export declare function f(): T;`) ends where its `;` does.
    result.signature = toQString(item.signature).trimmed();
    if (result.signature.endsWith(QLatin1Char(';')))
        result.signature.chop(1);
    result.comment = toQString(item.comment);
    result.filePath = filePath;
    return result;
}

Declaration moduleDeclaration(const QString& filePath) {
    Declaration result;
    result.name = QFileInfo(filePath).fileName();
    result.kind = ketplus::syntax::LocalKind::type;
    result.filePath = filePath;
    result.isModule = true;
    return result;
}

} // namespace

DeclarationIndex::DeclarationIndex(QString storePath)
    : DeclarationIndex(std::move(storePath), Limits{}) {}

DeclarationIndex::DeclarationIndex(QString storePath, Limits limits)
    : limits_(limits), store_(std::move(storePath)) {}

QString DeclarationIndex::defaultStorePath() {
    const QString overridden = qEnvironmentVariable("FAIFOCODE_DECLARATION_STORE");
    if (!overridden.isEmpty())
        return overridden;
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
           QStringLiteral("/FaifoCode/declarations.sqlite");
}

DeclarationIndex& DeclarationIndex::shared() {
    static DeclarationIndex index(defaultStorePath());
    return index;
}

QByteArray DeclarationIndex::blobId(const QByteArray& content) {
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray("blob ") + QByteArray::number(content.size()) + '\0');
    hash.addData(content);
    return hash.result();
}

std::optional<qint64> DeclarationIndex::moduleFor(const QString& filePath) {
    if (!opened_) {
        opened_ = true;
        store_.open();
    }
    if (!store_.isOpen())
        return std::nullopt;
    const QFileInfo info(filePath);
    if (!info.isFile() || info.size() > limits_.maxFileBytes)
        return std::nullopt;
    const QDateTime modified = info.lastModified();
    if (const auto known = files_.constFind(filePath);
        known != files_.constEnd() && known->modified == modified && known->size == info.size()) {
        ++counters_.cached;
        return known->module;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray content = file.read(limits_.maxFileBytes + 1);
    if (content.size() > limits_.maxFileBytes)
        return std::nullopt;
    const QByteArray id = blobId(content);
    std::optional<qint64> module = store_.module(id);
    if (module) {
        ++counters_.reused;
    } else {
        const std::string path = filePath.toStdString();
        const std::string_view grammar = ketplus::syntax::treeGrammarForPath(path);
        ketplus::syntax::SyntaxTree::Limits parseLimits;
        parseLimits.maxBytes = std::size_t(limits_.maxFileBytes);
        parseLimits.parseBudgetMicros = moduleParseBudgetMicros;
        const auto summary =
            grammar.empty()
                ? std::nullopt
                : ketplus::syntax::summarizeModule(
                      grammar, std::string_view(content.constData(), std::size_t(content.size())),
                      parseLimits);
        // A file that cannot be read as a module is stored empty, so it is not parsed again.
        module =
            store_.add(id, content.size(), summary ? *summary : ketplus::syntax::ModuleSummary{});
        if (!module)
            return std::nullopt;
        ++counters_.parsed;
    }
    files_.insert(filePath, {modified, info.size(), *module});
    return module;
}

std::optional<Declaration> DeclarationIndex::lookup(const QString& fromFile,
                                                    const ketplus::syntax::ModuleImport& import) {
    const auto target = resolver_.resolve(fromFile, toQString(import.specifier));
    if (!target)
        return std::nullopt;
    QSet<QString> visited;
    return find(*target, toQString(import.importedName), 0, visited);
}

std::optional<Declaration> DeclarationIndex::find(const QString& filePath, const QString& name,
                                                  const int depth, QSet<QString>& visited) {
    if (name == QLatin1String("*"))
        return moduleDeclaration(filePath);
    const QString key = filePath + QLatin1Char('\n') + name;
    if (depth > limits_.maxReexportDepth || visited.contains(key))
        return std::nullopt;
    visited.insert(key);
    const auto module = moduleFor(filePath);
    if (!module)
        return std::nullopt;
    if (const auto item = store_.exportOf(*module, name))
        return declarationOf(*item, filePath);
    const auto reexports = store_.reexportsOf(*module);
    for (const auto& item : reexports) {
        if (toQString(item.name) != name)
            continue;
        const auto target = resolver_.resolve(filePath, toQString(item.specifier));
        if (target)
            return find(*target, toQString(item.importedName), depth + 1, visited);
    }
    // `export * from` passes on every name but the default.
    if (name == QLatin1String("default"))
        return std::nullopt;
    for (const auto& item : reexports) {
        if (!item.name.empty() || item.importedName != "*")
            continue;
        const auto target = resolver_.resolve(filePath, toQString(item.specifier));
        if (!target)
            continue;
        if (auto found = find(*target, name, depth + 1, visited))
            return found;
    }
    return std::nullopt;
}

} // namespace faifocode::codeindex
