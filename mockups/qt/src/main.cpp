// SPDX-License-Identifier: MPL-2.0
// FaifoCode Qt mock. Options make review evidence repeatable:
//   --screen=<id> --state=<state> --dark|--light --zoom=1.25   open one screen
//   --open=model|mode|limits|reviewer|composer|images|mermaid   a composer panel, the image viewer
//   or diagrams; plan presses the Plan ring, atlas-toggle presses Atlas twice
//   --scroll=0.5                        scroll the transcript, the Connections intro or a team
//   (0 top, 1 end)
//   --screenshot=<file>                                         save the window and exit
//   --product-shot  without the Brand destination and the drawn window buttons
//   --size=1024x640                                             the window's size
//   --smoke         open every screen and run the teams checks; exit non-zero on QML warnings
//   --edition=lite --chrome=windows|linux       FaifoCode instead of Pro, with that platform's
//   chrome
//   --display=secondary|<index>      open on another display, leaving the main one free
//   --keys                     with --smoke and --edition=lite: drive the menu bar by keyboard
#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "MacTitleBar.h"
#include "MockController.h"
#include "WorkflowChecks.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDirIterator>
#include <QFontDatabase>
#include <QFontInfo>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRawFont>
#include <QScreen>
#include <QTest>
#include <QTimer>
#include <QtQml/qqmlextensionplugin.h>

#include <cstdio>

Q_IMPORT_QML_PLUGIN(FaifoPlugin)

namespace {

int qmlProblems = 0;
QtMessageHandler previousHandler = nullptr;

void countQmlProblems(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (type != QtDebugMsg && type != QtInfoMsg &&
        (message.contains(QLatin1String(".qml")) || message.contains(QLatin1String("QML"))))
        ++qmlProblems;
    previousHandler(type, context, message);
}

bool checkTeamLanguages(QQuickWindow* window) {
    if (window->metaObject()->indexOfMethod("startTeamLanguageChecks()") < 0)
        return true;
    QMetaObject::invokeMethod(window, "startTeamLanguageChecks");
    if (!QTest::qWaitFor([window] { return window->property("teamLanguageCheckDone").toBool(); },
                         3000)) {
        qWarning("QML team language check did not finish");
        return false;
    }
    const QVariantList failures = window->property("teamLanguageProblems").toList();
    for (const QVariant& failure : failures)
        qWarning("QML team language check failed: %s", qPrintable(failure.toString()));
    return failures.isEmpty();
}

bool checkDecisionKeys(QQuickWindow* window) {
    auto* card = window->findChild<QQuickItem*>(QStringLiteral("decisionReplyFixture"));
    auto* allow = window->findChild<QQuickItem*>(QStringLiteral("decisionAllow"));
    auto* decline = window->findChild<QQuickItem*>(QStringLiteral("decisionDecline"));
    if (!card || !allow || !decline)
        return false;
    allow->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_Tab);
    if (!decline->hasActiveFocus() || card->property("status").toString() != QStringLiteral("open"))
        return false;
    QTest::keyClick(window, Qt::Key_Space);
    if (card->property("status").toString() != QStringLiteral("pending") || allow->isEnabled() ||
        decline->isEnabled())
        return false;
    return QTest::qWaitFor(
               [card] { return card->property("status").toString() == QStringLiteral("answered"); },
               1200) &&
           card->property("response") == card->property("decline");
}

bool checkPullRequestRow(QQuickWindow* window, int number, bool wraps = false) {
    const auto find = [window, number](const char* prefix) {
        return findVisibleItem(window->contentItem(),
                               QString::fromLatin1(prefix) + QString::number(number));
    };
    return QTest::qWaitFor(
        [&] {
            const auto* row = find("pullRequestRow");
            const auto* summary = find("pullRequestSummary");
            const auto* github = find("pullRequestGitHub");
            const auto* title = find("pullRequestTitle");
            return row && summary && github && title && summary->width() > 0 &&
                   github->width() >= github->implicitWidth() &&
                   summary->x() + summary->width() < github->x() &&
                   qAbs(github->x() + github->width() - row->width()) <= 1 &&
                   (!wraps || title->property("lineCount").toInt() >= 2);
        },
        1000);
}

