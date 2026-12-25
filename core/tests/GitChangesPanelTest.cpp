#include "git/GitChangesPanel.h"
#include "git/GitService.h"
#include "ui/Theme.h"
#include "workspace/TreeRowColumns.h"

#include "FaifoAppearance.h"
#include "FaifoControlRecipes.h"
#include "FaifoEmptyState.h"
#include "FaifoSurfaceRecipes.h"
#include <QAction>
#include <QDir>
#include <QFont>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

class GitChangesPanelTest final : public QObject {
    Q_OBJECT

  private slots:
    void rendersRepositoryAndGroupedFiles();
    void keepsSelectionAcrossRefreshes();
    void foldersTakeTheExplorersColumns();
    void aClosedFolderStaysClosedAcrossRefreshes();
    void contextMenuKeepsItsTargetAcrossRefresh();
    void aComputerWithoutGitSaysSoInsteadOfNoRepository();
    void saysWhenTheFilesMayBeOutOfDate();
};

void GitChangesPanelTest::rendersRepositoryAndGroupedFiles() {
    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-desktop");
    snapshot.branch = QStringLiteral("develop");
    snapshot.files = {
        {QStringLiteral("modules/ai/src/agent/qml/NavigationRail.qml"),
         {},
         QLatin1Char('.'),
         QLatin1Char('M')},
        {QStringLiteral("modules/ai/src/agent/qml/WorktreeItem.qml"),
         {},
         QLatin1Char('.'),
         QLatin1Char('M')},
        {QStringLiteral("apps/desktop/src/ui/ThemeManager.cpp"),
         {},
         QLatin1Char('M'),
         QLatin1Char('.')},
    };

    faifocode::GitChangesPanel panel;
    panel.resize(224, 640);
    panel.setSnapshot(snapshot);
    panel.show();
    QTest::qWait(50);

    auto* repository = panel.findChild<QLabel*>(QStringLiteral("sourceControlRepositoryName"));
    auto* branch = panel.findChild<QLabel*>(QStringLiteral("sourceControlBranch"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(repository);
    QVERIFY(branch);
    QVERIFY(tree);
    QCOMPARE(repository->text(), QStringLiteral("faifocode-desktop"));
    QCOMPARE(branch->text(), QStringLiteral("develop"));
    QCOMPARE(branch->toolTip(), QDir::toNativeSeparators(snapshot.repositoryRoot));
    QCOMPARE(tree->topLevelItemCount(), 2);

    auto* changes = tree->topLevelItem(0);
    auto* staged = tree->topLevelItem(1);
    QCOMPARE(changes->text(0), QStringLiteral("Changes"));
    QCOMPARE(changes->data(0, Qt::UserRole + 3).toInt(), 2);
    // Folders come from the paths; a chain of single folders folds into one row.
    QCOMPARE(changes->childCount(), 1);
    auto* changedFolder = changes->child(0);
    QCOMPARE(changedFolder->text(0), QStringLiteral("modules / ai / src / agent / qml"));
    QCOMPARE(changedFolder->childCount(), 2);
    QCOMPARE(staged->text(0), QStringLiteral("Staged Changes"));
    QCOMPARE(staged->data(0, Qt::UserRole + 3).toInt(), 1);
    QCOMPARE(staged->child(0)->text(0), QStringLiteral("apps / desktop / src / ui"));
    auto* changedFile = changedFolder->child(0);
    QCOMPARE(changedFile->text(0), QStringLiteral("NavigationRail.qml"));
    QCOMPARE(changedFolder->toolTip(0),
             QDir::toNativeSeparators(QStringLiteral("modules/ai/src/agent/qml")));
    QCOMPARE(changedFile->toolTip(0),
             QDir::toNativeSeparators(snapshot.repositoryRoot +
                                      "/modules/ai/src/agent/qml/NavigationRail.qml"));
    QCOMPARE(changedFile->data(0, Qt::UserRole + 2).toString(),
             QStringLiteral("modules/ai/src/agent/qml"));
    QCOMPARE(changedFile->text(1), QStringLiteral("M"));
    QCOMPARE(staged->child(0)->child(0)->text(1), QStringLiteral("M"));
    QCOMPARE(tree->columnWidth(1), 32);
    QCOMPARE(tree->itemDelegate()->sizeHint({}, tree->model()->index(0, 0)).height(),
             qRound(faifo::groupHeaderRecipe(false, {}, faifo::Theme::Light).height));
    const QModelIndex folderIndex = tree->model()->index(0, 0, tree->model()->index(0, 0));
    QCOMPARE(tree->itemDelegate()->sizeHint({}, folderIndex).height(),
             qRound(faifo::fileRowRecipe(false, {}, faifo::Theme::Light).folderHeight));
    QCOMPARE(tree->itemDelegate()->sizeHint({}, tree->model()->index(0, 0, folderIndex)).height(),
             qRound(faifo::fileRowRecipe(false, {}, faifo::Theme::Light).height));

    panel.focusChanges();
    QCOMPARE(tree->currentItem(), changedFile);
    const auto capture = qEnvironmentVariable("FAIFOCODE_GIT_PANEL_CAPTURE");
    if (!capture.isEmpty())
        QVERIFY(panel.grab().save(capture));
    QSignalSpy diffRequested(&panel, &faifocode::GitChangesPanel::diffRequested);
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                      tree->visualItemRect(changedFile).center());
    QCOMPARE(diffRequested.count(), 1);
    QCOMPARE(diffRequested.constFirst().at(1).value<faifocode::GitDiffMode>(),
             faifocode::GitDiffMode::Unstaged);
}

void GitChangesPanelTest::saysWhenTheFilesMayBeOutOfDate() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-outdated");
    snapshot.branch = QStringLiteral("develop");
    snapshot.files = {{QStringLiteral("src/notes.cpp"), {}, QLatin1Char('.'), QLatin1Char('M')}};
    faifocode::GitChangesPanel panel;
    panel.setSnapshot(snapshot);
    // Tall enough for a wide font at the largest zoom step here: this checks the narrow width.
    panel.resize(panel.minimumWidth(), 1400);
    panel.show();
    QTest::qWait(50);
    auto* notice = panel.findChild<QWidget*>(QStringLiteral("gitStatusOutdated"));
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(notice);
    QVERIFY(tree);
    QVERIFY(!notice->isVisible());

    // It stays while the next action runs and ends; only a status that was read removes it.
    panel.setStatusOutdated(true);
    panel.setMutationRunning(true);
    panel.setMutationRunning(false);
    panel.mutationFinished(QStringLiteral("stage"), true, {});
    QVERIFY(notice->isVisible());

    auto& appearance = faifo::Appearance::instance();
    const qreal zoom = appearance.zoom();
    const QFont font = qApp->font();
    const auto restore = qScopeGuard([&] {
        appearance.setZoom(zoom);
        qApp->setFont(font);
    });
    const auto capture = qEnvironmentVariable("FAIFOCODE_GIT_OUTDATED_CAPTURE");
    const auto layoutProblem = [&]() -> QString {
        const QRect placed(notice->mapTo(&panel, QPoint()), notice->size());
        const QString label = QStringLiteral("zoom %1, letter spacing %2")
                                  .arg(appearance.zoom())
                                  .arg(qApp->font().letterSpacing());
        if (!panel.rect().contains(placed))
            return label + QStringLiteral(": the notice leaves the panel");
        if (placed.bottom() >= tree->mapTo(&panel, QPoint()).y())
            return label + QStringLiteral(": the notice covers the files");
        for (const auto* text : notice->findChildren<QLabel*>()) {
            const int needed = text->heightForWidth(text->width());
            if (text->isVisible() && text->height() < needed)
                return QStringLiteral("%1: \"%2\" is %3 x %4 and needs %5")
                    .arg(label, text->text())
                    .arg(text->width())
                    .arg(text->height())
                    .arg(needed);
        }
        return {};
    };
    // The wide letters stand for a font whose words are wider than the notice's text. They come
    // last: the panel keeps them once it has them.
    for (const bool wide : {false, true}) {
        for (const auto mode :
             {faifocode::ThemeManager::Mode::Light, faifocode::ThemeManager::Mode::Dark}) {
            theme.setMode(mode);
            for (const qreal step : {1.0, 1.5}) {
                appearance.setZoom(step);
                if (wide) {
                    QFont spaced = qApp->font();
                    spaced.setLetterSpacing(QFont::PercentageSpacing, 140);
                    qApp->setFont(spaced);
                }
                QTest::qWait(50);
                if (!capture.isEmpty())
                    QVERIFY(panel.grab().save(
                        QStringLiteral("%1/%2-%3%4.png")
                            .arg(capture, mode == faifocode::ThemeManager::Mode::Dark
                                              ? QStringLiteral("dark")
                                              : QStringLiteral("light"))
                            .arg(step)
                            .arg(wide ? QStringLiteral("-wide") : QString())));
                // A busy machine can need longer than the wait above to lay the panel out again.
                QTRY_COMPARE(layoutProblem(), QString());
            }
        }
    }
    panel.setStatusOutdated(false);
    QVERIFY(!notice->isVisible());
}

