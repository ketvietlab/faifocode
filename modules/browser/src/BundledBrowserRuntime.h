#pragma once

#include "ToolPackageRegistry.h"

#include <QCoreApplication>
#include <QString>

#include <optional>

// ADR 0009: the browser.v0 runtime shipped inside FaifoCode.app at
// Contents/Resources/faifocode-browser (pinned Node, production node_modules, skill, runtime.json).
namespace faifocode::browser_tools {

struct BundledRuntime final {
    QString rootDir;      // absolute, canonical
    QString nodePath;     // executable
    QString mcpEntry;     // absolute path to src/mcp.mjs
    QString jsonRpcEntry; // absolute path to src/cli.mjs
    QString skillFile;    // absolute path to .claude/skills/faifocode-browser/SKILL.md
    QString version;      // runtime.json "version"
    QString nodeVersion;  // runtime.json "nodeVersion", e.g. "v24.21.0"
};

inline constexpr auto bundledRuntimeDirName = "faifocode-browser";
inline constexpr auto browserV0Protocol = "browser.v0";

// Validates <rootDir>/runtime.json (name "faifocode-browser", protocols containing "browser.v0",
// relative entrypoints that stay inside rootDir) and that node is executable and every
// referenced file exists. File checks only; nothing is executed.
[[nodiscard]] std::optional<BundledRuntime> loadBundledBrowserRuntime(const QString& rootDir);

// Directories searched, in order, for Desktop in Contents/MacOS and the daemon in
// Contents/Helpers alike: <appDir>/../Resources/faifocode-browser (the signed layout),
// <appDir>/../Helpers/faifocode-browser, <appDir>/faifocode-browser (sibling of the daemon,
// or a flat install) and <appDir>/../lib/faifocode/faifocode-browser (the Linux and Windows
// packages). The first valid runtime wins.
[[nodiscard]] QStringList bundledBrowserRuntimeCandidates(const QString& applicationDirPath);
// The Node executable inside a runtime root: bin/node, or bin/node.exe on Windows.
[[nodiscard]] QString bundledNodeRelativePath();
[[nodiscard]] std::optional<BundledRuntime> findBundledBrowserRuntime(
    const QString& applicationDirPath = QCoreApplication::applicationDirPath());

// Where the runtime keeps a downloaded Chrome for Testing when neither Google Chrome nor
// Microsoft Edge is installed: productDataDirectory()/browser-runtime/chrome.
[[nodiscard]] QString defaultBrowserCacheDir();

// Resolves faifocode.browser + mcp-stdio to the bundled node + src/mcp.mjs with
// FAIFOCODE_BROWSER_CACHE set (directory created 0700) and NODE_OPTIONS plus Playwright download
// host variables set to empty. Not registered anywhere by default; the registry owner decides
// the order relative to SourceCheckoutProvider.
class BundledRuntimeProvider final : public ToolPackageProvider {
  public:
    static constexpr auto sourceName = "bundled";

    explicit BundledRuntimeProvider(
        QString applicationDirPath = QCoreApplication::applicationDirPath(),
        QString browserCacheDir = defaultBrowserCacheDir());
    [[nodiscard]] std::optional<ToolLaunch> resolve(const QString& toolId,
                                                    const QString& protocol) const override;

  private:
    QString applicationDirPath_;
    QString browserCacheDir_;
};

} // namespace faifocode::browser_tools
