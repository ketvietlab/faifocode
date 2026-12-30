#include "ComputerToolLaunch.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoSegmentedControl.h"
#include "FaifoThemeCard.h"
#include "FaifoToast.h"
#include "FaifoTokens.h"
#include "FaifoUpdateCard.h"
#include "RetiredProviders.h"
#include "SidebarDestinations.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentConversationWidth.h"
#include "app/AppearanceSettings.h"
#include "app/ArchivedSettingsPage.h"
#include "app/MainWindow.h"
#include "app/SettingsBrowserPage.h"
#include "app/SettingsDialog.h"
#include "app/SettingsProvidersPage.h"
#include "app/SettingsUpdatesPage.h"
#include "app/SettingsWorkspacePage.h"
#include "daemon/FakeSshLink.h"
#include "editor/EditorWidget.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "preview/MarkdownPreviewPane.h"
#include "runners/SettingsRunnersPage.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"
#include "update/AppUpdater.h"
#include "workspace/ActivityBar.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTableView>
#include <QThread>
#include <algorithm>

#include "app/PixelSelect.h"
#include "app/ProviderSetupCard.h"
#include <QAbstractButton>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScopeGuard>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTimeZone>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QtTest>
#include <atomic>

namespace {

QAction* actionWithText(QObject& parent, const QString& text) {
    for (auto* action : parent.findChildren<QAction*>()) {
        if (action->text() == text) {
            return action;
        }
    }
    return nullptr;
}

class FakeAppUpdater final : public faifocode::AppUpdater {
  public:
    explicit FakeAppUpdater(const bool configured) : configured_(configured) {}

    [[nodiscard]] bool isConfigured() const override { return configured_; }
    [[nodiscard]] bool canCheckForUpdates() const override { return configured_ && canCheck_; }
    void checkForUpdates() override { ++checks_; }
    [[nodiscard]] bool automaticallyChecksForUpdates() const override { return automaticChecks_; }
    void setAutomaticallyChecksForUpdates(const bool enabled) override {
        automaticChecks_ = enabled;
        emit stateChanged();
    }
    [[nodiscard]] bool automaticallyDownloadsUpdates() const override {
        return automaticDownloads_;
    }
    void setAutomaticallyDownloadsUpdates(const bool enabled) override {
        automaticDownloads_ = enabled;
        emit stateChanged();
    }
    [[nodiscard]] QDateTime lastUpdateCheck() const override { return lastCheck_; }

    // An updater with no window of its own, as the Microsoft Store's.
    [[nodiscard]] bool installsInApp() const override { return inApp_; }
    void restartToUpdate() override {
        if (inApp_)
            ++restarts_;
        else
            AppUpdater::restartToUpdate(); // Sparkle asks in its own window
    }
    [[nodiscard]] bool installing() const override { return installing_; }
    [[nodiscard]] QString overdueText() const override { return overdue_; }
    void reportOverdue(const QString& overdue) {
        installing_ = true;
        overdue_ = overdue;
        emit stateChanged();
    }
    [[nodiscard]] QString waitingReason() const override { return waiting_; }
    [[nodiscard]] QString errorText() const override { return error_; }
    [[nodiscard]] QString noticeText() const override { return notice_; }
    void report(const bool installing, const QString& waiting = {}, const QString& error = {},
                const QString& notice = {}) {
        installing_ = installing;
        overdue_.clear();
        waiting_ = waiting;
        error_ = error;
        notice_ = notice;
        emit stateChanged();
    }

    void setCanCheck(const bool canCheck) {
        canCheck_ = canCheck;
        emit stateChanged();
    }
    void remind(const QString& version, const bool downloaded = false) {
        setPendingVersion(version, downloaded);
    }

    int checks_{0};
    int restarts_{0};
    bool inApp_{false};
    QDateTime lastCheck_;

  private:
    bool installing_{false};
    QString overdue_;
    QString waiting_;
    QString error_;
    QString notice_;
    bool configured_;
    bool canCheck_{true};
    bool automaticChecks_{true};
    bool automaticDownloads_{false};
};

// Installs a fake process-wide updater for one test and restores the default afterwards.
class ScopedAppUpdater final {
  public:
    explicit ScopedAppUpdater(faifocode::AppUpdater& updater) {
        faifocode::AppUpdater::setInstanceForTesting(&updater);
    }
    ~ScopedAppUpdater() { faifocode::AppUpdater::setInstanceForTesting(nullptr); }
    ScopedAppUpdater(const ScopedAppUpdater&) = delete;
    ScopedAppUpdater& operator=(const ScopedAppUpdater&) = delete;
};

// Stands in for the program that opens a URL scheme, so no test opens the real Store.
class UrlRecorder final : public QObject {
    Q_OBJECT

  public slots:
    void open(const QUrl& url) { urls.append(url); }

  public:
    QList<QUrl> urls;
};

} // namespace

class MainWindowSettingsTest final : public QObject {
    Q_OBJECT

  private slots:
    void appliesSavedAppearanceToPublicAndPrivateSurfaces();
    void archivedPageStopsRunningTurnAndRestoresInPlace();
    void settingsUsesWorkspacePage();
    void themeSwitchRecoloursAnOpenDiff();
    void themeChangeOnAnotherPageReachesTheEditor();
    void browserPageDefaultsOnAndPersistsChoices();
    void providersPageShowsRuntimeStatus();
    void providersPageGuidesAProviderThatCannotWork();
    void providersPageSummarizesWhatIsInstalled_data();
    void providersPageSummarizesWhatIsInstalled();
    void conversationWidthFollowsOnlyTheAgentWorkspace();
    void returningAFieldToItsOpeningValueSavesIt();
    void updatesPageAndReminderDriveTheUpdater();
    void theSidebarSaysWhereAStoreInstallStands();
    void laterKeepsRestartNowForTheStoreUpdater();
    void hiddenStatusMessagesShowAsToasts();
    void unconfiguredBuildExplainsUpdatesInsteadOfChecking();
    void windowsInstallsSayWhoUpdatesThem();
};

void MainWindowSettingsTest::providersPageShowsRuntimeStatus() {
    const QJsonArray providers{
        QJsonObject{{"provider", "codex"},
                    {"name", "Codex CLI"},
                    {"status", "outdated"},
                    {"executable", "/test/bin/codex"},
                    {"version", "0.120.0"},
                    {"minimum", "0.142.1"},
                    {"newest_tested", "0.154.0"},
                    {"update_command", "npm install -g @openai/codex@latest"},
                    {"message", "Codex CLI 0.120.0 is older than the oldest version FaifoCode "
                                "supports (0.142.1)."}},
        QJsonObject{{"provider", "claude"},
                    {"name", "Claude Agent SDK"},
                    {"status", "bundled"},
                    {"version", "0.3.1"},
                    {"components", QJsonObject{{"sdk", "0.3.1"}, {"claude_code", "2.1.1"}}}},
        QJsonObject{{"provider", "copilot"}, {"name", "Copilot CLI"}, {"status", "missing"}},
        // An older FaifoEngine still reports the retired agent.
        QJsonObject{{"provider", "cursor"}, {"name", "Cursor CLI"}, {"status", "outdated"}}};
    int fetches = 0;
    QList<bool> rechecks;
    faifocode::SettingsProvidersPage page(
        [&fetches, &rechecks, providers](bool recheck, auto reply) {
            rechecks.append(recheck);
            ++fetches;
            reply(providers, {});
        });
    QSignalSpy refreshed(&page, &faifocode::SettingsProvidersPage::refreshed);
    QTRY_COMPARE(refreshed.count(), 1);
    QCOMPARE(page.providers().size(), 3);
    QVERIFY(!page.findChild<QWidget*>(QStringLiteral("providerRuntime-cursor")));
    auto* codex = page.findChild<QWidget*>(QStringLiteral("providerRuntime-codex"));
    QVERIFY(codex != nullptr);
    auto* codexBadge = codex->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"));
    QCOMPARE(codexBadge->text(), QStringLiteral("Update required"));
    QCOMPARE(codexBadge->tone(), faifo::BadgeTone::Danger);
    // The update command is a button that copies it, not a row of its own.
    auto* update = codex->findChild<QAbstractButton*>(QStringLiteral("providerRuntimeUpdate"));
    QVERIFY(update);
    QCOMPARE(update->property("command").toString(),
             QStringLiteral("npm install -g @openai/codex@latest"));
    update->click();
    QCOMPARE(QApplication::clipboard()->text(),
             QStringLiteral("npm install -g @openai/codex@latest"));
    // An outdated version says which versions work, and why it needs updating.
    QVERIFY(codex->findChild<QLabel*>(QStringLiteral("providerRuntimeRange"))
                ->text()
                .contains(QStringLiteral("0.142.1 or newer")));
    QCOMPARE(codex->findChild<QLabel*>(QStringLiteral("providerRuntimePath"))->text(),
             QStringLiteral("/test/bin/codex"));
    QVERIFY(codex->findChild<QLabel*>(QStringLiteral("settingsWorkspaceFieldLabel")) == nullptr);
    auto* claude = page.findChild<QWidget*>(QStringLiteral("providerRuntime-claude"));
    QVERIFY(claude != nullptr);
    QVERIFY(claude->findChild<QLabel*>(QStringLiteral("providerRuntimeVersion"))
                ->text()
                .contains(QStringLiteral("Claude Code 2.1.1")));
    QVERIFY(claude->findChild<QWidget*>(QStringLiteral("providerRuntimeUpdate")) == nullptr);
    QCOMPARE(claude->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"))->text(),
             QStringLiteral("Ready")); // the mock's badge for the bundled runtime
    auto* copilot = page.findChild<QWidget*>(QStringLiteral("providerRuntime-copilot"));
    QVERIFY(copilot != nullptr);
    QVERIFY(copilot->findChild<QLabel*>(QStringLiteral("providerRuntimeVersion")) == nullptr);
    // Not installed is no reason for attention.
    QCOMPARE(page.findChild<QLabel*>(QStringLiteral("providersStatus"))->text(),
             QStringLiteral("1 provider needs attention."));

    // Newer than tested still works: its explanation sits on the badge, the range is not
    // repeated, and the provider does not need attention.
    faifocode::SettingsProvidersPage newer([](bool, auto reply) {
        reply(QJsonArray{QJsonObject{
                  {"provider", "copilot"},
                  {"name", "Copilot CLI"},
                  {"status", "newer"},
                  {"executable", "/test/bin/agent"},
                  {"version", "2026.11.11"},
                  {"minimum", "2026.6.25"},
                  {"newest_tested", "2026.9.18"},
                  {"update_command", "agent update"},
                  {"message", "Copilot CLI 2026.11.11 is newer than the newest version tested."}}},
              {});
    });
    QTRY_COMPARE(newer.findChild<QLabel*>(QStringLiteral("providersStatus"))->text(),
                 QStringLiteral("All providers are ready."));
    auto* newerCard = newer.findChild<QWidget*>(QStringLiteral("providerRuntime-copilot"));
    QVERIFY(newerCard);
    QVERIFY(newerCard->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"))
                ->toolTip()
                .contains(QStringLiteral("newer than the newest version tested")));
    QVERIFY(newerCard->findChild<QLabel*>(QStringLiteral("providerRuntimeRange")) == nullptr);
    QVERIFY(newerCard->findChild<QLabel*>(QStringLiteral("settingsWorkspaceHelp")) == nullptr);

    page.findChild<QAbstractButton*>(QStringLiteral("providersRecheck"))->click();
    QTRY_COMPARE(refreshed.count(), 2);
    QCOMPARE(fetches, 2);
    // Opening reads; Check again asks the daemon to probe again (ADR 0110).
    QCOMPARE(rechecks, (QList<bool>{false, true}));
    // A refresh rebuilds the rows instead of appending to them.
    QCOMPARE(page.findChildren<QWidget*>(QStringLiteral("providerRuntime-codex")).size(), 1);

    faifocode::SettingsProvidersPage failing(
        [](bool, auto reply) { reply({}, QStringLiteral("FaifoEngine offline")); });
    QTRY_VERIFY(failing.findChild<QLabel*>(QStringLiteral("providersStatus"))
                    ->text()
                    .contains(QStringLiteral("FaifoEngine offline")));
}

