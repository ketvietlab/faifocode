#include "workspace/ExplorerPanel.h"
#include "FaifoAppearance.h"
#include "FaifoFileRow.h"
#include "FaifoSurfaceRecipes.h"
#include "workspace/FileTransfer.h"
#include "workspace/TreeRowColumns.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileSystemModel>
#include <QImage>
#include <QLineEdit>
#include <QMetaObject>
#include <QMimeData>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest>

#include <utility>

class ExplorerPanelTest final : public QObject {
    Q_OBJECT

  private slots:
    void loadsOnlyAfterReceivingARoot();
    void updatesTheLinkedWorktreeAfterExternalFileChanges();
    void opensFilesFromTheTree();
    void togglesFoldersFromTheTree();
    void revealsAnOpenFile();
    void hiddenPanelLoadsItsRootWhenShown();
    void reportsInlineRenames();
    void transfersFilesAndFolders();
    void copiesCutsAndPastesFromTheKeyboard();
    void dropsMoveIntoAFolder();
    void createsInlineWithoutOverwritingExistingFiles();
    void filesAndFoldersShareTheIconAndNameColumns();
};

void ExplorerPanelTest::createsInlineWithoutOverwritingExistingFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    faifocode::ExplorerPanel panel;
    panel.resize(360, 600);
    panel.setRootPath(directory.path());
    panel.show();
    panel.createEntry(false);
    auto* field = panel.findChild<QLineEdit*>(QStringLiteral("explorerNewEntryName"));
    QVERIFY(field);
    field->setText(QStringLiteral("../outside.txt"));
    QTest::keyClick(field, Qt::Key_Return);
    QVERIFY(field->isVisible());
    QSignalSpy opened(&panel, &faifocode::ExplorerPanel::fileOpenRequested);
    field->setText(QStringLiteral("notes.md"));
    QTest::keyClick(field, Qt::Key_Return);
    QCOMPARE(opened.count(), 1);
    QVERIFY(QFile::exists(directory.filePath("notes.md")));
    QVERIFY(!field->isVisible());
    QFile file(directory.filePath("notes.md"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("keep me");
    file.close();
    panel.createEntry(false);
    field->setText(QStringLiteral("notes.md"));
    QTest::keyClick(field, Qt::Key_Return);
    QVERIFY(field->isVisible());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("keep me"));
    QTest::keyClick(field, Qt::Key_Escape);
    QTRY_VERIFY(!field->isVisible());
}

namespace {

// Whether any pixel of `image` in columns [from, to) of the `row` differs from `background`.
// The outer two pixels of the row are left out: the keyboard focus ring runs along them.
bool hasInk(const QImage& image, const QRect& row, const int from, const int to,
            const QColor& background) {
    for (int y = row.top() + 2; y <= row.bottom() - 2 && y < image.height(); ++y)
        for (int x = qMax(2, from); x < to && x < image.width(); ++x)
            if (image.pixelColor(x, y) != background)
                return true;
    return false;
}

} // namespace

