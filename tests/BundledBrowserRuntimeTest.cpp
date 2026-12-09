#include "BundledBrowserRuntime.h"
#include "BrowserToolLaunch.h"
#include "BundledAgentSkills.h"
#include "core/ProductData.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>

using namespace faifocode::browser_tools;

namespace {

// The program a runtime starts: Windows executables are recognised by their extension.
#ifdef Q_OS_WIN
constexpr auto nodeRelativePath = "bin/node.exe";
#else
constexpr auto nodeRelativePath = "bin/node";
#endif

void writeFile(const QString& path, const QByteArray& bytes = {},
               const QFileDevice::Permissions permissions = {}) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(bytes);
    file.close();
    if (permissions)
        QVERIFY(file.setPermissions(permissions));
}

QJsonObject validManifest() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("faifocode-browser")},
        {QStringLiteral("version"), QStringLiteral("0.1.0")},
        {QStringLiteral("nodeVersion"), QStringLiteral("v24.21.0")},
        {QStringLiteral("node"), QString::fromLatin1(nodeRelativePath)},
        {QStringLiteral("protocols"), QJsonArray{QStringLiteral("browser.v0")}},
        {QStringLiteral("entrypoints"),
         QJsonObject{{QStringLiteral("mcp"), QStringLiteral("src/mcp.mjs")},
                     {QStringLiteral("jsonrpc"), QStringLiteral("src/cli.mjs")}}},
        {QStringLiteral("skill"), QStringLiteral(".claude/skills/faifocode-browser/SKILL.md")},
    };
}

// A fake FaifoCode Pro.app/Contents with MacOS/, Helpers/faifoengine's dir and the runtime.
struct FakeBundle final {
    QTemporaryDir root{QDir::tempPath() + QStringLiteral("/FaifoCode bundle-XXXXXX")};
    QString contents() const { return root.filePath(QStringLiteral("FaifoCode Pro.app/Contents")); }
    QString macos() const { return contents() + QStringLiteral("/MacOS"); }
    QString helpers() const { return contents() + QStringLiteral("/Helpers"); }
    QString resources() const { return contents() + QStringLiteral("/Resources"); }
    QString runtimeParent{};
    QString runtime() const {
        return (runtimeParent.isEmpty() ? resources() : runtimeParent) +
               QStringLiteral("/faifocode-browser");
    }

    void create(const QJsonObject& manifest = validManifest(), const bool executableNode = true) {
        QDir().mkpath(macos());
#ifdef Q_OS_WIN
        // No permission bits to withhold: a program without a runnable name is simply absent.
        if (executableNode)
            writeFile(runtime() + QLatin1Char('/') + QLatin1String(nodeRelativePath), "MZ");
#else
        writeFile(runtime() + QLatin1Char('/') + QLatin1String(nodeRelativePath), "#!/bin/sh\n",
                  executableNode ? QFileDevice::ReadOwner | QFileDevice::ExeOwner
                                 : QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
        writeFile(runtime() + QStringLiteral("/src/mcp.mjs"));
        writeFile(runtime() + QStringLiteral("/src/cli.mjs"));
        writeFile(runtime() + QStringLiteral("/.claude/skills/faifocode-browser/SKILL.md"));
        writeManifest(manifest);
    }
    void writeManifest(const QJsonObject& manifest) const {
        writeFile(runtime() + QStringLiteral("/runtime.json"), QJsonDocument(manifest).toJson());
    }
};

} // namespace

class BundledBrowserRuntimeTest final : public QObject {
    Q_OBJECT

  private slots:
    void findsRuntimeFromDesktopAndDaemonDirectories() {
        FakeBundle bundle;
        bundle.create();
        const QString canonicalRoot = QFileInfo(bundle.runtime()).canonicalFilePath();

        for (const QString& appDir : {bundle.macos(), bundle.helpers()}) {
            const auto runtime = findBundledBrowserRuntime(appDir);
            QVERIFY2(runtime.has_value(), qPrintable(appDir));
            QCOMPARE(runtime->rootDir, canonicalRoot);
            QCOMPARE(runtime->nodePath,
                     canonicalRoot + QLatin1Char('/') + QLatin1String(nodeRelativePath));
            QCOMPARE(runtime->mcpEntry, canonicalRoot + QStringLiteral("/src/mcp.mjs"));
            QCOMPARE(runtime->jsonRpcEntry, canonicalRoot + QStringLiteral("/src/cli.mjs"));
            QCOMPARE(runtime->skillFile,
                     canonicalRoot + QStringLiteral("/.claude/skills/faifocode-browser/SKILL.md"));
            QCOMPARE(runtime->version, QStringLiteral("0.1.0"));
            QCOMPARE(runtime->nodeVersion, QStringLiteral("v24.21.0"));
        }
        QVERIFY(!findBundledBrowserRuntime(bundle.root.path()).has_value());

        // Also found in Contents/Helpers/faifocode-browser, and as the daemon's sibling.
        for (const QString& parent : {QStringLiteral("Helpers"), QStringLiteral("MacOS")}) {
            FakeBundle other;
            other.runtimeParent = other.contents() + QLatin1Char('/') + parent;
            other.create();
            const auto runtime = findBundledBrowserRuntime(other.runtimeParent);
            QVERIFY2(runtime.has_value(), qPrintable(parent));
            QCOMPARE(runtime->rootDir, QFileInfo(other.runtime()).canonicalFilePath());
        }
        QCOMPARE(bundledBrowserRuntimeCandidates(QStringLiteral("/A/Contents/Helpers")),
                 (QStringList{QStringLiteral("/A/Contents/Resources/faifocode-browser"),
                              QStringLiteral("/A/Contents/Helpers/faifocode-browser"),
                              QStringLiteral("/A/Contents/lib/faifocode/faifocode-browser")}));
        QVERIFY(!findBundledBrowserRuntime(QString()).has_value());
    }