void MainWindowSettingsTest::providersPageSummarizesWhatIsInstalled_data() {
    QTest::addColumn<QJsonArray>("providers");
    QTest::addColumn<QString>("summary");
    const auto entry = [](const char* id, const char* name, const char* status) {
        return QJsonObject{{"provider", id}, {"name", name}, {"status", status}};
    };
    const QJsonObject codex = entry("codex", "Codex CLI", "missing");
    const QJsonObject copilot = entry("copilot", "Copilot CLI", "missing");
    const QJsonObject ready = entry("copilot", "Copilot CLI", "supported");
    QTest::newRow("nothing installed")
        << QJsonArray{codex, copilot} << "No agents are installed yet.";
    QTest::newRow("no agent reported") << QJsonArray{} << "No agents are installed yet.";
    QTest::newRow("installed and ready")
        << QJsonArray{codex, ready} << "All installed providers are ready.";
    QTest::newRow("all installed") << QJsonArray{ready} << "All providers are ready.";
    QTest::newRow("needs attention")
        << QJsonArray{codex, entry("copilot", "Copilot CLI", "outdated")}
        << "1 provider needs attention.";
}

void MainWindowSettingsTest::providersPageSummarizesWhatIsInstalled() {
    QFETCH(QJsonArray, providers);
    QFETCH(QString, summary);
    faifocode::SettingsProvidersPage page([&providers](bool, auto reply) { reply(providers, {}); });
    QSignalSpy refreshed(&page, &faifocode::SettingsProvidersPage::refreshed);
    QTRY_COMPARE(refreshed.count(), 1);
    QCOMPARE(page.findChild<QLabel*>(QStringLiteral("providersStatus"))->text(), summary);
    // Packages carry no Claude, and a development build updates agents: neither is claimed.
    const QString intro = page.findChild<QLabel*>(QStringLiteral("settingsWorkspaceIntro"))->text();
    QCOMPARE(intro, QStringLiteral("The agents FaifoCode can run on this computer and the "
                                   "versions it finds. Set up only the ones you use."));

    const auto directory = qEnvironmentVariable("FAIFOCODE_SETTINGS_CAPTURE_DIR");
    if (directory.isEmpty() || qstrcmp(QTest::currentDataTag(), "nothing installed") != 0)
        return;
    // The application stylesheet colours the page, so the capture loads it as the app does.
    faifocode::ThemeManager theme(*qApp);
    page.setAttribute(Qt::WA_StyledBackground);
    page.resize(760, 1500);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    using Mode = faifocode::ThemeManager::Mode;
    for (const auto mode : {Mode::Light, Mode::Dark}) {
        theme.setMode(mode);
        QCoreApplication::processEvents();
        QVERIFY(page.grab().save(QDir(directory).filePath(
            QStringLiteral("providers-none-%1.png")
                .arg(mode == Mode::Dark ? QStringLiteral("dark") : QStringLiteral("light")))));
    }
    theme.setMode(Mode::Light);
}

void MainWindowSettingsTest::providersPageGuidesAProviderThatCannotWork() {
    // Cursor is retired; its guide drives the card that stays.
    const QStringList offered = std::exchange(faifocode::retired_providers::list(), {});
    const auto restore =
        qScopeGuard([&offered] { faifocode::retired_providers::list() = offered; });
    // ADR 0110: readiness decides the guide; the page shows it in place of the version rows.
    QJsonArray providers{
        QJsonObject{{"provider", "codex"},
                    {"name", "Codex CLI"},
                    {"status", "supported"},
                    {"version", "0.150.0"},
                    {"readiness", QJsonObject{{"state", "ready"}, {"account", "dev@example.com"}}}},
        QJsonObject{{"provider", "claude"},
                    {"name", "Claude Agent SDK"},
                    {"status", "bundled"},
                    {"version", "0.3.1"},
                    {"readiness", QJsonObject{{"state", "expired"},
                                              {"message", "OAuth token has expired"},
                                              {"login_command", "claude"}}}},
        QJsonObject{{"provider", "cursor"},
                    {"name", "Cursor CLI"},
                    {"status", "missing"},
                    {"readiness",
                     QJsonObject{{"state", "missing"},
                                 {"install_command", "curl https://cursor.com/install -fsS | bash"},
                                 {"login_command", "cursor-agent login"}}}}};
    QList<bool> rechecks;
    faifocode::SettingsProvidersPage page([&rechecks, &providers](bool recheck, auto reply) {
        rechecks.append(recheck);
        reply(providers, {});
    });
    QSignalSpy refreshed(&page, &faifocode::SettingsProvidersPage::refreshed);
    QTRY_COMPARE(refreshed.count(), 1);
    QCOMPARE(page.findChild<QLabel*>(QStringLiteral("providersStatus"))->text(),
             QStringLiteral("1 provider needs attention."));

    // A ready provider keeps its rows and has no guide.
    auto* codex = page.findChild<QWidget*>(QStringLiteral("providerRuntime-codex"));
    QVERIFY(codex->findChild<faifocode::ProviderSetupCard*>() == nullptr);

    auto* cursor = page.findChild<QWidget*>(QStringLiteral("providerRuntime-cursor"));
    auto* cursorBadge = cursor->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"));
    QCOMPARE(cursorBadge->text(), QStringLiteral("Not installed"));
    QCOMPARE(cursorBadge->property("setupId").toString(), QStringLiteral("cli-missing"));
    auto* cursorSetup = cursor->findChild<faifocode::ProviderSetupCard*>();
    QVERIFY(cursorSetup != nullptr);
    // Installing a provider is optional: its guide opens on request.
    QVERIFY(!cursorSetup->isVisibleTo(cursor));
    auto* howTo = cursor->findChild<QAbstractButton*>(QStringLiteral("providerRuntimeShowSetup"));
    QVERIFY(howTo);
    howTo->click();
    QVERIFY(cursorSetup->isVisibleTo(cursor));
    QVERIFY(!howTo->isVisibleTo(cursor));
    QCOMPARE(cursorSetup->guideId(), QStringLiteral("cli-missing"));
    QStringList commands;
    for (auto* label :
         cursorSetup->findChildren<QLabel*>(QStringLiteral("providerSetupCommandText")))
        commands << label->text();
    QVERIFY2(commands.contains(QStringLiteral("curl https://cursor.com/install -fsS | bash")),
             qPrintable(commands.join(u'|')));
    QVERIFY(cursorSetup->findChildren<QLabel*>(QStringLiteral("providerSetupStep")).size() >= 2);

    // Copy and Type in Terminal hand the command over; nothing runs it.
    QSignalSpy copied(cursorSetup, &faifocode::ProviderSetupCard::commandCopied);
    cursorSetup->findChildren<QAbstractButton*>(QStringLiteral("providerSetupCopy"))
        .first()
        ->click();
    QCOMPARE(copied.count(), 1);
    QCOMPARE(QApplication::clipboard()->text(), copied.first().first().toString());
    QSignalSpy typed(&page, &faifocode::SettingsProvidersPage::typeInTerminalRequested);
    cursorSetup->findChildren<QAbstractButton*>(QStringLiteral("providerSetupTypeInTerminal"))
        .first()
        ->click();
    QCOMPARE(typed.count(), 1);
    QCOMPARE(typed.first().first().toString(), copied.first().first().toString());

    auto* claude = page.findChild<QWidget*>(QStringLiteral("providerRuntime-claude"));
    auto* claudeSetup = claude->findChild<faifocode::ProviderSetupCard*>();
    QVERIFY(claudeSetup != nullptr);
    QCOMPARE(claudeSetup->guideId(), QStringLiteral("expired"));
    QCOMPARE(claudeSetup->findChild<QLabel*>(QStringLiteral("providerSetupError"))->text(),
             QStringLiteral("OAuth token has expired"));
    QCOMPARE(claudeSetup->findChild<QLabel*>(QStringLiteral("providerSetupError"))->textFormat(),
             Qt::PlainText);

    if (const auto directory = qEnvironmentVariable("FAIFOCODE_SETTINGS_CAPTURE_DIR");
        !directory.isEmpty()) {
        page.resize(760, 2400);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            faifo::Appearance::instance().setMode(mode);
            QCoreApplication::processEvents();
            QVERIFY(page.grab().save(QDir(directory).filePath(
                QStringLiteral("providers-setup-%1.png")
                    .arg(mode == faifo::Appearance::Mode::Dark ? QStringLiteral("dark")
                                                               : QStringLiteral("light")))));
        }
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    // Check again probes; a guide that comes back says it is still failing.
    QSignalSpy still(&page, &faifocode::SettingsProvidersPage::refreshed);
    // Only the guide that was checked says so (the mock's cli-missing `still`).
    auto* checkCursor =
        cursorSetup->findChild<QAbstractButton*>(QStringLiteral("providerSetupPrimary"));
    QCOMPARE(checkCursor->text(), QStringLiteral("Check again"));
    checkCursor->click();
    QTRY_COMPARE(still.count(), 1);
    QCOMPARE(rechecks, (QList<bool>{false, true}));
    cursor = page.findChild<QWidget*>(QStringLiteral("providerRuntime-cursor"));
    QVERIFY(cursor->findChild<QLabel*>(QStringLiteral("providerSetupStill"))->isVisibleTo(cursor));
    claude = page.findChild<QWidget*>(QStringLiteral("providerRuntime-claude"));
    QVERIFY(!claude->findChild<QLabel*>(QStringLiteral("providerSetupStill"))->isVisibleTo(claude));

    // Once the sign-in works, the guide goes away.
    QJsonObject fixed = providers.at(1).toObject();
    fixed.insert("readiness", QJsonObject{{"state", "ready"}});
    providers.replace(1, fixed);
    page.findChild<QAbstractButton*>(QStringLiteral("providersRecheck"))->click();
    QTRY_COMPARE(still.count(), 2);
    claude = page.findChild<QWidget*>(QStringLiteral("providerRuntime-claude"));
    QVERIFY(claude->findChild<faifocode::ProviderSetupCard*>() == nullptr);
    QCOMPARE(claude->findChild<faifo::Badge*>(QStringLiteral("providerRuntimeStatus"))->text(),
             QStringLiteral("Ready"));
}