bool checkPullRequests(QQuickWindow* window) {
    const auto failed = [](const char* step) {
        qWarning("Pull requests fixture check failed at %s", step);
        return false;
    };
    const auto find = [window](const char* name) {
        return findVisibleItem(window->contentItem(), QString::fromLatin1(name));
    };
    const auto click = [window, &find](const char* name) {
        auto* item = find(name);
        if (!item || !item->isVisible()) {
            qWarning("Pull requests check: cannot click %s", name);
            return false;
        }
        const QPointF center(item->width() / 2, item->height() / 2);
        QTest::mouseClick(window, Qt::LeftButton, {}, item->mapToScene(center).toPoint(), 20);
        QCoreApplication::processEvents();
        return true;
    };
    const auto hasText = [&find](const char* name, const char* text) {
        const auto* item = find(name);
        return item && item->isVisible() && item->property("text") == QString::fromUtf8(text);
    };
    const auto selectConversation = [window](const char* number) {
        return QMetaObject::invokeMethod(window, "openPullRequestConversation",
                                         Q_ARG(QVariant, QString::fromLatin1(number)));
    };
    if (!find("workspacePullRequestsDot") || !click("workspacePullRequests") ||
        !click("workspacePullRequests"))
        return failed("workspace toolbar");
    const auto* details = find("workspaceDetailsPane");
    if (!details || details->property("tabCount").toInt() != 1)
        return failed("duplicate tab");
    if (!QTest::qWaitFor(
            [&] {
                return hasText("pullRequestState418", "Draft") &&
                       hasText("pullRequestChecks418", "CI: Running") &&
                       hasText("pullRequestChecks421", "CI: Failed");
            },
            1000) ||
        find("pullRequestChecks405") || !checkPullRequestRow(window, 418) ||
        !checkPullRequestRow(window, 421))
        return failed("Open filter");
    auto* filter = find("pullRequestFilter");
    if (!filter)
        return failed("filter focus");
    filter->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_End);
    if (!QTest::qWaitFor([&] { return hasText("pullRequestChecks405", "CI: Passed"); }, 1000))
        return failed("All filter");
    QTest::keyClick(window, Qt::Key_Home);
    if (!QTest::qWaitFor([&] { return !find("pullRequestChecks405"); }, 1000))
        return failed("Open filter restored");
    auto* github = find("pullRequestGitHub418");
    if (!github)
        return failed("GitHub action");
    github->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_Space);
    if (!QTest::qWaitFor(
            [window] {
                const auto* preview =
                    window->findChild<QObject*>(QStringLiteral("pullRequestGitHubPreview"));
                return preview && preview->property("visible").toBool() &&
                       preview->property("destination") ==
                           QStringLiteral("https://github.com/cinder-labs/cinder-trail/pull/418");
            },
            1200))
        return failed("GitHub destination");
    QTest::keyClick(window, Qt::Key_Escape);
    if (!selectConversation("9410") ||
        !QTest::qWaitFor(
            [&] {
                const auto* empty = find("emptyPullRequests");
                return empty && empty->isVisible();
            },
            1000) ||
        find("pullRequestChecks418") || find("workspacePullRequestsDot"))
        return failed("empty conversation");
    if (!selectConversation("2035") || find("workspacePullRequestsDot"))
        return failed("conversation with only a merged PR");
    filter = find("pullRequestFilter");
    if (!filter)
        return failed("merged conversation filter");
    filter->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_End);
    if (!QTest::qWaitFor([&] { return hasText("pullRequestState405", "Merged"); }, 1000) ||
        find("workspacePullRequestsDot") || !checkPullRequestRow(window, 405))
        return failed("merged PR in All filter");
    if (!selectConversation("8215") ||
        !QTest::qWaitFor([&] { return hasText("pullRequestState418", "Draft"); }, 1000) ||
        !find("workspacePullRequestsDot") || find("pullRequestChecks421"))
        return failed("conversation with only an open draft");
    if (!selectConversation("8213") ||
        !QTest::qWaitFor([&] { return hasText("pullRequestChecks421", "CI: Failed"); }, 1000) ||
        !click("retryPullRequests") || !hasText("pullRequestChecks421", "CI: Passed"))
        return failed("paused conversation and retry");
    if (!click("openContentButton") || !click("openWorkReportItem") ||
        details->property("tab") != QStringLiteral("report") || !click("workspacePullRequests") ||
        details->property("tabCount").toInt() != 2)
        return failed("Work report and PR tab reselection");
    if (!QMetaObject::invokeMethod(window, "openTeam",
                                   Q_ARG(QVariant, QStringLiteral("release"))) ||
        !find("teamPullRequestsDot") || !click("teamPullRequests") || !click("teamPullRequests"))
        return failed("team toolbar");
    auto* teamDetails = find("teamDetailsPane");
    const auto* teamPane =
        teamDetails ? findVisibleItem(teamDetails, QStringLiteral("pullRequestsPane")) : nullptr;
    if (!teamPane || !teamPane->isVisible() || teamDetails->property("tabCount").toInt() != 1 ||
        teamPane->property("scope") != QStringLiteral("Team · Cinder Trail 1.4") ||
        !hasText("pullRequestReference418", "T-6 · cinder-labs/cinder-trail #418"))
        return failed("team scope and task link");
    if (!QMetaObject::invokeMethod(window, "openTeam", Q_ARG(QVariant, QStringLiteral("docs"))))
        return failed("open another team");
    return QTest::qWaitFor(
               [&] {
                   const auto* empty = find("emptyPullRequests");
                   return empty && empty->isVisible() && !find("pullRequestReference418") &&
                          !find("teamPullRequestsDot");
               },
               1000) ||
           failed("empty team");
}

} // namespace