void GitChangesPanelTest::keepsSelectionAcrossRefreshes() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-refresh");
    snapshot.branch = QStringLiteral("develop");
    for (int index = 0; index < 40; ++index)
        snapshot.files.append({QStringLiteral("src/file%1.cpp").arg(index, 2, 10, QLatin1Char('0')),
                               {},
                               QLatin1Char('.'),
                               QLatin1Char('M')});

    faifocode::GitChangesPanel panel;
    panel.resize(224, 320);
    panel.setSnapshot(snapshot);
    panel.show();
    QTest::qWait(50);
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(tree);
    auto* target = tree->topLevelItem(0)->child(0)->child(30);
    tree->setCurrentItem(target);
    tree->scrollToItem(target);
    const int scroll = tree->verticalScrollBar()->value();
    QVERIFY(scroll > 0);

    // A save or a Git command refreshes with an unrelated new file at the top.
    snapshot.files.prepend({QStringLiteral("aaa/new.txt"), {}, QLatin1Char('.'), QLatin1Char('M')});
    QSignalSpy diffRequested(&panel, &faifocode::GitChangesPanel::diffRequested);
    panel.setSnapshot(snapshot);
    QVERIFY(tree->currentItem() != nullptr);
    QCOMPARE(tree->currentItem()->text(0), QStringLiteral("file30.cpp"));
    QCOMPARE(tree->verticalScrollBar()->value(), scroll);
    QCOMPARE(diffRequested.count(), 0);
}