void MainWindowSettingsTest::browserPageDefaultsOnAndPersistsChoices() {
    QTemporaryDir root;
    const QString app = root.filePath(QStringLiteral("apps/browser"));
    QVERIFY(QDir().mkpath(app + QStringLiteral("/src")));
    QFile script(app + QStringLiteral("/src/mcp.mjs"));
    QVERIFY(script.open(QIODevice::WriteOnly));
    script.close();
    const QString settingsPath = root.filePath(QStringLiteral("browser-tools.json"));
    // Shared with worker threads, so the probe state is atomic and outlives the page.
    static std::atomic_bool chromium{false};
    static std::atomic_int slowMilliseconds{0};
    static std::atomic_int nodeVersionMajor{22};
    chromium = false;
    faifocode::browser_tools::Probes probes;
    probes.nodeCandidates = [] { return QStringList{QStringLiteral("/fake/node")}; };
    probes.nodeVersion = [](const QString&) {
        const int delay = slowMilliseconds.exchange(0);
        if (delay > 0)
            QThread::msleep(static_cast<unsigned long>(delay));
        return QStringLiteral("v%1.16.0").arg(nodeVersionMajor.load());
    };
    probes.chromiumInstalled = [](const QString&, const QString&) { return chromium.load(); };

    faifocode::SettingsBrowserPage page(settingsPath, root.path(), probes);
    auto* enabled = page.findChild<QAbstractButton*>(QStringLiteral("browserToolsEnabled"));
    auto* chromeWindow = page.findChild<QAbstractButton*>(QStringLiteral("browserChromeSetting"));
    auto* all = page.findChild<QAbstractButton*>(QStringLiteral("browserToolsAllOrigins"));
    auto* only = page.findChild<QAbstractButton*>(QStringLiteral("browserToolsOnlyOrigins"));
    auto* origins = page.findChild<QLineEdit*>(QStringLiteral("browserToolsOrigins"));
    auto* status = page.findChild<QLabel*>(QStringLiteral("browserToolsStatus"));
    QVERIFY(enabled && chromeWindow && all && only && origins && status);
    // Defaults: on, all websites, the origin list unused.
    QVERIFY(enabled->isChecked());
    QVERIFY(enabled->isEnabled());
    QVERIFY(!chromeWindow->isChecked());
    chromeWindow->click();
    QVERIFY(faifocode::browser_tools::loadSettings(settingsPath).openChromeWindow);
    page.setWindowFallbackReason(QStringLiteral("no-display"));
    const auto labels = page.findChildren<QLabel*>();
    const auto reason = std::find_if(labels.cbegin(), labels.cend(), [](const QLabel* label) {
        return label->text().contains(QStringLiteral("has no display"));
    });
    QVERIFY(reason != labels.cend());
    QVERIFY(!(*reason)->isHidden());
    QVERIFY(!chromeWindow->isEnabled());
    page.setWindowFallbackReason({});
    QVERIFY(chromeWindow->isEnabled());
    chromeWindow->click();
    QVERIFY(!faifocode::browser_tools::loadSettings(settingsPath).openChromeWindow);
    QVERIFY((*reason)->isHidden());
    QVERIFY(all->isChecked());
    QVERIFY(!origins->isEnabled());
    QTRY_VERIFY(status->text().contains(QStringLiteral("npm ci")));
    QVERIFY(page.runtimeSource().isEmpty());
    // The mock's layout: choices, 200 px fields, and the one-line status keeps its text in
    // the tooltip.
    QVERIFY(qobject_cast<faifo::Choice*>(enabled) && qobject_cast<faifo::Choice*>(all) &&
            qobject_cast<faifo::Choice*>(only));
    QCOMPARE(origins->width(), 200);
    QCOMPARE(status->toolTip(), status->text());
    QVERIFY(enabled->isEnabled()); // never gated on the runtime

    QVERIFY(QDir().mkpath(app + QStringLiteral("/node_modules/@modelcontextprotocol/server")));
    QVERIFY(QDir().mkpath(app + QStringLiteral("/node_modules/playwright-core")));
    page.refresh();
    QTRY_VERIFY(status->text().contains(QStringLiteral("install:browser")));
    chromium = true;
    page.refresh(); // cache hit shows the stale result first, then revalidates
    QTRY_VERIFY(!page.checking());
    QVERIFY2(status->text().startsWith(QStringLiteral("Ready")), qPrintable(status->text()));
    QCOMPARE(page.runtimeSource(), QStringLiteral("source-checkout"));
    // A cache hit derives the source at once (file checks), matching the full check.
    page.refresh();
    QVERIFY(page.checking());
    QCOMPARE(page.runtimeSource(), QStringLiteral("source-checkout"));
    QVERIFY(status->text().startsWith(QStringLiteral("Ready")));
    QTRY_VERIFY(!page.checking());
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).nodePath,
             QStringLiteral("/fake/node"));

    // Slow probes never block the GUI thread.
    QFile lock(app + QStringLiteral("/package-lock.json"));
    QVERIFY(lock.open(QIODevice::WriteOnly));
    lock.write("{\"lockfileVersion\":3}");
    lock.close();
    slowMilliseconds = 1500;
    QElapsedTimer timer;
    timer.start();
    page.refresh();
    QVERIFY2(timer.elapsed() < 50, qPrintable(QString::number(timer.elapsed())));
    QVERIFY(status->text().contains(QStringLiteral("Checking")));
    // A newer refresh supersedes the slow one; the slow (stale) result must be dropped.
    QTest::qWait(100); // the slow worker has consumed its delay
    nodeVersionMajor = 20;
    QVERIFY(lock.open(QIODevice::WriteOnly));
    lock.write("{\"lockfileVersion\":3,\"v\":2}");
    lock.close();
    page.refresh();
    QTRY_VERIFY(status->text().contains(QStringLiteral("Node.js 22")));
    nodeVersionMajor = 22;
    QTest::qWait(1800); // let the slow worker finish with a (stale) ready result
    QVERIFY2(status->text().contains(QStringLiteral("Node.js 22")), qPrintable(status->text()));
    QTRY_VERIFY(!page.checking());
    QVERIFY(lock.open(QIODevice::WriteOnly));
    lock.write("{\"lockfileVersion\":3,\"v\":3}");
    lock.close();
    page.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!page.checking(), 5000);
    QVERIFY2(status->text().startsWith(QStringLiteral("Ready")), qPrintable(status->text()));

    // "Only these origins" starts from loopback and saves a normalized list.
    only->setChecked(true);
    QVERIFY(origins->isEnabled());
    QCOMPARE(origins->text(), QStringLiteral("loopback"));
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).allowedOrigins,
             QStringLiteral("loopback"));
    origins->setText(QStringLiteral("loopback, http://localhost:5173/"));
    emit origins->editingFinished();
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).allowedOrigins,
             QStringLiteral("loopback,http://localhost:5173"));
    origins->setText(QStringLiteral("ftp://example.com"));
    emit origins->editingFinished();
    QVERIFY(status->text().contains(QStringLiteral("not saved")));
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).allowedOrigins,
             QStringLiteral("loopback,http://localhost:5173"));

    // A refresh never rewrites user fields: another writer's values survive.
    auto external = faifocode::browser_tools::loadSettings(settingsPath);
    external.allowedOrigins = QStringLiteral("http://[::1]:3000");
    QVERIFY(faifocode::browser_tools::saveSettings(external, settingsPath));
    page.refresh();
    QTRY_VERIFY(!page.checking());
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).allowedOrigins,
             QStringLiteral("http://[::1]:3000"));

    all->setChecked(true);
    QVERIFY(!origins->isEnabled());
    QCOMPARE(faifocode::browser_tools::loadSettings(settingsPath).allowedOrigins,
             QStringLiteral("*"));

    // An explicit "off" sticks across reloads (schema version 2), even with a broken runtime.
    chromium = false;
    enabled->setChecked(false);
    QVERIFY(!faifocode::browser_tools::loadSettings(settingsPath).enabled);
    faifocode::SettingsBrowserPage reopened(settingsPath, root.path(), probes);
    QVERIFY(
        !reopened.findChild<QAbstractButton*>(QStringLiteral("browserToolsEnabled"))->isChecked());
    enabled->setChecked(true);
    QVERIFY(faifocode::browser_tools::loadSettings(settingsPath).enabled);

    // A hand-edited list containing "*" launches with all websites, so the page says so.
    auto mixed = faifocode::browser_tools::loadSettings(settingsPath);
    mixed.allowedOrigins = QStringLiteral("loopback, *");
    QVERIFY(faifocode::browser_tools::saveSettings(mixed, settingsPath));
    faifocode::SettingsBrowserPage mixedPage(settingsPath, root.path(), probes);
    QVERIFY(mixedPage.findChild<QAbstractButton*>(QStringLiteral("browserToolsAllOrigins"))
                ->isChecked());
    QVERIFY(!mixedPage.findChild<QLineEdit*>(QStringLiteral("browserToolsOrigins"))->isEnabled());

    // A damaged file loads off, says so, and is not rewritten by a refresh.
    const QString damagedPath = root.filePath(QStringLiteral("damaged/browser-tools.json"));
    QVERIFY(QDir().mkpath(QFileInfo(damagedPath).absolutePath()));
    const QByteArray garbage("{not json");
    {
        QFile damaged(damagedPath);
        QVERIFY(damaged.open(QIODevice::WriteOnly));
        damaged.write(garbage);
    }
    faifocode::SettingsBrowserPage damagedPage(damagedPath, root.path(), probes);
    QVERIFY(!damagedPage.findChild<QAbstractButton*>(QStringLiteral("browserToolsEnabled"))
                 ->isChecked());
    auto* damagedStatus = damagedPage.findChild<QLabel*>(QStringLiteral("browserToolsStatus"));
    QVERIFY2(damagedStatus->text().contains(QStringLiteral("could not be read")),
             qPrintable(damagedStatus->text()));
    QSignalSpy damagedChecked(&damagedPage, &faifocode::SettingsBrowserPage::prerequisitesChecked);
    QTRY_COMPARE_WITH_TIMEOUT(damagedChecked.count(), 1, 5000); // the async check keeps the error
    QVERIFY2(damagedStatus->text().contains(QStringLiteral("could not be read")),
             qPrintable(damagedStatus->text()));
    QFile damaged(damagedPath);
    QVERIFY(damaged.open(QIODevice::ReadOnly));
    QCOMPARE(damaged.readAll(), garbage);
}

