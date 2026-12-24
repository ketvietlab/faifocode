#include "FaifoCommandPalette.h"
#include "FaifoIcons.h"
#include "app/RepositoryRouter.h"
#include "app/SpotlightDialog.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <cstdio>

class SpotlightTest final : public QObject {
    Q_OBJECT
    static bool createWorktree(const QString& root, const QString& worktree) {
        const auto git = [](const QStringList& args) {
            QProcess process;
            process.start("git", args);
            return process.waitForFinished(5000) && process.exitCode() == 0;
        };
        return git({"init", "-q", root}) &&
               git({"-C", root, "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                    "commit", "--allow-empty", "-qm", "Initial"}) &&
               git({"-C", root, "worktree", "add", "-qb", "linked", worktree});
    }
    // A `git` that hangs, so every lookup hits the router's 1.5 s timeout.
    static QString slowGitDirectory(const QTemporaryDir& directory) {
        const QString folder = directory.filePath("slow-git");
        QDir().mkpath(folder);
        QFile script(folder + "/git");
        script.open(QIODevice::WriteOnly);
        script.write("#!/bin/sh\n/bin/sleep 5\n");
        script.close();
        script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                              QFileDevice::ExeOwner);
        return folder;
    }
  private slots:
    void initTestCase() {
        qRegisterMetaType<QWidget*>("QWidget*");
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QCoreApplication::setOrganizationName("FaifoCodeSpotlightTest");
        QCoreApplication::setApplicationName("FaifoCodeSpotlightTest");
    }
    void searchesAndActivates() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::SpotlightDialog dialog;
        dialog.setEntries({{"one", "FaifoCode.cpp", "/dev/faifocode/src", "Files"},
                           {"two", "Website.md", "/dev/client/website", "Files"},
                           {"missing", "Missing.md", "/old/missing", "Files", false}});
        dialog.show();
        QVERIFY(dialog.isWindow());
        QVERIFY(dialog.windowFlags().testFlag(Qt::Popup));
        QVERIFY(dialog.commandPalette()->isOpen());
        QVERIFY(dialog.commandPalette()->panel()->width() < dialog.width());
        const auto capture = qEnvironmentVariable("FAIFOCODE_SPOTLIGHT_CAPTURE");
        if (!capture.isEmpty()) {
            QTest::qWait(100);
            QVERIFY(dialog.grab().save(capture));
        }
        auto* query = dialog.findChild<QLineEdit*>("spotlightQuery");
        auto* results = dialog.commandPalette();
        QVERIFY(query && results);
        QCOMPARE(query->placeholderText(), QStringLiteral("Search files and Atlases…"));
        QCOMPARE(results->groups().size(), 1);
        QCOMPARE(results->groups().first().title, QStringLiteral("FILES"));
        QCOMPARE(results->groups().first().items.size(), 2); // Unavailable entries cannot activate.
        query->setText("CLIENT web");
        QCOMPARE(results->groups().first().items.size(), 1);
        QCOMPARE(results->groups().first().items.first().id, QStringLiteral("two"));
        query->setText("Missing");
        QVERIFY(results->groups().isEmpty());
        query->setText("nothing-found");
        QVERIFY(results->groups().isEmpty());
        query->clear();
        QSignalSpy activated(&dialog, &faifocode::SpotlightDialog::entryActivated);
        QTest::keyClick(query, Qt::Key_Down);
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(activated.count(), 1);
        QCOMPARE(activated.first().first().toString(), QStringLiteral("two"));
        QVERIFY(!dialog.isVisible());
        dialog.show();
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!dialog.isVisible());
    }
    void rendersSearchIconUnderApplicationStyle() {
        using Mode = faifocode::ThemeManager::Mode;
        faifocode::ThemeManager theme(*qApp);
        const auto capture = qEnvironmentVariable("FAIFOCODE_SPOTLIGHT_MATRIX_CAPTURE_DIR");
        faifocode::SpotlightDialog dialog;
        dialog.resize(430, 520);
        dialog.setEntries({{"one", "Example.cpp", "src", "Files"}});
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* palette = dialog.commandPalette();
        auto* query = palette->searchField();
        QTRY_VERIFY(query->hasFocus());
        QCOMPARE(query->accessibleName(), QStringLiteral("Search files and Atlases"));

        auto& appearance = faifo::Appearance::instance();
        for (const auto mode : {Mode::Light, Mode::Dark, Mode::System}) {
            theme.setMode(mode);
            for (const int zoom : faifocode::InterfaceZoomMetrics::steps()) {
                theme.setInterfaceScale(theme.interfaceFontSizePixels(), zoom);
                const auto recipe = faifo::commandPaletteRecipe(appearance.theme());
                const int inset = qRound(appearance.scaled(recipe.searchPaddingInline));
                const int box = qRound(appearance.scaled(recipe.searchIconSize));
                query->clear();
                for (const bool typed : {false, true}) {
                    if (typed) {
                        QTest::keyClicks(query, "example");
                        QCOMPARE(query->text(), QStringLiteral("example"));
                        QCOMPARE(palette->groups().size(), 1);
                        QCOMPARE(palette->groups().first().items.size(), 1);
                        QCOMPARE(palette->groups().first().items.first().id, QStringLiteral("one"));
                    }
                    QVERIFY(query->hasFocus());
                    const QPoint origin = query->mapTo(&dialog, QPoint{});
                    const QPoint iconOrigin = origin + QPoint(inset, (query->height() - box) / 2);
                    const QImage actual = dialog.grab().toImage();
                    const qreal dpr = actual.devicePixelRatio();
                    QImage expected(actual.size(), QImage::Format_ARGB32_Premultiplied);
                    expected.setDevicePixelRatio(dpr);
                    expected.fill(recipe.background);
                    {
                        QPainter painter(&expected);
                        painter.drawPixmap(iconOrigin, faifo::Icons::pixmap(u"search", box, dpr,
                                                                            recipe.searchIcon));
                    }
                    int inkPixels = 0;
                    for (int y = iconOrigin.y(); y < iconOrigin.y() + box; ++y) {
                        for (int x = iconOrigin.x(); x < iconOrigin.x() + box; ++x) {
                            const QPoint pixel(qRound(x * dpr), qRound(y * dpr));
                            const QColor ink = expected.pixelColor(pixel);
                            if (ink != recipe.background) {
                                ++inkPixels;
                                QCOMPARE(actual.pixelColor(pixel), ink);
                            }
                        }
                    }
                    QVERIFY(inkPixels > 0);
                    const QRect caret = query->inputMethodQuery(Qt::ImCursorRectangle).toRect();
                    QVERIFY(caret.left() >= inset + box);
                    if (!capture.isEmpty()) {
                        const auto name = QStringLiteral("%1-%2-%3.png")
                                              .arg(int(mode))
                                              .arg(zoom)
                                              .arg(typed ? "query" : "empty");
                        QVERIFY(actual.save(QDir(capture).filePath(name)));
                    }
                }
            }
        }
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!dialog.isVisible());
    }
    void remembersAndReusesWindow() {
        QTemporaryDir repo;
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(repo.path(), &window);
        router.registerWindow(repo.path() + "/.", &window);
        QCOMPARE(faifocode::RepositoryRouter::recentRepositories().count(
                     faifocode::RepositoryRouter::canonicalPath(repo.path())),
                 1);
        QSignalSpy requested(&router, &faifocode::RepositoryRouter::openRequested);
        router.activate(repo.path());
        QVERIFY(window.isVisible());
        QCOMPARE(requested.count(), 0);
        window.hide();
        faifocode::RepositoryRouter remote;
        QSignalSpy remoteOpen(&remote, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy errors(&remote, &faifocode::RepositoryRouter::activationFailed);
        remote.activate(repo.path());
        QTRY_VERIFY(window.isVisible());
        QTest::qWait(100);
        QCOMPARE(remoteOpen.count(), 0);
        QCOMPARE(errors.count(), 0);
    }
    // One user, two desktop sessions: a window is only ever reached from its own display.
    void anotherDisplayKeepsItsOwnWindows_data() {
        QTest::addColumn<QByteArray>("variable");
        QTest::newRow("x11") << QByteArray("DISPLAY");
        QTest::newRow("wayland") << QByteArray("WAYLAND_DISPLAY");
    }
    void anotherDisplayKeepsItsOwnWindows() {
#ifndef Q_OS_LINUX
        QSKIP("Only Linux runs several desktop sessions for one user.");
#endif
        QFETCH(QByteArray, variable);
        const auto wayland = qgetenv("WAYLAND_DISPLAY");
        const auto x11 = qgetenv("DISPLAY");
        const auto restore = qScopeGuard([&] {
            wayland.isNull() ? qunsetenv("WAYLAND_DISPLAY") : qputenv("WAYLAND_DISPLAY", wayland);
            x11.isNull() ? qunsetenv("DISPLAY") : qputenv("DISPLAY", x11);
        });
        qunsetenv("WAYLAND_DISPLAY");
        QTemporaryDir repo;
        const QString filePath = repo.filePath(QStringLiteral("file.txt"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        qputenv(variable.constData(), "first-display");
        QWidget window;
        faifocode::RepositoryRouter first;
        first.registerWindow(repo.path(), &window);

        // The app of the other session: every way in opens there and leaves `window` alone.
        qputenv(variable.constData(), "second-display");
        QWidget otherWindow;
        faifocode::RepositoryRouter second;
        QSignalSpy folders(&second, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy files(&second, &faifocode::RepositoryRouter::openFileRequested);
        QSignalSpy diffs(&second, &faifocode::RepositoryRouter::openFileDiffRequested);
        second.activate(repo.path());
        second.openFolder(repo.path());
        second.openFile(filePath);
        second.openFileDiff(filePath);
        QTRY_COMPARE(folders.count(), 2);
        QTRY_COMPARE(files.count(), 1);
        QTRY_COMPARE(diffs.count(), 1);
        QVERIFY(!window.isVisible());

        // Both sessions have the repository open: a third process reaches the one it shares.
        second.registerWindow(repo.path(), &otherWindow);
        faifocode::RepositoryRouter launched;
        launched.activate(repo.path());
        QTRY_VERIFY(otherWindow.isVisible());
        QVERIFY(!window.isVisible());
        qputenv(variable.constData(), "first-display");
        launched.activate(repo.path());
        QTRY_VERIFY(window.isVisible());
    }
    void dropsOversizedRoutingRequests() {
        QTemporaryDir repo;
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(repo.path(), &window);
        QLocalSocket client;
        client.connectToServer(faifocode::RepositoryRouter::endpointName(repo.path()));
        QVERIFY(client.waitForConnected(1000));
        // A client that never ends its line is cut off instead of buffering until the timeout.
        client.write(QByteArray(32 * 1024, 'a'));
#if defined(Q_OS_WIN)
        // A named pipe write only completes while the server (this thread) services the pipe, so
        // waiting here would block; the event loop in the next line drives it.
        client.waitForBytesWritten(0);
#else
        QVERIFY(client.waitForBytesWritten(1000));
#endif
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QLocalSocket::UnconnectedState, 600);
        QVERIFY(!window.isVisible());
    }

    void timeoutRoutesToTheCachedCheckout() {
        QTemporaryDir directory;
        const auto root = directory.filePath("project");
        const auto linked = directory.filePath("project-feature");
        QVERIFY(createWorktree(root, linked));
        QVERIFY(QDir().mkpath(linked + "/src"));
        QFile file(linked + "/src/file.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("text\n");
        file.close();
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(linked, &window);
        QCOMPARE(faifocode::RepositoryRouter::repositoryRoot(linked + "/src"),
                 faifocode::RepositoryRouter::canonicalPath(root));
        QSignalSpy worktrees(&router, &faifocode::RepositoryRouter::worktreeRequested);
        QSignalSpy files(&router, &faifocode::RepositoryRouter::fileRequested);
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openFileRequested);
        const auto oldPath = qgetenv("PATH");
        qputenv("PATH", slowGitDirectory(directory).toUtf8());
        router.openFile(file.fileName());
        qputenv("PATH", oldPath);
        // The window stays on its checkout instead of switching into `src`.
        QCOMPARE(files.count(), 1);
        QCOMPARE(worktrees.count(), 0);
        QCOMPARE(opened.count(), 0);
    }

    void dropsDataAfterTheRoutingRequest() {
        QTemporaryDir repo;
        QTemporaryDir directory;
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(repo.path(), &window);
        QLocalSocket client;
        client.connectToServer(faifocode::RepositoryRouter::endpointName(repo.path()));
        QVERIFY(client.waitForConnected(1000));
        const auto oldPath = qgetenv("PATH");
        qputenv("PATH", slowGitDirectory(directory).toUtf8());
        const QByteArray request =
            QJsonDocument(QJsonObject{{"action", "activate"}, {"path", repo.path()}})
                .toJson(QJsonDocument::Compact) +
            '\n';
        client.write(request + QByteArray(512 * 1024, 'a'));
        // Cut off well before the 1.5 s lookup could answer, without buffering the rest.
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QLocalSocket::UnconnectedState, 1000);
        for (auto* socket : router.findChildren<QLocalSocket*>())
            QVERIFY(socket->bytesAvailable() <= 16 * 1024 + 1);
        QTest::qWait(1700);
        qputenv("PATH", oldPath);
        QVERIFY(!window.isVisible());
    }

    void registersWindowOffTheGuiThread() {
        QTemporaryDir first;
        QTemporaryDir second;
        QWidget window;
        faifocode::RepositoryRouter router;
        QSignalSpy requested(&router, &faifocode::RepositoryRouter::openRequested);
        // The later folder wins even if the earlier lookup lands after it.
        router.registerWindowLater(first.path(), &window);
        router.registerWindowLater(second.path(), &window);
        QTRY_VERIFY(faifocode::RepositoryRouter::recentRepositories().contains(
            faifocode::RepositoryRouter::canonicalPath(second.path())));
        router.activate(second.path());
        QVERIFY(window.isVisible());
        QCOMPARE(requested.count(), 0);
        window.hide();
        router.activate(first.path());
        QTRY_COMPARE(requested.count(), 1);
        QVERIFY(!window.isVisible());
        QCOMPARE(requested.first().first().toString(),
                 faifocode::RepositoryRouter::canonicalPath(first.path()));
        // A window closed before its lookup lands is never registered.
        auto* closing = new QWidget;
        router.registerWindowLater(first.path(), closing);
        delete closing;
        QTest::qWait(200);
        requested.clear();
        router.activate(first.path());
        QTRY_COMPARE(requested.count(), 1);
    }
    void searchesOnlyFilesAndAtlases() {
        faifocode::SpotlightDialog dialog;
        dialog.setEntries({{"file", "main.cpp", "/worktrees/pos/src", "Files", true, "file"},
                           {"atlas", "Checkout", "/worktrees/pos/docs/atlas.json", "Atlases", true,
                            "atlas", "/other/linked-checkout/docs/atlas.json"}});
        auto* query = dialog.findChild<QLineEdit*>("spotlightQuery");
        auto* results = dialog.commandPalette();
        QCOMPARE(results->groups().size(), 2);
        QCOMPARE(results->groups().at(1).title, QStringLiteral("ATLAS"));
        query->setText("linked-checkout");
        QCOMPARE(results->groups().size(), 1);
        QCOMPARE(results->groups().first().items.first().id, QStringLiteral("atlas"));
        query->setText("@repo");
        QVERIFY(results->groups().isEmpty());
    }
    void recentRepositoriesCollapseLinkedWorktrees() {
        QTemporaryDir directory;
        const auto root = directory.filePath("project");
        const auto linked = directory.filePath("project-feature");
        QVERIFY(createWorktree(root, linked));
        QSettings settings;
        settings.setValue("spotlight/repositories", QStringList{linked, root});
        settings.setValue("workspace/recentFolders", QStringList{linked});
        const auto repos = faifocode::RepositoryRouter::recentRepositories();
        QCOMPARE(repos, QStringList{faifocode::RepositoryRouter::canonicalPath(root)});
        QCOMPARE(faifocode::RepositoryRouter::repositoryRoot(linked), repos.first());
        // Cached navigation reads survive Git being unavailable and retain deduplication.
        const auto oldPath = qgetenv("PATH");
        qputenv("PATH", directory.filePath("no-executables").toUtf8());
        const auto cachedRoot = faifocode::RepositoryRouter::cachedRepositoryRoot(linked);
        const auto cachedRepos = faifocode::RepositoryRouter::cachedRecentRepositories();
        qputenv("PATH", oldPath);
        QCOMPARE(cachedRoot, repos.first());
        QCOMPARE(cachedRepos, repos);
    }
    void opensClosedAndRejectsMissing() {
        QTemporaryDir repo;
        faifocode::RepositoryRouter router;
        QSignalSpy requested(&router, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy errors(&router, &faifocode::RepositoryRouter::activationFailed);
        router.activate(repo.path());
        QTRY_COMPARE(requested.count(), 1);
        QCOMPARE(requested.first().first().toString(),
                 faifocode::RepositoryRouter::canonicalPath(repo.path()));
        router.activate(repo.filePath("missing"));
        QCOMPARE(errors.count(), 1);
        QCOMPARE(requested.count(), 1);
    }
    void aFolderInsideACheckoutOpensAsItself() {
        QTemporaryDir directory;
        const auto root = directory.filePath("repo");
        const auto linked = directory.filePath("linked worktree");
        QVERIFY(createWorktree(root, linked));
        QVERIFY(QDir().mkpath(root + "/src"));
        const auto canonical = &faifocode::RepositoryRouter::canonicalPath;
        QWidget window;
        faifocode::RepositoryRouter router;
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy switched(&router, &faifocode::RepositoryRouter::worktreeRequested);

        // With no window of the repository, and with one: never the checkout around it.
        router.openFolder(root + "/src");
        QCOMPARE(opened.count(), 1);
        router.registerWindow(root + "/src", &window);
        router.openFolder(root + "/src");
        QCOMPARE(opened.count(), 2);
        for (const auto& request : std::as_const(opened))
            QCOMPARE(request.first().toString(), canonical(root + "/src"));
        QCOMPARE(switched.count(), 0);

        // The window shows src, so the checkout itself is asked for, not only raised.
        router.openFolder(root);
        router.openFolder(linked);
        QCOMPARE(opened.count(), 2);
        QCOMPARE(switched.count(), 2);
        QCOMPARE(switched.at(0).at(1).toString(), canonical(root));
        QCOMPARE(switched.at(1).at(1).toString(), canonical(linked));
    }
    void linkedWorktreeUsesSameWindow() {
        QTemporaryDir directory;
        const auto root = directory.filePath("repo");
        const auto linked = directory.filePath("linked worktree");
        QVERIFY(createWorktree(root, linked));
        QCOMPARE(faifocode::RepositoryRouter::endpointName(root),
                 faifocode::RepositoryRouter::endpointName(linked));
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(root, &window);
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy switched(&router, &faifocode::RepositoryRouter::worktreeRequested);
        connect(&router, &faifocode::RepositoryRouter::worktreeRequested, &router,
                [&router](QWidget* target, const QString& path) {
                    router.registerWindow(path, target);
                });
        router.activate(linked);
        QCOMPARE(opened.count(), 0);
        QCOMPARE(switched.count(), 1);
        QCOMPARE(switched.first().at(0).value<QWidget*>(), &window);
        QCOMPARE(switched.first().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(linked));
        router.activate(linked);
        QCOMPARE(switched.count(), 1);
        router.activate(root);
        QCOMPARE(switched.count(), 2);
        QCOMPARE(opened.count(), 0);
    }
    void routesFileToLinkedWorktree() {
        QTemporaryDir directory;
        const auto root = directory.filePath("repo");
        const auto linked = directory.filePath("linked worktree");
        QVERIFY(createWorktree(root, linked));
        const QString filePath = QDir(linked).filePath(QStringLiteral("external.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("int external = 1;\n") > 0);
        file.close();

        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(root, &window);
        QSignalSpy switched(&router, &faifocode::RepositoryRouter::worktreeRequested);
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::fileRequested);
        QSignalSpy diffed(&router, &faifocode::RepositoryRouter::fileDiffRequested);
        connect(&router, &faifocode::RepositoryRouter::worktreeRequested, &router,
                [&router](QWidget* target, const QString& path) {
                    router.registerWindow(path, target);
                });

        router.openFile(filePath);
        QCOMPARE(switched.count(), 1);
        QCOMPARE(switched.constFirst().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(linked));
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.constFirst().at(0).value<QWidget*>(), &window);
        QCOMPARE(opened.constFirst().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(filePath));
        QVERIFY(window.isVisible());

        router.openFileDiff(filePath);
        QCOMPARE(switched.count(), 1);
        QCOMPARE(diffed.count(), 1);
        QCOMPARE(diffed.constFirst().at(0).value<QWidget*>(), &window);
        QCOMPARE(diffed.constFirst().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(filePath));
    }
    void opensWindowForFileWhenClosed() {
        QTemporaryDir directory;
        const auto root = directory.filePath("repo");
        const auto linked = directory.filePath("linked worktree");
        QVERIFY(createWorktree(root, linked));
        const QString filePath = QDir(linked).filePath(QStringLiteral("external.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("int external = 1;\n") > 0);
        file.close();

        faifocode::RepositoryRouter router;
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openFileRequested);
        QSignalSpy diffed(&router, &faifocode::RepositoryRouter::openFileDiffRequested);
        QSignalSpy errors(&router, &faifocode::RepositoryRouter::activationFailed);
        router.openFile(filePath);
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(errors.count(), 0);
        QCOMPARE(opened.constFirst().at(0).toString(),
                 faifocode::RepositoryRouter::canonicalPath(linked));
        QCOMPARE(opened.constFirst().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(filePath));

        router.openFileDiff(filePath);
        QTRY_COMPARE(diffed.count(), 1);
        QCOMPARE(diffed.constFirst().at(0).toString(),
                 faifocode::RepositoryRouter::canonicalPath(linked));
        QCOMPARE(diffed.constFirst().at(1).toString(),
                 faifocode::RepositoryRouter::canonicalPath(filePath));
    }
    void servesPeer() {
        const auto path = qEnvironmentVariable("FAIFOCODE_TEST_REPOSITORY");
        if (path.isEmpty())
            QSKIP("Only used by the cross-process test");
        QWidget window;
        faifocode::RepositoryRouter router;
        router.registerWindow(path, &window);
        QSignalSpy switched(&router, &faifocode::RepositoryRouter::worktreeRequested);
        QSignalSpy files(&router, &faifocode::RepositoryRouter::fileRequested);
        QSignalSpy diffs(&router, &faifocode::RepositoryRouter::fileDiffRequested);
        connect(&router, &faifocode::RepositoryRouter::worktreeRequested, &router,
                [&router](QWidget* target, const QString& worktree) {
                    router.registerWindow(worktree, target);
                });
        std::puts("READY");
        std::fflush(stdout);
        QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
        const auto expected = qEnvironmentVariable("FAIFOCODE_TEST_WORKTREE");
        if (!expected.isEmpty()) {
            QCOMPARE(switched.count(), 1);
            QCOMPARE(switched.first().at(1).toString(),
                     faifocode::RepositoryRouter::canonicalPath(expected));
        }
        const auto expectedFile = qEnvironmentVariable("FAIFOCODE_TEST_FILE");
        if (!expectedFile.isEmpty()) {
            const bool expectsDiff = qEnvironmentVariableIsSet("FAIFOCODE_TEST_FILE_DIFF");
            const QSignalSpy& routed = expectsDiff ? diffs : files;
            QCOMPARE(routed.count(), 1);
            QCOMPARE(routed.constFirst().at(1).toString(),
                     faifocode::RepositoryRouter::canonicalPath(expectedFile));
        }
        QTest::qWait(100);
    }
    void activatesOtherProcess() {
        QTemporaryDir repo;
        const auto root = repo.filePath("main");
        const auto linked = repo.filePath("linked");
        QVERIFY(createWorktree(root, linked));
        QProcess peer;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_TEST_REPOSITORY", root);
        environment.insert("FAIFOCODE_TEST_WORKTREE", linked);
        peer.setProcessEnvironment(environment);
        peer.start(QCoreApplication::applicationFilePath(), {"servesPeer"});
        QVERIFY(peer.waitForStarted());
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += peer.readAllStandardOutput()).contains("READY"), 5000);
        faifocode::RepositoryRouter router;
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openRequested);
        QSignalSpy errors(&router, &faifocode::RepositoryRouter::activationFailed);
        router.activate(linked);
        QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QProcess::NotRunning, 5000);
        QCOMPARE(peer.exitCode(), 0);
        QCOMPARE(opened.count(), 0);
        QCOMPARE(errors.count(), 0);
    }
    void opensFileInOtherProcess() {
        QTemporaryDir repo;
        const auto root = repo.filePath("main");
        const auto linked = repo.filePath("linked");
        QVERIFY(createWorktree(root, linked));
        const QString filePath = QDir(linked).filePath(QStringLiteral("external.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("int external = 1;\n") > 0);
        file.close();

        QProcess peer;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_TEST_REPOSITORY", root);
        environment.insert("FAIFOCODE_TEST_WORKTREE", linked);
        environment.insert("FAIFOCODE_TEST_FILE", filePath);
        peer.setProcessEnvironment(environment);
        peer.start(QCoreApplication::applicationFilePath(), {"servesPeer"});
        QVERIFY(peer.waitForStarted());
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += peer.readAllStandardOutput()).contains("READY"), 5000);
        faifocode::RepositoryRouter router;
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openFileRequested);
        QSignalSpy errors(&router, &faifocode::RepositoryRouter::activationFailed);
        router.openFile(filePath);
        QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QProcess::NotRunning, 5000);
        QCOMPARE(peer.exitCode(), 0);
        QCOMPARE(opened.count(), 0);
        QCOMPARE(errors.count(), 0);
    }
    void opensFileDiffInOtherProcess() {
        QTemporaryDir repo;
        const auto root = repo.filePath("main");
        const auto linked = repo.filePath("linked");
        QVERIFY(createWorktree(root, linked));
        const QString filePath = QDir(linked).filePath(QStringLiteral("external.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("int external = 1;\n") > 0);
        file.close();

        QProcess peer;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_TEST_REPOSITORY", root);
        environment.insert("FAIFOCODE_TEST_WORKTREE", linked);
        environment.insert("FAIFOCODE_TEST_FILE", filePath);
        environment.insert("FAIFOCODE_TEST_FILE_DIFF", "1");
        peer.setProcessEnvironment(environment);
        peer.start(QCoreApplication::applicationFilePath(), {"servesPeer"});
        QVERIFY(peer.waitForStarted());
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += peer.readAllStandardOutput()).contains("READY"), 5000);
        faifocode::RepositoryRouter router;
        QSignalSpy opened(&router, &faifocode::RepositoryRouter::openFileDiffRequested);
        QSignalSpy errors(&router, &faifocode::RepositoryRouter::activationFailed);
        router.openFileDiff(filePath);
        QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QProcess::NotRunning, 5000);
        QCOMPARE(peer.exitCode(), 0);
        QCOMPARE(opened.count(), 0);
        QCOMPARE(errors.count(), 0);
    }

  private:
    QTemporaryDir settings_;
};

QTEST_MAIN(SpotlightTest)
#include "SpotlightTest.moc"