// A file keeps the folder's chevron slot free, so its icon and its name start where a folder's
// do, at every depth and interface zoom.
void ExplorerPanelTest::filesAndFoldersShareTheIconAndNameColumns() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkpath(QStringLiteral("docs/guides")));
    for (const QString& name : {QStringLiteral("a.txt"), QStringLiteral("docs/b.txt")}) {
        QFile file(directory.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    faifocode::ExplorerPanel panel;
    panel.resize(420, 400);
    panel.setRootPath(directory.path());
    panel.show();
    auto* tree = panel.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    tree->expand(model->index(directory.filePath(QStringLiteral("docs"))));
    // The row showing `name`, found where the tree draws it.
    const auto rowOf = [tree](const QString& name) {
        for (int y = 1; y < tree->viewport()->height(); y += 4) {
            const QModelIndex index = tree->indexAt(QPoint(60, y));
            if (index.isValid() && index.data().toString() == name)
                return std::pair{index, tree->visualRect(index)};
        }
        return std::pair{QModelIndex(), QRect()};
    };
    QTRY_VERIFY_WITH_TIMEOUT(rowOf(QStringLiteral("b.txt")).first.isValid(), 3000);

    auto& appearance = faifo::Appearance::instance();
    const qreal zoom = appearance.zoom();
    for (const qreal step : {1.0, 1.25, 1.5}) {
        appearance.setZoom(step);
        QTest::qWait(50);
        const QImage image = tree->viewport()->grab().toImage();
        const auto px = [&appearance](qreal v) { return qRound(appearance.scaled(v)); };
        const auto recipe = faifo::fileRowRecipe(false, {}, appearance.theme());
        // Entries of the open folder are depth 0; the ones inside `docs` are depth 1.
        const struct {
            QString name;
            bool isFolder;
            int depth;
        } rows[] = {{QStringLiteral("docs"), true, 0},
                    {QStringLiteral("a.txt"), false, 0},
                    {QStringLiteral("b.txt"), false, 1}};
        // The folder's name above the tree has no icons; its entries start under it.
        auto* root = panel.findChild<faifo::FileRow*>(QStringLiteral("explorerRoot"));
        QVERIFY(root != nullptr && !root->iconsVisible());
        QCOMPARE(faifocode::tree_rows::explorerColumns(recipe, 0, px).chevron,
                 qRound(root->indent()));
        // Every depth steps by the same amount, and a folder's entries start under its icon.
        for (int depth = 0; depth < 3; ++depth) {
            const auto here = faifocode::tree_rows::explorerColumns(recipe, depth, px);
            const auto next = faifocode::tree_rows::explorerColumns(recipe, depth + 1, px);
            const auto after = faifocode::tree_rows::explorerColumns(recipe, depth + 2, px);
            QVERIFY(qAbs((next.chevron - here.chevron) - (after.chevron - next.chevron)) <= 1);
            QVERIFY(qAbs(next.chevron - here.icon) <= 1);
        }
        for (const auto& row : rows) {
            QTRY_VERIFY_WITH_TIMEOUT(!rowOf(row.name).second.isEmpty(), 3000);
            const QRect rect = rowOf(row.name).second;
            const QColor background = image.pixelColor(image.width() - 8, rect.center().y());
            const auto columns = faifocode::tree_rows::explorerColumns(recipe, row.depth, px);
            const QString label = QStringLiteral("zoom %1, depth %2, %3")
                                      .arg(step)
                                      .arg(row.depth)
                                      .arg(row.isFolder ? "folder" : "file");
            // Nothing but a folder's chevron is left of the icon column.
            QVERIFY2(hasInk(image, rect, columns.chevron, columns.icon, background) == row.isFolder,
                     qPrintable(label));
            // Left of the chevron column there is only a faint guide for each folder above.
            int from = 0;
            for (int level = 0; level < row.depth; ++level) {
                const int guide = faifocode::tree_rows::indentGuide(recipe, level, px);
                QVERIFY2(!hasInk(image, rect, from, guide, background), qPrintable(label));
                QVERIFY2(hasInk(image, rect, guide, guide + 1, background), qPrintable(label));
                from = guide + 1;
            }
            QVERIFY2(!hasInk(image, rect, from, columns.chevron, background), qPrintable(label));
            // The icon is in the shared column, and nothing is drawn between it and the name.
            QVERIFY2(
                hasInk(image, rect, columns.icon, columns.icon + px(recipe.iconSize), background),
                qPrintable(label));
            QVERIFY2(
                !hasInk(image, rect, columns.icon + px(recipe.iconSize), columns.text, background),
                qPrintable(label));
        }
    }
    appearance.setZoom(zoom);
}

void ExplorerPanelTest::reportsInlineRenames() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("notes.md"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    faifocode::ExplorerPanel explorer;
    explorer.show();
    explorer.setRootPath(directory.path());
    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(model->index(path).isValid(), 3000);

    QSignalSpy renamed(&explorer, &faifocode::ExplorerPanel::pathRenamed);
    // What the tree's inline editor commits.
    QVERIFY(model->setData(model->index(path), QStringLiteral("todo.md")));
    QCOMPARE(renamed.count(), 1);
    QCOMPARE(QDir::cleanPath(renamed.constFirst().at(0).toString()), QDir::cleanPath(path));
    QCOMPARE(QDir::cleanPath(renamed.constFirst().at(1).toString()),
             QDir::cleanPath(directory.filePath(QStringLiteral("todo.md"))));
}

namespace {

void writeFile(const QString& path, const QByteArray& text = {}) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(text);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

void ExplorerPanelTest::transfersFilesAndFolders() {
    namespace transfer = faifocode::file_transfer;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(QFileInfo(directory.path()).canonicalFilePath());
    QVERIFY(root.mkpath(QStringLiteral("src/nested")));
    QVERIFY(root.mkpath(QStringLiteral("out")));
    writeFile(root.filePath(QStringLiteral("notes.txt")), "notes");
    writeFile(root.filePath(QStringLiteral("src/nested/a.cpp")), "a");
    writeFile(root.filePath(QStringLiteral("src/.hidden")), "h");

    QCOMPARE(transfer::availableCopyName(root.path(), QStringLiteral("new.txt")),
             QStringLiteral("new.txt"));
    QCOMPARE(transfer::availableCopyName(root.path(), QStringLiteral("notes.txt")),
             QStringLiteral("notes copy.txt"));
    QCOMPARE(transfer::availableCopyName(root.path(), QStringLiteral("src")),
             QStringLiteral("src copy"));

    // A copy into the same folder gets a copy name; a second one is numbered.
    auto result = transfer::copyInto(root.filePath(QStringLiteral("notes.txt")), root.path());
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.path, root.filePath(QStringLiteral("notes copy.txt")));
    QCOMPARE(readFile(result.path), QByteArray("notes"));
    result = transfer::copyInto(root.filePath(QStringLiteral("notes.txt")), root.path());
    QCOMPARE(result.path, root.filePath(QStringLiteral("notes copy 2.txt")));

    // A folder is copied whole, hidden files included.
    result = transfer::copyInto(root.filePath(QStringLiteral("src")), root.filePath("out"));
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(readFile(root.filePath(QStringLiteral("out/src/nested/a.cpp"))), QByteArray("a"));
    QCOMPARE(readFile(root.filePath(QStringLiteral("out/src/.hidden"))), QByteArray("h"));
    QVERIFY(!transfer::copyInto(root.filePath(QStringLiteral("src")),
                                root.filePath(QStringLiteral("src/nested")))
                 .ok);

    // A move keeps the name, and refuses a taken one or a folder inside itself.
    result = transfer::moveInto(root.filePath(QStringLiteral("notes.txt")), root.filePath("src"));
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.path, root.filePath(QStringLiteral("src/notes.txt")));
    QVERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("notes.txt"))));
    QVERIFY(!transfer::moveInto(root.filePath(QStringLiteral("src")), root.filePath("out")).ok);
    QVERIFY(QFileInfo::exists(root.filePath(QStringLiteral("src/nested/a.cpp"))));
    QVERIFY(!transfer::moveInto(root.filePath(QStringLiteral("src")),
                                root.filePath(QStringLiteral("src/nested")))
                 .ok);
    QVERIFY(QFileInfo::exists(root.filePath(QStringLiteral("src/nested/a.cpp"))));
}