void MainWindowSettingsTest::archivedPageStopsRunningTurnAndRestoresInPlace() {
    QVariantList archived{
        QVariantMap{{QStringLiteral("id"), QStringLiteral("conversation-1")},
                    {QStringLiteral("path"), QStringLiteral("/workspace")},
                    {QStringLiteral("title"), QStringLiteral("Running conversation")},
                    {QStringLiteral("kind"), QStringLiteral("conversation")},
                    {QStringLiteral("running"), true}},
        QVariantMap{{QStringLiteral("id"), QString{}},
                    {QStringLiteral("path"), QStringLiteral("/workspace/tree")},
                    {QStringLiteral("title"), QStringLiteral("tree")},
                    {QStringLiteral("kind"), QStringLiteral("worktree")}},
    };
    archived[0] = [&] {
        auto first = archived.at(0).toMap();
        first.insert(QStringLiteral("number"), QStringLiteral("1022"));
        first.insert(QStringLiteral("archived_at"),
                     QDateTime(QDate(2026, 10, 28), QTime(9, 0), QTimeZone::UTC));
        return QVariant(first);
    }();
    QString stopped;
    QString restored;
    QString deleted;
    faifocode::ArchivedSettingsPage page(
        archived,
        [&restored](const QString&, const QString& id) {
            restored = id;
            return true;
        },
        [&stopped](const QString&, const QString& id) {
            stopped = id;
            return true;
        },
        [&deleted](const QString&, const QString& id) { deleted = id; });
    page.resize(760, 400);
    page.show();
    const auto cards = [&page] {
        QList<QWidget*> visible;
        for (auto* card : page.findChildren<QWidget*>(QStringLiteral("archivedItem")))
            if (card->parent() != nullptr && !card->isHidden())
                visible.append(card);
        return visible;
    };
    // The mock's card: the title, then the number, folder and archive date.
    QTRY_COMPARE(cards().size(), 2);
    auto* first = cards().first();
    const auto details = first->findChild<QLabel*>(QStringLiteral("settingsWorkspaceHelp"));
    QVERIFY(details->text().startsWith(QStringLiteral("@agent/1022 · workspace · archived ")));
    QVERIFY(details->text().endsWith(QStringLiteral(" · Running")));
    auto* stop = first->findChild<QAbstractButton*>(QStringLiteral("stopArchivedTurnButton"));
    QVERIFY(stop != nullptr);
    // A worktree has Restore only, and no Stop while nothing runs.
    QVERIFY(cards().last()->findChild<QAbstractButton*>(
                QStringLiteral("deleteArchivedItemButton")) == nullptr);
    QVERIFY(cards().last()->findChild<QAbstractButton*>(QStringLiteral("stopArchivedTurnButton")) ==
            nullptr);

    if (const auto capture = qEnvironmentVariable("FAIFOCODE_ARCHIVED_CAPTURE"); !capture.isEmpty())
        QVERIFY(page.grab().save(capture));
    stop->click();
    QCOMPARE(stopped, QStringLiteral("conversation-1"));
    QTRY_COMPARE(cards().size(), 2); // rebuilt; a new card shows once the event loop runs
    QVERIFY(cards().first()->findChild<QAbstractButton*>(
                QStringLiteral("stopArchivedTurnButton")) == nullptr);
    cards()
        .first()
        ->findChild<QAbstractButton*>(QStringLiteral("deleteArchivedItemButton"))
        ->click();
    QCOMPARE(deleted, QStringLiteral("conversation-1"));
    cards()
        .first()
        ->findChild<QAbstractButton*>(QStringLiteral("restoreArchivedItemButton"))
        ->click();
    QCOMPARE(restored, QStringLiteral("conversation-1"));
    QTRY_COMPARE(cards().size(), 1);
    page.setConversations({});
    QTRY_COMPARE(cards().size(), 0);
    QVERIFY(page.findChild<QWidget*>(QStringLiteral("archivedEmptyState"))->isVisible());
}

void MainWindowSettingsTest::appliesSavedAppearanceToPublicAndPrivateSurfaces() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    const QString markdownPath = workspace.filePath(QStringLiteral("README.md"));
    QFile markdown(markdownPath);
    QVERIFY(markdown.open(QIODevice::WriteOnly | QIODevice::Text));
    QVERIFY(markdown.write("# Settings\n\nPrivate shell integration.\n") > 0);
    markdown.close();

    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFile(markdownPath);

    auto* previewAction = actionWithText(window, QStringLiteral("Markdown Preview"));
    auto* terminalAction = actionWithText(window, QStringLiteral("Terminal"));
    auto* settingsAction = actionWithText(window, QStringLiteral("Settings…"));
    QVERIFY(previewAction != nullptr);
    QVERIFY(terminalAction != nullptr);
    QVERIFY(settingsAction != nullptr);
    previewAction->setChecked(true);
    terminalAction->setChecked(true);
    terminalAction->setChecked(false);

    QVERIFY(sidebar_destinations::openAgentWorkspace(window));
    auto* agentWorkspace = window.findChild<faifocode::AgentWorkspaceView*>();
    QVERIFY(agentWorkspace != nullptr);
    agentWorkspace->requestTerminal();
    QTRY_COMPARE(window.findChildren<faifocode::TerminalView*>().size(), 2);

    bool saved = false;
    QTimer::singleShot(0, &window, [&window, &saved] {
        auto* dialog = window.findChild<faifocode::SettingsDialog*>();
        if (dialog == nullptr) {
            return;
        }
        window.findChild<faifo::SegmentedControl*>(QStringLiteral("interfaceZoom"))
            ->setCurrentIndex(2);
        window.findChild<faifocode::PixelSelect*>(QStringLiteral("editorFontSize"))->setValue(17);
        window.findChild<faifocode::PixelSelect*>(QStringLiteral("editorLineHeight"))->setValue(29);
        window.findChild<QAbstractButton*>(QStringLiteral("followSystemTheme"))->setChecked(false);
        window.findChild<QAbstractButton*>(QStringLiteral("darkThemeCard"))->click();
        // Every change applied as it was made; there is no Save button.
        QVERIFY(window.findChild<QAbstractButton*>(QStringLiteral("settingsSaveButton")) ==
                nullptr);
        saved = true;
    });
    settingsAction->trigger();
    QTRY_VERIFY(saved);
    QTRY_VERIFY(window.findChild<faifocode::SettingsWorkspacePage*>() != nullptr);
    auto* embeddedSettings = window.findChild<faifocode::SettingsDialog*>();
    QVERIFY(embeddedSettings != nullptr);
    QVERIFY(!embeddedSettings->isWindow());
    QVERIFY(!embeddedSettings->isModal());

    const auto appearance = faifocode::AppearanceSettings::load();
    QCOMPARE(appearance.interfaceZoomPercent, 110);
    QCOMPARE(appearance.interfaceFontSizePixels, 14);
    QCOMPARE(appearance.editor.fontSizePixels, 17);
    QCOMPARE(appearance.editor.lineHeightPixels, 29);
    // Terminal text follows the editor, and Markdown reads a pixel over the interface at the
    // zoom: 15 px at 110%.
    QCOMPARE(appearance.terminal, (faifocode::TextTypographySettings{17, 29}));
    QCOMPARE(appearance.preview, (faifocode::TextTypographySettings{17, 29}));
    QCOMPARE(theme.interfaceZoomPercent(), 110);
    QCOMPARE(theme.interfaceFontSizePixels(), 14);
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);
    QVERIFY(actionWithText(window, QStringLiteral("Dark"))->isChecked());
    QVERIFY(!actionWithText(window, QStringLiteral("System"))->isChecked());

    const auto editors = window.findChildren<faifocode::EditorWidget*>();
    QVERIFY(!editors.isEmpty());
    for (const auto* editor : editors) {
        QCOMPARE(editor->editorSettings(), appearance.editor);
    }
    for (const auto* terminal : window.findChildren<faifocode::TerminalView*>()) {
        QCOMPARE(terminal->font().pixelSize(), 17);
    }

    auto* preview = window.findChild<faifocode::MarkdownPreviewPane*>();
    QVERIFY(preview != nullptr);
    auto* browser = preview->findChild<QTextBrowser*>(QStringLiteral("markdownPreviewBrowser"));
    QVERIFY(browser != nullptr);
    QTRY_VERIFY(
        browser->document()->defaultStyleSheet().contains(QStringLiteral("font-size: 17px")));
}