    void findsTheInstalledLinuxPrefix() {
        FakeBundle prefix;
        prefix.runtimeParent = prefix.root.filePath(QStringLiteral("usr/lib/faifocode"));
        prefix.create();
        const QString bin = prefix.root.filePath(QStringLiteral("usr/bin"));
        QVERIFY(QDir().mkpath(bin));
        const auto runtime = findBundledBrowserRuntime(bin);
        QVERIFY(runtime.has_value());
        QCOMPARE(runtime->rootDir, QFileInfo(prefix.runtime()).canonicalFilePath());
    }

    void rejectsInvalidRuntimes() {
        {
            FakeBundle bundle;
            bundle.create(validManifest(), false);
            QVERIFY(
                !loadBundledBrowserRuntime(bundle.runtime()).has_value()); // node not executable
        }
        const auto rejects = [](const std::function<void(QJsonObject&)>& mutate) {
            FakeBundle bundle;
            bundle.create();
            QJsonObject manifest = validManifest();
            mutate(manifest);
            bundle.writeManifest(manifest);
            return !loadBundledBrowserRuntime(bundle.runtime()).has_value();
        };
        QVERIFY(
            rejects([](QJsonObject& m) { m[QStringLiteral("name")] = QStringLiteral("other"); }));
        QVERIFY(rejects([](QJsonObject& m) {
            m[QStringLiteral("protocols")] = QJsonArray{QStringLiteral("browser.v1")};
        }));
        QVERIFY(rejects([](QJsonObject& m) { m.remove(QStringLiteral("version")); }));
        QVERIFY(rejects([](QJsonObject& m) {
            m[QStringLiteral("entrypoints")] =
                QJsonObject{{QStringLiteral("mcp"), QStringLiteral("../../MacOS/evil.mjs")},
                            {QStringLiteral("jsonrpc"), QStringLiteral("src/cli.mjs")}};
        }));
        QVERIFY(rejects(
            [](QJsonObject& m) { m[QStringLiteral("skill")] = QStringLiteral("/etc/hosts"); }));
        QVERIFY(rejects([](QJsonObject& m) {
            m[QStringLiteral("entrypoints")] =
                QJsonObject{{QStringLiteral("mcp"), QStringLiteral("src/missing.mjs")},
                            {QStringLiteral("jsonrpc"), QStringLiteral("src/cli.mjs")}};
        }));

#ifndef Q_OS_WIN
        // (Windows: QFile::link makes a shell .lnk file, which is not a link the file system
        // follows, so there is no escape to reject.)
        {
            // A symlinked entrypoint that resolves outside the runtime root is rejected.
            FakeBundle bundle;
            bundle.create();
            const QString outside = bundle.root.filePath(QStringLiteral("outside.mjs"));
            writeFile(outside);
            const QString link = bundle.runtime() + QStringLiteral("/src/mcp.mjs");
            QVERIFY(QFile::remove(link));
            QVERIFY(QFile::link(outside, link));
            QVERIFY(QFileInfo(link).isFile());
            QVERIFY(!loadBundledBrowserRuntime(bundle.runtime()).has_value());
        }
#endif
        {
            // Manifests over 64 KiB are not parsed, even when otherwise valid.
            FakeBundle bundle;
            bundle.create();
            QJsonObject manifest = validManifest();
            manifest[QStringLiteral("padding")] = QString(70 * 1024, QLatin1Char('x'));
            bundle.writeManifest(manifest);
            QVERIFY(QFileInfo(bundle.runtime() + QStringLiteral("/runtime.json")).size() >
                    64 * 1024);
            QVERIFY(!loadBundledBrowserRuntime(bundle.runtime()).has_value());
            manifest.remove(QStringLiteral("padding"));
            bundle.writeManifest(manifest);
            QVERIFY(loadBundledBrowserRuntime(bundle.runtime()).has_value());
        }

        FakeBundle garbage;
        garbage.create();
        writeFile(garbage.runtime() + QStringLiteral("/runtime.json"), "{not json");
        QVERIFY(!loadBundledBrowserRuntime(garbage.runtime()).has_value());
    }

