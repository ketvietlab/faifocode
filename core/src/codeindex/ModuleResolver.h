#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode::codeindex {

// Finds the file an import specifier of a TypeScript or JavaScript file names, the way the
// TypeScript compiler's bundler resolution does, without running it (ADR 0138): relative paths
// with or without an extension, a `.js` specifier that names a `.ts` source, directory
// `index` files, `baseUrl` and `paths` from the nearest tsconfig.json or jsconfig.json (and the
// configs it extends), workspace packages listed by package.json `workspaces` or
// pnpm-workspace.yaml, and packages in node_modules through their package.json `exports`,
// `types` and `main`. Reads only the file system; results and the configs it read are cached
// until clear().
class ModuleResolver final {
  public:
    // The absolute path of the module `specifier` names when `fromFile` imports it; nothing for
    // a built-in module, a package that is not installed, or a file that does not exist.
    [[nodiscard]] std::optional<QString> resolve(const QString& fromFile, const QString& specifier);
    void clear();

  private:
    struct PathMapping final {
        QString pattern; // `@app/*`
        QStringList targets;
    };
    struct TsConfig final {
        QString baseUrl;   // absolute, or empty
        QString pathsBase; // what `paths` targets are relative to
        QList<PathMapping> paths;
    };

    std::optional<QString> resolveFile(const QString& base);
    std::optional<QString> resolvePackage(const QString& fromDirectory, const QString& specifier);
    std::optional<QString> resolveInPackage(const QString& packageDirectory,
                                            const QString& subpath);
    const TsConfig& tsConfigFor(const QString& directory);
    TsConfig readTsConfig(const QString& path, int depth);
    const QHash<QString, QString>& workspacePackages(const QString& root);

    QHash<QString, TsConfig> tsConfigs_;                 // by directory
    QHash<QString, QHash<QString, QString>> workspaces_; // by root: package name to directory
    QHash<QString, QJsonObject> packageJsons_;
    QHash<QString, std::optional<QString>> resolved_; // by "<from directory>\n<specifier>"
};

// Reads JSON with comments and trailing commas, as tsconfig.json allows. Empty on failure.
[[nodiscard]] QJsonObject readJsonWithComments(const QString& path);

} // namespace faifocode::codeindex
