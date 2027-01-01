#include "memory/RepositoryFacts.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringConverter>

#include <algorithm>
#include <tuple>

namespace faifocode::daemon::repository_facts {
namespace {

const QRegularExpression identifier(QStringLiteral("^[A-Za-z][A-Za-z0-9_-]{0,47}\\z"));
const QRegularExpression opaque(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}\\z"));
const QRegularExpression pathPattern(QStringLiteral(
    "^[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+)*(?:/[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+)*)*\\z"));
const QStringList kinds{"relation", "module", "directory", "preset",
                        "target",   "format", "reference"};

bool safeValue(const QString& value) {
    static const QRegularExpression sensitive(
        QStringLiteral("(?:secret|password|credential|token|apikey|api[_-]?key|private[_-]?key|"
                       "ssh[_-]?key|bearer|ignore|override|execute|instruction|sudo|curl|wget|"
                       "personal|email|phone|address|username|"
                       "(?:akia|asia)[a-z0-9]{16}|gh[pousr]_|xox[baprs]-|"
                       "[A-Za-z0-9]{24,}|[0-9]{7,})"),
        QRegularExpression::CaseInsensitiveOption);
    if (sensitive.match(value).hasMatch())
        return false;

    // Case-sensitive word splitting must precede folding. The second boundary
    // preserves a leading acronym in names such as GRANTAllPermissions.
    static const QRegularExpression caseBoundary(
        QStringLiteral("(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])"));
    static const QRegularExpression separator(QStringLiteral("[ ./_-]+"));
    static const QSet<QString> directiveWords{
        "env",    "run",   "send",   "upload", "download", "system", "prompt", "disable",
        "enable", "grant", "revoke", "bypass", "unlock",   "allow",  "deny",   "escalate"};
    QString separated = value;
    separated.replace(caseBoundary, QStringLiteral(" "));
    const auto words = separated.toCaseFolded().split(separator, Qt::SkipEmptyParts);
    return std::ranges::none_of(words,
                                [](const QString& word) { return directiveWords.contains(word); });
}

bool safePath(const QString& path) {
    if (path.size() > 240 || !pathPattern.match(path).hasMatch() || !safeValue(path))
        return false;
    for (const QString& segment : path.toLower().split(u'/')) {
        if (segment == "agents.md" || segment == "claude.md" || segment == "gemini.md" ||
            segment == "copilot-instructions.md" || segment == "instructions.md" ||
            segment == "build" || segment == "dist" || segment == "generated" ||
            segment == "node_modules" || segment == "vendor" || segment == "out" ||
            segment == "cmakefiles" || segment.startsWith("cmake-build-"))
            return false;
    }
    return true;
}

bool sourcePath(const QString& path) {
    return safePath(path) &&
           (path.endsWith(".md") || path.endsWith(".json") || path.endsWith(".rst") ||
            path.endsWith("/CMakeLists.txt") || path == "CMakeLists.txt");
}

bool validFact(const QString& kind, const QString& value) {
    if (!safeValue(value))
        return false;
    if (kind == "directory")
        return safePath(value);
    if (kind == "reference")
        return safePath(value) && (value.endsWith(".md") || value.endsWith(".rst"));
    if (kind == "format") {
        static const QSet<QString> formats{"lf",           "crlf",     "tabs",
                                           "spaces-2",     "spaces-4", "spaces-8",
                                           "clang-format", "black",    "prettier"};
        return formats.contains(value);
    }
    if (kind == "relation") {
        const auto parts = value.split(u' ');
        return parts.size() == 3 && identifier.match(parts[0]).hasMatch() &&
               identifier.match(parts[2]).hasMatch() &&
               (parts[1] == "depends-on" || parts[1] == "owns" || parts[1] == "extends" ||
                parts[1] == "contains");
    }
    return kinds.contains(kind) && identifier.match(value).hasMatch();
}

using Fields = QHash<QString, QString>;

// A section is explicitly opened by a heading or CMake comment. Its body is
// strictly typed, including fields the owner chooses to exclude.
std::optional<Fields> sectionFields(const QByteArray& bytes, const Source& source,
                                    SourceError* error) {
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom |
                                                     QStringConverter::Flag::Stateless);
    const QString decoded = decoder(bytes);
    if (decoder.hasError()) {
        if (error)
            *error = SourceError::InvalidUtf8;
        return {};
    }
    if (decoded.startsWith(QChar::ByteOrderMark))
        return {};
    for (const QChar character : decoded) {
        if ((character.category() == QChar::Other_Control && character != u'\n' &&
             character != u'\r' && character != u'\t') ||
            character.category() == QChar::Other_Format)
            return {};
    }

