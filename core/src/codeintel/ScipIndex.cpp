#include "codeintel/ScipIndex.h"

#include "codeintel/ProtoReader.h"

#include <QCoreApplication>

#include <algorithm>
#include <tuple>

namespace ketplus::codeintel {
namespace {

// Field numbers from sourcegraph/scip `scip.proto`.
namespace index {
constexpr std::uint32_t metadata = 1, documents = 2, externalSymbols = 3;
}
namespace metadata {
constexpr std::uint32_t toolInfo = 2, projectRoot = 3;
}
namespace toolInfo {
constexpr std::uint32_t name = 1, version = 2;
}
namespace document {
constexpr std::uint32_t relativePath = 1, occurrences = 2, symbols = 3, language = 4,
                        positionEncoding = 6;
}
namespace occurrence {
constexpr std::uint32_t range = 1, symbol = 2, symbolRoles = 3, overrideDocumentation = 4,
                        singleLineRange = 8, multiLineRange = 9;
}
namespace symbolInformation {
constexpr std::uint32_t symbol = 1, documentation = 3, kind = 5, displayName = 6,
                        signatureDocumentation = 7;
}
namespace signature {
constexpr std::uint32_t language = 4, text = 5;
}

QString tr(const char* text) { return QCoreApplication::translate("ScipIndex", text); }

bool isLocal(std::string_view symbol) { return symbol.rfind("local ", 0) == 0; }

std::optional<ScipRange> typedRange(std::string_view bytes, bool singleLine) {
    ProtoReader reader(bytes);
    int values[4] = {0, 0, 0, 0};
    while (reader.next()) {
        const auto field = reader.field();
        if (field >= 1 && field <= (singleLine ? 3u : 4u))
            values[field - 1] = reader.int32();
    }
    if (reader.failed())
        return std::nullopt;
    if (singleLine)
        return ScipRange{values[0], values[1], values[0], values[2]};
    return ScipRange{values[0], values[1], values[2], values[3]};
}

std::optional<ScipOccurrence> decodeOccurrence(std::string_view bytes) {
    ProtoReader reader(bytes);
    ScipOccurrence result;
    std::vector<int> legacy;
    std::optional<ScipRange> typed;
    while (reader.next()) {
        switch (reader.field()) {
        case occurrence::range:
            reader.int32s([&](std::int32_t value) {
                if (legacy.size() < 5)
                    legacy.push_back(value);
            });
            break;
        case occurrence::singleLineRange:
        case occurrence::multiLineRange:
            typed = typedRange(reader.bytes(), reader.field() == occurrence::singleLineRange);
            if (!typed)
                return std::nullopt;
            break;
        case occurrence::symbol:
            result.symbol = std::string(reader.bytes());
            break;
        case occurrence::symbolRoles:
            result.roles = reader.int32();
            break;
        case occurrence::overrideDocumentation:
            result.overrideDocumentation.emplace_back(reader.bytes());
            break;
        default:
            reader.skip();
        }
    }
    if (reader.failed())
        return std::nullopt;
    if (typed) {
        result.range = *typed;
    } else if (legacy.size() == 3) {
        result.range = {legacy[0], legacy[1], legacy[0], legacy[2]};
    } else if (legacy.size() == 4) {
        result.range = {legacy[0], legacy[1], legacy[2], legacy[3]};
    } else {
        return std::nullopt;
    }
    return result;
}

std::optional<ScipSymbol> decodeSymbol(std::string_view bytes) {
    ProtoReader reader(bytes);
    ScipSymbol result;
    while (reader.next()) {
        switch (reader.field()) {
        case symbolInformation::symbol:
            result.symbol = std::string(reader.bytes());
            break;
        case symbolInformation::documentation:
            result.documentation.emplace_back(reader.bytes());
            break;
        case symbolInformation::kind:
            result.kind = reader.int32();
            break;
        case symbolInformation::displayName:
            result.displayName = std::string(reader.bytes());
            break;
        case symbolInformation::signatureDocumentation: {
            ProtoReader signatureReader(reader.bytes());
            while (signatureReader.next()) {
                if (signatureReader.field() == signature::text)
                    result.signature = std::string(signatureReader.bytes());
                else if (signatureReader.field() == signature::language)
                    result.signatureLanguage = std::string(signatureReader.bytes());
                else
                    signatureReader.skip();
            }
            if (signatureReader.failed())
                return std::nullopt;
            break;
        }
        default:
            reader.skip();
        }
    }
    if (reader.failed())
        return std::nullopt;
    return result;
}

// The `symbol` field of a SymbolInformation message, without decoding the rest.
std::optional<std::string_view> symbolName(std::string_view bytes) {
    ProtoReader reader(bytes);
    std::string_view name;
    while (reader.next()) {
        if (reader.field() == symbolInformation::symbol)
            name = reader.bytes();
        else
            reader.skip();
    }
    if (reader.failed())
        return std::nullopt;
    return name;
}

std::shared_ptr<ScipDocument> decodeDocument(std::string_view bytes) {
    auto result = std::make_shared<ScipDocument>();
    ProtoReader reader(bytes);
    while (reader.next()) {
        switch (reader.field()) {
        case document::relativePath:
            result->relativePath = std::string(reader.bytes());
            break;
        case document::language:
            result->language = std::string(reader.bytes());
            break;
        case document::positionEncoding: {
            const auto value = reader.int32();
            result->encoding = value == 1   ? ScipEncoding::utf8
                               : value == 3 ? ScipEncoding::utf32
                                            : ScipEncoding::utf16;
            break;
        }
        case document::occurrences: {
            auto occurrence = decodeOccurrence(reader.bytes());
            if (!occurrence)
                return nullptr;
            result->occurrences.push_back(std::move(*occurrence));
            break;
        }
        case document::symbols: {
            auto symbol = decodeSymbol(reader.bytes());
            if (!symbol)
                return nullptr;
            result->symbols.push_back(std::move(*symbol));
            break;
        }
        default:
            reader.skip();
        }
    }
    if (reader.failed())
        return nullptr;
    std::stable_sort(result->occurrences.begin(), result->occurrences.end(),
                     [](const ScipOccurrence& left, const ScipOccurrence& right) {
                         return std::tie(left.range.startLine, left.range.startCharacter) <
                                std::tie(right.range.startLine, right.range.startCharacter);
                     });
    return result;
}

bool before(int lineA, int characterA, int lineB, int characterB) {
    return lineA < lineB || (lineA == lineB && characterA < characterB);
}

} // namespace

bool ScipRange::contains(int line, int character) const noexcept {
    if (before(line, character, startLine, startCharacter))
        return false;
    // Half-open, but an empty range still contains its own start.
    if (startLine == endLine && startCharacter == endCharacter)
        return line == startLine && character == startCharacter;
    return before(line, character, endLine, endCharacter);
}

ScipIndex::~ScipIndex() = default;

std::unique_ptr<ScipIndex> ScipIndex::open(const QString& path, QString* error, Limits limits) {
    std::unique_ptr<ScipIndex> index(new ScipIndex);
    index->limits_ = limits;
    index->file_.setFileName(path);
    if (!index->file_.open(QIODevice::ReadOnly)) {
        if (error)
            *error = tr("Cannot open the code index: %1").arg(index->file_.errorString());
        return nullptr;
    }
    const auto size = index->file_.size();
    if (size > limits.maxFileBytes) {
        if (error)
            *error = tr("The code index is larger than the %1 MB limit.")
                         .arg(limits.maxFileBytes / (1024 * 1024));
        return nullptr;
    }
    if (size > 0) {
        const auto* mapped = index->file_.map(0, size);
        if (mapped == nullptr) {
            // Some file systems cannot map; read it instead, still within the size limit.
            index->owned_ = index->file_.readAll();
            index->data_ = std::string_view(index->owned_.constData(), index->owned_.size());
        } else {
            index->data_ =
                std::string_view(reinterpret_cast<const char*>(mapped), std::size_t(size));
        }
    }
    if (!index->scan(error))
        return nullptr;
    return index;
}

std::unique_ptr<ScipIndex> ScipIndex::fromBytes(QByteArray bytes, QString* error, Limits limits) {
    if (bytes.size() > limits.maxFileBytes) {
        if (error)
            *error = tr("The code index is larger than the %1 MB limit.")
                         .arg(limits.maxFileBytes / (1024 * 1024));
        return nullptr;
    }
    std::unique_ptr<ScipIndex> index(new ScipIndex);
    index->limits_ = limits;
    index->owned_ = std::move(bytes);
    index->data_ = std::string_view(index->owned_.constData(), index->owned_.size());
    if (!index->scan(error))
        return nullptr;
    return index;
}

bool ScipIndex::scan(QString* error) {
    const auto invalid = [&] {
        if (error)
            *error = tr("The file is not a valid SCIP code index.");
        documents_.clear();
        symbols_.clear();
        return false;
    };
    const auto addSymbol = [&](std::string_view bytes, bool external) {
        const auto name = symbolName(bytes);
        if (!name)
            return false;
        if (name->empty() || isLocal(*name))
            return true;
        // The defining document's information wins over an external stub.
        if (external)
            symbols_.try_emplace(*name, bytes);
        else
            symbols_[*name] = bytes;
        return true;
    };

    ProtoReader reader(data_);
    bool sawMetadata = false;
    std::vector<std::string_view> externals;
    while (reader.next()) {
        switch (reader.field()) {
        case index::metadata: {
            sawMetadata = true;
            ProtoReader meta(reader.bytes());
            while (meta.next()) {
                if (meta.field() == metadata::projectRoot) {
                    projectRoot_ = std::string(meta.bytes());
                } else if (meta.field() == metadata::toolInfo) {
                    ProtoReader tool(meta.bytes());
                    while (tool.next()) {
                        if (tool.field() == toolInfo::name)
                            toolName_ = std::string(tool.bytes());
                        else if (tool.field() == toolInfo::version)
                            toolVersion_ = std::string(tool.bytes());
                        else
                            tool.skip();
                    }
                    if (tool.failed())
                        return invalid();
                } else {
                    meta.skip();
                }
            }
            if (meta.failed())
                return invalid();
            break;
        }
        case index::documents: {
            const auto bytes = reader.bytes();
            ProtoReader doc(bytes);
            std::string_view path;
            while (doc.next()) {
                if (doc.field() == document::relativePath) {
                    path = doc.bytes();
                } else if (doc.field() == document::symbols) {
                    if (!addSymbol(doc.bytes(), false))
                        return invalid();
                } else {
                    doc.skip();
                }
            }
            if (doc.failed() || path.empty())
                return invalid();
            documents_[path] = bytes;
            break;
        }
        case index::externalSymbols:
            externals.push_back(reader.bytes());
            break;
        default:
            reader.skip();
        }
    }
    if (reader.failed() || !sawMetadata)
        return invalid();
    for (const auto bytes : externals) {
        if (!addSymbol(bytes, true))
            return invalid();
    }
    return true;
}

std::vector<std::string> ScipIndex::documentPaths() const {
    std::vector<std::string> paths;
    paths.reserve(documents_.size());
    for (const auto& [path, bytes] : documents_)
        paths.emplace_back(path);
    std::sort(paths.begin(), paths.end());
    return paths;
}

bool ScipIndex::hasDocument(std::string_view relativePath) const {
    return documents_.count(relativePath) != 0;
}

std::shared_ptr<const ScipDocument> ScipIndex::document(std::string_view relativePath) const {
    const auto found = documents_.find(relativePath);
    if (found == documents_.end())
        return nullptr;
    const std::lock_guard lock(mutex_);
    for (auto it = cache_.begin(); it != cache_.end(); ++it) {
        if ((*it)->relativePath == relativePath) {
            cache_.splice(cache_.begin(), cache_, it);
            return cache_.front();
        }
    }
    auto decoded = decodeDocument(found->second);
    if (!decoded)
        return nullptr;
    cache_.push_front(decoded);
    while (int(cache_.size()) > std::max(1, limits_.cachedDocuments))
        cache_.pop_back();
    return decoded;
}

std::optional<ScipOccurrence> ScipIndex::occurrenceAt(std::string_view relativePath, int line,
                                                      int character) const {
    const auto doc = document(relativePath);
    if (!doc)
        return std::nullopt;
    const ScipOccurrence* best = nullptr;
    for (const auto& occurrence : doc->occurrences) {
        const auto& range = occurrence.range;
        if (before(line, character, range.startLine, range.startCharacter))
            break; // ordered by start: nothing later can contain the position
        if (occurrence.symbol.empty() || !range.contains(line, character))
            continue;
        const auto span = [](const ScipRange& r) {
            return std::pair(r.endLine - r.startLine, r.endCharacter - r.startCharacter);
        };
        if (best == nullptr || span(range) < span(best->range))
            best = &occurrence;
    }
    if (best == nullptr)
        return std::nullopt;
    return *best;
}

std::optional<ScipSymbol> ScipIndex::symbolInformation(std::string_view symbol,
                                                       std::string_view relativePath) const {
    if (isLocal(symbol)) {
        const auto doc = document(relativePath);
        if (!doc)
            return std::nullopt;
        for (const auto& info : doc->symbols) {
            if (info.symbol == symbol)
                return info;
        }
        return std::nullopt;
    }
    const auto found = symbols_.find(symbol);
    if (found == symbols_.end())
        return std::nullopt;
    return decodeSymbol(found->second);
}

int ScipIndex::characterFor(QStringView line, int utf16Column, ScipEncoding encoding) {
    utf16Column = std::clamp(utf16Column, 0, int(line.size()));
    if (encoding == ScipEncoding::utf16)
        return utf16Column;
    const auto prefix = line.first(utf16Column);
    if (encoding == ScipEncoding::utf8)
        return int(prefix.toUtf8().size());
    return int(prefix.toUcs4().size());
}

} // namespace ketplus::codeintel
