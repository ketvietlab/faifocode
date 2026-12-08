#include "codeindex/ModuleResolver.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>
#include <limits>

namespace faifocode::codeindex {
namespace {

constexpr int maxExtendsDepth = 5;
constexpr qint64 maxConfigBytes = 1024 * 1024;

const QStringList& sourceExtensions() {
    static const QStringList extensions{
        QStringLiteral(".ts"),  QStringLiteral(".tsx"), QStringLiteral(".d.ts"),
        QStringLiteral(".mts"), QStringLiteral(".cts"), QStringLiteral(".js"),
        QStringLiteral(".jsx"), QStringLiteral(".mjs"), QStringLiteral(".cjs")};
    return extensions;
}

bool isSourceFile(const QString& path) {
    for (const QString& extension : sourceExtensions()) {
        if (path.endsWith(extension, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool isFile(const QString& path) { return QFileInfo(path).isFile(); }

// `name` of a package specifier and the rest: `@scope/pkg/sub/path` → `@scope/pkg`, `sub/path`.
std::pair<QString, QString> splitPackage(const QString& specifier) {
    const QStringList parts = specifier.split(QLatin1Char('/'));
    const int nameParts = specifier.startsWith(QLatin1Char('@')) && parts.size() > 1 ? 2 : 1;
    return {parts.mid(0, nameParts).join(QLatin1Char('/')),
            parts.mid(nameParts).join(QLatin1Char('/'))};
}

// Matches `value` against a pattern with at most one `*`; the part it stands for, or nothing.
std::optional<QString> matchStar(const QString& pattern, const QString& value) {
    const auto star = pattern.indexOf(QLatin1Char('*'));
    if (star < 0)
        return pattern == value ? std::optional<QString>(QString()) : std::nullopt;
    const QString prefix = pattern.left(star);
    const QString suffix = pattern.mid(star + 1);
    if (value.size() < prefix.size() + suffix.size() || !value.startsWith(prefix) ||
        !value.endsWith(suffix))
        return std::nullopt;
    return value.mid(prefix.size(), value.size() - prefix.size() - suffix.size());
}

// The file a package.json `exports` value names, by the conditions a type-aware bundler uses.
QString exportTarget(const QJsonValue& value) {
    if (value.isString())
        return value.toString();
    if (value.isArray()) {
        for (const QJsonValue& item : value.toArray()) {
            const QString target = exportTarget(item);
            if (!target.isEmpty())
                return target;
        }
        return {};
    }
    if (!value.isObject())
        return {};
    const QJsonObject conditions = value.toObject();
    for (const char* condition : {"types", "import", "module", "default", "node", "require"}) {
        const auto found = conditions.find(QLatin1String(condition));
        if (found != conditions.end()) {
            const QString target = exportTarget(*found);
            if (!target.isEmpty())
                return target;
        }
    }
    return {};
}

QString stripJsonComments(const QByteArray& input) {
    QString text = QString::fromUtf8(input);
    QString out;
    out.reserve(text.size());
    bool inString = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inString) {
            out += c;
            if (c == QLatin1Char('\\') && i + 1 < text.size())
                out += text.at(++i);
            else if (c == QLatin1Char('"'))
                inString = false;
            continue;
        }
        if (c == QLatin1Char('"')) {
            inString = true;
            out += c;
        } else if (c == QLatin1Char('/') && i + 1 < text.size() &&
                   text.at(i + 1) == QLatin1Char('/')) {
            while (i < text.size() && text.at(i) != QLatin1Char('\n'))
                ++i;
            out += QLatin1Char('\n');
        } else if (c == QLatin1Char('/') && i + 1 < text.size() &&
                   text.at(i + 1) == QLatin1Char('*')) {
            i += 2;
            while (i + 1 < text.size() &&
                   !(text.at(i) == QLatin1Char('*') && text.at(i + 1) == QLatin1Char('/')))
                ++i;
            ++i;
        } else {
            out += c;
        }
    }
    static const QRegularExpression trailingComma(QStringLiteral(",(\\s*[}\\]])"));
    out.replace(trailingComma, QStringLiteral("\\1"));
    return out;
}

// The package globs of a pnpm-workspace.yaml: the items of its `packages:` list.
QStringList pnpmWorkspaceGlobs(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxConfigBytes)
        return {};
    QStringList globs;
    bool inPackages = false;
    for (const QByteArray& raw : file.readAll().split('\n')) {
        const QString line = QString::fromUtf8(raw);
        const QString trimmed = line.trimmed();
        if (!line.startsWith(QLatin1Char(' ')) && !line.startsWith(QLatin1Char('-')) &&
            !trimmed.isEmpty()) {
            inPackages = trimmed.startsWith(QStringLiteral("packages:"));
            continue;
        }
        if (inPackages && trimmed.startsWith(QLatin1Char('-'))) {
            QString glob = trimmed.mid(1).trimmed();
            if (glob.size() >= 2 &&
                (glob.front() == QLatin1Char('\'') || glob.front() == QLatin1Char('"')))
                glob = glob.mid(1, glob.size() - 2);
            globs << glob;
        }
    }
    return globs;
}

} // namespace

QJsonObject readJsonWithComments(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxConfigBytes)
        return {};
    const QByteArray bytes = file.readAll();
    QJsonParseError error{};
    QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError)
        document = QJsonDocument::fromJson(stripJsonComments(bytes).toUtf8(), &error);
    return document.isObject() ? document.object() : QJsonObject();
}

