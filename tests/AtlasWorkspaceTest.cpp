#include "FaifoDialog.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "SidebarDestinations.h"
#include "ThisMachine.h"
#include "agent/AgentWorkspaceView.h"
#include "app/ApplicationAttributes.h"
#include "app/AtlasBuilderTab.h"
#include "app/AtlasConversationPanel.h"
#include "app/MainWindow.h"
#include "atlas/AtlasTab.h"
#include "atlas/ManagedAtlasViewers.h"
#include "machine/MachineAtlasCopies.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/AtlasIndex.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextDocumentFragment>
#include <QWebView>
#include <QtTest>

class AtlasWorkspaceTest final : public QObject {
    Q_OBJECT
    static bool writeAtlas(const QString& path, const QString& title) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        const QByteArray data =
            QStringLiteral(
                R"({"version":1,"title":"%1","screens":[],"flows":[{"id":"primary","title":"Primary flow"}]})")
                .arg(title)
                .toUtf8();
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    }

  private slots:
    void bothBrowserEntryPointsRequestRendererConsent() {
#ifndef Q_OS_UNIX
        QSKIP("The harmless CLI fixture uses a Unix shell.");
#else
        QTemporaryDir settings;
        QTemporaryDir workspace;
        const auto path = workspace.filePath("sample.ketatlas/atlas.json");
        QVERIFY(writeAtlas(path, "Sample Atlas"));
        QFile sidecar(workspace.filePath("sample.ketatlas/atlas.renderer.json"));
        QVERIFY(sidecar.open(QIODevice::WriteOnly));
        sidecar.write(R"({"version":1,"framework":"fixture","command":["/bin/echo","fixture"]})");
        sidecar.close();
        QFile cli(workspace.filePath("fake-atlas"));
        QVERIFY(cli.open(QIODevice::WriteOnly));
        cli.write("#!/bin/sh\nprintf unexpected > unexpected-launch\nexit 1\n");
        cli.close();
        QVERIFY(cli.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                   QFileDevice::ExeOwner));
        const auto oldCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        const auto restore = qScopeGuard([&] {
            oldCli.isNull() ? qunsetenv("FAIFOCODE_KETATLAS_CLI")
                            : qputenv("FAIFOCODE_KETATLAS_CLI", oldCli);
        });
        qputenv("FAIFOCODE_KETATLAS_CLI", cli.fileName().toUtf8());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1000, 720);
        if (QGuiApplication::platformName() == "cocoa") {
            const auto screens = QGuiApplication::screens();
            if (screens.size() < 2)
                QSKIP("Native consent acceptance requires the secondary work display.");
            window.setScreen(screens.at(1));
            window.move(screens.at(1)->availableGeometry().topLeft() + QPoint(24, 24));
        }
        window.show();
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(bar);
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        auto* chat = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(chat);
        chat->setActivePath(workspace.path());
        chat->setExecutionBranch("main", workspace.path(), 1);
        chat->requestProductNavigation("atlas");
        auto* panel =
            window.findChild<faifocode::AtlasConversationPanel*>("conversationAtlasPanel");
        QVERIFY(panel);
        QTRY_VERIFY(panel->findChild<QAbstractButton*>("conversationAtlasOpen"));
        auto* registry = faifocode::ManagedAtlasViewers::instance();
        const auto canonical = QFileInfo(path).canonicalFilePath();
        const auto stop = qScopeGuard([&] { registry->stop(canonical); });
        panel->findChild<QAbstractButton*>("conversationAtlasOpen")->click();
        auto* dialog = window.findChild<faifo::Dialog*>("atlasRendererPermission");
        QVERIFY(dialog && dialog->isOpen());
        const auto capture = [&](const QString& entry) {
            const auto dir = qEnvironmentVariable("FAIFOCODE_ATLAS_PERMISSION_ENTRY_CAPTURE_DIR");
            if (dir.isEmpty())
                return true;
            QCoreApplication::processEvents();
            return QDir().mkpath(dir) && dialog->grab().save(dir + "/" + entry + ".png");
        };
        QVERIFY(capture("atlas-list"));
        registry->stop(canonical);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        chat->openAtlasResult("sample.ketatlas/atlas.json", true);
        dialog = window.findChild<faifo::Dialog*>("atlasRendererPermission");
        QVERIFY(dialog && dialog->isOpen());
        QVERIFY(capture("transcript-result"));
        registry->stop(canonical);
        QVERIFY(registry->viewers().isEmpty());
        QVERIFY(!QFileInfo::exists(workspace.filePath("sample.ketatlas/unexpected-launch")));