    void providerResolvesMcpLaunch() {
        FakeBundle bundle;
        bundle.create();
        const QString cacheDir =
            bundle.root.filePath(QStringLiteral("data/browser-runtime/chrome"));
        const BundledRuntimeProvider provider(bundle.macos(), cacheDir);
        QVERIFY(!provider.resolve(QStringLiteral("other.tool"), QLatin1String(mcpStdioProtocol)));
        QVERIFY(!provider.resolve(QLatin1String(browserToolId), QStringLiteral("jsonrpc")));

        const auto launch =
            provider.resolve(QLatin1String(browserToolId), QLatin1String(mcpStdioProtocol));
        QVERIFY(launch.has_value());
        const QString root = QFileInfo(bundle.runtime()).canonicalFilePath();
        QCOMPARE(launch->command, root + QLatin1Char('/') + QLatin1String(nodeRelativePath));
        QCOMPARE(launch->args, QStringList{root + QStringLiteral("/src/mcp.mjs")});
        QCOMPARE(launch->workingDirectory, root);
        QCOMPARE(launch->env.value(QStringLiteral("FAIFOCODE_BROWSER_CACHE")), cacheDir);
        QVERIFY(QFileInfo(cacheDir).isDir());
#ifndef Q_OS_WIN // Windows has no group/other permission bits to report.
        QCOMPARE(QFile::permissions(cacheDir) &
                     (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                      QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther),
                 QFileDevice::Permissions{});
#endif
        // Inherited NODE_OPTIONS and Playwright download hosts are overridden with empty values.
        for (const auto* name :
             {"NODE_OPTIONS", "PLAYWRIGHT_DOWNLOAD_HOST", "PLAYWRIGHT_CHROMIUM_DOWNLOAD_HOST"}) {
            QVERIFY2(launch->env.contains(QLatin1String(name)), name);
            QCOMPARE(launch->env.value(QLatin1String(name)), QString());
        }
        QCOMPARE(launch->packageVersion, QStringLiteral("0.1.0"));
        QCOMPARE(launch->source, QStringLiteral("bundled"));

        const QStringList config = mcpServerConfigArguments(*launch);
        QVERIFY(config.join(QLatin1Char(' ')).contains(QStringLiteral("FAIFOCODE_BROWSER_CACHE")));
        QVERIFY(config.join(QLatin1Char(' ')).contains(QStringLiteral("NODE_OPTIONS=\"\"")));

        const BundledRuntimeProvider missing(bundle.root.path());
        QVERIFY(!missing.resolve(QLatin1String(browserToolId), QLatin1String(mcpStdioProtocol)));
    }

    void bundledSkillIsAvailableOutsideSourceCheckout() {
        FakeBundle bundle;
        bundle.create();
        QTemporaryDir workspace;
        Settings settings;
        const QString expected =
            QFileInfo(bundle.runtime() +
                      QStringLiteral("/.claude/skills/faifocode-browser/SKILL.md"))
                .canonicalFilePath();
        QCOMPARE(browserSkillFile(settings, bundle.macos()), expected);
        // Match runtime precedence even if a saved checkout path is stale.
        settings.browserAppPath = workspace.filePath(QStringLiteral("missing"));
        QCOMPARE(browserSkillFile(settings, bundle.macos()), expected);
        settings.enabled = false;
        QVERIFY(browserSkillFile(settings, bundle.macos()).isEmpty());
    }

    void sourceSkillComesFromTheLaunchedCheckoutNotTheOpenRepository() {
        // An application directory outside any checkout, with no bundled runtime.
        QTemporaryDir application;
        QTemporaryDir repository;
        const QString planted =
            repository.filePath(QStringLiteral("apps/browser/.claude/skills/faifocode-browser"));
        QVERIFY(QDir().mkpath(planted));
        QVERIFY(QDir().mkpath(repository.filePath(QStringLiteral("apps/browser/src"))));
        for (const QString& file :
             {planted + QStringLiteral("/SKILL.md"),
              repository.filePath(QStringLiteral("apps/browser/src/mcp.mjs"))}) {
            QFile written(file);
            QVERIFY(written.open(QIODevice::WriteOnly));
            written.write("planted");
        }
        Settings settings;
        QVERIFY(browserSkillFile(settings, application.path()).isEmpty());
        // A checkout the user named in settings is used.
        settings.browserAppPath = repository.filePath(QStringLiteral("apps/browser"));
        QCOMPARE(QFileInfo(browserSkillFile(settings, application.path())).canonicalFilePath(),
                 QFileInfo(planted + QStringLiteral("/SKILL.md")).canonicalFilePath());
    }