void ModuleResolver::clear() {
    tsConfigs_.clear();
    workspaces_.clear();
    packageJsons_.clear();
    resolved_.clear();
}

std::optional<QString> ModuleResolver::resolve(const QString& fromFile, const QString& specifier) {
    if (specifier.isEmpty() || specifier.startsWith(QStringLiteral("node:")))
        return std::nullopt;
    const QString fromDirectory = QFileInfo(fromFile).absolutePath();
    const QString key = fromDirectory + QLatin1Char('\n') + specifier;
    if (const auto cached = resolved_.constFind(key); cached != resolved_.constEnd()) {
        if (*cached && isFile(**cached))
            return *cached;
    }
    std::optional<QString> result;
    if (specifier.startsWith(QLatin1String("./")) || specifier.startsWith(QLatin1String("../")) ||
        specifier == QLatin1String(".") || specifier == QLatin1String("..")) {
        result = resolveFile(QDir(fromDirectory).absoluteFilePath(specifier));
    } else if (QDir::isAbsolutePath(specifier)) {
        result = resolveFile(specifier);
    } else {
        const TsConfig& config = tsConfigFor(fromDirectory);
        for (const PathMapping& mapping : config.paths) {
            const auto star = matchStar(mapping.pattern, specifier);
            if (!star)
                continue;
            for (QString target : mapping.targets) {
                target.replace(QLatin1Char('*'), *star);
                result = resolveFile(QDir(config.pathsBase).absoluteFilePath(target));
                if (result)
                    break;
            }
            if (result)
                break;
        }
        if (!result && !config.baseUrl.isEmpty())
            result = resolveFile(QDir(config.baseUrl).absoluteFilePath(specifier));
        if (!result)
            result = resolvePackage(fromDirectory, specifier);
    }
    if (result) {
        const QString canonical = QFileInfo(*result).canonicalFilePath();
        if (!canonical.isEmpty())
            result = canonical;
        resolved_.insert(key, result);
    }
    return result;
}

std::optional<QString> ModuleResolver::resolveFile(const QString& base) {
    const QString clean = QDir::cleanPath(base);
    // `./util.js` written for the emitted file names `./util.ts` in the sources.
    for (const auto& [emitted, sources] :
         {std::pair<QString, QStringList>{
              QStringLiteral(".js"),
              {QStringLiteral(".ts"), QStringLiteral(".tsx"), QStringLiteral(".d.ts")}},
          {QStringLiteral(".jsx"), {QStringLiteral(".tsx")}},
          {QStringLiteral(".mjs"), {QStringLiteral(".mts"), QStringLiteral(".d.mts")}},
          {QStringLiteral(".cjs"), {QStringLiteral(".cts"), QStringLiteral(".d.cts")}}}) {
        if (!clean.endsWith(emitted))
            continue;
        const QString stem = clean.left(clean.size() - emitted.size());
        for (const QString& source : sources) {
            if (isFile(stem + source))
                return stem + source;
        }
    }
    const QFileInfo info(clean);
    if (info.isFile() && isSourceFile(clean))
        return clean;
    // A package built with `rewriteRelativeImportExtensions` (or `allowImportingTsExtensions`)
    // ships `.d.ts` files whose specifiers still name `./fn.ts`; the compiler reads `./fn.d.ts`.
    for (const auto& [source, declarations] :
         {std::pair<QString, QStringList>{QStringLiteral(".ts"),
                                          {QStringLiteral(".d.ts"), QStringLiteral(".js")}},
          {QStringLiteral(".tsx"),
           {QStringLiteral(".d.ts"), QStringLiteral(".jsx"), QStringLiteral(".js")}},
          {QStringLiteral(".mts"), {QStringLiteral(".d.mts"), QStringLiteral(".mjs")}},
          {QStringLiteral(".cts"), {QStringLiteral(".d.cts"), QStringLiteral(".cjs")}}}) {
        if (!clean.endsWith(source) || clean.endsWith(QStringLiteral(".d") + source))
            continue;
        const QString stem = clean.left(clean.size() - source.size());
        for (const QString& declaration : declarations) {
            if (isFile(stem + declaration))
                return stem + declaration;
        }
    }
    for (const QString& extension : sourceExtensions()) {
        if (isFile(clean + extension))
            return clean + extension;
    }
    if (info.isDir()) {
        if (QFileInfo::exists(clean + QStringLiteral("/package.json"))) {
            if (auto inPackage = resolveInPackage(clean, QString()))
                return inPackage;
        }
        for (const QString& extension : sourceExtensions()) {
            const QString index = clean + QStringLiteral("/index") + extension;
            if (isFile(index))
                return index;
        }
    }
    return std::nullopt;
}