void ExplorerPanelTest::copiesCutsAndPastesFromTheKeyboard() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(QFileInfo(directory.path()).canonicalFilePath());
    QVERIFY(root.mkpath(QStringLiteral("docs")));
    const QString path = root.filePath(QStringLiteral("draft.md"));
    writeFile(path, "draft");

    faifocode::ExplorerPanel explorer;
    explorer.show();
    explorer.setRootPath(root.path());
    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QTRY_VERIFY_WITH_TIMEOUT(model->index(path).isValid(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(model->index(root.filePath(QStringLiteral("docs"))).isValid(), 3000);
    const auto press = [tree](const QKeySequence::StandardKey key) {
        const QKeySequence sequence(key);
        QKeyEvent event(QEvent::KeyPress, sequence[0].key(), sequence[0].keyboardModifiers());
        QApplication::sendEvent(tree, &event);
    };

    // Copy puts the file on the system clipboard; Paste onto a folder copies it there.
    tree->setCurrentIndex(model->index(path));
    press(QKeySequence::Copy);
    const auto* data = QApplication::clipboard()->mimeData();
    QVERIFY(data != nullptr && data->hasUrls());
    QCOMPARE(data->urls().value(0).toLocalFile(), path);
    tree->setCurrentIndex(model->index(root.filePath(QStringLiteral("docs"))));
    press(QKeySequence::Paste);
    QCOMPARE(readFile(root.filePath(QStringLiteral("docs/draft.md"))), QByteArray("draft"));
    QVERIFY(QFileInfo::exists(path));

    // Cut then Paste moves it, and the open tabs hear of the new path.
    QSignalSpy renamed(&explorer, &faifocode::ExplorerPanel::pathRenamed);
    // The copy moves aside first: a taken name would refuse the move with a dialog.
    QVERIFY(QDir(root.filePath(QStringLiteral("docs")))
                .rename(QStringLiteral("draft.md"), QStringLiteral("copy.md")));
    tree->setCurrentIndex(model->index(path));
    press(QKeySequence::Cut);
    QVERIFY(QFileInfo::exists(path));
    tree->setCurrentIndex(model->index(root.filePath(QStringLiteral("docs"))));
    press(QKeySequence::Paste);
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(readFile(root.filePath(QStringLiteral("docs/draft.md"))), QByteArray("draft"));
    QCOMPARE(renamed.count(), 1);
    QCOMPARE(renamed.constFirst().at(0).toString(), path);
    QCOMPARE(renamed.constFirst().at(1).toString(), root.filePath(QStringLiteral("docs/draft.md")));
    // A cut is pasted once.
    QVERIFY(QApplication::clipboard()->mimeData() == nullptr ||
            !QApplication::clipboard()->mimeData()->hasUrls());
}

void ExplorerPanelTest::dropsMoveIntoAFolder() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(QFileInfo(directory.path()).canonicalFilePath());
    QVERIFY(root.mkpath(QStringLiteral("src")));
    const QString path = root.filePath(QStringLiteral("main.cpp"));
    writeFile(path, "int main() {}");

    faifocode::ExplorerPanel explorer;
    explorer.show();
    explorer.setRootPath(root.path());
    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QTRY_VERIFY_WITH_TIMEOUT(model->index(path).isValid(), 3000);
    const QModelIndex folder = model->index(root.filePath(QStringLiteral("src")));
    QVERIFY(folder.isValid());
    QVERIFY(model->flags(model->index(path)).testFlag(Qt::ItemIsDragEnabled));

    QSignalSpy renamed(&explorer, &faifocode::ExplorerPanel::pathRenamed);
    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(path)});
    QVERIFY(model->dropMimeData(&data, Qt::MoveAction, -1, -1, folder));
    QCOMPARE(readFile(root.filePath(QStringLiteral("src/main.cpp"))), QByteArray("int main() {}"));
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(renamed.count(), 1);

    // Copying back onto a file lands beside it, in the file's folder.
    const QModelIndex moved = model->index(root.filePath(QStringLiteral("src/main.cpp")));
    data.setUrls({QUrl::fromLocalFile(root.filePath(QStringLiteral("src/main.cpp")))});
    QVERIFY(model->dropMimeData(&data, Qt::CopyAction, -1, -1, moved));
    QVERIFY(QFileInfo::exists(root.filePath(QStringLiteral("src/main copy.cpp"))));
    QCOMPARE(renamed.count(), 1);
}