#endif
    }
    void transcriptAtlasResultOpensExistingBuilder() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(writeAtlas(workspace.filePath("sample.ketatlas/atlas.json"), "Sample Atlas"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(bar);
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        auto* chat = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(chat);
        chat->setActivePath(workspace.path());
        chat->setExecutionBranch("main", workspace.path(), 1);
        const auto receipt = chat->inspectAtlasResult("sample.ketatlas/atlas.json");
        QVERIFY(receipt.value("available").toBool());
        QCOMPARE(receipt.value("title").toString(), QString("Sample Atlas"));
        QCOMPARE(receipt.value("screens").toInt(), 0);
        QCOMPARE(receipt.value("flows").toInt(), 1);
        const auto previousCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        const auto restoreCli = qScopeGuard([previousCli] {
            if (previousCli.isNull())
                qunsetenv("FAIFOCODE_KETATLAS_CLI");
            else
                qputenv("FAIFOCODE_KETATLAS_CLI", previousCli);
        });
        qputenv("FAIFOCODE_KETATLAS_CLI", "/missing/ketatlas");
        QSignalSpy viewerChanges(chat, &faifocode::AgentWorkspaceView::atlasResultsChanged);
        chat->openAtlasResult("sample.ketatlas/atlas.json", true);
        QVERIFY(!viewerChanges.isEmpty());
        QVERIFY(!chat->inspectAtlasResult("sample.ketatlas/atlas.json")
                     .value("viewerError")
                     .toString()
                     .isEmpty());
        chat->openAtlasResult("sample.ketatlas/atlas.json", false);
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        QVERIFY(tabs);
        auto* builder = qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget());
        QVERIFY(builder);
        QTRY_COMPARE(
            builder->atlasPath(),
            QFileInfo(workspace.filePath("sample.ketatlas/atlas.json")).canonicalFilePath());
        QVERIFY(builder->chatView()
                    ->inspectAtlasResult("sample.ketatlas/atlas.json")
                    .value("available")
                    .toBool());
    }
    void conversationHeaderOpensAtlasListAndEdit() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(writeAtlas(workspace.filePath("sample.ketatlas/atlas.json"),
                           QStringLiteral("Sample Atlas")));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(bar);
        QVERIFY(!bar->findChild<QAbstractButton*>(QStringLiteral("atlasActivityButton")));
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        auto* workspaceView = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(workspaceView);
        auto* headerAtlas = workspaceView->quickView()->rootObject()->findChild<QQuickItem*>(
            QStringLiteral("headerAtlasButton"));
        QVERIFY(headerAtlas);
        workspaceView->requestProductNavigation(QStringLiteral("atlas"));
        auto* panel = window.findChild<faifocode::AtlasConversationPanel*>(
            QStringLiteral("conversationAtlasPanel"));
        QVERIFY(panel);
        QTRY_VERIFY(panel->isVisible());
        const QPoint nativeHeader =
            workspaceView->quickView()->mapToGlobal(headerAtlas->mapToScene(QPointF()).toPoint()) -
            window.mapToGlobal(QPoint());
        qInfo() << "Atlas header Qt position" << nativeHeader << "size" << headerAtlas->width()
                << headerAtlas->height();
        qInfo() << "Agent view origin" << workspaceView->mapTo(&window, QPoint()) << "size"
                << workspaceView->size() << "Quick size" << workspaceView->quickView()->size()
                << "QQuickView scene" << headerAtlas->mapToScene(QPointF());
        auto* panelTitle = panel->findChild<QLabel*>(QStringLiteral("conversationAtlasTitle"));
        auto* panelSearch = panel->findChild<QLineEdit*>(QStringLiteral("conversationAtlasSearch"));
        QVERIFY(panelTitle && panelSearch);
        qInfo() << "Atlas panel title Qt position" << panelTitle->mapTo(&window, QPoint())
                << "search" << panelSearch->mapTo(&window, QPoint());
        if (const auto capture = qEnvironmentVariable("FAIFOCODE_UI_PARITY_CAPTURE");
            !capture.isEmpty())
            QVERIFY(window.grab().save(capture));
        QTRY_COMPARE(panel->findChildren<QWidget*>(QStringLiteral("conversationAtlasRow")).size(),
                     1);
        const auto priorCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", "/missing/ketatlas");
        auto* open = panel->findChild<QAbstractButton*>(QStringLiteral("conversationAtlasOpen"));
        QVERIFY(open);
        open->click();
        QTRY_VERIFY(
            panel->findChild<QAbstractButton*>(QStringLiteral("conversationAtlasInstallCli")));
        if (priorCli.isNull())
            qunsetenv("FAIFOCODE_KETATLAS_CLI");
        else
            qputenv("FAIFOCODE_KETATLAS_CLI", priorCli);
        QList<QWidget*> nativeBefore;
        for (QWidget* page = workspaceView; page != nullptr && page != &window;
             page = page->parentWidget())
            if (page->internalWinId() != 0)
                nativeBefore << page;
        auto* edit = panel->findChild<QAbstractButton*>(QStringLiteral("conversationAtlasEdit"));
        QVERIFY(edit);
        edit->click();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        QVERIFY(tabs);
        auto* builder = qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget());
        QVERIFY(builder);
        QTRY_COMPARE(
            builder->atlasPath(),
            QFileInfo(workspace.filePath("sample.ketatlas/atlas.json")).canonicalFilePath());
        // The builder chat is a native window. Neither its siblings nor its ancestors may turn
        // native with it: the page around the Agent Workspace's QQuickView, made native, got a
        // native window above the view's and the conversation drew blank.
        for (QWidget* page = workspaceView; page != nullptr && page != &window;
             page = page->parentWidget())
            QVERIFY2(page->internalWinId() == 0 || nativeBefore.contains(page),
                     page->metaObject()->className());
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        QTRY_VERIFY(workspaceView->isVisible());
    }

    void mockSidebarGeometryAtDesktopViewport() {
        QTemporaryDir settings;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1440, 900);
        window.show();
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(bar);
        // The mock's places, 35 px lower since the 44 px top band (window buttons, the sidebar
        // toggle and the Attention bell) sits above the
        // brand, and 31 px higher since the Attention row left. The machine follows the filter:
        // with this computer alone, its heading stands where the picker did.
        const QList<QPair<QString, int>> landmarks = {
            {QStringLiteral("productMachineHeader"), 147},
        };
        auto* band = bar->findChild<QWidget*>(QStringLiteral("sidebarTitleBand"));
        QVERIFY(band);
        auto* bell = bar->findChild<QWidget*>(QStringLiteral("sidebarAttention"));
        QVERIFY(bell);
        // In the band's middle, 6 from the sidebar's edge.
        QCOMPARE(bell->mapTo(bar, bell->rect().center()).y(),
                 band->mapTo(bar, band->rect().center()).y());
        QCOMPARE(bar->width() - bell->mapTo(bar, QPoint(bell->width(), 0)).x(), 6);
        // Connections ends the account's row, beside it and in its middle.
        auto* connections = sidebar_destinations::connectionsButton(*bar);
        auto* identity = bar->findChild<QWidget*>(QStringLiteral("productIdentityButton"));
        QVERIFY(connections && identity);
        QCOMPARE(bar->width() - connections->mapTo(bar, QPoint(connections->width(), 0)).x(), 4);
        QVERIFY(connections->mapTo(bar, QPoint()).x() >=
                identity->mapTo(bar, QPoint(identity->width(), 0)).x());
        QVERIFY(qAbs(connections->mapTo(bar, connections->rect().center()).y() -
                     identity->mapTo(bar, identity->rect().center()).y()) <= 1);
        for (const auto& [name, mockY] : landmarks) {
            auto* control = bar->findChild<QWidget*>(name);
            QVERIFY2(control, qPrintable(name));
            const int actualY = control->mapTo(bar, QPoint()).y();
            qInfo().noquote() << name << "mock y=" << mockY << "Qt y=" << actualY
                              << "height=" << control->height();
            QVERIFY2(qAbs(actualY - mockY) < mockY * 0.05,
                     qPrintable(name + QStringLiteral(" exceeds the 5% placement budget")));
        }
        auto* machineSelect = bar->findChild<QComboBox*>(QStringLiteral("productMachineSelect"));
        QVERIFY(machineSelect);
        auto* filter = bar->findChild<QWidget*>(QStringLiteral("sidebarFilterField"));
        QVERIFY(filter);
        auto* heading = bar->findChild<QWidget*>(QStringLiteral("productMachineHeader"));
        QVERIFY(heading && !machineSelect->isVisible());
        QVERIFY(filter->mapTo(bar, filter->rect().bottomLeft()).y() <
                heading->mapTo(bar, QPoint()).y());
        // The sidebar and its picker paint from the kit's tokens; no style sheet of their own.
        QVERIFY(bar->styleSheet().isEmpty());
        QVERIFY(machineSelect->styleSheet().isEmpty());
        // The user's own computer is named as its system names it.
        QCOMPARE(machineSelect->itemText(0), faifocode::remote::thisMachineName());