std::optional<QString> ModuleResolver::resolveInPackage(const QString& packageDirectory,
                                                        const QString& subpath) {
    auto json = packageJsons_.constFind(packageDirectory);
    if (json == packageJsons_.constEnd())
        json = packageJsons_.insert(
            packageDirectory,
            readJsonWithComments(packageDirectory + QStringLiteral("/package.json")));
    const QDir directory(packageDirectory);
    const QJsonValue exports = json->value(QStringLiteral("exports"));
    if (!exports.isUndefined() && !exports.isNull()) {
        const QString key =
            subpath.isEmpty() ? QStringLiteral(".") : QStringLiteral("./") + subpath;
        QString target;
        if (exports.isObject()) {
            const QJsonObject map = exports.toObject();
            bool keyed = false;
            for (auto it = map.begin(); it != map.end(); ++it) {
                if (!it.key().startsWith(QLatin1Char('.')))
                    continue;
                keyed = true;
                const auto star = matchStar(it.key(), key);
                if (!star)
                    continue;
                target = exportTarget(it.value());
                target.replace(QLatin1Char('*'), *star);
                if (it.key() == key)
                    break; // an exact key wins over a pattern
            }
            if (!keyed && subpath.isEmpty())
                target = exportTarget(exports);
        } else if (subpath.isEmpty()) {
            target = exportTarget(exports);
        }
        if (!target.isEmpty()) {
            if (auto file = resolveFile(directory.absoluteFilePath(target)))
                return file;
        }
    }
    if (subpath.isEmpty()) {
        for (const char* field : {"types", "typings", "module", "main"}) {
            const QString value = json->value(QLatin1String(field)).toString();
            if (value.isEmpty())
                continue;
            if (auto file = resolveFile(directory.absoluteFilePath(value)))
                return file;
        }
        for (const QString& extension : sourceExtensions()) {
            const QString index = directory.absoluteFilePath(QStringLiteral("index") + extension);
            if (isFile(index))
                return index;
        }
        return std::nullopt;
    }
    return resolveFile(directory.absoluteFilePath(subpath));
}

std::optional<QString> ModuleResolver::resolvePackage(const QString& fromDirectory,
                                                      const QString& specifier) {
    const auto [name, subpath] = splitPackage(specifier);
    QDir directory(fromDirectory);
    while (true) {
        const QString here = directory.absolutePath();
        // A workspace package, found through the workspace that lists it.
        if (QFileInfo::exists(here + QStringLiteral("/pnpm-workspace.yaml")) ||
            QFileInfo::exists(here + QStringLiteral("/package.json"))) {
            const auto& packages = workspacePackages(here);
            const auto found = packages.constFind(name);
            if (found != packages.constEnd()) {
                if (auto file = resolveInPackage(*found, subpath))
                    return file;
            }
        }
        const QString installed = here + QStringLiteral("/node_modules/") + name;
        if (QFileInfo(installed).isDir()) {
            const QString real = QFileInfo(installed).canonicalFilePath();
            if (auto file = resolveInPackage(real.isEmpty() ? installed : real, subpath))
                return file;
        }
        QString typesName = name;
        if (typesName.startsWith(QLatin1Char('@')))
            typesName = typesName.mid(1).replace(QLatin1Char('/'), QStringLiteral("__"));
        const QString types = here + QStringLiteral("/node_modules/@types/") + typesName;
        if (QFileInfo(types).isDir()) {
            if (auto file = resolveInPackage(types, subpath))
                return file;
        }
        if (!directory.cdUp())
            return std::nullopt;
    }
}