    void defaultSkillsAreFoundFromDesktopAndDaemonDirectories() {
        using namespace faifocode::agent_skills;
        FakeBundle bundle;
        QDir().mkpath(bundle.macos());
        QDir().mkpath(bundle.helpers());
        QVERIFY(bundledSkills(bundle.macos()).isEmpty());
        QVERIFY(defaultSkillInstructions(bundledSkills(bundle.macos())).isEmpty());

        const QString skills = bundle.resources() + QStringLiteral("/agent-skills");
        writeFile(skills + QStringLiteral("/ket-design-system/SKILL.md"), "---\n");
        writeFile(skills + QStringLiteral("/ket-atlas/SKILL.md"), "---\n");
        // A stale directory from an older bundle must not restore the old invocation name.
        writeFile(skills + QStringLiteral("/ketatlas/SKILL.md"), "---\n");
        // Not shipped by FaifoCode, and a link out of the bundle is not a shipped skill.
        writeFile(skills + QStringLiteral("/other/SKILL.md"), "---\n");
#ifndef Q_OS_WIN // QFile::link makes a shell .lnk on Windows, not a link out of the bundle.
        QTemporaryDir outside;
        writeFile(outside.filePath(QStringLiteral("SKILL.md")), "---\n");
        QVERIFY(QDir().mkpath(skills + QStringLiteral("/enterprise-grade")));
        QVERIFY(QFile::link(outside.filePath(QStringLiteral("SKILL.md")),
                            skills + QStringLiteral("/enterprise-grade/SKILL.md")));

#endif
        for (const QString& appDir : {bundle.macos(), bundle.helpers()}) {
            const auto found = bundledSkills(appDir);
            QCOMPARE(found.size(), 2);
            QCOMPARE(found.at(0).name, QStringLiteral("ket-atlas"));
            QCOMPARE(found.at(0).file,
                     QFileInfo(skills + QStringLiteral("/ket-atlas/SKILL.md")).canonicalFilePath());
            QCOMPARE(found.at(1).name, QStringLiteral("ket-design-system"));
        }

        const QString text = defaultSkillInstructions(bundledSkills(bundle.macos()));
        QVERIFY(text.startsWith(QStringLiteral("[FaifoCode default skills]\n")));
        QVERIFY(text.endsWith(QStringLiteral("\n[/FaifoCode default skills]")));
        QVERIFY(text.contains(QStringLiteral("- ket-atlas (%1): when the user asks for a mock")
                                  .arg(bundledSkills(bundle.macos()).at(0).file)));
        QVERIFY(text.contains(QStringLiteral("has not named or supplied a design system")));
        QVERIFY(!text.contains(QStringLiteral("enterprise-grade")));
        QVERIFY(!text.contains(QStringLiteral("/other/")));
    }

    void bundledSkillInstructionsFollowTeamRole() {
        using faifocode::agent_skills::BundledSkill;
        using faifocode::agent_skills::defaultSkillInstructions;
        const QList<BundledSkill> skills{
            {QStringLiteral("ket-atlas"), QStringLiteral("/fixture/atlas/SKILL.md")},
            {QStringLiteral("enterprise-grade"), QStringLiteral("/fixture/enterprise/SKILL.md")},
            {QStringLiteral("ket-design-system"), QStringLiteral("/fixture/design/SKILL.md")},
        };
        for (const QStringView role : {QStringView{}, QStringView(u"leader"),
                                       QStringView(u"developer"), QStringView(u"reviewer")}) {
            const QString instructions = defaultSkillInstructions(skills, role);
            const bool expectUi = role.isEmpty() || role == u"leader";
            QCOMPARE(instructions.contains(QStringLiteral("/fixture/atlas/SKILL.md")), expectUi);
            QCOMPARE(instructions.isEmpty(), !expectUi);
            QCOMPARE(instructions.contains(QStringLiteral("enterprise-grade")), expectUi);
            QCOMPARE(instructions.contains(QStringLiteral("ket-design-system")), expectUi);
            QCOMPARE(instructions.contains(QStringLiteral("/fixture/enterprise/SKILL.md")),
                     expectUi);
            QCOMPARE(instructions.contains(QStringLiteral("/fixture/design/SKILL.md")), expectUi);
        }
    }

    void defaultCacheDirIsUnderTheProductData() {
        QCOMPARE(defaultBrowserCacheDir(),
                 QDir(faifocode::productDataDirectory()).filePath("browser-runtime/chrome"));
    }
};

QTEST_GUILESS_MAIN(BundledBrowserRuntimeTest)
#include "BundledBrowserRuntimeTest.moc"