void MainWindowSettingsTest::themeSwitchRecoloursAnOpenDiff() {
    // #142 / #100: switching the theme recolours an open diff tab without reopening it.
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::MainWindow window(theme);
    window.show();
    window.openFolder(workspace.path());
    auto* git = window.findChild<faifocode::GitService*>();
    QVERIFY(git != nullptr);
    const QString file = QDir(workspace.path()).filePath(QStringLiteral("example.cpp"));
    emit git->diffReady(file, faifocode::GitDiffMode::Unstaged,
                        QStringLiteral("diff --git a/example.cpp b/example.cpp\n"
                                       "--- a/example.cpp\n+++ b/example.cpp\n"
                                       "@@ -1,2 +1,2 @@\n int unchanged = 0;\n"
                                       "-int value = 1;\n+int value = 2;\n"),
                        {});
    faifocode::GitDiffView* diff = nullptr;
    QTRY_VERIFY((diff = window.findChild<faifocode::GitDiffView*>()) != nullptr);
    auto* table = diff->findChild<QTableView*>();
    QVERIFY(table != nullptr && table->model() != nullptr);
    const auto contextBackground = [table] {
        auto* model = table->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            for (int column = 0; column < model->columnCount(); ++column) {
                const QModelIndex index = model->index(row, column);
                if (index.data(Qt::DisplayRole).toString().contains(QStringLiteral("unchanged")))
                    return index.data(Qt::BackgroundRole).value<QColor>();
            }
        }
        return QColor();
    };
    QCOMPARE(contextBackground(), QColor(faifo::Tokens::color(u"panel-bg", faifo::Theme::Light)));
    theme.setMode(faifocode::ThemeManager::Mode::Dark);
    QTRY_COMPARE(contextBackground(),
                 QColor(faifo::Tokens::color(u"panel-bg", faifo::Theme::Dark)));
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    QTRY_COMPARE(contextBackground(),
                 QColor(faifo::Tokens::color(u"panel-bg", faifo::Theme::Light)));
}