const QHash<QString, QString>& ModuleResolver::workspacePackages(const QString& root) {
    if (const auto cached = workspaces_.constFind(root); cached != workspaces_.constEnd())
        return *cached;
    QStringList globs = pnpmWorkspaceGlobs(root + QStringLiteral("/pnpm-workspace.yaml"));
    const QJsonObject json = readJsonWithComments(root + QStringLiteral("/package.json"));
    const QJsonValue workspaces = json.value(QStringLiteral("workspaces"));
    const QJsonArray list = workspaces.isArray()
                                ? workspaces.toArray()
                                : workspaces.toObject().value(QStringLiteral("packages")).toArray();
    for (const QJsonValue& glob : list)
        globs << glob.toString();
    QHash<QString, QString> packages;
    QStringList excluded;
    for (const QString& glob : std::as_const(globs)) {
        if (glob.startsWith(QLatin1Char('!')))
            excluded << QDir::cleanPath(root + QLatin1Char('/') + glob.mid(1));
    }
    const auto add = [&](const QString& directory) {
        if (excluded.contains(directory))
            return;
        const QString name = readJsonWithComments(directory + QStringLiteral("/package.json"))
                                 .value(QStringLiteral("name"))
                                 .toString();
        if (!name.isEmpty() && !packages.contains(name))
            packages.insert(name, directory);
    };
    for (const QString& glob : std::as_const(globs)) {
        if (glob.isEmpty() || glob.startsWith(QLatin1Char('!')))
            continue;
        const QString pattern = QDir::cleanPath(root + QLatin1Char('/') + glob);
        if (pattern.endsWith(QStringLiteral("/*")) || pattern.endsWith(QStringLiteral("/**"))) {
            const QString parent = pattern.left(pattern.lastIndexOf(QLatin1Char('/')));
            const auto entries = QDir(parent).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QString& entry : entries)
                add(parent + QLatin1Char('/') + entry);
        } else if (!pattern.contains(QLatin1Char('*'))) {
            add(pattern);
        }
    }
    return *workspaces_.insert(root, packages);
}

const ModuleResolver::TsConfig& ModuleResolver::tsConfigFor(const QString& directory) {
    if (const auto cached = tsConfigs_.constFind(directory); cached != tsConfigs_.constEnd())
        return *cached;
    TsConfig config;
    for (const char* name : {"tsconfig.json", "jsconfig.json"}) {
        const QString path = directory + QLatin1Char('/') + QLatin1String(name);
        if (isFile(path)) {
            config = readTsConfig(path, 0);
            return *tsConfigs_.insert(directory, config);
        }
    }
    QDir parent(directory);
    if (parent.cdUp() && parent.absolutePath() != directory)
        config = tsConfigFor(parent.absolutePath());
    return *tsConfigs_.insert(directory, config);
}

ModuleResolver::TsConfig ModuleResolver::readTsConfig(const QString& path, const int depth) {
    TsConfig config;
    const QJsonObject json = readJsonWithComments(path);
    const QDir directory = QFileInfo(path).absoluteDir();
    if (depth < maxExtendsDepth) {
        QStringList bases;
        const QJsonValue extends = json.value(QStringLiteral("extends"));
        if (extends.isString())
            bases << extends.toString();
        for (const QJsonValue& base : extends.toArray())
            bases << base.toString();
        for (const QString& base : std::as_const(bases)) {
            if (!base.startsWith(QLatin1Char('.')) && !QDir::isAbsolutePath(base))
                continue; // a config from a package: its paths would not point into this tree
            QString basePath = directory.absoluteFilePath(base);
            if (!basePath.endsWith(QStringLiteral(".json")) && !isFile(basePath))
                basePath += QStringLiteral(".json");
            const TsConfig inherited = readTsConfig(basePath, depth + 1);
            if (!inherited.baseUrl.isEmpty())
                config.baseUrl = inherited.baseUrl;
            if (!inherited.paths.isEmpty()) {
                config.paths = inherited.paths;
                config.pathsBase = inherited.pathsBase;
            }
        }
    }
    const QJsonObject options = json.value(QStringLiteral("compilerOptions")).toObject();
    const QString baseUrl = options.value(QStringLiteral("baseUrl")).toString();
    if (!baseUrl.isEmpty())
        config.baseUrl = QDir::cleanPath(directory.absoluteFilePath(baseUrl));
    const QJsonObject paths = options.value(QStringLiteral("paths")).toObject();
    if (!paths.isEmpty()) {
        config.paths.clear();
        for (auto it = paths.begin(); it != paths.end(); ++it) {
            PathMapping mapping{it.key(), {}};
            for (const QJsonValue& target : it.value().toArray())
                mapping.targets << target.toString();
            config.paths << mapping;
        }
        config.pathsBase = config.baseUrl.isEmpty() ? directory.absolutePath() : config.baseUrl;
    } else if (!baseUrl.isEmpty() && !config.paths.isEmpty()) {
        config.pathsBase = config.baseUrl;
    }
    // An exact pattern first, then the longest prefix before `*`, as in the compiler.
    const auto prefixLength = [](const PathMapping& mapping) {
        const auto star = mapping.pattern.indexOf(QLatin1Char('*'));
        return star < 0 ? std::numeric_limits<qsizetype>::max() : star;
    };
    std::stable_sort(config.paths.begin(), config.paths.end(),
                     [&](const PathMapping& a, const PathMapping& b) {
                         return prefixLength(a) > prefixLength(b);
                     });
    return config;
}

} // namespace faifocode::codeindex