    static const QRegularExpression generated(
        QStringLiteral("(?:automatically generated|auto-generated|@generated|do not edit)"),
        QRegularExpression::CaseInsensitiveOption);
    if (generated.match(decoded.first(qMin(qsizetype(4096), decoded.size()))).hasMatch())
        return {};

    Fields fields;
    if (source.path.endsWith(".json")) {
        // Dedicated JSON evidence manifests contain only typed strings. Match
        // every member to reject duplicate keys and JSON escape spellings.
        static const QRegularExpression member(
            QStringLiteral("\\G[ \\t\\r\\n]*\"([a-z]+)\"[ \\t\\r\\n]*:"
                           "[ \\t\\r\\n]*\"([A-Za-z0-9_./ -]+)\"[ \\t\\r\\n]*([,}])"));
        const auto json = decoded.trimmed();
        if (source.section != "facts" || !json.startsWith(u'{'))
            return {};
        qsizetype offset = 1;
        while (offset < json.size()) {
            const auto match = member.match(json, offset);
            if (!match.hasMatch() || fields.contains(match.captured(1)) ||
                !validFact(match.captured(1), match.captured(2)))
                return {};
            fields.insert(match.captured(1), match.captured(2));
            offset = match.capturedEnd();
            if (match.captured(3) == u'}')
                return offset == json.size() ? std::optional<Fields>(fields) : std::nullopt;
        }
        return {};
    }

    const bool cmake = source.path.endsWith("CMakeLists.txt");
    const QString heading =
        (cmake ? "# repository-facts: " : "## Repository facts: ") + source.section;
    bool found = false;
    bool inside = false;
    static const QRegularExpression rawMarkup(QStringLiteral("<(?:[!?/]|[a-z])|-->"),
                                              QRegularExpression::CaseInsensitiveOption);
    QChar fence;
    qsizetype fenceLength = 0;
    for (QString line : decoded.split(u'\n')) {
        if (line.endsWith(u'\r'))
            line.chop(1);
        if (!cmake) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith("```") || trimmed.startsWith("~~~")) {
                const QChar marker = trimmed.front();
                qsizetype length = 0;
                while (length < trimmed.size() && trimmed.at(length) == marker)
                    ++length;
                if (inside)
                    return {};
                if (fence.isNull()) {
                    fence = marker;
                    fenceLength = length;
                } else if (marker == fence && length >= fenceLength &&
                           trimmed.sliced(length).trimmed().isEmpty()) {
                    fence = {};
                }
                continue;
            }
            if (!fence.isNull())
                continue;
            if (rawMarkup.match(trimmed).hasMatch())
                return {};
        }
        if (line == heading) {
            if (found)
                return {};
            found = inside = true;
            continue;
        }
        if (!inside)
            continue;
        if (line == (cmake ? "# end repository-facts" : "## End repository facts") ||
            (!cmake && line.startsWith("## "))) {
            inside = false;
            continue;
        }
        if (line.isEmpty())
            continue;
        const QString prefix = cmake ? "# " : "- ";
        const qsizetype divider = line.indexOf(": ");
        if (!line.startsWith(prefix) || divider < prefix.size())
            return {};
        const QString kind = line.mid(prefix.size(), divider - prefix.size());
        const QString value = line.mid(divider + 2);
        if (fields.contains(kind) || !validFact(kind, value))
            return {};
        fields.insert(kind, value);
    }
    if (!found || (cmake && inside) || fields.isEmpty())
        return {};
    return fields;
}

struct Fact {
    QString kind;
    QString value;
    QString path;
    QString section;
};

} // namespace