#if defined(Q_OS_MACOS)
        QCOMPARE(machineSelect->itemText(0), QStringLiteral("This Mac"));
#elif defined(Q_OS_WIN)
        QCOMPARE(machineSelect->itemText(0), QStringLiteral("This PC"));
#else
        QCOMPARE(machineSelect->itemText(0), QStringLiteral("This computer"));
#endif
        bar->setMachines({QStringLiteral("local"), QStringLiteral("linux-1")},
                         {QStringLiteral("This Mac"), QStringLiteral("Linux lab")},
                         QStringLiteral("linux-1"));
        QCOMPARE(machineSelect->currentData().toString(), QStringLiteral("linux-1"));
        // The picked machine lists no repositories yet: the notice says so.
        bar->setRepositories({});
        bar->setRemoteMachineSelected(true);
        auto* notice = bar->findChild<QLabel*>(QStringLiteral("productMachineNotice"));
        QVERIFY(notice->isVisible());
        QVERIFY(!bar->findChild<QAbstractButton*>(QStringLiteral("productAddRepositoryButton"))
                     ->isEnabled());
        // Once its backend lists one, the sidebar shows it and the notice goes.
        bar->setRepositories({faifocode::SidebarRepository{.path = QStringLiteral("/srv/faifocode"),
                                                           .name = QStringLiteral("faifocode")}});
        QVERIFY(!notice->isVisible());
    }

    void ownsSeparateTabs() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(
            writeAtlas(workspace.filePath("first.ketatlas/atlas.json"), QStringLiteral("First")));
        QVERIFY(
            writeAtlas(workspace.filePath("second.ketatlas/atlas.json"), QStringLiteral("Second")));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto oldCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", "/missing/ketatlas");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1000, 700);
        window.show();
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        auto* atlasButton = window.findChild<QAbstractButton*>("atlasActivityButton");
        auto* newAtlas = window.findChild<QAction*>("newAtlasTabAction");
        QVERIFY(bar && newAtlas);
        QVERIFY(!atlasButton); // Atlas is reached from the conversation header, not the sidebar.
        newAtlas->trigger();
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        auto* addTab = window.findChild<QAbstractButton*>("atlasNewTabButton");
        QVERIFY(tabs);
        QVERIFY(addTab);
        QVERIFY(!faifo::Icons::codeForLucide(u"plus").isEmpty());
        QVERIFY(!faifo::Icons::codeForLucide(u"x").isEmpty());
        QCOMPARE(tabs->cornerWidget(Qt::TopRightCorner), addTab);
        QTRY_VERIFY(tabs->rect().contains(QRect(addTab->mapTo(tabs, QPoint()), addTab->size())));
        QVERIFY(tabs->isVisible());
        QVERIFY(!tabs->tabBar()->expanding());
        QCOMPARE(bar->mode(), faifocode::ActivityBar::Mode::Atlas);
        QVERIFY(!window.statusBar()->isVisible());
        QCOMPARE(tabs->count(), 1);
        auto* first = qobject_cast<faifocode::AtlasTab*>(tabs->widget(0));
        QVERIFY(first);
        auto* firstGrid = first->findChild<QListWidget*>("atlasGrid");
        QTRY_COMPARE(firstGrid->count(), 2);
        theme.setMode(faifocode::ThemeManager::Mode::Dark);
        QTRY_VERIFY(first->styleSheet().contains(
            faifo::Tokens::color(u"page-bg", faifo::Theme::Dark).name(QColor::HexArgb)));
        theme.setMode(faifocode::ThemeManager::Mode::Light);
        QTRY_VERIFY(first->styleSheet().contains(
            faifo::Tokens::color(u"page-bg", faifo::Theme::Light).name(QColor::HexArgb)));
        auto* createAtlas = first->findChild<QAbstractButton*>("atlasCreateButton");
        QVERIFY(createAtlas);
        createAtlas->click();
        QCOMPARE(tabs->count(), 1);
        auto* builder = qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget());
        QVERIFY(builder);
        theme.setMode(faifocode::ThemeManager::Mode::Dark);
        QTRY_VERIFY(builder->styleSheet().contains(
            faifo::Tokens::color(u"page-bg", faifo::Theme::Dark).name(QColor::HexArgb)));
        theme.setMode(faifocode::ThemeManager::Mode::Light);
        QTRY_VERIFY(builder->styleSheet().contains(
            faifo::Tokens::color(u"page-bg", faifo::Theme::Light).name(QColor::HexArgb)));
        QVERIFY(builder->conversationId().size() > 0);
        QVERIFY(builder->chatView()->compactMode());
        auto* placeholder = builder->findChild<QLabel*>("atlasBuilderPlaceholderTitle");
        auto* explanation = builder->findChild<QLabel*>("atlasBuilderExplanation");
        auto* guidance = builder->findChild<QLabel*>("atlasBuilderGuidance");
        auto* samplePrompt = builder->findChild<QLabel*>("atlasBuilderSamplePrompt");
        QVERIFY(placeholder);
        QVERIFY(explanation);
        QVERIFY(guidance);
        QVERIFY(samplePrompt);
        QCOMPARE(placeholder->text(), QStringLiteral("Your Atlas will appear here."));
        QVERIFY(samplePrompt->text().contains(QStringLiteral("Design onboarding for FaifoCode")));
        QVERIFY(samplePrompt->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
        QCoreApplication::processEvents();
        if (const auto screenshot = qEnvironmentVariable("FAIFOCODE_ATLAS_BUILDER_SCREENSHOT");
            !screenshot.isEmpty()) {
            QVERIFY(window.grab().save(screenshot));
        }
        QVERIFY(placeholder->geometry().bottom() < explanation->geometry().top());
        QVERIFY(explanation->geometry().bottom() < guidance->geometry().top());
        QVERIFY(guidance->geometry().bottom() < samplePrompt->geometry().top());
        QVERIFY(explanation->geometry().top() - placeholder->geometry().bottom() <= 16);
        QVERIFY(guidance->geometry().top() - explanation->geometry().bottom() <= 16);
        QVERIFY(samplePrompt->geometry().top() - guidance->geometry().bottom() <= 16);
        QVERIFY(explanation->height() + 1 >= explanation->heightForWidth(explanation->width()));
        QVERIFY(guidance->height() + 1 >= guidance->heightForWidth(guidance->width()));
        QVERIFY(samplePrompt->height() + 1 >= samplePrompt->heightForWidth(samplePrompt->width()));
        const auto wrappedTextHeight = [](const QLabel* label) {
            return label->fontMetrics()
                .boundingRect(QRect(0, 0, label->width(), 10000), Qt::TextWordWrap, label->text())
                .height();
        };
        QVERIFY(explanation->height() <= wrappedTextHeight(explanation) + 4);
        QVERIFY(guidance->height() <= wrappedTextHeight(guidance) + 4);
        addTab->click();
        QCOMPARE(tabs->count(), 2);
        auto* duplicatePicker = qobject_cast<faifocode::AtlasTab*>(tabs->currentWidget());
        QVERIFY(duplicatePicker);
        auto* duplicateCreate = duplicatePicker->findChild<QAbstractButton*>("atlasCreateButton");
        QVERIFY(duplicateCreate);
        duplicateCreate->click();
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), builder);
        auto* builderClose = qobject_cast<QAbstractButton*>(
            tabs->tabBar()->tabButton(tabs->indexOf(builder), QTabBar::RightSide));
        QVERIFY(builderClose);
        QCOMPARE(builderClose->objectName(), QStringLiteral("atlasCloseTabButton"));
        builderClose->click();
        QCOMPARE(tabs->count(), 1);
        first = qobject_cast<faifocode::AtlasTab*>(tabs->widget(0));
        QVERIFY(first);
        firstGrid = first->findChild<QListWidget*>("atlasGrid");
        QTRY_COMPARE(firstGrid->count(), 2);
        QTest::mouseClick(firstGrid->viewport(), Qt::LeftButton, Qt::NoModifier,
                          firstGrid->visualItemRect(firstGrid->item(0)).center());
        QTRY_VERIFY(!first->atlasPath().isEmpty());
        addTab->click();
        QCOMPARE(tabs->count(), 2);
        auto* second = qobject_cast<faifocode::AtlasTab*>(tabs->currentWidget());
        QVERIFY(second);
        auto* secondGrid = second->findChild<QListWidget*>("atlasGrid");
        QTRY_COMPARE(secondGrid->count(), 2);
        int secondRow =
            secondGrid->item(0)->data(Qt::UserRole).toString() == first->atlasPath() ? 1 : 0;
        QTest::mouseClick(secondGrid->viewport(), Qt::LeftButton, Qt::NoModifier,
                          secondGrid->visualItemRect(secondGrid->item(secondRow)).center());
        QTRY_VERIFY(!second->atlasPath().isEmpty());
        QVERIFY(second->atlasPath() != first->atlasPath());
        QVERIFY(sidebar_destinations::openExplorer(window));
        QVERIFY(!tabs->isVisible());
        newAtlas->trigger();
        QCOMPARE(tabs->count(), 3);
        QVERIFY(tabs->isVisible());
        QCOMPARE(tabs->widget(0), first);
        tabs->setCurrentWidget(second);
        auto* close =
            qobject_cast<QAbstractButton*>(tabs->tabBar()->tabButton(1, QTabBar::RightSide));
        QVERIFY(close);
        QCOMPARE(close->objectName(), QStringLiteral("atlasCloseTabButton"));
        close->click();
        QCOMPARE(tabs->count(), 2);
        QVERIFY(QMetaObject::invokeMethod(tabs, "tabCloseRequested", Q_ARG(int, 0)));
        QCOMPARE(tabs->count(), 1);
        auto* picker = qobject_cast<faifocode::AtlasTab*>(tabs->widget(0));
        QVERIFY(picker && picker->atlasId().isEmpty());
        QVERIFY(sidebar_destinations::openExplorer(window));
        newAtlas->trigger();
        QCOMPARE(bar->mode(), faifocode::ActivityBar::Mode::Atlas);
        QCOMPARE(tabs->count(), 2);
        for (auto* host : window.findChildren<QTabWidget*>()) {
            if (host == tabs)
                continue;
            for (int i = 0; i < host->count(); ++i)
                QVERIFY(!qobject_cast<faifocode::AtlasTab*>(host->widget(i)));
        }
        if (const auto screenshot = qEnvironmentVariable("FAIFOCODE_ATLAS_WORKSPACE_SCREENSHOT");
            !screenshot.isEmpty()) {
            QTest::qWait(200);
            QVERIFY(window.grab().save(screenshot));
        }
        if (oldCli.isNull())
            qunsetenv("FAIFOCODE_KETATLAS_CLI");
        else
            qputenv("FAIFOCODE_KETATLAS_CLI", oldCli);
    }

    void builderOpensFirstNewAtlas() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto oldCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", "/missing/ketatlas");

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1000, 700);
        window.show();
        auto* newAtlas = window.findChild<QAction*>("newAtlasTabAction");
        QVERIFY(newAtlas);
        newAtlas->trigger();
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        QVERIFY(tabs);
        auto* picker = qobject_cast<faifocode::AtlasTab*>(tabs->currentWidget());
        QVERIFY(picker);
        auto* create = picker->findChild<QAbstractButton*>("atlasCreateButton");
        QVERIFY(create && create->isVisible());
        create->click();

        auto* builder = qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget());
        QVERIFY(builder);
        auto* chat = builder->chatView();
        const auto conversation = builder->conversationId();
        auto* frame = builder->findChild<QWidget*>("atlasBuilderChatFrame");
        QVERIFY(frame);
        QCoreApplication::processEvents();
        const auto chatGeometry = frame->geometry();
        auto* atlasIndex = window.findChild<faifocode::AtlasIndex*>();
        QVERIFY(atlasIndex);
        // The initial background scan must finish before publishing this two-file batch.
        // Otherwise it can discover only z-created while a-created is still being written.
        atlasIndex->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!atlasIndex->isIndexing(), 5000);
        QVERIFY(writeAtlas(workspace.filePath("z-created.ketatlas/atlas.json"),
                           QStringLiteral("Z created")));
        QVERIFY(writeAtlas(workspace.filePath("a-created.ketatlas/atlas.json"),
                           QStringLiteral("A created")));
        atlasIndex->scheduleRefresh(0);
        QTRY_VERIFY(builder->hasBuiltAtlas());
        QCOMPARE(
            builder->atlasPath(),
            QFileInfo(workspace.filePath("a-created.ketatlas/atlas.json")).canonicalFilePath());
        auto* collapse = builder->findChild<QAbstractButton*>("atlasBuilderChatCollapse");
        QVERIFY(collapse && collapse->isVisible());
        auto* preview = builder->findChild<faifocode::AtlasTab*>("atlasBuilderPreview");
        QVERIFY(preview);
        QCOMPARE(builder->chatView(), chat);
        QCOMPARE(builder->conversationId(), conversation);
        QCOMPARE(tabs->currentWidget(), builder);
        QCOMPARE(frame->geometry(), chatGeometry);
        QVERIFY(chat->isVisible());
        QVERIFY(!preview->geometry().intersects(frame->geometry()));
        QVERIFY(frame->width() <= 410);
        // The mock names the flow under the Atlas and asks for a change to it in the composer.
        auto* subtitle = builder->findChild<QLabel*>("atlasBuilderToolbarSubtitle");
        QVERIFY(subtitle);
        QCOMPARE(subtitle->text(), QStringLiteral("Primary flow · 0 screens"));
        QCOMPARE(chat->composerHint(), QStringLiteral("Ask for a change to Primary flow…"));
        auto* validated = builder->findChild<QWidget*>("atlasBuilderValidated");
        QVERIFY(validated && validated->isVisible());
        if (const auto capture = qEnvironmentVariable("FAIFOCODE_ATLAS_BUILDER_CAPTURE");
            !capture.isEmpty())
            QVERIFY(window.grab().save(capture));
        QCOMPARE(builder->promptContext().value("atlasFlowId").toString(),
                 QStringLiteral("primary"));
        QCOMPARE(builder->promptContext().value("atlasConversationId").toString(), conversation);
        QSignalSpy titles(builder, &faifocode::AtlasBuilderTab::titleChanged);
        QVERIFY(writeAtlas(builder->atlasPath(), QStringLiteral("Updated while streaming")));
        QTRY_VERIFY_WITH_TIMEOUT(!titles.isEmpty(), 5000);
        QCOMPARE(titles.last().first().toString(), QStringLiteral("Updated while streaming"));
        QCOMPARE(builder->chatView(), chat);
        QCOMPARE(builder->conversationId(), conversation);
        QCOMPARE(tabs->currentWidget(), builder);
        QVERIFY(chat->isVisible());
        titles.clear();
        QFile html(workspace.filePath("a-created.ketatlas/screen.html"));
        QVERIFY(html.open(QIODevice::WriteOnly));
        html.write("<h1>New screen without a manifest change</h1>");
        html.close();
        QTRY_VERIFY_WITH_TIMEOUT(!titles.isEmpty(), 5000);
        QCOMPARE(builder->chatView(), chat);
        collapse->click();
        QVERIFY(!chat->isVisible());
        QCOMPARE(preview->width(), builder->width());
        auto* aiButton = builder->findChild<QAbstractButton*>("atlasBuilderAiButton");
        QVERIFY(aiButton && aiButton->isVisible());
        aiButton->click();
        QVERIFY(chat->isVisible());
        QCOMPARE(frame->geometry(), chatGeometry);

        QVERIFY(QFile::remove(builder->atlasPath()));
        atlasIndex->scheduleRefresh(0);
        auto* chooseAnother = builder->findChild<QAbstractButton*>("atlasChooseAnotherButton");
        QVERIFY(chooseAnother);
        QTRY_VERIFY_WITH_TIMEOUT(chooseAnother->isVisible(), 5000);
        chooseAnother->click();
        auto* replacementGrid = builder->findChild<QListWidget*>("atlasGrid");
        QVERIFY(replacementGrid);
        QTRY_COMPARE(replacementGrid->count(), 1);
        QTest::mouseClick(replacementGrid->viewport(), Qt::LeftButton, Qt::NoModifier,
                          replacementGrid->visualItemRect(replacementGrid->item(0)).center());
        QTRY_COMPARE(
            builder->atlasPath(),
            QFileInfo(workspace.filePath("z-created.ketatlas/atlas.json")).canonicalFilePath());
        QCOMPARE(builder->conversationId(), conversation);

        if (oldCli.isNull())
            qunsetenv("FAIFOCODE_KETATLAS_CLI");
        else
            qputenv("FAIFOCODE_KETATLAS_CLI", oldCli);
    }

    // A bundle's names are text, also where Qt would read them as HTML.
    void theTabsShowABundlesNamesAsText() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto oldCli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", "/missing/ketatlas");
        const auto restore = qScopeGuard([&] {
            oldCli.isNull() ? qunsetenv("FAIFOCODE_KETATLAS_CLI")
                            : qputenv("FAIFOCODE_KETATLAS_CLI", oldCli);
        });
        const QString bold = QStringLiteral("<b>bold");
        const QJsonObject flow{{"id", "main"},
                               {"title", bold + " flow"},
                               {"nodes", QJsonArray{}},
                               {"edges", QJsonArray{}}};
        const QJsonObject manifest{{"version", 1},
                                   {"title", bold + " title"},
                                   {"screens", QJsonArray{}},
                                   {"flows", QJsonArray{flow}}};
        // Windows refuses < and > in a file's name; there only the manifest's names hold them.