void MainWindowSettingsTest::themeChangeOnAnotherPageReachesTheEditor() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid() && workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();
    const QString path = workspace.filePath(QStringLiteral("example.cpp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("int value = 1;\n");
    file.close();

    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::MainWindow window(theme);
    window.show();
    window.openFolder(workspace.path());
    window.openFile(path);
    faifocode::EditorWidget* editor = nullptr;
    QTRY_VERIFY((editor = window.findChild<faifocode::EditorWidget*>()) != nullptr);

    // The Agent Workspace and Atlas pages cover the editor; returning changes no tab.
    for (const auto& page : {QStringLiteral("Agent Workspace"), QStringLiteral("New Atlas Tab")}) {
        QAction* open = nullptr;
        for (auto* action : window.findChildren<QAction*>())
            if (action->text() == page)
                open = action;
        QVERIFY2(open != nullptr, qPrintable(page));
        open->trigger();
        QTRY_VERIFY(!editor->isVisible());
        for (const auto mode :
             {faifocode::ThemeManager::Mode::Dark, faifocode::ThemeManager::Mode::Light}) {
            theme.setMode(mode);
            QVERIFY2(!editor->hasPendingTheme(), qPrintable(page));
        }
    }
}

void MainWindowSettingsTest::settingsUsesWorkspacePage() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    namespace ipc = faifocode::remote::ssh::testing;
    QTemporaryDir ipcDirectory(QDir::tempPath() + QStringLiteral("/fct3-XXXXXX"));
    QVERIFY(ipcDirectory.isValid());
    const QString socketPath = ipcDirectory.filePath(QStringLiteral("d.sock"));
    ipc::FakeDaemon daemon(socketPath);
    QVERIFY2(daemon.server.isListening(), qPrintable(daemon.server.errorString()));
    QFile tokenFile(ipcDirectory.filePath(QStringLiteral("local.token")));
    QVERIFY(tokenFile.open(QIODevice::WriteOnly));
    QVERIFY(tokenFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    const QByteArray token(ipc::token);
    QCOMPARE(tokenFile.write(token), token.size());
    tokenFile.close();
    const auto previousSocket = qgetenv("FAIFOCODE_DAEMON_SOCKET");
    const auto previousToken = qgetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
    const auto restoreEnvironment = qScopeGuard([&] {
        qputenv("FAIFOCODE_DAEMON_SOCKET", previousSocket);
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", previousToken);
    });
    qputenv("FAIFOCODE_DAEMON_SOCKET", socketPath.toUtf8());
    qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", tokenFile.fileName().toUtf8());

    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFolder(workspace.path());

    auto* activity = window.findChild<faifocode::ActivityBar*>();
    QVERIFY(activity != nullptr);
    // Worktrees have no page of their own; they are managed from a conversation.
    QVERIFY(window.findChild<QAction*>(QStringLiteral("manageWorktreesAction")) == nullptr);
    QVERIFY(sidebar_destinations::openAgentWorkspace(window));
    QCOMPARE(activity->mode(), faifocode::ActivityBar::Mode::AgentWorkspace);

    auto* settingsAction = window.findChild<QAction*>(QStringLiteral("productSettingsAction"));
    QVERIFY(settingsAction != nullptr);
    settingsAction->trigger();
    faifocode::SettingsWorkspacePage* settingsPage = nullptr;
    QTRY_VERIFY((settingsPage = window.findChild<faifocode::SettingsWorkspacePage*>()) != nullptr &&
                settingsPage->isVisible());
    QTRY_VERIFY(settingsPage->width() >= 320);
    QTRY_VERIFY(settingsPage->height() >= 240);
    // Settings is a modal dialog over the window: what was on screen stays beneath it.
    auto* modal = window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"));
    QVERIFY(modal != nullptr);
    QVERIFY(modal->isOpen());
    QVERIFY(modal->card()->isAncestorOf(settingsPage));
    QCOMPARE(modal->title(), QStringLiteral("Settings"));
    QCOMPARE(modal->geometry(), window.rect());
    QCOMPARE(activity->mode(), faifocode::ActivityBar::Mode::AgentWorkspace);
    QVERIFY(!window.statusBar()->isVisible());
    // ⌘, again keeps the one already open.
    settingsAction->trigger();
    QCOMPARE(window.findChildren<faifo::Dialog*>(QStringLiteral("settingsModal")).size(), 1);
    auto* settingsNavigation =
        settingsPage->findChild<QListWidget*>(QStringLiteral("settingsWorkspaceNavigation"));
    QVERIFY(settingsNavigation != nullptr);
    // Windows hosts do not offer computer use (isSupportedOnThisPlatform), so there that item
    // is missing and the ones after it move up by one; macOS and Linux keep it.
    const bool hasComputerUse = faifocode::computer_tools::isSupportedOnThisPlatform();
    const int afterComputer = hasComputerUse ? 0 : -1;
    QCOMPARE(settingsNavigation->count(), 11 + afterComputer);
    for (int row = 0; row < settingsNavigation->count(); ++row) {
        const auto* item = settingsNavigation->item(row);
        QVERIFY(item->data(Qt::UserRole).toString() != QStringLiteral("agent-models"));
        QVERIFY(item->data(Qt::UserRole).toString() != QStringLiteral("runners"));
        QVERIFY(item->text() != QStringLiteral("Runners"));
    }
    QVERIFY(settingsPage->findChild<faifocode::SettingsRunnersPage*>() == nullptr);
    QVERIFY(actionWithText(window, QStringLiteral("Runners")) == nullptr);
    QCOMPARE(settingsNavigation->item(9 + afterComputer)->data(Qt::UserRole).toString(),
             QStringLiteral("storage"));
    auto* storageShortcut =
        activity->findChild<QAbstractButton*>(QStringLiteral("sidebarStorageSettings"));
    QVERIFY(storageShortcut != nullptr);
    storageShortcut->click();
    QTRY_VERIFY(
        settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspaceStorage"))->isVisible());
    QCOMPARE(settingsNavigation->item(10 + afterComputer)->data(Qt::UserRole).toString(),
             QStringLiteral("updates"));
    // Teams follows Account & devices.
    QCOMPARE(settingsNavigation->item(4)->data(Qt::UserRole).toString(), QStringLiteral("teams"));
    QCOMPARE(settingsNavigation->item(4)->text(), QStringLiteral("Teams"));
    QCOMPARE(settingsNavigation->item(5)->data(Qt::UserRole).toString(), QStringLiteral("browser"));
    QCOMPARE(settingsNavigation->item(5)->text(), QStringLiteral("Browser"));
    settingsPage->showSection(QStringLiteral("teams"));
    QTRY_VERIFY(
        settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspaceTeams"))->isVisible());
    settingsPage->showSection(QStringLiteral("runners"));
    QCOMPARE(settingsPage->currentSection(), QStringLiteral("teams"));
    settingsPage->showSection(QStringLiteral("browser"));
    QTRY_VERIFY(
        settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspaceBrowser"))->isVisible());
    auto* computerPage =
        settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspaceComputer"));
    if (hasComputerUse) {
        QCOMPARE(settingsNavigation->item(6)->data(Qt::UserRole).toString(),
                 QStringLiteral("computer"));
        QCOMPARE(settingsNavigation->item(6)->text(), QStringLiteral("Computer use"));
        QVERIFY(computerPage != nullptr);
    } else {
        QVERIFY(computerPage == nullptr);
    }
    const int providersRow = 7 + afterComputer;
    QCOMPARE(settingsNavigation->item(providersRow)->data(Qt::UserRole).toString(),
             QStringLiteral("providers"));
    if (hasComputerUse) {
        settingsNavigation->setCurrentRow(6);
        QTRY_VERIFY(computerPage->isVisible());
    }
    auto* providersPage =
        settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspaceProviders"));
    QVERIFY(providersPage != nullptr);
    settingsNavigation->setCurrentRow(providersRow);
    QTRY_VERIFY(providersPage->isVisible());
    if (hasComputerUse)
        QVERIFY(!computerPage->isVisible());
    settingsNavigation->setCurrentRow(0);
    QTRY_VERIFY(!providersPage->isVisible());
    QCOMPARE(settingsNavigation->currentItem()->data(Qt::UserRole).toString(),
             QStringLiteral("appearance"));
    auto* lightTheme = settingsPage->findChild<faifo::ThemeCard*>(QStringLiteral("lightThemeCard"));
    auto* darkTheme = settingsPage->findChild<faifo::ThemeCard*>(QStringLiteral("darkThemeCard"));
    auto* settingsTitle =
        settingsPage->findChild<QLabel*>(QStringLiteral("settingsWorkspaceTitle"));
    auto* sectionTitle =
        settingsPage->findChild<QLabel*>(QStringLiteral("settingsWorkspaceSectionTitle"));
    QVERIFY(lightTheme != nullptr);
    QVERIFY(darkTheme != nullptr);
    QVERIFY(settingsTitle != nullptr);
    QVERIFY(sectionTitle != nullptr);
    // The dialog's header names Settings in place of the page's own heading.
    QVERIFY(!settingsTitle->isVisible());
    QCOMPARE(sectionTitle->font().pixelSize(), 22);
    QVERIFY(settingsPage->findChild<QWidget*>(QStringLiteral("settingsWorkspacePreview")) !=
            nullptr);
    QCOMPARE(lightTheme->text(), QStringLiteral("Light"));
    QCOMPARE(darkTheme->text(), QStringLiteral("Dark"));
    QCOMPARE(lightTheme->width(), darkTheme->width());
    QVERIFY(lightTheme->width() >= 264);
    QVERIFY(darkTheme->isVisible());
    darkTheme->click();
    QTRY_VERIFY(theme.palette().dark);
    lightTheme->click();
    QTRY_VERIFY(!theme.palette().dark);
    // Following the system keeps the card of the theme in use marked.
    auto* followSystem =
        settingsPage->findChild<QAbstractButton*>(QStringLiteral("followSystemTheme"));
    QVERIFY(followSystem != nullptr);
    followSystem->click();
    QVERIFY(followSystem->isChecked());
    QCOMPARE(lightTheme->isChecked(), !theme.palette().dark);
    QCOMPARE(darkTheme->isChecked(), theme.palette().dark);
    followSystem->click();
    QVERIFY(!followSystem->isChecked());
    // Appearance has the mock's zoom steps (ADR 0104).
    auto* zoom = window.findChild<faifo::SegmentedControl*>(QStringLiteral("interfaceZoom"));
    QVERIFY(zoom != nullptr);
    QTRY_VERIFY(zoom->isVisible());
    QCOMPARE(zoom->options(), QStringList({"90%", "100%", "110%", "125%"}));
    QCOMPARE(zoom->currentIndex(), 1);
    zoom->setCurrentIndex(2);
    QCOMPARE(faifocode::AppearanceSettings::load().interfaceZoomPercent, 110);
    QCOMPARE(theme.interfaceZoomPercent(), 110);
    // Typography has the interface font size, which leaves the zoom.
    settingsNavigation->setCurrentRow(1);
    auto* interfaceSize =
        window.findChild<faifocode::PixelSelect*>(QStringLiteral("interfaceFontSize"));
    QVERIFY(interfaceSize != nullptr);
    QTRY_VERIFY(interfaceSize->isVisible());
    QCOMPARE(interfaceSize->minimum(), 13);
    QCOMPARE(interfaceSize->maximum(), 16);
    interfaceSize->setValue(16);
    QCOMPARE(faifocode::AppearanceSettings::load().interfaceFontSizePixels, 16);
    QCOMPARE(faifocode::AppearanceSettings::load().interfaceZoomPercent, 110);
    QCOMPARE(theme.interfaceTextPixels(), 18);
    QCOMPARE(QApplication::font().pixelSize(), 18);
    QCOMPARE(faifo::Appearance::instance().zoom(), 1.1);
    interfaceSize->setValue(14);
    QVERIFY(settingsPage->findChild<QComboBox*>(QStringLiteral("settingsInterfaceFont")) !=
            nullptr);
    auto* preview = settingsPage->findChild<QWidget*>(QStringLiteral("typographyPreview"));
    QVERIFY(preview && preview->isVisible());
    auto* editorSize =
        settingsPage->findChild<faifocode::PixelSelect*>(QStringLiteral("editorFontSize"));
    // The sample shows the interface text at the zoom; Restore defaults returns it to 100%.
    const int zoomedHeight = preview->minimumHeight();
    editorSize->setValue(32);
    QVERIFY(preview->minimumHeight() > zoomedHeight);
    window.findChild<QAbstractButton*>(QStringLiteral("settingsResetButton"))->click();
    QCOMPARE(editorSize->value(), 14);
    QCOMPARE(zoom->currentIndex(), 1);
    QCOMPARE(faifocode::AppearanceSettings::load().interfaceZoomPercent, 100);
    QCOMPARE(preview->minimumHeight(), zoomedHeight - 1);
    QCoreApplication::processEvents();
    QCOMPARE(settingsNavigation->currentItem()->data(Qt::UserRole).toString(),
             QStringLiteral("typography"));
    if (const auto capture = qEnvironmentVariable("FAIFOCODE_SETTINGS_REVIEW_CAPTURE");
        !capture.isEmpty()) {
        window.resize(1440, 900);
        // A change's toast would cover the page.
        const auto hideToasts = [&window] {
            for (auto* toast : window.findChildren<faifo::Toast*>())
                toast->hide();
            QCoreApplication::processEvents();
        };
        hideToasts();
        QVERIFY(window.grab().save(capture + ".light.png"));
        darkTheme->click();
        hideToasts();
        QVERIFY(window.grab().save(capture + ".dark.png"));
        lightTheme->click();
    }

    // Escape, the close button and a click outside the card each close it, back to the
    // Agent Workspace it covered.
    // From the control that has focus (the window may not be active offscreen).
    QWidget* focused = QApplication::focusWidget();
    QTest::keyClick(focused != nullptr && modal->isAncestorOf(focused) ? focused : modal,
                    Qt::Key_Escape);
    QTRY_VERIFY(window.findChild<faifocode::SettingsWorkspacePage*>() == nullptr);
    QCOMPARE(activity->mode(), faifocode::ActivityBar::Mode::AgentWorkspace);
    settingsAction->trigger();
    QTRY_VERIFY((modal = window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"))) !=
                    nullptr &&
                modal->isOpen());
    auto* close = modal->card()->findChild<QAbstractButton*>();
    for (auto* button : modal->card()->findChildren<QAbstractButton*>())
        if (button->accessibleName() == QStringLiteral("Close"))
            close = button;
    QVERIFY(close != nullptr && close->accessibleName() == QStringLiteral("Close"));
    close->click();
    QTRY_VERIFY(window.findChild<faifocode::SettingsWorkspacePage*>() == nullptr);
    settingsAction->trigger();
    QTRY_VERIFY((modal = window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"))) !=
                    nullptr &&
                modal->isOpen());
    QTest::mouseClick(modal, Qt::LeftButton, {}, QPoint(2, 2));
    QTRY_VERIFY(window.findChild<faifocode::SettingsWorkspacePage*>() == nullptr);
    QCOMPARE(activity->mode(), faifocode::ActivityBar::Mode::AgentWorkspace);

    settingsAction->trigger();
    QTRY_VERIFY((settingsPage = window.findChild<faifocode::SettingsWorkspacePage*>()) != nullptr &&
                settingsPage->isVisible());
    settingsPage->showSection(QStringLiteral("runners"));
    QCOMPARE(settingsPage->currentSection(), QStringLiteral("appearance"));
    const auto statusReads = daemon.requests.count(QStringLiteral("remote.status"));
    settingsPage->showSection(QStringLiteral("account-devices"));
    auto* manage =
        settingsPage->findChild<QAbstractButton*>(QStringLiteral("accountManageConnections"));
    QVERIFY(manage != nullptr && manage->isVisible());
    QTRY_VERIFY(daemon.requests.count(QStringLiteral("remote.status")) > statusReads);
    manage->click();
    QTRY_VERIFY(window.findChild<faifocode::SettingsWorkspacePage*>() == nullptr);
    auto* connections = window.findChild<QWidget*>(QStringLiteral("remoteControlWorkspace"));
    QVERIFY(connections != nullptr && connections->isVisible());
    QVERIFY(connections->findChild<QWidget*>(QStringLiteral("linuxMachinesColumn")) != nullptr);
    QVERIFY(connections->findChild<QAbstractButton*>(QStringLiteral("remotePairButton")) !=
            nullptr);
    for (const auto& request : daemon.requests)
        QVERIFY2(!request.startsWith(QStringLiteral("runner.")), qPrintable(request));
}

// Changes apply one at a time, so a field taken back to the value it had when Settings
// opened must be saved too, by a direct edit or by Restore defaults.
void MainWindowSettingsTest::returningAFieldToItsOpeningValueSavesIt() {
    QTemporaryDir settingsDirectory;
    QVERIFY(settingsDirectory.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.findChild<QAction*>(QStringLiteral("productSettingsAction"))->trigger();
    faifocode::PixelSelect* size = nullptr;
    QTRY_VERIFY((size = window.findChild<faifocode::PixelSelect*>(
                     QStringLiteral("editorFontSize"))) != nullptr);
    const int opening = size->value();
    size->setValue(opening + 2);
    QCOMPARE(faifocode::AppearanceSettings::load().editor.fontSizePixels, opening + 2);
    size->setValue(opening);
    QCOMPARE(faifocode::AppearanceSettings::load().editor.fontSizePixels, opening);

    size->setValue(opening + 3);
    QCOMPARE(faifocode::AppearanceSettings::load().editor.fontSizePixels, opening + 3);
    for (auto* button : window.findChildren<QAbstractButton*>()) {
        if (button->property("kvRole") == QStringLiteral("settingsReset"))
            button->click();
    }
    QCOMPARE(faifocode::AppearanceSettings::load().editor.fontSizePixels,
             faifocode::AppearanceSettings::defaults().editor.fontSizePixels);
}

void MainWindowSettingsTest::conversationWidthFollowsOnlyTheAgentWorkspace() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFolder(workspace.path());
    QVERIFY(sidebar_destinations::openAgentWorkspace(window));
    faifocode::AgentWorkspaceView* agent = nullptr;
    QTRY_VERIFY((agent = window.findChild<faifocode::AgentWorkspaceView*>()) != nullptr);
    QCOMPARE(agent->conversationWidth(), faifocode::AgentWorkspaceView::defaultConversationWidth);
    // Stands in for Atlas's embedded chat, which never reads the preference.
    faifocode::AgentWorkspaceView atlasChat;

    faifocode::SettingsWorkspacePage* settingsPage = nullptr;
    const auto openTypography = [&window, &settingsPage] {
        if (window.findChild<faifocode::SettingsWorkspacePage*>() == nullptr)
            window.findChild<QAction*>(QStringLiteral("productSettingsAction"))->trigger();
        QTRY_VERIFY((settingsPage = window.findChild<faifocode::SettingsWorkspacePage*>()) !=
                        nullptr &&
                    settingsPage->isVisible());
        settingsPage->findChild<QListWidget*>(QStringLiteral("settingsWorkspaceNavigation"))
            ->setCurrentRow(1);
    };
    const auto widthControl = [&settingsPage] {
        return settingsPage->findChild<QComboBox*>(QStringLiteral("agentConversationWidth"));
    };
    const auto widthIndex = [](int pixels) {
        const auto choices = faifocode::AgentConversationWidth::choices();
        for (int i = 0; i < choices.size(); ++i)
            if (choices[i].pixels == pixels)
                return i;
        return -1;
    };
    const auto selectWidth = [&](int pixels) {
        widthControl()->setCurrentIndex(widthIndex(pixels));
    };
    constexpr int widePixels = 864;
    openTypography();
    const int defaultIndex = widthIndex(faifocode::AgentWorkspaceView::defaultConversationWidth);
    QVERIFY(widthControl() != nullptr);
    QCOMPARE(widthControl()->count(), faifocode::AgentConversationWidth::choices().size());
    QCOMPARE(widthControl()->itemText(0), QString::fromUtf8("Default · 760 px"));
    QTRY_VERIFY(widthControl()->isVisible());
    QCOMPARE(widthControl()->currentIndex(), defaultIndex);
    QVERIFY(!QSettings().contains(QStringLiteral("agent/conversationWidth")));

    // A width applies as it is chosen, to the Agent Workspace only.
    selectWidth(widePixels);
    QCOMPARE(QSettings().value(QStringLiteral("agent/conversationWidth")).toInt(), widePixels);
    QCOMPARE(agent->conversationWidth(), widePixels);
    QCOMPARE(atlasChat.conversationWidth(),
             faifocode::AgentWorkspaceView::defaultConversationWidth);
    QCOMPARE(widthControl()->currentIndex(), widthIndex(widePixels));

    selectWidth(0);
    QCOMPARE(faifocode::AgentConversationWidth::load(), 0);
    QCOMPARE(agent->conversationWidth(), 0);

    // Restore defaults covers the width too; going back to the default leaves
    // nothing behind in the settings file.
    for (auto* button : settingsPage->findChildren<QAbstractButton*>()) {
        if (button->property("kvRole") == QStringLiteral("settingsReset"))
            button->click();
    }
    QCOMPARE(widthControl()->currentIndex(), defaultIndex);
    QVERIFY(!QSettings().contains(QStringLiteral("agent/conversationWidth")));
    QCOMPARE(agent->conversationWidth(), faifocode::AgentWorkspaceView::defaultConversationWidth);

    // Wide was 960 px; a saved choice of it stays Wide.
    QSettings().setValue(QStringLiteral("agent/conversationWidth"), 960);
    QCOMPARE(faifocode::AgentConversationWidth::load(), widePixels);
}

void MainWindowSettingsTest::hiddenStatusMessagesShowAsToasts() {
    QTemporaryDir settingsDirectory;
    QVERIFY(settingsDirectory.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();
    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto toasts = [&window] {
        QStringList texts;
        for (auto* toast : window.findChildren<faifo::Toast*>()) {
            texts.append(toast->text());
            // Status messages include failures, so none reads as a success.
            if (toast->tone() != faifo::ToastTone::Neutral)
                texts.append(QStringLiteral("not neutral"));
        }
        return texts;
    };

    // Settings covers the status bar, so its message shows as a toast, as in the Agent
    // Workspace.
    window.findChild<QAction*>(QStringLiteral("productSettingsAction"))->trigger();
    QTRY_VERIFY(window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal")) != nullptr);
    // The idle text is not an event.
    window.statusBar()->showMessage(QStringLiteral("Ready"));
    QVERIFY(!toasts().contains(QStringLiteral("Ready")));
    window.statusBar()->showMessage(QStringLiteral("Saved the plan"), 2000);
    QVERIFY(toasts().contains(QStringLiteral("Saved the plan")));
    QVERIFY(!toasts().contains(QStringLiteral("not neutral")));
    // FAIFOCODE_OVERLAYS_CAPTURE=<dir> saves the toast for the side by side with
    // `FaifoCodeMock --open=toast`.
    if (const auto dir = qEnvironmentVariable("FAIFOCODE_OVERLAYS_CAPTURE"); !dir.isEmpty()) {
        QTest::qWait(400); // the toast has faded in
        QVERIFY(window.grab().save(QDir(dir).filePath(QStringLiteral("toast.png"))));
    }

    // With the status bar on screen and nothing over it, the message stays there.
    window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal"))->reject();
    QTRY_VERIFY(window.findChild<faifo::Dialog*>(QStringLiteral("settingsModal")) == nullptr);
    window.statusBar()->show();
    window.statusBar()->showMessage(QStringLiteral("Replaced 3 matches"), 2000);
    QVERIFY(!toasts().contains(QStringLiteral("Replaced 3 matches")));
}

void MainWindowSettingsTest::updatesPageAndReminderDriveTheUpdater() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    FakeAppUpdater updater(true);
    const ScopedAppUpdater scopedUpdater(updater);
    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFolder(workspace.path());

    auto* menuCheck = window.findChild<QAction*>(QStringLiteral("checkForUpdatesAction"));
    QVERIFY(menuCheck != nullptr);
    QCOMPARE(menuCheck->menuRole(), QAction::ApplicationSpecificRole);
    QVERIFY(menuCheck->isEnabled());
    menuCheck->trigger();
    QCOMPARE(updater.checks_, 1);
    updater.setCanCheck(false);
    QVERIFY(!menuCheck->isEnabled());
    updater.setCanCheck(true);
    QVERIFY(menuCheck->isEnabled());

    auto* userMenuCheck =
        window.findChild<QAction*>(QStringLiteral("productCheckForUpdatesAction"));
    QVERIFY(userMenuCheck != nullptr);
    userMenuCheck->trigger();
    QCOMPARE(updater.checks_, 2);

    // A scheduled check found an update while FaifoCode was not in focus.
    auto* reminder = window.findChild<QAbstractButton*>(QStringLiteral("productUpdateReadyButton"));
    QVERIFY(reminder != nullptr);
    QVERIFY(reminder->isHidden());
    updater.remind(QStringLiteral("0.1.18"));
    QVERIFY(!reminder->isHidden());
    QVERIFY(reminder->accessibleDescription().contains(QStringLiteral("FaifoCode 0.1.18")));
    QVERIFY(reminder->accessibleDescription().contains(QStringLiteral("Review and install")));
    // Downloaded, it reads as the mock's "Restart to install".
    updater.remind(QStringLiteral("0.1.18"), true);
    QVERIFY(reminder->accessibleDescription().contains(QStringLiteral("Restart to install")));
    // And the reminder, with `FaifoCodeMock --screen=workspace`.
    if (const auto dir = qEnvironmentVariable("FAIFOCODE_OVERLAYS_CAPTURE"); !dir.isEmpty()) {
        updater.remind(QStringLiteral("1.8.0"), true);
        QTest::qWait(100);
        QVERIFY(window.grab().save(QDir(dir).filePath(QStringLiteral("update-pill.png"))));
        updater.remind(QStringLiteral("0.1.18"), true);
    }
    reminder->click();
    QCOMPARE(updater.checks_, 3);
    updater.remind({});
    QVERIFY(reminder->isHidden());

    window.findChild<QAction*>(QStringLiteral("productSettingsAction"))->trigger();
    QListWidget* navigation = nullptr;
    QTRY_VERIFY((navigation = window.findChild<QListWidget*>(
                     QStringLiteral("settingsWorkspaceNavigation"))) != nullptr &&
                navigation->isVisible());
    navigation->setCurrentRow(navigation->count() - 1);
    QWidget* page = nullptr;
    QTRY_VERIFY((page = window.findChild<QWidget*>(QStringLiteral("settingsWorkspaceUpdates"))) !=
                    nullptr &&
                page->isVisible());
    auto* status = page->findChild<QLabel*>(QStringLiteral("updatesStatus"));
    auto* checkNow = page->findChild<QAbstractButton*>(QStringLiteral("updatesCheckNow"));
    auto* automaticDownloads =
        page->findChild<QAbstractButton*>(QStringLiteral("updatesAutomaticDownloads"));
    auto* card = page->findChild<faifo::UpdateCard*>(QStringLiteral("updatesCard"));
    auto* restart = page->findChild<QAbstractButton*>(QStringLiteral("updatesRestart"));
    auto* later = page->findChild<QAbstractButton*>(QStringLiteral("updatesLater"));
    QVERIFY(status != nullptr);
    QVERIFY(checkNow != nullptr);
    QVERIFY(automaticDownloads != nullptr);
    QVERIFY(card != nullptr && restart != nullptr && later != nullptr);
    auto* automaticChecks =
        page->findChild<QAbstractButton*>(QStringLiteral("updatesAutomaticChecks"));
    QVERIFY(automaticChecks != nullptr);
    const auto cardText = [card] {
        QStringList texts;
        for (auto* label : card->findChildren<QLabel*>())
            if (!label->isHidden())
                texts.append(label->text());
        return texts.join(QLatin1Char('\n'));
    };
    const auto badge = [card] { return card->findChild<faifo::Badge*>()->text(); };
    QCOMPARE(status->text(), QStringLiteral("FaifoCode checks for updates every day and installs "
                                            "them when you restart."));
    QVERIFY(card->isVisible());
    QVERIFY(cardText().contains(QStringLiteral("FaifoCode has not checked for updates yet.")));
    QCOMPARE(badge(), QStringLiteral("Installed"));
    QVERIFY(!restart->isVisible());
    QCOMPARE(checkNow->text(), QStringLiteral("Check for updates"));
    QVERIFY(checkNow->isEnabled());
    QVERIFY(automaticDownloads->isEnabled());
    QVERIFY(!automaticDownloads->isChecked());
    QVERIFY(automaticChecks->isChecked());

    checkNow->click();
    QCOMPARE(updater.checks_, 4);
    automaticDownloads->click();
    QVERIFY(updater.automaticallyDownloadsUpdates());
    QVERIFY(updater.automaticallyChecksForUpdates());
    automaticDownloads->click();
    QVERIFY(!updater.automaticallyDownloadsUpdates());
    QVERIFY(updater.automaticallyChecksForUpdates()); // the daily check stays
    // The scheduled check can be turned off, which also stops background downloads.
    automaticDownloads->click();
    automaticChecks->click();
    QVERIFY(!updater.automaticallyChecksForUpdates());
    QVERIFY(!updater.automaticallyDownloadsUpdates());
    QVERIFY(!automaticDownloads->isChecked());
    QVERIFY(status->text().contains(QStringLiteral("when you ask")));
    // Turning downloads on also turns the scheduled check back on.
    automaticDownloads->click();
    QVERIFY(updater.automaticallyChecksForUpdates());
    QVERIFY(automaticChecks->isChecked());
    QVERIFY(automaticDownloads->isChecked());

    updater.setCanCheck(false);
    QVERIFY(!checkNow->isEnabled());
    updater.remind(QStringLiteral("0.1.18"));
    QCOMPARE(badge(), QStringLiteral("Available"));
    QVERIFY(cardText().contains(QStringLiteral("FaifoCode 0.1.18")));
    QVERIFY(!restart->isVisible());
    updater.setCanCheck(true);
    updater.remind(QStringLiteral("0.1.18"), true);
    QCOMPARE(badge(), QStringLiteral("Ready"));
    QVERIFY(card->isReady());
    QVERIFY(restart->isVisible() && later->isVisible());
    restart->click();
    QCOMPARE(updater.checks_, 5); // Sparkle's prompt installs and relaunches
    later->click();
    QVERIFY(!restart->isVisible());
    QVERIFY(cardText().contains(QStringLiteral("installs the next time FaifoCode restarts")));
    updater.remind({});
    updater.lastCheck_ = QDateTime::currentDateTime();
    updater.setCanCheck(true);
    QCOMPARE(badge(), QStringLiteral("Up to date"));
    QVERIFY(cardText().contains(QStringLiteral("Checked ")));
    const QString capture = qEnvironmentVariable("FAIFOCODE_UPDATES_CAPTURE");
    if (!capture.isEmpty()) {
        updater.remind(QStringLiteral("0.1.19"), true); // a newer download shows its actions
        QVERIFY(restart->isVisible());
        QVERIFY(window.grab().save(capture));
    }
}

void MainWindowSettingsTest::theSidebarSaysWhereAStoreInstallStands() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    FakeAppUpdater updater(true);
    updater.inApp_ = true;
    const ScopedAppUpdater scopedUpdater(updater);
    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFolder(workspace.path());

    auto* pill = window.findChild<QAbstractButton*>(QStringLiteral("productUpdateReadyButton"));
    QVERIFY(pill != nullptr);
    updater.remind(QStringLiteral("1.8.0"), true);
    QCOMPARE(pill->text(), QStringLiteral("Update ready"));
    updater.report(true);
    QCOMPARE(pill->text(), QStringLiteral("Installing update"));
    updater.reportOverdue(QStringLiteral("Windows has not answered about the update."));
    QCOMPARE(pill->text(), QStringLiteral("Update stalled"));
    QCOMPARE(pill->toolTip(), QStringLiteral("Windows has not answered about the update."));
    updater.report(false, QStringLiteral("1 agent turn is running."));
    QCOMPARE(pill->text(), QStringLiteral("Update waiting"));
    QCOMPARE(pill->accessibleDescription(), QStringLiteral("1 agent turn is running."));
    updater.report(false, {}, QStringLiteral("The update was not installed."));
    QCOMPARE(pill->text(), QStringLiteral("Update failed"));
    QCOMPARE(pill->toolTip(), QStringLiteral("The update was not installed."));
    // Opening the failure reads it; a check here would clear it first.
    pill->click();
    QCOMPARE(updater.checks_, 0);
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("settingsWorkspaceUpdates")) != nullptr);
    updater.report(false, {}, {}, QStringLiteral("The update was cancelled."));
    QCOMPARE(pill->text(), QStringLiteral("Update cancelled"));
    updater.report(false);
    QCOMPARE(pill->text(), QStringLiteral("Update ready"));
    QVERIFY(pill->toolTip().isEmpty());
}

void MainWindowSettingsTest::laterKeepsRestartNowForTheStoreUpdater() {
    FakeAppUpdater updater(true);
    updater.inApp_ = true;
    updater.remind(QStringLiteral("1.8.0"), true);
    faifocode::SettingsUpdatesPage page(updater);
    page.show();
    auto* restart = page.findChild<QAbstractButton*>(QStringLiteral("updatesRestart"));
    auto* later = page.findChild<QAbstractButton*>(QStringLiteral("updatesLater"));
    auto* card = page.findChild<faifo::UpdateCard*>(QStringLiteral("updatesCard"));
    QVERIFY(restart != nullptr && later != nullptr && card != nullptr);
    const auto cardText = [card] {
        QStringList texts;
        for (auto* label : card->findChildren<QLabel*>())
            if (!label->isHidden())
                texts.append(label->text());
        return texts.join(QLatin1Char('\n'));
    };
    later->click();
    // Nothing remembers the choice across runs, so it promises no later install.
    QVERIFY(!later->isVisible());
    QVERIFY(restart->isVisible());
    QVERIFY(cardText().contains(QStringLiteral("Not installing now")));
    QVERIFY(!cardText().contains(QStringLiteral("next time FaifoCode restarts")));
    restart->click();
    QCOMPARE(updater.restarts_, 1);

    updater.reportOverdue(QStringLiteral("Windows has not answered about the update."));
    QCOMPARE(card->findChild<faifo::Badge*>()->text(), QStringLiteral("Installing"));
    QVERIFY(cardText().contains(QStringLiteral("Windows has not answered")));
    QVERIFY(!restart->isVisible());

    updater.report(false, {}, {}, QStringLiteral("The update was cancelled."));
    QCOMPARE(card->findChild<faifo::Badge*>()->text(), QStringLiteral("Cancelled"));
    QVERIFY(cardText().contains(QStringLiteral("The update was cancelled.")));
}

void MainWindowSettingsTest::unconfiguredBuildExplainsUpdatesInsteadOfChecking() {
    QTemporaryDir settingsDirectory;
    QTemporaryDir workspace;
    QVERIFY(settingsDirectory.isValid());
    QVERIFY(workspace.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings().clear();

    FakeAppUpdater updater(false);
    const ScopedAppUpdater scopedUpdater(updater);
    faifocode::ThemeManager theme(*qApp);
    faifocode::MainWindow window(theme);
    window.resize(1100, 720);
    window.show();
    window.openFolder(workspace.path());

    auto* menuCheck = window.findChild<QAction*>(QStringLiteral("checkForUpdatesAction"));
    QVERIFY(menuCheck != nullptr);
    QVERIFY(menuCheck->isEnabled());
    menuCheck->trigger();
    QCOMPARE(updater.checks_, 0);
    QWidget* page = nullptr;
    QTRY_VERIFY((page = window.findChild<QWidget*>(QStringLiteral("settingsWorkspaceUpdates"))) !=
                    nullptr &&
                page->isVisible());
    QVERIFY(page->findChild<QLabel*>(QStringLiteral("updatesStatus"))
                ->text()
                .startsWith(QStringLiteral("Updates are not configured for this build.")));
    QVERIFY(!page->findChild<QAbstractButton*>(QStringLiteral("updatesCheckNow"))->isEnabled());
    QVERIFY(!page->findChild<QAbstractButton*>(QStringLiteral("updatesAutomaticDownloads"))
                 ->isEnabled());
    QVERIFY(
        !page->findChild<QAbstractButton*>(QStringLiteral("updatesAutomaticChecks"))->isEnabled());
    QVERIFY(page->findChild<QWidget*>(QStringLiteral("updatesCard"))->isHidden());
    // Opening Settings again must keep the requested section rather than reset to Appearance.
    auto* navigation =
        window.findChild<QListWidget*>(QStringLiteral("settingsWorkspaceNavigation"));
    QVERIFY(navigation != nullptr);
    QTest::qWait(20);
    QCOMPARE(navigation->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("updates"));
}

void MainWindowSettingsTest::windowsInstallsSayWhoUpdatesThem() {
    using Source = faifocode::AppUpdater::ExternalUpdates;
    UrlRecorder recorder;
    QDesktopServices::setUrlHandler(QStringLiteral("ms-windows-store"), &recorder, "open");
    const auto restore =
        qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("ms-windows-store")); });
    QCoreApplication::setApplicationVersion(QStringLiteral("9.8.7"));
    QObject owner;

    for (const auto source : {Source::MicrosoftStore, Source::PortableArchive}) {
        auto* updater = faifocode::AppUpdater::createExternal(source, &owner);
        QVERIFY(!updater->isConfigured());
        QCOMPARE(updater->externalUpdates(), source);
        faifocode::SettingsUpdatesPage page(*updater);
        page.show();
        const QString status = page.findChild<QLabel*>(QStringLiteral("updatesStatus"))->text();
        auto* open = page.findChild<QAbstractButton*>(QStringLiteral("updatesCheckNow"));
        QVERIFY(status.contains(QStringLiteral("FaifoCode 9.8.7")));
        // There is no feed to schedule or download from.
        for (const auto* name : {"updatesAutomaticChecks", "updatesAutomaticDownloads"})
            QVERIFY(!page.findChild<QAbstractButton*>(QLatin1String(name))->isVisible());
        QVERIFY(!page.findChild<QWidget*>(QStringLiteral("updatesCard"))->isVisible());
        if (source == Source::MicrosoftStore) {
            QVERIFY(status.contains(QStringLiteral("Store downloads and installs new versions")));
            QCOMPARE(open->text(), QStringLiteral("Open Microsoft Store updates"));
            QVERIFY(open->isVisible() && open->isEnabled());
            open->click();
            QCOMPARE(recorder.urls,
                     QList<QUrl>{QUrl(QStringLiteral("ms-windows-store://downloadsandupdates"))});
        } else {
            QVERIFY(status.contains(QStringLiteral("does not update itself")));
            QVERIFY(status.contains(QStringLiteral("Update it manually")));
            QVERIFY(!open->isVisible());
            updater->checkForUpdates();
            QCOMPARE(recorder.urls.size(), 1); // only the Store package opens anything
        }
    }

#ifdef Q_OS_WIN
    // This test binary is not installed from a package, like the ZIP.
    faifocode::AppUpdater::setInstanceForTesting(nullptr);
    QCOMPARE(faifocode::AppUpdater::instance().externalUpdates(), Source::PortableArchive);
#endif
}

QTEST_MAIN(MainWindowSettingsTest)
#include "MainWindowSettingsTest.moc"