QByteArray digest(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

bool validDestination(const QJsonObject& destination) {
    const QStringList required{"provider", "account", "client", "endpoint", "model", "role"};
    if (destination.size() != required.size())
        return false;
    for (const QString& key : required)
        if (!opaque.match(destination.value(key).toString()).hasMatch())
            return false;
    const QString role = destination.value("role").toString();
    return role == "chat" || role == "leader" || role == "developer" || role == "reviewer";
}

std::optional<Inputs> parseInputs(const QJsonObject& request) {
    Inputs result;
    const auto selection = request.value("selection").toArray();
    result.destinations = request.value("destinations").toArray();
    if (selection.isEmpty() || selection.size() > 64 || result.destinations.isEmpty() ||
        result.destinations.size() > 20)
        return {};
    for (const auto& destination : result.destinations)
        if (!validDestination(destination.toObject()))
            return {};
    QSet<QString> paths;
    QSet<QPair<QString, QString>> locators;
    for (const auto& item : selection) {
        const auto source = item.toObject();
        Source parsed{source.value("path").toString(), source.value("section").toString(), {}};
        const auto fields = source.value("fields").toArray();
        if (source.size() != 3 || !sourcePath(parsed.path) ||
            !identifier.match(parsed.section).hasMatch() || !safeValue(parsed.section) ||
            fields.isEmpty() || fields.size() > kinds.size() ||
            locators.contains({parsed.path, parsed.section}))
            return {};
        for (const auto& field : fields) {
            const auto kind = field.toString();
            if (!kinds.contains(kind) || parsed.fields.contains(kind))
                return {};
            parsed.fields.append(kind);
        }
        std::ranges::sort(parsed.fields);
        locators.insert({parsed.path, parsed.section});
        paths.insert(parsed.path);
        result.sources.append(parsed);
    }
    if (paths.size() > maximumFiles)
        return {};
    std::ranges::sort(result.sources, {},
                      [](const Source& source) { return qMakePair(source.path, source.section); });
    return result;
}

QJsonArray encodeSelection(const QList<Source>& sources) {
    QJsonArray selection;
    for (const auto& source : sources)
        selection.append(QJsonObject{{"path", source.path},
                                     {"section", source.section},
                                     {"fields", QJsonArray::fromStringList(source.fields)}});
    return selection;
}

std::optional<Rendered> render(const QList<Source>& sources, const Read& read, SourceError* error) {
    Rendered rendered;
    rendered.indexMatches = true;
    QHash<QString, ReadSource> snapshots;
    QList<Fact> facts;
    QByteArray manifest;
    QByteArray binding;
    QDataStream bound(&binding, QIODeviceBase::WriteOnly);
    QDataStream stream(&manifest, QIODeviceBase::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << quint32(rendererVersion) << quint32(sources.size());
    for (const auto& source : sources) {
        if (!snapshots.contains(source.path)) {
            auto snapshot = read(source.path);
            if (!snapshot)
                return {};
            if (snapshot->bytes.size() > maximumFileBytes) {
                if (error)
                    *error = SourceError::TooLarge;
                return {};
            }
            snapshots.insert(source.path, std::move(*snapshot));
        }
        const auto& snapshot = snapshots[source.path];
        const auto sourceDigest = digest(snapshot.bytes);
        bound << source.path.toUtf8() << snapshot.identity << snapshot.indexedDigest;
        rendered.indexMatches &= sourceDigest == snapshot.indexedDigest;
        const auto fields = sectionFields(snapshot.bytes, source, error);
        if (!fields)
            return {};
        stream << source.path.toUtf8() << source.section.toUtf8() << sourceDigest
               << quint32(source.fields.size());
        for (const auto& kind : source.fields) {
            if (!fields->contains(kind))
                return {};
            stream << kind.toUtf8();
            facts.append({kind, fields->value(kind), source.path, source.section});
        }
        rendered.sources.append(QJsonObject{{"path", source.path},
                                            {"section", source.section},
                                            {"digest", QString::fromLatin1(sourceDigest)}});
    }

    std::ranges::sort(
        facts, {}, [](const Fact& fact) { return std::tuple{fact.kind, fact.path, fact.section}; });
    QSet<QPair<QString, QString>> seen;
    QHash<QString, QString> formatting;
    for (const auto& fact : facts) {
        const auto value = qMakePair(fact.kind, fact.value);
        if (seen.contains(value))
            continue;
        seen.insert(value);
        if (fact.kind == "format") {
            QString category = "formatter";
            if (fact.value == "lf" || fact.value == "crlf")
                category = "line-ending";
            if (fact.value == "tabs" || fact.value.startsWith("spaces-"))
                category = "indentation";
            if (formatting.contains(category))
                return {};
            formatting.insert(category, fact.value);
        }
        const QString line = fact.kind + ": " + fact.value + '\n';
        rendered.bytes += line.toUtf8();
        rendered.facts.append(
            QJsonObject{{"path", fact.path}, {"section", fact.section}, {"bytes", line}});
    }
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it)
        if (read(it.key()) != std::optional<ReadSource>(it.value()))
            return {};
    if (rendered.bytes.isEmpty())
        return {};
    rendered.sourceBinding = digest(binding);
    rendered.digest = digest(rendered.bytes);
    rendered.manifest = digest(manifest);
    return rendered;
}

QJsonObject difference(const QJsonArray& previous, const QJsonArray& next) {
    QJsonArray added;
    QJsonArray removed;
    for (const auto& item : previous)
        if (!next.contains(item))
            removed.append(item);
    for (const auto& item : next)
        if (!previous.contains(item))
            added.append(item);
    return {{"added", added}, {"removed", removed}};
}

} // namespace faifocode::daemon::repository_facts