int main(int argc, char* argv[]) {
    // A QApplication, not QGuiApplication: the image viewer prints through the system print
    // dialog, which is a widget.
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FaifoCode Mock"));
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption screen(QStringLiteral("screen"), QStringLiteral("Open <id>."),
                                    QStringLiteral("id"));
    const QCommandLineOption state(QStringLiteral("state"),
                                   QStringLiteral("Screen state, e.g. running or welcome."),
                                   QStringLiteral("state"));
    const QCommandLineOption open(
        QStringLiteral("open"),
        QStringLiteral(
            "Open a panel: model, mode, limits, reviewer, picker, toast, or activity, device "
            "device-focus, pair, linux and signin on connections, or rename or delete on any "
            "screen."),
        QStringLiteral("panel"));
    const QCommandLineOption dark(QStringLiteral("dark"), QStringLiteral("Start in dark mode."));
    const QCommandLineOption light(QStringLiteral("light"), QStringLiteral("Start in light mode."));
    const QCommandLineOption zoom(QStringLiteral("zoom"), QStringLiteral("Interface zoom."),
                                  QStringLiteral("factor"), QStringLiteral("1"));
    const QCommandLineOption screenshot(QStringLiteral("screenshot"),
                                        QStringLiteral("Save the window to <file> and exit."),
                                        QStringLiteral("file"));
    const QCommandLineOption smoke(QStringLiteral("smoke"),
                                   QStringLiteral("Open every screen; fail on QML warnings."));
    const QCommandLineOption scroll(QStringLiteral("scroll"),
                                    QStringLiteral("Scroll the transcript, 0 (top) to 1 (end)."),
                                    QStringLiteral("fraction"));
    const QCommandLineOption edition(QStringLiteral("edition"),
                                     QStringLiteral("pro (FaifoCode Pro) or lite (FaifoCode)."),
                                     QStringLiteral("edition"), QStringLiteral("pro"));
    const QCommandLineOption chrome(QStringLiteral("chrome"),
                                    QStringLiteral("Lite window chrome: macos, windows or linux."),
                                    QStringLiteral("platform"), QStringLiteral("macos"));
    const QCommandLineOption display(
        QStringLiteral("display"),
        QStringLiteral("Display to open on: secondary (the first that is not the main one) or "
                       "an index."),
        QStringLiteral("display"));
    const QCommandLineOption keys(
        QStringLiteral("keys"),
        QStringLiteral("With --smoke: choose a menu item by keyboard. It activates the window."));
    const QCommandLineOption size(
        QStringLiteral("size"), QStringLiteral("Window size, as 1024x640."), QStringLiteral("WxH"));
    const QCommandLineOption productShot(
        QStringLiteral("product-shot"),
        QStringLiteral("Leave out the Brand destination and the drawn window buttons."));
    const QCommandLineOption checkState(
        QStringLiteral("check-state"),
        QStringLiteral("Verify the requested startup state and exit."));
    parser.addOptions({checkState, screen, state, open, dark, light, zoom, scroll, screenshot,
                       smoke, edition, chrome, display, keys, size, productShot});
    parser.process(application);

    previousHandler = qInstallMessageHandler(countQmlProblems);

    // Register Porto Faifo Sans and Mono before FaifoTheme reads its font families.
    QDirIterator fonts(QStringLiteral(":/fonts"), {QStringLiteral("*.ttf")}, QDir::Files);
    while (fonts.hasNext())
        if (QFontDatabase::addApplicationFont(fonts.next()) < 0)
            std::fprintf(stderr, "Could not load %s\n", qPrintable(fonts.filePath()));

    if (parser.isSet(smoke)) {
        QFont brandFont(QStringLiteral("Porto Faifo Sans"));
        brandFont.setWeight(QFont::Bold);
        brandFont.setPixelSize(32);
        const QFontInfo resolved(brandFont);
        const QRawFont face = QRawFont::fromFont(brandFont);
        std::fprintf(stderr, "Brand font: %s / %s / weight %d\n", qPrintable(resolved.family()),
                     qPrintable(face.styleName()), face.weight());
        if (resolved.family() != QStringLiteral("Porto Faifo Sans") ||
            !face.styleName().contains(QStringLiteral("Bold")) || face.weight() != 700)
            return 1;
    }

    // Mock overrides of the FaifoCode profile. Monospace text (code, diffs, inline code,
    // conversation numbers) reads at 14 px.
    faifo::Profile profile = faifo::Profile::ketPlus();
    profile.codePixels = 14;
    profile.conversationNumberPixels = 14;
    // The composer's context ring reads lighter at 15 px with a 2 px stroke (kit: 19 and 3).
    profile.usageRingSize = 15;
    profile.usageRingStroke = 2;
    // Sidebar text in Medium: conversation titles (selected or not) and their status line.
    profile.conversationTitleWeight = 500;
    profile.conversationSelectedTitleWeight = 500;
    profile.conversationMetaWeight = 500;
    profile.navItemActiveWeight = 500;
    faifo::Profile::setCurrent(profile);

    if (parser.isSet(dark))
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
    else if (parser.isSet(light))
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    faifo::Appearance::instance().setZoom(parser.value(zoom).toDouble());

    MockController controller;
    controller.edition = parser.value(edition) == QLatin1String("lite") ? QStringLiteral("lite")
                                                                        : QStringLiteral("pro");
    if (const QString platform = parser.value(chrome);
        platform == QLatin1String("windows") || platform == QLatin1String("linux"))
        controller.chrome = platform;
    controller.productShot = parser.isSet(productShot);
    if (controller.edition == QLatin1String("lite"))
        controller.initialScreen = QStringLiteral("editor");
    if (parser.isSet(screen))
        controller.initialScreen = parser.value(screen);
    controller.initialState = parser.value(state);
    controller.initialPanel = parser.value(open);
    if (parser.isSet(scroll))
        controller.initialScroll = parser.value(scroll).toDouble();
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    // No title bar: the window buttons sit in the sidebar's top band, as the app's toolbar.
    // Offscreen there is no system to draw them, so a picture draws its own.
    if (controller.edition != QLatin1String("lite") &&
        QGuiApplication::platformName() == QLatin1String("cocoa")) {
        controller.windowFlags =
            Qt::Window | Qt::ExpandedClientAreaHint | Qt::NoTitleBarBackgroundHint;
        controller.titleBand = 44; // The conversation header height at zoom 1.
        controller.windowButtonsRight = macWindowButtonsRight();
    } else if (controller.edition != QLatin1String("lite") && parser.isSet(screenshot)) {
        controller.drawsMacWindow = true;
        controller.titleBand = 44;
        controller.windowButtonsRight = 78; // Three buttons of 14, 8 apart, from 20.
    }
#endif
    qmlRegisterSingletonInstance("FaifoCodeMock.Native", 1, 0, "Mock", &controller);

    QQmlApplicationEngine engine;
    engine.loadFromModule("FaifoCodeMock",
                          controller.edition == QLatin1String("lite") ? "LiteMain" : "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (controller.titleBand > 0 && !controller.drawsMacWindow)
        placeMacWindowButtons(window, controller.titleBand);
    // Initialize only after every QML Component.onCompleted handler has finished.
    if (window->metaObject()->indexOfMethod("initializeMock()") >= 0)
        QMetaObject::invokeMethod(window, "initializeMock");
    // Fail reproducible captures if a child initialization resets the requested plan state.
    if (controller.edition != QLatin1String("lite") &&
        controller.initialScreen == QLatin1String("workspace") &&
        controller.initialState.startsWith(QLatin1String("plan-"))) {
        const QString expected = controller.initialState.mid(5);
        if (window->property("planningState").toString() != expected) {
            std::fprintf(stderr, "Planning startup state does not match --state\n");
            return 1;
        }
    }
    if (const QStringList parts = parser.value(size).split(QLatin1Char('x')); parts.size() == 2)
        window->resize(parts.at(0).toInt(), parts.at(1).toInt());
    if (parser.isSet(display)) {
        const QList<QScreen*> screens = QGuiApplication::screens();
        QScreen* target = nullptr;
        if (parser.value(display) == QLatin1String("secondary")) {
            for (QScreen* candidate : screens)
                if (candidate != QGuiApplication::primaryScreen() && !target)
                    target = candidate;
        } else {
            bool ok = false;
            const int index = parser.value(display).toInt(&ok);
            if (ok && index >= 0 && index < screens.size())
                target = screens.at(index);
        }
        if (target) {
            for (auto* owned : QGuiApplication::allWindows()) {
                owned->setScreen(target);
                owned->setPosition(target->availableGeometry().topLeft() + QPoint(60, 60));
            }
            window->setScreen(target);
            window->setPosition(target->availableGeometry().topLeft() + QPoint(40, 40));
            std::fprintf(stderr, "Opening on %s\n", qPrintable(target->name()));
        } else {
            std::fprintf(stderr,
                         "Requested display %s is unavailable; refusing to open on the main one\n",
                         qPrintable(parser.value(display)));
            return 1;
        }
    }

    if (window->metaObject()->indexOfMethod("presentMock()") >= 0)
        QMetaObject::invokeMethod(window, "presentMock");
    if (const QStringList parts = parser.value(size).split(QLatin1Char('x')); parts.size() == 2) {
        auto* evidence =
            qobject_cast<QQuickWindow*>(window->property("evidenceWindow").value<QObject*>());
        if (evidence && evidence != window)
            evidence->resize(parts.at(0).toInt(), parts.at(1).toInt());
    }

    const auto evidenceValid = [window] {
        if (window->metaObject()->indexOfMethod("evidenceChecks()") < 0)
            return true;
        QVariant valid;
        const bool invoked =
            QMetaObject::invokeMethod(window, "evidenceChecks", Q_RETURN_ARG(QVariant, valid));
        return invoked && valid.toBool();
    };
    if (parser.isSet(checkState)) {
        const bool checkLanguage = controller.initialScreen == QLatin1String("teams") &&
                                   controller.initialState.startsWith(QLatin1String("vi"));
        const bool checkDecision = controller.initialScreen == QLatin1String("workspace") &&
                                   controller.initialState == QLatin1String("decision");
        const bool checkRequests = controller.initialScreen == QLatin1String("workspace") &&
                                   controller.initialState == QLatin1String("pull-requests-test");
        const bool checkNarrowRequestRows =
            window->width() == 1024 &&
            ((controller.initialScreen == QLatin1String("workspace") &&
              controller.initialState == QLatin1String("pull-requests-all")) ||
             (controller.initialScreen == QLatin1String("teams") &&
              controller.initialState == QLatin1String("pull-requests")));
        QTimer::singleShot(
            1200, window,
            [window, evidenceValid, checkLanguage, checkDecision, checkRequests,
             checkNarrowRequestRows, flowScreen = controller.initialScreen,
             flowState = controller.initialState.isEmpty() ? controller.initialPanel
                                                           : controller.initialState] {
                const bool languageValid = !checkLanguage || checkTeamLanguages(window);
                const bool decisionValid = !checkDecision || checkDecisionKeys(window);
                const bool requestsValid =
                    (!checkRequests || checkPullRequests(window)) &&
                    (!checkNarrowRequestRows ||
                     (checkPullRequestRow(window, 418) && checkPullRequestRow(window, 421, true)));
                const bool workflowValid = checkWorkflow(window, flowScreen, flowState);
                if (!decisionValid)
                    qWarning("Decision fixture keyboard check failed");
                if (!requestsValid)
                    qWarning("Pull requests fixture interaction check failed");
                QApplication::exit(evidenceValid() && languageValid && decisionValid &&
                                           requestsValid && workflowValid && qmlProblems == 0
                                       ? 0
                                       : 1);
            });
        return QApplication::exec();
    }

    if (parser.isSet(smoke)) {
        const QStringList ids = window->property("screenIds").toStringList();
        for (const QString& id : ids) {
            QMetaObject::invokeMethod(window, "showScreen", Q_ARG(QVariant, id));
            QTimer::singleShot(150, &application, &QCoreApplication::quit);
            QApplication::exec();
        }
        QMetaObject::invokeMethod(window, "openEveryOverlay");
        QTimer::singleShot(300, &application, &QCoreApplication::quit);
        QApplication::exec();
        // Teams: a pointer drags a conversation onto a team's folder, then the mock checks
        // its own rules. A broken rule is a QML warning, so it fails the run.
        if (window->metaObject()->indexOfMethod("teamChecks()") >= 0) {
            // The fixture teams again (the last screen has none), then the workspace.
            for (const char* id : {"teams", "workspace"})
                QMetaObject::invokeMethod(window, "showScreen",
                                          Q_ARG(QVariant, QString::fromLatin1(id)));
            QMetaObject::invokeMethod(window, "prepareTeamDrag");
            QTest::qWait(150);
            QVariant points;
            QMetaObject::invokeMethod(window, "teamDragPoints", Q_RETURN_ARG(QVariant, points));
            const QVariantList drag = points.toList();
            if (drag.size() == 4) {
                const QPoint from(drag.at(0).toInt(), drag.at(1).toInt());
                const QPoint to(drag.at(2).toInt(), drag.at(3).toInt());
                QTest::mousePress(window, Qt::LeftButton, {}, from);
                for (int step = 1; step <= 8; ++step)
                    QTest::mouseMove(window, from + (to - from) * step / 8, 20);
                QTest::mouseRelease(window, Qt::LeftButton, {}, to, 20);
                QTest::qWait(150);
            } else {
                qWarning(
                    "QML teams check failed: no conversation row or team folder to drag between");
            }
            QMetaObject::invokeMethod(window, "teamChecks");
            checkTeamLanguages(window);
            QTest::qWait(100);
        }
        if (window->metaObject()->indexOfMethod("scheduleChecks()") >= 0) {
            QMetaObject::invokeMethod(window, "scheduleChecks");
            QTest::qWait(100);
        }
        if (controller.edition == QLatin1String("lite") && parser.isSet(keys)) {
            // The Windows menu bar without a pointer: F10 focuses File, Right ×4 reaches
            // View, Down opens it, Down Down Enter chooses Search in Files. Keys reach Qt
            // Quick only in the active window; when another app keeps the focus, say so and
            // skip rather than report the mock.
            QMetaObject::invokeMethod(window, "showScreen",
                                      Q_ARG(QVariant, QStringLiteral("explorer/windows")));
            window->requestActivate();
            if (!QTest::qWaitForWindowActive(window)) {
                std::fprintf(stderr, "Keyboard check skipped: the window is not active\n");
            } else {
                QTest::qWait(150);
                QTest::keyClick(window, Qt::Key_F10);
                for (int i = 0; i < 4; ++i)
                    QTest::keyClick(window, Qt::Key_Right);
                for (const Qt::Key key :
                     {Qt::Key_Down, Qt::Key_Down, Qt::Key_Down, Qt::Key_Return}) {
                    QTest::qWait(50);
                    QTest::keyClick(window, key);
                }
                const bool opened = QTest::qWaitFor(
                    [window] {
                        return window->property("screen").toString() == QLatin1String("search");
                    },
                    1000);
                if (!opened) {
                    std::fprintf(stderr,
                                 "QML keyboard check: View > Search in Files did not open it\n");
                    ++qmlProblems;
                } else {
                    std::fprintf(stderr, "Keyboard check: View > Search in Files opened Search\n");
                }
            }
        }
        if (window->metaObject()->indexOfMethod("brandChecks()") >= 0) {
            for (const auto mode :
                 {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
                faifo::Appearance::instance().setMode(mode);
                for (const double scale : {1.0, 3.0}) {
                    faifo::Appearance::instance().setZoom(scale);
                    QTest::qWait(100);
                    QMetaObject::invokeMethod(window, "brandChecks");
                    if (window->metaObject()->indexOfMethod("sidebarChecks()") >= 0)
                        QMetaObject::invokeMethod(window, "sidebarChecks");
                }
            }
        }
        std::fprintf(stderr, "%lld screens, %d QML problems\n", qlonglong(ids.size()), qmlProblems);
        return ids.isEmpty() || qmlProblems > 0 ? 1 : 0;
    }
    if (const QString file = parser.value(screenshot); !file.isEmpty()) {
        QTimer::singleShot(1200, window, [window, file, evidenceValid] {
            if (!evidenceValid() || qmlProblems > 0) {
                QApplication::exit(1);
                return;
            }
            // Schedules is a non-modal window rather than a replacement primary page.
            // Capture that window, including its kit dialogs, when a schedule state opens it.
            auto* target =
                qobject_cast<QQuickWindow*>(window->property("evidenceWindow").value<QObject*>());
            QApplication::exit((target ? target : window)->grabWindow().save(file) ? 0 : 1);
        });
    }
    return QApplication::exec();
}