void ExplorerPanelTest::revealsAnOpenFile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    QVERIFY(root.mkpath(QStringLiteral("src/app")));
    const QString path = root.filePath(QStringLiteral("src/app/main.cpp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    faifocode::ExplorerPanel explorer;
    explorer.resize(280, 500);
    explorer.show();
    explorer.setRootPath(directory.path());

    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);

    // The folders on the way are not loaded yet, so revealing finishes as they arrive.
    explorer.revealPath(path);
    QTRY_VERIFY_WITH_TIMEOUT(model->filePath(tree->currentIndex()) == path, 3000);
    QVERIFY(tree->isExpanded(model->index(root.filePath(QStringLiteral("src")))));
    QVERIFY(tree->isExpanded(model->index(root.filePath(QStringLiteral("src/app")))));

    // A file outside the open folder leaves the selection alone.
    QTemporaryDir elsewhere;
    QVERIFY(elsewhere.isValid());
    explorer.revealPath(QDir(elsewhere.path()).filePath(QStringLiteral("other.cpp")));
    QCOMPARE(model->filePath(tree->currentIndex()), path);
}

void ExplorerPanelTest::hiddenPanelLoadsItsRootWhenShown() {
    QTemporaryDir first;
    QTemporaryDir second;
    QVERIFY(first.isValid());
    QVERIFY(second.isValid());
    const QDir secondRoot(second.path());
    QVERIFY(secondRoot.mkpath(QStringLiteral("src")));
    const QString path = secondRoot.filePath(QStringLiteral("src/main.cpp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    faifocode::ExplorerPanel explorer;
    explorer.resize(280, 500);
    explorer.show();
    explorer.setRootPath(first.path());
    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QCOMPARE(model->rootPath(), first.path());

    // Switching conversations while the panel is hidden names the new folder but does not
    // load or watch it yet.
    explorer.hide();
    explorer.setRootPath(second.path());
    explorer.revealPath(path);
    QCOMPARE(explorer.rootPath(), second.path());
    QCOMPARE(model->rootPath(), first.path());
    QCOMPARE(model->filePath(tree->rootIndex()), first.path());

    explorer.show();
    QCOMPARE(model->rootPath(), second.path());
    QCOMPARE(model->filePath(tree->rootIndex()), second.path());
    QTRY_VERIFY_WITH_TIMEOUT(model->filePath(tree->currentIndex()) == path, 3000);
}

void ExplorerPanelTest::loadsOnlyAfterReceivingARoot() {
    faifocode::ExplorerPanel explorer;
    QCOMPARE(explorer.rootPath(), QString());

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkdir(QStringLiteral("nested")));
    QFile file(directory.filePath(QStringLiteral("readme.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("FaifoCode"), 7);
    file.close();

    explorer.setRootPath(directory.path());
    QCOMPARE(explorer.rootPath(), directory.path());

    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount(tree->rootIndex()) >= 2, 3000);
    QVERIFY(model->index(file.fileName()).isValid());
}

void ExplorerPanelTest::updatesTheLinkedWorktreeAfterExternalFileChanges() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkdir(QStringLiteral("repo")));
    const QString repository = directory.filePath(QStringLiteral("repo"));
    const QString worktree = directory.filePath(QStringLiteral("worktree"));
    const auto git = [&repository](const QStringList& arguments) {
        QProcess process;
        process.setWorkingDirectory(repository);
        process.start(QStringLiteral("git"), arguments);
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 0);
    };
    git({"init", "-q", "-b", "main"});
    QFile tracked(QDir(repository).filePath(QStringLiteral("tracked.txt")));
    QVERIFY(tracked.open(QIODevice::WriteOnly));
    tracked.close();
    git({"add", "tracked.txt"});
    git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
         "commit.gpgsign=false", "commit", "-qm", "Initial commit"});
    git({"worktree", "add", "-qb", "linked", worktree});

    const QDir checkout(worktree);
    QVERIFY(checkout.mkdir(QStringLiteral("large")));
    for (int index = 0; index < 2'000; ++index) {
        QFile file(checkout.filePath(QStringLiteral("large/entry-%1.txt").arg(index)));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }

    faifocode::ExplorerPanel explorer;
    explorer.setRootPath(worktree);
    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree);
    auto* model = tree->model();
    const auto names = [&] {
        QStringList result;
        const QModelIndex root = tree->rootIndex();
        for (int row = 0; row < model->rowCount(root); ++row)
            result.append(model->index(row, 0, root).data().toString());
        return result;
    };
    const QStringList rootEntries{QStringLiteral("large"), QStringLiteral("tracked.txt")};
    QTRY_COMPARE(names(), rootEntries);
    const QModelIndex folder = model->index(0, 0, tree->rootIndex());
    QVERIFY(model->canFetchMore(folder));
    QCOMPARE(model->rowCount(folder), 0);
    const QString unicodeName = QStringLiteral("tệp-雪.txt");
    QFile external(QDir(worktree).filePath(unicodeName));
    QVERIFY(external.open(QIODevice::WriteOnly));
    external.close();
    QTRY_VERIFY(names().contains(unicodeName));
    QVERIFY(external.remove());
    QTRY_COMPARE(names(), rootEntries);
}