// Under a group, folders and files take the Explorer's columns at every interface zoom: a folder
// leads with its chevron, a file keeps that slot free, and a nested row hangs from a guide.
void GitChangesPanelTest::foldersTakeTheExplorersColumns() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-columns");
    snapshot.branch = QStringLiteral("develop");
    snapshot.files = {{QStringLiteral("src/main.cpp"), {}, QLatin1Char('.'), QLatin1Char('M')},
                      {QStringLiteral("README.md"), {}, QLatin1Char('.'), QLatin1Char('M')}};
    faifocode::GitChangesPanel panel;
    panel.resize(320, 900);
    panel.setSnapshot(snapshot);
    panel.show();
    QTest::qWait(50);
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(tree);
    auto* group = tree->topLevelItem(0);
    QVERIFY(group && group->childCount() == 2);
    auto* folder = group->child(0);
    auto* rootFile = group->child(1);
    QCOMPARE(folder->text(0), QStringLiteral("src"));
    QCOMPARE(rootFile->text(0), QStringLiteral("README.md"));
    QVERIFY(folder->childCount() == 1);
    auto* nestedFile = folder->child(0);

    const auto hasInk = [](const QImage& image, const QRect& row, int from, int to,
                           const QColor& background) {
        // The outer two pixels of the row are left out: the keyboard focus ring runs along them.
        for (int y = row.top() + 2; y <= row.bottom() - 2 && y < image.height(); ++y)
            for (int x = qMax(2, from); x < to && x < image.width(); ++x)
                if (image.pixelColor(x, y) != background)
                    return true;
        return false;
    };
    auto& appearance = faifo::Appearance::instance();
    const qreal zoom = appearance.zoom();
    for (const qreal step : {1.0, 1.25, 1.5}) {
        appearance.setZoom(step);
        QTest::qWait(50);
        const QImage image = tree->viewport()->grab().toImage();
        const auto px = [&appearance](qreal v) { return qRound(appearance.scaled(v)); };
        const auto file = faifo::fileRowRecipe(false, {}, appearance.theme());
        const auto header = faifo::groupHeaderRecipe(false, {}, appearance.theme());
        const auto group0 = faifocode::tree_rows::sourceControlColumns(file, header, px);
        const auto depth0 = faifocode::tree_rows::explorerColumns(file, 0, px);
        const auto depth1 = faifocode::tree_rows::explorerColumns(file, 1, px);
        const int guide = faifocode::tree_rows::indentGuide(file, 0, px);
        const auto background = [&image](const QRect& row) {
            return image.pixelColor(image.width() - 8, row.center().y());
        };
        const QRect groupRow = tree->visualItemRect(group);
        const QRect folderRow = tree->visualItemRect(folder);
        const QRect nestedRow = tree->visualItemRect(nestedFile);
        const QRect rootRow = tree->visualItemRect(rootFile);
        const QString label = QStringLiteral("zoom %1").arg(step);
        QVERIFY2(
            hasInk(image, groupRow, group0.groupChevron, group0.groupText, background(groupRow)),
            qPrintable(label));
        // The folder: its chevron, then its icon.
        QVERIFY2(!hasInk(image, folderRow, 0, depth0.chevron, background(folderRow)),
                 qPrintable(label));
        QVERIFY2(hasInk(image, folderRow, depth0.chevron, depth0.icon, background(folderRow)),
                 qPrintable(label));
        // A file beside it leaves the chevron slot empty and lines its icon up with the folder's.
        QVERIFY2(!hasInk(image, rootRow, 0, depth0.icon, background(rootRow)), qPrintable(label));
        QVERIFY2(hasInk(image, rootRow, depth0.icon, depth0.text, background(rootRow)),
                 qPrintable(label));
        // The nested file: only the folder's guide before its own icon column.
        QVERIFY2(hasInk(image, nestedRow, guide, guide + 1, background(nestedRow)),
                 qPrintable(label));
        QVERIFY2(!hasInk(image, nestedRow, guide + 1, depth1.icon, background(nestedRow)),
                 qPrintable(label));
        QVERIFY2(hasInk(image, nestedRow, depth1.icon, depth1.text, background(nestedRow)),
                 qPrintable(label));
    }
    appearance.setZoom(zoom);
}

