// Synthetic Qt fixture; settings and paths are isolated from the installed application.
#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "app/MainWindow.h"
#include "app/SpotlightDialog.h"
#include "attention/AttentionPage.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarControls.h"
#include "workspace/SidebarFilterText.h"
#include "workspace/SidebarRepositoryList.h"
#include <QAbstractButton>
#include <QAction>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <memory>
using namespace faifocode;
namespace {
QVariantMap conversation(const QString& id, const QString& title, bool selected = false) {
    return {
        {"id", id},        {"title", title}, {"path", "/synthetic/work"}, {"selected", selected},
        {"started", true}, {"seen", true},   {"lastTurnStartedAt", 10}};
}
QVector<SidebarRepository> fixture() {
    QVariantList rows;
    for (int i = 0; i < 7; ++i)
        rows << conversation(QString::number(i),
                             i == 6 ? "Hidden Needle" : "Conversation " + QString::number(i));
    return {{.path = "/synthetic/alpha",
             .name = "Alpha",
             .active = true,
             .conversations = {conversation("active", "Current discussion", true)}},
            {.path = "/synthetic/tools/beta",
             .name = "Beta with a deliberately very long repository name",
             .conversations = rows,
             .teams = {{.id = "7",
                        .name = "Delivery",
                        .members = {conversation("lead", "Review Needle"),
                                    conversation("dev", "Other work")}}}},
            {.path = "/synthetic/empty", .name = "Empty Repo"}};
}
QStringList shownGroups(const SidebarRepositoryList& list) {
    QStringList paths;
    for (auto* group : list.findChildren<QWidget*>("productRepositoryGroup"))
        if (group->isVisible())
            paths << group->property("repositoryPath").toString();
    return paths;
}
QStringList shownRows(const SidebarRepositoryList& list) {
    QStringList ids;
    for (auto* row : list.findChildren<faifo::SidebarRow*>("productConversationButton"))
        if (row->isVisible())
            ids << row->property("conversationId").toString();
    return ids;
}
QStringList verticalLayoutProblems(const SidebarRepositoryList& list) {
    QList<const QWidget*> containers{&list};
    for (auto* group : list.findChildren<QWidget*>("productRepositoryGroup"))
        containers.append(group);
    for (auto* folder : list.findChildren<QWidget*>("productTeamFolder"))
        containers.append(folder);
    for (auto* guide : list.findChildren<faifo::SidebarTreeGuide*>())
        containers.append(guide);
    QStringList problems;
    for (const auto* container : containers) {
        if (!container->isVisible() || !container->layout())
            continue;
        const auto* layout = container->layout();
        const auto margins = layout->contentsMargins();
        int bottom = margins.top();
        bool first = true;
        for (int index = 0; index < layout->count(); ++index) {
            auto* item = layout->itemAt(index);
            const auto* part = item->widget();
            const auto* row = item->layout();
            if ((!part && !row) || item->isEmpty())
                continue;
            const QRect bounds = part ? part->geometry() : row->geometry();
            const auto name = part ? part->objectName() : QStringLiteral("layout %1").arg(index);
            const int expected = bottom + (first ? 0 : layout->spacing());
            if (bounds.top() != expected)
                problems.append(QStringLiteral("%1/%2 y=%3 expected=%4")
                                    .arg(container->objectName(), name)
                                    .arg(bounds.top())
                                    .arg(expected));
            bottom = bounds.top() + bounds.height();
            first = false;
        }
        if (container->height() != bottom + margins.bottom())
            problems.append(QStringLiteral("%1 height=%2 visible-content=%3")
                                .arg(container->objectName())
                                .arg(container->height())
                                .arg(bottom + margins.bottom()));
    }
    return problems;
}
} // namespace
class SidebarFilterTest final : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> settings_;
    QLocale originalLocale_;
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }
    void init() {
        settings_ = std::make_unique<QTemporaryDir>();
        QVERIFY(settings_->isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_->path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_->path());
        QLocale::setDefault(QLocale("en_US"));
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        faifo::Appearance::instance().setZoom(1.0);
    }
    void cleanup() { QLocale::setDefault(originalLocale_); }
    void titleMatchKeepsParentsAndBypassesPreviewAndFold() {
        QSettings().setValue("sidebar/collapsedRepositories", QStringList{"/synthetic/tools/beta"});
        SidebarRepositoryList list;
        list.resize(240, 600);
        list.setRepositories(fixture());
        list.show();
        QTest::qWait(1);
        QVERIFY(!shownRows(list).contains("6"));
        const auto folds = QSettings().value("sidebar/collapsedRepositories");
        list.setFilterText("nEeDlE");
        QCOMPARE(shownGroups(list), QStringList{"/synthetic/tools/beta"});
        QCOMPARE(shownRows(list), (QStringList{"lead", "6"}));
        QCOMPARE(QSettings().value("sidebar/collapsedRepositories"), folds);
        list.setFilterText({});
        QVERIFY(!shownRows(list).contains("6"));
        QCOMPARE(shownGroups(list).size(), 3);
        QCOMPARE(QSettings().value("sidebar/collapsedRepositories"), folds);
    }
    void repositoryNameAndPathShowWholeGroupEmptyIsHonest() {
        SidebarRepositoryList list;
        list.resize(240, 600);
        list.setRepositories(fixture());
        list.show();
        list.setFilterText("  TOOLS/BETA  ");
        QCOMPARE(shownGroups(list), QStringList{"/synthetic/tools/beta"});
        QCOMPARE(shownRows(list).size(), 9);
        list.setFilterText("alpha");
        QCOMPARE(shownRows(list), QStringList{"active"});
        list.setFilterText("Empty Repo");
        QCOMPARE(shownGroups(list), QStringList{"/synthetic/empty"});
        auto* empty = list.findChild<QLabel*>("sidebarFilterEmpty");
        QVERIFY(empty);
        QVERIFY(!empty->isVisible());
        list.setFilterText("missing transcript contents");
        QVERIFY(shownGroups(list).isEmpty());
        QVERIFY(empty->isVisible());
        list.setFilterText({});
        QVERIFY(!empty->isVisible());
        QCOMPARE(shownGroups(list).size(), 3);
    }
    void updatesKeepQuerySelectionAndOrder_data() {
        QTest::addColumn<bool>("remote");
        QTest::newRow("local") << false;
        QTest::newRow("selected-machine") << true;
    }
    void updatesKeepQuerySelectionAndOrder() {
        QFETCH(bool, remote);
        ActivityBar sidebar;
        sidebar.setRemoteMachineSelected(remote);
        auto data = fixture();
        sidebar.setRepositories(data);
        sidebar.show();
        auto* input = sidebar.findChild<QLineEdit*>("sidebarRepositoryFilter");
        QVERIFY(input);
        QSignalSpy activated(&sidebar, &ActivityBar::conversationRequested);
        QSignalSpy repository(&sidebar, &ActivityBar::repositoryActivationRequested);
        input->setText("Needle");
        const auto before = shownGroups(*sidebar.repositoryList());
        auto row = data[1].conversations[6].toMap();
        row["lastTurnStartedAt"] = 99999;
        row["running"] = true;
        data[1].conversations[6] = row;
        sidebar.setRepositories(data);
        QCOMPARE(input->text(), QStringLiteral("Needle"));
        QCOMPARE(shownGroups(*sidebar.repositoryList()), before);
        QCOMPARE(activated.count(), 0);
        QCOMPARE(repository.count(), 0);
        row["title"] = "Renamed away";
        data[1].conversations[6] = row;
        sidebar.setRepositories(data);
        QCOMPARE(shownRows(*sidebar.repositoryList()), QStringList{"lead"});
        input->clear();
        QCOMPARE(shownGroups(*sidebar.repositoryList()),
                 (QStringList{"/synthetic/alpha", "/synthetic/tools/beta", "/synthetic/empty"}));
        auto* selected = sidebar.findChild<faifo::SidebarRow*>("productConversationButton");
        QVERIFY(selected && selected->property("selectedConversation").toBool());
        QCOMPARE(selected->property("conversationId").toString(), QString("active"));
        QVERIFY(selected->isChecked());
        QCOMPARE(activated.count(), 0);
    }
    void historyMatchesMaterializeWithoutBuildingUnmatchedHistory() {
        SidebarRepositoryList list;
        list.resize(240, 600);
        auto data = fixture();
        data[1].teams.clear();
        data[1].conversations.clear();
        for (int i = 0; i < 2500; ++i)
            data[1].conversations << conversation(QString::number(i),
                                                  i == 2499 ? "Deep history match"
                                                            : "Conversation " + QString::number(i));
        list.setRepositories(data);
        list.show();
        QCOMPARE(list.findChildren<faifo::SidebarRow*>("productConversationButton").size(), 6);
        list.setFilterText("deep history");
        QCOMPARE(shownRows(list), QStringList{"2499"});
        QCOMPARE(list.findChildren<faifo::SidebarRow*>("productConversationButton").size(), 1);
        QPointer<faifo::SidebarRow> kept =
            list.findChild<faifo::SidebarRow*>("productConversationButton");
        auto hidden = data[1].conversations[100].toMap();
        hidden["title"] = "Unrelated title changed";
        data[1].conversations[100] = hidden;
        list.setRepositories(data);
        QVERIFY(kept);
        QCOMPARE(shownRows(list), QStringList{"2499"});
        list.setFilterText({});
        QCOMPARE(list.findChildren<faifo::SidebarRow*>("productConversationButton").size(), 6);
        QCOMPARE(shownGroups(list).size(), 3);
    }
    void filteredGroupsUseOnlyVisibleRowHeight_data() {
        QTest::addColumn<bool>("remote");
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("height");
        QTest::newRow("local-tall-narrow") << false << 240 << 1400;
        QTest::newRow("paired-tall-narrow") << true << 240 << 1400;
        QTest::newRow("local-normal") << false << 340 << 800;
        QTest::newRow("paired-normal") << true << 340 << 800;
    }
    void filteredGroupsUseOnlyVisibleRowHeight() {
        QFETCH(bool, remote);
        QFETCH(int, width);
        QFETCH(int, height);
        QVector<SidebarRepository> data;
        for (int group = 0; group < 4; ++group) {
            SidebarRepository repo{.path = QStringLiteral("/synthetic/project-%1").arg(group),
                                   .name = QStringLiteral("Project %1").arg(group)};
            for (int row = 0; row < 8; ++row)
                repo.conversations.append(
                    conversation(QStringLiteral("%1-%2").arg(group).arg(row),
                                 row == 7 ? QStringLiteral("Needle — kiểm tra %1").arg(group)
                                          : QStringLiteral("Discussion %1").arg(row)));
            data.append(repo);
        }
        ActivityBar sidebar;
        sidebar.setRemoteMachineSelected(remote);
        sidebar.resize(width, height);
        sidebar.setRepositories(data);
        sidebar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
        auto* input = sidebar.findChild<QLineEdit*>("sidebarRepositoryFilter");
        auto* list = sidebar.repositoryList();
        QVERIFY(input && list);
        for (const auto& query : {QStringLiteral("Needle"), QStringLiteral("kiểm tra 3"),
                                  QStringLiteral("absent-result"), QString{}}) {
            input->setText(query);
            QTest::qWait(50);
            QStringList geometry;
            bool compact = true;
            int previousBottom = -1;
            for (auto* group : list->findChildren<QWidget*>("productRepositoryGroup")) {
                if (!group->isVisible())
                    continue;
                auto* header = group->findChild<faifo::SidebarRepositoryHeader*>(
                    "productRepositoryGroupButton");
                auto* held = group->findChild<faifo::SidebarTreeGuide*>("productRepositoryHeld");
                QVERIFY(header && held);
                const auto rows =
                    held->findChildren<faifo::SidebarRow*>("productConversationButton");
                int bottom = header->mapTo(list, QPoint(0, header->height())).y();
                for (auto* row : rows) {
                    if (!row->isVisible())
                        continue;
                    const int top = row->mapTo(list, QPoint{}).y();
                    geometry.append(QStringLiteral("%1 row=%2 top=%3 priorBottom=%4 gap=%5")
                                        .arg(group->property("repositoryPath").toString(),
                                             row->property("conversationId").toString())
                                        .arg(top)
                                        .arg(bottom)
                                        .arg(top - bottom));
                    compact = compact && top - bottom >= 0 && top - bottom <= 1;
                    bottom = top + row->height();
                }
                // Unfiltered previews also contain the existing Show N more footer.
                if (auto* more = held->findChild<QPushButton*>("productShowMoreConversations");
                    more && more->isVisible()) {
                    const int top = more->mapTo(list, QPoint{}).y();
                    compact = compact && top - bottom >= 0 && top - bottom <= 1;
                    bottom = top + more->height();
                }
                const int top = group->mapTo(list, QPoint{}).y();
                const int groupBottom = top + group->height();
                geometry.append(
                    QStringLiteral("group top=%1 bottom=%2 contentBottom=%3 listHeight=%4 hint=%5")
                        .arg(top)
                        .arg(groupBottom)
                        .arg(bottom)
                        .arg(list->height())
                        .arg(list->sizeHint().height()));
                compact = compact && groupBottom - bottom <= 1;
                if (previousBottom >= 0)
                    compact = compact && top - previousBottom >= 0 && top - previousBottom <= 1;
                previousBottom = groupBottom;
            }
            qInfo().noquote() << "query=" << query << geometry.join('\n');
            const QString capture = qEnvironmentVariable("FAIFOCODE_SIDEBAR_LAYOUT_CAPTURE");
            if (!capture.isEmpty() && query == "Needle") {
                QVERIFY(QDir().mkpath(capture));
                QVERIFY(sidebar.grab().save(capture + QStringLiteral("/filtered-%1-%2-%3.png")
                                                          .arg(remote ? "paired" : "local")
                                                          .arg(width)
                                                          .arg(height)));
            }
            QVERIFY2(compact, qPrintable(geometry.join('\n')));
            if (query == "Needle")
                QCOMPARE(shownRows(*list).size(), 4);
            else if (query == "kiểm tra 3")
                QCOMPARE(shownRows(*list).size(), 1);
            else if (query == "absent-result")
                QVERIFY(shownGroups(*list).isEmpty());
            else
                QCOMPARE(shownGroups(*list).size(), 4);
        }
    }
    void teamGuidesStayPackedThroughUpdatesFoldsResizeAndLiveAppearance() {
        const auto previousMode = faifo::Appearance::instance().mode();
        const auto previousZoom = faifo::Appearance::instance().zoom();
        const auto restore = qScopeGuard([&] {
            faifo::Appearance::instance().setMode(previousMode);
            faifo::Appearance::instance().setZoom(previousZoom);
        });
        ThemeManager theme(*qApp);
        for (const bool remote : {false, true}) {
            ActivityBar sidebar;
            sidebar.setRemoteMachineSelected(remote);
            auto repositories = fixture();
            for (auto& repository : repositories)
                for (auto& team : repository.teams)
                    team.activity = QStringLiteral("Finalizing plan");
            sidebar.setRepositories(repositories);
            sidebar.resize(240, 1400);
            sidebar.show();
            QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
            auto* input = sidebar.findChild<QLineEdit*>("sidebarRepositoryFilter");
            auto* list = sidebar.repositoryList();
            QSignalSpy activated(&sidebar, &ActivityBar::conversationRequested);
            QSignalSpy navigated(&sidebar, &ActivityBar::repositoryActivationRequested);
            for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark,
                                    faifo::Appearance::Mode::System}) {
                faifo::Appearance::instance().setMode(mode);
                for (const int zoom : InterfaceZoomMetrics::steps()) {
                    faifo::Appearance::instance().setZoom(InterfaceZoomMetrics::factor(zoom));
                    sidebar.applyZoom(zoom);
                    for (const auto& query :
                         {QStringLiteral("Needle"), QStringLiteral("Other work"),
                          QStringLiteral("missing"), QStringLiteral("TOOLS/BETA"), QString{}}) {
                        input->setText(query);
                        for (const int width : {240, 340}) {
                            sidebar.resize(width, width == 240 ? 1400 : 800);
                            QTest::qWait(10);
                            const auto problems = verticalLayoutProblems(*list);
                            QVERIFY2(problems.isEmpty(), qPrintable(problems.join(';')));
                            // Wrapped empty-state text has a width-dependent height; the
                            // actual child bounds above are the invariant, not sizeHint().
                            const QString capture =
                                qEnvironmentVariable("FAIFOCODE_SIDEBAR_LAYOUT_CAPTURE");
                            if (!capture.isEmpty() && !remote &&
                                mode == faifo::Appearance::Mode::Dark && zoom == 125 &&
                                query == "Needle" && width == 240) {
                                QVERIFY(QDir().mkpath(capture));
                                QVERIFY(sidebar.grab().save(capture + "/team-dark-125.png"));
                            }
                        }
                    }
                    // Both folds must remeasure their ancestors, then recover the same rows.
                    auto* group = list->findChild<QWidget*>("productTeamFolder")
                                      ->parentWidget()
                                      ->parentWidget();
                    auto* header = group->findChild<faifo::SidebarRepositoryHeader*>(
                        "productRepositoryGroupButton");
                    for (int toggle = 0; toggle < 2; ++toggle) {
                        header->click();
                        QTest::qWait(10);
                        const auto problems = verticalLayoutProblems(*list);
                        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(';')));
                    }
                    auto* branch =
                        group->findChild<faifo::SidebarTeamBranch*>("productTeamFolderHeader");
                    for (int toggle = 0; toggle < 2; ++toggle) {
                        branch->foldButton()->click();
                        QTest::qWait(10);
                        const auto problems = verticalLayoutProblems(*list);
                        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(';')));
                    }
                }
            }
            QCOMPARE(activated.count(), 0);
            QCOMPARE(navigated.count(), 0);
        }
    }
    void filteringDoesNotRewritePinsOrOrder() {
        QTemporaryDir dirs;
        QVERIFY(dirs.isValid());
        const QString alpha = QDir(dirs.path()).filePath("alpha");
        const QString beta = QDir(dirs.path()).filePath("beta");
        QVERIFY(QDir().mkpath(alpha) && QDir().mkpath(beta));
        QVector<SidebarRepository> data{{.path = alpha, .name = "Alpha", .pinnable = true},
                                        {.path = beta, .name = "Beta", .pinnable = true}};
        SidebarRepositoryList list;
        list.setRepositories(data);
        list.show();
        list.setRepositoryPinned(beta, true);
        const auto saved = QSettings().value("sidebar/pinnedRepositories");
        QCOMPARE(shownGroups(list), (QStringList{beta, alpha}));
        list.setFilterText("Alpha");
        QCOMPARE(shownGroups(list), QStringList{alpha});
        data[0].conversations = {conversation("new", "New running update")};
        list.setRepositories(data);
        list.setFilterText({});
        QCOMPARE(shownGroups(list), (QStringList{beta, alpha}));
        QCOMPARE(QSettings().value("sidebar/pinnedRepositories"), saved);
    }
    void keyboardKeepsGlobalSearchSeparate() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1100, 720);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* field = window.findChild<QLineEdit*>("sidebarRepositoryFilter");
        auto* focus = window.findChild<QAction*>("sidebarFilterAction");
        auto* global = window.findChild<QAction*>("goToFileAction");
        QVERIFY(field && focus && global);
        QCOMPARE(focus->shortcut(), SidebarFilterField::shortcut());
        QCOMPARE(global->shortcut(), QKeySequence("Ctrl+P"));
        QSignalSpy opened(global, &QAction::triggered);
        QTest::keyClick(&window, Qt::Key_K, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(field->hasFocus());
        QTest::keyClicks(field, "Needle");
        QTest::keyClick(field, Qt::Key_Return);
        QVERIFY(window.findChildren<SpotlightDialog*>().isEmpty());
        QCOMPARE(opened.count(), 0);
        QTest::keyClick(field, Qt::Key_Escape);
        QVERIFY(field->text().isEmpty());
        QTest::keyClick(field, Qt::Key_P, Qt::ControlModifier);
        QTRY_COMPARE(opened.count(), 1);
        QTRY_COMPARE(window.findChildren<SpotlightDialog*>().size(), 1);
        window.findChild<SpotlightDialog*>()->close();
        bool chord = false;
        for (auto* action : window.findChildren<QAction*>())
            chord = chord || action->shortcut() == QKeySequence("Ctrl+K, Ctrl+O");
        QVERIFY(chord);
    }
    // The bar alone keeps focus on a click; the window then opens the page, which must too.
    void bellClickKeepsTheFilterFocused() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1100, 720);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto* field = window.findChild<QLineEdit*>("sidebarRepositoryFilter");
        auto* bell = window.findChild<QAbstractButton*>("sidebarAttention");
        QVERIFY(field && bell);
        field->setFocus();
        QTRY_VERIFY(field->hasFocus());
        // Opening the page, then clicking again with it open.
        for (int click = 0; click < 2; ++click) {
            QTest::mouseClick(bell, Qt::LeftButton);
            auto* page = window.findChild<attention::Page*>();
            QVERIFY(page && page->isVisible());
            QCOMPARE(window.focusWidget(), field);
        }
        // From the keyboard the bell holds the focus, and the page takes it.
        bell->setFocus(Qt::TabFocusReason);
        QTest::keyClick(bell, Qt::Key_Space);
        // The page hands it to the list inside.
        QVERIFY(window.findChild<attention::Page*>()->isAncestorOf(window.focusWidget()));
    }
    void renderedField_data() {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<int>("width");
        QTest::addColumn<double>("zoom");
        QTest::newRow("en-light") << QString("en_US") << false << 240 << 1.0;
        QTest::newRow("vi-dark-narrow") << QString("vi_VN") << true << 180 << 1.0;
        QTest::newRow("en-dark-wide") << QString("en_US") << true << 360 << 1.1;
        QTest::newRow("vi-light-narrow-zoom") << QString("vi_VN") << false << 180 << 1.25;
    }
    void shortcutHintYieldsToThePlaceholderWhenNarrow() {
        ThemeManager theme(*qApp);
        SidebarFilterField wrapper;
        wrapper.resize(320, wrapper.sizeHint().height());
        wrapper.show();
        auto* field = wrapper.findChild<QLineEdit*>("sidebarRepositoryFilter");
        QVERIFY(field);
        auto* hint = field->findChild<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(hint);
        QTRY_VERIFY(hint->isVisible());
        wrapper.resize(100, wrapper.height());
        QTRY_VERIFY(!hint->isVisible());
        QVERIFY(field->toolTip().contains(
            SidebarFilterField::shortcut().toString(QKeySequence::NativeText)));
        wrapper.resize(320, wrapper.height());
        QTRY_VERIFY(hint->isVisible());
    }
    void liveAppearanceAndClearKeepTheFilterUsable() {
        QLocale::setDefault(QLocale("vi_VN"));
        ThemeManager theme(*qApp);
        ActivityBar sidebar;
        connect(&theme, &ThemeManager::themeChanged, &sidebar,
                [&] { sidebar.applyZoom(theme.interfaceZoomPercent()); });
        sidebar.applyZoom(theme.interfaceZoomPercent());
        sidebar.setSidebarWidth(180);
        sidebar.setRepositories(fixture());
        sidebar.show();
        auto* field = sidebar.findChild<QLineEdit*>("sidebarRepositoryFilter");
        auto* wrapper = sidebar.findChild<SidebarFilterField*>();
        QVERIFY(field && wrapper);
        QTest::mouseClick(field, Qt::LeftButton);
        QTest::keyClicks(field, "Needle");
        for (auto mode :
             {ThemeManager::Mode::Dark, ThemeManager::Mode::Light, ThemeManager::Mode::System}) {
            theme.setMode(mode);
            for (int percent : InterfaceZoomMetrics::steps()) {
                theme.setInterfaceScale(14, percent);
                QTRY_COMPARE(wrapper->height(), wrapper->sizeHint().height());
                QCOMPARE(field->geometry(), wrapper->rect());
                QCOMPARE(field->text(), QString("Needle"));
                QCOMPARE(shownRows(*sidebar.repositoryList()).size(), 2);
            }
        }
        auto* clear = field->findChild<QToolButton*>();
        QVERIFY(clear);
        QTRY_VERIFY(clear->isVisible());
        QVERIFY(field->rect().contains(clear->geometry()));
        QTest::mouseClick(clear, Qt::LeftButton);
        QTRY_VERIFY(field->text().isEmpty());
        QTRY_VERIFY(!clear->isVisible());
        QCOMPARE(shownGroups(*sidebar.repositoryList()).size(), 3);
        field->clearFocus();
        const auto capture = qEnvironmentVariable("FAIFOCODE_SIDEBAR_FILTER_CAPTURE");
        if (!capture.isEmpty())
            QVERIFY(sidebar.grab().save(QDir(capture).filePath("vi-placeholder-live-zoom.png")));
        field->setText("no synthetic match");
        auto* empty = sidebar.findChild<QLabel*>("sidebarFilterEmpty");
        QTRY_VERIFY(empty && empty->isVisible());
        QVERIFY(empty->height() >= empty->heightForWidth(empty->width()));
        QCOMPARE(shownGroups(*sidebar.repositoryList()).size(), 0);
        if (!capture.isEmpty())
            QVERIFY(sidebar.grab().save(QDir(capture).filePath("vi-empty-live-zoom.png")));
    }
    // The sidebar scrolls only vertically. Content wider than it moved under the hidden
    // horizontal scroll bar when a row was scrolled into view, cutting names at the left.
    void contentNeverScrollsSideways_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("zoom");
        for (const int width : {ActivityBar::kMinWidth, 240})
            for (const int zoom : {100, 150})
                QTest::addRow("%d-%d", width, zoom) << width << zoom;
    }
    void contentNeverScrollsSideways() {
        QFETCH(int, width);
        QFETCH(int, zoom);
        ThemeManager theme(*qApp);
        // Shown at another zoom first: a zoom switch measures every widget again.
        theme.setInterfaceScale(14, zoom == 100 ? 150 : 100);
        ActivityBar sidebar;
        connect(&theme, &ThemeManager::themeChanged, &sidebar,
                [&] { sidebar.applyZoom(theme.interfaceZoomPercent()); });
        sidebar.applyZoom(theme.interfaceZoomPercent());
        sidebar.setSidebarWidth(width);
        auto repositories = fixture();
        repositories[1].teams[0].name = "A team whose name is far longer than any sidebar is wide";
        repositories[1].conversations.append(conversation(
            "long", "A conversation title that is far longer than any sidebar is wide"));
        sidebar.setRepositories(repositories);
        // A machine picker at least as wide as its longest machine made the body that wide.
        sidebar.setMachines({"local", "remote"},
                            {"This Mac", "ubuntu-s5-1vcpu-1gb-30gb-sfo3 · Relay · Online"},
                            "remote");
        sidebar.resize(sidebar.width(), 900);
        sidebar.show();
        QTest::qWait(1);
        theme.setInterfaceScale(14, zoom);
        auto* scroll = sidebar.findChild<QScrollArea*>("productSidebarContext");
        QVERIFY(scroll && scroll->widget());
        QTRY_VERIFY2(scroll->viewport()->width() > 0 &&
                         scroll->widget()->width() <= scroll->viewport()->width(),
                     qPrintable(QStringLiteral("content %1, viewport %2")
                                    .arg(scroll->widget()->width())
                                    .arg(scroll->viewport()->width())));
        // Nothing for a trackpad swipe to move.
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        for (auto* row : sidebar.findChildren<faifo::SidebarRow*>("productConversationButton")) {
            if (!row->isVisible())
                continue;
            scroll->ensureWidgetVisible(row);
            QCOMPARE(scroll->horizontalScrollBar()->value(), 0);
        }
        QVERIFY2(sidebar.repositoryList()->layoutProblems().isEmpty(),
                 qPrintable(sidebar.repositoryList()->layoutProblems().join("; ")));
    }
    void renderedField() {
        QFETCH(QString, locale);
        QFETCH(bool, dark);
        QFETCH(int, width);
        QFETCH(double, zoom);
        QLocale::setDefault(QLocale(locale));
        ThemeManager theme(*qApp);
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        theme.setInterfaceScale(14, qRound(zoom * 100));
        ActivityBar sidebar;
        sidebar.applyZoom(theme.interfaceZoomPercent());
        sidebar.setSidebarWidth(width);
        sidebar.setRepositories(fixture());
        sidebar.show();
        auto* field = sidebar.findChild<QLineEdit*>("sidebarRepositoryFilter");
        QVERIFY(field);
        QCOMPARE(field->accessibleName(), sidebar_filter::text(sidebar_filter::name));
        QCOMPARE(field->accessibleName(), QStringLiteral("Filter repositories and conversations"));
        QVERIFY(field->toolTip().contains(
            SidebarFilterField::shortcut().toString(QKeySequence::NativeText)));
        QTest::mouseClick(field, Qt::LeftButton);
        QTest::keyClicks(field, "Needle");
        QTRY_COMPARE(shownRows(*sidebar.repositoryList()).size(), 2);
        QVERIFY(sidebar.rect().contains(field->mapTo(&sidebar, QPoint(0, 0))));
        QVERIFY(sidebar.rect().contains(
            field->mapTo(&sidebar, QPoint(field->width() - 1, field->height() - 1))));
        QVERIFY2(sidebar.repositoryList()->layoutProblems().isEmpty(),
                 qPrintable(sidebar.repositoryList()->layoutProblems().join("; ")));
        const auto capture = qEnvironmentVariable("FAIFOCODE_SIDEBAR_FILTER_CAPTURE");
        if (!capture.isEmpty()) {
            QDir().mkpath(capture);
            QVERIFY(sidebar.grab().save(
                QDir(capture).filePath(QString::fromLatin1(QTest::currentDataTag()) + ".png")));
        }
        QTest::keyClick(field, Qt::Key_Escape);
        QCOMPARE(shownGroups(*sidebar.repositoryList()).size(), 3);
    }
};
QTEST_MAIN(SidebarFilterTest)
#include "SidebarFilterTest.moc"