void ExplorerPanelTest::opensFilesFromTheTree() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("main.cpp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    faifocode::ExplorerPanel explorer;
    explorer.resize(280, 500);
    explorer.show();
    explorer.setRootPath(directory.path());

    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(model->index(path).isValid(), 3000);

    const QModelIndex index = model->index(path);
    QSignalSpy opened(&explorer, &faifocode::ExplorerPanel::fileOpenRequested);
    QVERIFY(QMetaObject::invokeMethod(tree, "clicked", Qt::DirectConnection,
                                      Q_ARG(QModelIndex, index)));

    QCOMPARE(opened.count(), 1);
    QCOMPARE(opened.constFirst().constFirst().toString(), path);
}

void ExplorerPanelTest::togglesFoldersFromTheTree() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkdir(QStringLiteral("nested")));
    const QString path = directory.filePath(QStringLiteral("nested"));

    faifocode::ExplorerPanel explorer;
    explorer.setRootPath(directory.path());

    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(model->index(path).isValid(), 3000);

    const QModelIndex index = model->index(path);
    QSignalSpy opened(&explorer, &faifocode::ExplorerPanel::fileOpenRequested);
    QVERIFY(!tree->isExpanded(index));

    QVERIFY(QMetaObject::invokeMethod(tree, "clicked", Qt::DirectConnection,
                                      Q_ARG(QModelIndex, index)));
    QVERIFY(tree->isExpanded(index));
    QCOMPARE(opened.count(), 0);

    QVERIFY(QMetaObject::invokeMethod(tree, "clicked", Qt::DirectConnection,
                                      Q_ARG(QModelIndex, index)));
    QVERIFY(!tree->isExpanded(index));
    QCOMPARE(opened.count(), 0);
}

QTEST_MAIN(ExplorerPanelTest)
#include "ExplorerPanelTest.moc"
