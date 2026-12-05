#pragma once

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QStringView>

#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ketplus::codeintel {

// Unit of a SCIP position's character offset (`Document.position_encoding`).
enum class ScipEncoding : std::uint8_t { utf8, utf16, utf32 };

// A half-open [start, end) range; lines and characters are 0-based.
struct ScipRange final {
    int startLine{0};
    int startCharacter{0};
    int endLine{0};
    int endCharacter{0};

    [[nodiscard]] bool contains(int line, int character) const noexcept;
    friend bool operator==(const ScipRange&, const ScipRange&) = default;
};

// `SymbolRole` bits that hover reads.
namespace scipRole {
inline constexpr int definition = 0x1;
inline constexpr int import = 0x2;
} // namespace scipRole

struct ScipOccurrence final {
    ScipRange range;
    std::string symbol;
    int roles{0};
    std::vector<std::string> overrideDocumentation;
};

struct ScipSymbol final {
    std::string symbol;
    std::vector<std::string> documentation; // CommonMark
    std::string signature;                  // `signature_documentation.text`
    std::string signatureLanguage;
    std::string displayName;
    int kind{0};
};

struct ScipDocument final {
    std::string relativePath;
    std::string language;
    ScipEncoding encoding{ScipEncoding::utf16};
    std::vector<ScipOccurrence> occurrences; // ordered by start position
    std::vector<ScipSymbol> symbols;
};

// A SCIP index (sourcegraph/scip `scip.proto`) read without a protobuf library. Opening maps the
// file and records where each document and each global symbol's information sit; documents are
// decoded only when asked for and a few are kept. The index is untrusted input: anything
// malformed is rejected when opening, never read past. Lookups are thread-safe.
struct ScipIndexLimits final {
    qint64 maxFileBytes{512LL * 1024 * 1024};
    int cachedDocuments{8};
};

class ScipIndex final {
  public:
    using Limits = ScipIndexLimits;

    // Null with `error` set when the file is missing, too large or not a SCIP index.
    [[nodiscard]] static std::unique_ptr<ScipIndex> open(const QString& path, QString* error,
                                                         Limits limits);
    [[nodiscard]] static std::unique_ptr<ScipIndex> open(const QString& path, QString* error) {
        return open(path, error, Limits{});
    }
    [[nodiscard]] static std::unique_ptr<ScipIndex> fromBytes(QByteArray bytes, QString* error,
                                                              Limits limits = {});
    ~ScipIndex();
    ScipIndex(const ScipIndex&) = delete;
    ScipIndex& operator=(const ScipIndex&) = delete;

    [[nodiscard]] const std::string& toolName() const noexcept { return toolName_; }
    [[nodiscard]] const std::string& toolVersion() const noexcept { return toolVersion_; }
    // `Metadata.project_root`, a URI such as `file:///path/to/project/`.
    [[nodiscard]] const std::string& projectRoot() const noexcept { return projectRoot_; }
    [[nodiscard]] std::vector<std::string> documentPaths() const;
    [[nodiscard]] bool hasDocument(std::string_view relativePath) const;
    [[nodiscard]] std::size_t symbolCount() const noexcept { return symbols_.size(); }
    [[nodiscard]] qint64 sizeBytes() const noexcept { return qint64(data_.size()); }

    [[nodiscard]] std::shared_ptr<const ScipDocument> document(std::string_view relativePath) const;
    // The narrowest occurrence containing the position, in the document's encoding.
    [[nodiscard]] std::optional<ScipOccurrence> occurrenceAt(std::string_view relativePath,
                                                             int line, int character) const;
    // Information for `symbol`: a document-local symbol (`local N`) from `relativePath`, a global
    // one from the document that defines it or from `external_symbols`.
    [[nodiscard]] std::optional<ScipSymbol> symbolInformation(std::string_view symbol,
                                                              std::string_view relativePath) const;

    // The character offset `utf16Column` of `line` is at, in `encoding`.
    [[nodiscard]] static int characterFor(QStringView line, int utf16Column, ScipEncoding encoding);

  private:
    ScipIndex() = default;
    bool scan(QString* error);

    QFile file_;
    QByteArray owned_;
    std::string_view data_;
    Limits limits_;
    std::string toolName_;
    std::string toolVersion_;
    std::string projectRoot_;
    std::unordered_map<std::string_view, std::string_view> documents_;
    std::unordered_map<std::string_view, std::string_view> symbols_;

    mutable std::mutex mutex_;
    mutable std::list<std::shared_ptr<const ScipDocument>> cache_;
};

} // namespace ketplus::codeintel