void GitChangesPanelTest::aClosedFolderStaysClosedAcrossRefreshes() {
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-folders");
    snapshot.files = {{QStringLiteral("src/a.cpp"), {}, QLatin1Char('.'), QLatin1Char('M')},
                      {QStringLiteral("docs/b.md"), {}, QLatin1Char('.'), QLatin1Char('M')}};
    faifocode::GitChangesPanel panel;
    panel.resize(320, 480);
    panel.setSnapshot(snapshot);
    panel.show();
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(tree);
    auto* group = tree->topLevelItem(0);
    QCOMPARE(group->child(0)->text(0), QStringLiteral("docs"));
    auto* src = group->child(1);
    QCOMPARE(src->text(0), QStringLiteral("src"));
    QVERIFY(src->isExpanded());

    // A click on a folder closes it, and it stays closed when Git refreshes the list.
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                      tree->visualItemRect(src).center());
    QVERIFY(!src->isExpanded());
    snapshot.files.append({QStringLiteral("src/c.cpp"), {}, QLatin1Char('.'), QLatin1Char('M')});
    panel.setSnapshot(snapshot);
    group = tree->topLevelItem(0);
    QVERIFY(group->child(0)->isExpanded());
    QCOMPARE(group->child(1)->text(0), QStringLiteral("src"));
    QCOMPARE(group->child(1)->childCount(), 2);
    QVERIFY(!group->child(1)->isExpanded());
}