#if defined(Q_OS_WIN)
        const QString bundle = QStringLiteral("bold.ketatlas");
#else
        const QString bundle = bold + ".ketatlas";
#endif
        QVERIFY(QDir(workspace.path()).mkpath(bundle));
        QFile file(workspace.filePath(bundle + "/atlas.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(manifest).toJson()) > 0);
        file.close();

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.show();
        auto* index = window.findChild<faifocode::AtlasIndex*>();
        QVERIFY(index);
        QTRY_COMPARE(index->atlases().size(), 1);
        const auto atlas = index->atlases().constFirst();
        const auto shown = [](const QString& text) {
            return QTextDocumentFragment::fromHtml(text).toPlainText();
        };
        window.findChild<QAction*>("newAtlasTabAction")->trigger();
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        QVERIFY(tabs);
        auto* tab = qobject_cast<faifocode::AtlasTab*>(tabs->currentWidget());
        QVERIFY(tab);
        tab->findChild<QAbstractButton*>("atlasCreateButton")->click();
        auto* builder = qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget());
        QVERIFY(builder);
        builder->openExistingAtlas(atlas);
        QCOMPARE(shown(tabs->tabToolTip(tabs->indexOf(builder))), atlas.path);
        const auto* title = builder->findChild<QLabel*>("atlasBuilderToolbarTitle");
        QCOMPARE(title->text(), atlas.title);
        QCOMPARE(title->textFormat(), Qt::PlainText);
        const auto* subtitle = builder->findChild<QLabel*>("atlasBuilderToolbarSubtitle");
        QCOMPARE(subtitle->text(), bold + " flow · 0 screens");
        QCOMPARE(subtitle->textFormat(), Qt::PlainText);
        QCOMPARE(shown(builder->chatView()->composerHint()),
                 "Ask for a change to " + bold + " flow…");

        window.findChild<QAction*>("newAtlasTabAction")->trigger();
        tab = qobject_cast<faifocode::AtlasTab*>(tabs->currentWidget());
        QVERIFY(tab);
        tab->openAtlas(atlas);
        QCOMPARE(shown(tabs->tabToolTip(tabs->indexOf(tab))), atlas.path);
    }

    void aiPanelTogglePreservesConversation() {
        QTemporaryDir workspace;
        faifocode::AtlasIndex index;
        index.setRoot(workspace.path());
        faifocode::AtlasBuilderTab builder(&index, workspace.path());
        builder.resize(1100, 750);
        builder.show();
        auto* chat = builder.chatView();
        auto* back = builder.findChild<QAbstractButton*>("atlasBackToConversation");
        QVERIFY(back);
        QVERIFY(!back->isEnabled());
        builder.setConversationId(QStringLiteral("atlas-conversation"));
        QVERIFY(back->isEnabled());
        QSignalSpy backRequested(&builder, &faifocode::AtlasBuilderTab::conversationRequested);
        back->click();
        QCOMPARE(backRequested.count(), 1);
        QCOMPARE(backRequested.first().at(0).toString(), workspace.path());
        QCOMPARE(backRequested.first().at(1).toString(), QStringLiteral("atlas-conversation"));
        auto* collapse = builder.findChild<QAbstractButton*>("atlasBuilderChatCollapse");
        auto* ai = builder.findChild<QAbstractButton*>("atlasBuilderAiButton");
        auto* prompt = chat->quickView()->rootObject()->findChild<QObject*>("agentPrompt");
        QVERIFY(collapse && ai && prompt);
        QVERIFY(chat->isVisible());
        QVERIFY(ai->isChecked());
        prompt->setProperty("text", "Keep my draft");
        chat->setSessionState("Atlas", "Working", true);
        QSignalSpy stopped(chat, &faifocode::AgentWorkspaceView::stopRequested);
        collapse->click();
        QVERIFY(!chat->isVisible());
        QVERIFY(ai->isVisible() && !ai->isChecked());
        QVERIFY(ai->toolTip().contains("AI is working"));
        chat->appendMessage({{"kind", "tool"},
                             {"subtype", "question"},
                             {"running", true},
                             {"questions", QVariantList{QVariantMap{{"id", "choice"},
                                                                    {"question", "Continue?"}}}}});
        QVERIFY(ai->text().contains("Needs answer"));
        QVERIFY(!chat->isVisible());
        ai->click();
        QVERIFY(chat->isVisible());
        QCOMPARE(builder.chatView(), chat);
        QCOMPARE(prompt->property("text").toString(), QStringLiteral("Keep my draft"));
        QVERIFY(chat->sessionRunning());
        QCOMPARE(stopped.count(), 0);
        chat->updateMessage(0, {{"kind", "tool"}, {"subtype", "question"}, {"running", false}});
        QCOMPARE(ai->text(), QStringLiteral("Hide AI Chat"));
        chat->setSessionState("Atlas", "Ready", false);
        QVERIFY(ai->toolTip().contains("AI is idle"));
    }

    // The conversation must still draw after the Atlas builder was shown. Offscreen has no
    // native stacking, so this runs only on a real display.
    void nativeConversationDrawsAfterAtlas() {
        if (!qEnvironmentVariableIsSet("FAIFOCODE_NATIVE_ATLAS_TEST"))
            QSKIP("Enable native WebView test explicitly");
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(writeAtlas(workspace.filePath("sample.ketatlas/atlas.json"),
                           QStringLiteral("Sample Atlas")));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        if (const auto screens = QGuiApplication::screens(); screens.size() > 1)
            window.move(screens.last()->geometry().topLeft() + QPoint(40, 40));
        window.resize(1440, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* bar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        auto* workspaceView = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(workspaceView);
        const auto drawn = [&] {
            const QPixmap shot = window.screen()->grabWindow(window.winId());
            const QRect area(workspaceView->mapTo(&window, QPoint()), workspaceView->size());
            const QImage image = shot.toImage().copy(QRect(area.topLeft() * shot.devicePixelRatio(),
                                                           area.size() * shot.devicePixelRatio()));
            QSet<QRgb> colours;
            for (int y = 0; y < image.height(); y += 7)
                for (int x = 0; x < image.width(); x += 7)
                    colours.insert(image.pixel(x, y));
            return colours.size();
        };
        QTest::qWait(1500);
        const int before = drawn();
        qInfo() << "colours before" << before;
        QVERIFY(before > 3);
        workspaceView->requestProductNavigation(QStringLiteral("atlas"));
        auto* panel = window.findChild<faifocode::AtlasConversationPanel*>(
            QStringLiteral("conversationAtlasPanel"));
        QTRY_COMPARE(panel->findChildren<QWidget*>(QStringLiteral("conversationAtlasRow")).size(),
                     1);
        QTest::qWait(500);
        panel->findChild<QAbstractButton*>(QStringLiteral("conversationAtlasEdit"))->click();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("atlasWorkspaceTabs"));
        QTRY_VERIFY(tabs && qobject_cast<faifocode::AtlasBuilderTab*>(tabs->currentWidget()));
        QTest::qWait(1500);
        QVERIFY(sidebar_destinations::openAgentWorkspace(*bar));
        QTRY_VERIFY(workspaceView->isVisible());
        QTest::qWait(1500);
        const int after = drawn();
        qInfo() << "colours after" << after;
        QVERIFY2(after > before / 4, "the conversation draws blank after the Atlas builder");
    }
    void nativeBuilderRetainsChatDuringLiveReload() {
        if (!qEnvironmentVariableIsSet("FAIFOCODE_NATIVE_ATLAS_TEST"))
            QSKIP("Enable native WebView test explicitly");
        QTemporaryDir workspace;
        faifocode::AtlasIndex index;
        index.setRoot(workspace.path());
        faifocode::AtlasBuilderTab builder(&index, workspace.path());
        builder.setConversationId(QStringLiteral("live-builder"));
        builder.resize(1200, 750);
        builder.show();
        auto* chat = builder.chatView();
        chat->resetMessages({QVariantMap{{"kind", "assistant"}, {"body", "Building screens"}}},
                            "live-builder");
        chat->setSessionState("Atlas", "Working", true);
        auto* preview = builder.findChild<faifocode::AtlasTab*>("atlasBuilderPreview");
        QVERIFY(preview);
        QSignalSpy loaded(preview, &faifocode::AtlasTab::loaded);
        const auto write = [](const QString& path, const QByteArray& content) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        const auto htmlPath = workspace.filePath("live.ketatlas/screen.html");
        QVERIFY(write(htmlPath, "<h1>First version</h1>"));
        QVERIFY(write(
            workspace.filePath("live.ketatlas/atlas.json"),
            R"({"version":1,"title":"Live","screens":[{"id":"home","title":"Home","url":"./screen.html"}],"flows":[{"id":"main","title":"Main","nodes":[{"id":"entry","screen":"home"}],"edges":[]}]})"));
        index.scheduleRefresh(0);
        QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
        QWebView* browser = nullptr;
        for (auto* window : QGuiApplication::allWindows())
            if (auto* web = qobject_cast<QWebView*>(window))
                browser = web;
        QVERIFY(browser);
        loaded.clear();
        QVERIFY(write(htmlPath, "<h1>Updated by AI</h1>"));
        QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
        QVERIFY(QGuiApplication::allWindows().contains(browser));
        QCOMPARE(builder.chatView(), chat);
        QCOMPARE(builder.conversationId(), QStringLiteral("live-builder"));
        QVERIFY(chat->isVisible());
        auto* frame = builder.findChild<QWidget*>("atlasBuilderChatFrame");
        QVERIFY(frame && !preview->geometry().intersects(frame->geometry()));
        QVERIFY(frame->width() <= 410);
        if (const auto path = qEnvironmentVariable("FAIFOCODE_ATLAS_BUILDER_SCREENSHOT");
            !path.isEmpty())
            QVERIFY(builder.screen()->grabWindow(builder.winId()).save(path));
    }

    void theBuilderSaysThatACopyHasNoFolder() {
        QStandardPaths::setTestModeEnabled(true);
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        const auto copiesPath = QDir(cache).filePath("machine-atlas");
        // A file where the folder of the copies would be: it cannot be made.
        QVERIFY(QDir().mkpath(cache));
        QDir(copiesPath).removeRecursively();
        QFile blocker(copiesPath);
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        // Whatever lies in the app's working folder is not the copy.
        QTemporaryDir here;
        QVERIFY(writeAtlas(here.filePath("atlas.json"), "Not this one"));
        const auto before = QDir::currentPath();
        // Any executable file: without a copy nothing starts it.
        const auto cli = qgetenv("FAIFOCODE_KETATLAS_CLI");
        qputenv("FAIFOCODE_KETATLAS_CLI", QCoreApplication::applicationFilePath().toUtf8());
        const auto restore = qScopeGuard([&] {
            cli.isNull() ? qunsetenv("FAIFOCODE_KETATLAS_CLI")
                         : qputenv("FAIFOCODE_KETATLAS_CLI", cli);
            QDir::setCurrent(before);
            QFile::remove(copiesPath);
            QStandardPaths::setTestModeEnabled(false);
        });
        QVERIFY(QDir::setCurrent(here.path()));

        auto* copies = faifocode::MachineAtlasCopies::instance();
        copies->setRoute("m", [](const QString&, const QJsonObject&, const auto&) {});
        copies->setConnected("m", true);
        faifocode::AtlasIndex index;
        index.setMachine("build box", [](const QString&, const auto&) {});
        faifocode::AtlasBuilderTab builder(&index, "/srv/repo");
        faifocode::AtlasDescriptor atlas;
        atlas.directory = "/srv/repo/app.ketatlas";
        atlas.path = atlas.directory + "/atlas.json";
        atlas.workspaceRoot = "/srv/repo";
        atlas.title = "App";
        atlas.machineId = "m";
        atlas.machineName = "build box";
        builder.setActive(true);
        builder.openExistingAtlas(atlas);
        const auto copy = copies->find(atlas.atlasId());
        QVERIFY(copy != nullptr);
        QVERIFY(copy->folder().isEmpty());
        QTRY_COMPARE(copy->status(), faifocode::MachineAtlasCopy::Status::Failed);
        QTRY_VERIFY(
            builder.findChild<QLabel*>("atlasStatus")->text().contains("could not be made"));

        QSignalSpy titles(&builder, &faifocode::AtlasBuilderTab::titleChanged);
        auto* refresh = builder.findChild<QTimer*>("atlasBuilderRefreshTimer");
        QVERIFY(refresh != nullptr);
        refresh->start(0);
        QTRY_VERIFY(!refresh->isActive());
        QVERIFY(titles.isEmpty());
        QVERIFY(writeAtlas(here.filePath("later.json"), "Later"));
        QTest::qWait(600); // Two looks of the Builder at its bundle.
        QVERIFY(!refresh->isActive());
    }

    // #155 follow-up: an Atlas opened after choosing a zoom starts at it, not at 100%.
    void atlasTabsOpenAtTheCurrentZoom() {
        faifocode::ThemeManager theme(*qApp);
        const auto restore = qScopeGuard([&theme] { theme.setInterfaceScale(14, 100); });
        theme.setInterfaceScale(14, 125);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        faifocode::AtlasIndex index;
        faifocode::AtlasTab atlas(&index);
        QCOMPARE(atlas.property("_ketChromeZoom").toInt(), 125);
        faifocode::AtlasBuilderTab builder(&index, root.path());
        QCOMPARE(builder.property("_ketChromeZoom").toInt(), 125);
    }
};

int main(int argc, char** argv) {
    faifocode::applyApplicationAttributes();
    QApplication app(argc, argv);
    AtlasWorkspaceTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "AtlasWorkspaceTest.moc"