void GitChangesPanelTest::contextMenuKeepsItsTargetAcrossRefresh() {
    faifocode::GitChangesPanel panel;
    faifocode::GitSnapshot snapshot;
    snapshot.repositoryRoot = QStringLiteral("/tmp/faifocode-refresh");
    snapshot.files = {{QStringLiteral("one.txt"), {}, QLatin1Char('.'), QLatin1Char('M')}};
    panel.setSnapshot(snapshot);
    panel.resize(320, 480);
    panel.show();
    auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
    QVERIFY(tree);
    const QPoint position = tree->visualItemRect(tree->topLevelItem(0)->child(0)).center();
    QSignalSpy requested(&panel, &faifocode::GitChangesPanel::diffRequested);
    QTimer::singleShot(0, &panel, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            QApplication::closeAllWindows();
            return;
        }
        snapshot.files.first().path = QStringLiteral("two.txt");
        panel.setSnapshot(snapshot);
        menu->actions().first()->trigger();
        menu->close();
    });
    emit tree->customContextMenuRequested(position);
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.first().at(0).toString(), QStringLiteral("/tmp/faifocode-refresh/one.txt"));
}

void GitChangesPanelTest::aComputerWithoutGitSaysSoInsteadOfNoRepository() {
    QTemporaryDir folder;
    QTemporaryDir nothing;
    QVERIFY(folder.isValid() && nothing.isValid());
    const QByteArray path = qgetenv("PATH");
    const auto restore = qScopeGuard([&path] { qputenv("PATH", path); });

    faifocode::GitChangesPanel panel;
    auto* empty = panel.findChild<faifo::EmptyState*>(QStringLiteral("sourceControlEmpty"));
    auto* commit = panel.findChild<QWidget*>(QStringLiteral("gitCommitButton"));
    QVERIFY(empty && commit);
    QCOMPARE(empty->title(), QString());
    QCOMPARE(empty->message(), QStringLiteral("No Git repository"));
    QVERIFY(commit->isVisibleTo(&panel));

    qputenv("PATH", QDir::toNativeSeparators(nothing.path()).toLocal8Bit());
    QVERIFY(QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty());
    faifocode::GitService git;
    QVERIFY(git.snapshot().gitMissing);
    connect(&git, &faifocode::GitService::snapshotChanged, &panel,
            &faifocode::GitChangesPanel::setSnapshot);
    // The folder may well hold a repository: without Git nothing can tell.
    QVERIFY(QDir(folder.path()).mkpath(QStringLiteral(".git")));
    git.setWorkspacePath(folder.path());
    QCOMPARE(empty->title(), QStringLiteral("Git not found"));
    QVERIFY(empty->message().startsWith(
        QStringLiteral("Source Control needs Git, and none was found on this computer.")));
    QVERIFY(empty->message().endsWith(QStringLiteral("then restart the app.")));
    QVERIFY(!commit->isVisibleTo(&panel));

    // A repository on another machine uses that machine's Git.
    git.setRunner(
        [](const QStringList&, const QString&, const faifocode::GitService::CommandCallback& done) {
            done(128, {}, "fatal: not a git repository", true);
        });
    QVERIFY(!git.snapshot().gitMissing);
    QCOMPARE(empty->title(), QString());
    QCOMPARE(empty->message(), QStringLiteral("No Git repository"));
    QVERIFY(commit->isVisibleTo(&panel));
}

QTEST_MAIN(GitChangesPanelTest)
#include "GitChangesPanelTest.moc"
