#include "FaifoDialog.h"
#include "core/Document.h"
#include "core/WorkspaceFileSystem.h"
#include "editor/DiskChangePrompt.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/WorkspaceFileTreeModel.h"

#include <QAbstractButton>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QtTest>

#include <functional>
#include <utility>

using namespace faifocode;

namespace {

QByteArray sha256(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

// A machine's files in memory, answering listings later as a daemon does. Folders are the
// keys ending in '/'.
class FakeMachine final : public WorkspaceFileSystem {
  public:
    QMap<QString, QByteArray> files;
    QStringList expectations;
    QStringList shown;
    int listings{0};
    // What happens in this window while the machine answers the next stat or read, once.
    std::function<void()> duringStat;
    std::function<void()> duringRead;

    [[nodiscard]] QString machineName() const override { return QStringLiteral("build-node"); }
    [[nodiscard]] qint64 maximumFileBytes() const override { return 1024; }

    void list(const QString& directory, QObject* context, ListCallback callback) override {
        ++listings;
        Listing listing{true, {}, {}};
        const QString prefix = directory + '/';
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            if (!it.key().startsWith(prefix) || it.key() == prefix)
                continue;
            const QString rest = it.key().mid(prefix.size());
            const bool folder = rest.endsWith('/');
            const QString name = folder ? rest.chopped(1) : rest;
            if (!name.contains('/'))
                listing.entries.append({name, folder, it.value().size()});
        }
        QTimer::singleShot(0, context, [listing, callback] { callback(listing); });
    }
    [[nodiscard]] Status stat(const QString& path) override {
        if (const auto step = std::exchange(duringStat, {}))
            step();
        if (files.contains(path + '/'))
            return {true, {}, true, true, 0, {}};
        if (!files.contains(path))
            return {true, {}, false, false, 0, {}};
        return {true, {}, true, false, files.value(path).size(), sha256(files.value(path))};
    }
    [[nodiscard]] ReadResult read(const QString& path) override {
        if (const auto step = std::exchange(duringRead, {}))
            step();
        if (!files.contains(path))
            return {false, QStringLiteral("The file no longer exists."), {}, {}};
        return {true, {}, files.value(path), sha256(files.value(path))};
    }
    [[nodiscard]] Result write(const QString& path, const QByteArray& bytes,
                               const QByteArray& expectedSha256, const bool createOnly) override {
        expectations.append(QString::fromLatin1(expectedSha256));
        if (createOnly && (files.contains(path) || files.contains(path + '/')))
            return {false, QStringLiteral("An item with this name already exists."), {}};
        if (!expectedSha256.isEmpty() &&
            (!files.contains(path) || sha256(files.value(path)) != expectedSha256))
            return {
                false, QStringLiteral("The file changed on the machine after it was opened."), {}};
        files.insert(path, bytes);
        emit directoryChanged(QFileInfo(path).path());
        return {true, {}, sha256(bytes)};
    }
    [[nodiscard]] Result rename(const QString& from, const QString& to) override {
        if (!files.contains(from) || files.contains(to))
            return {false, QStringLiteral("The item could not be renamed."), {}};
        files.insert(to, files.take(from));
        emit directoryChanged(QFileInfo(from).path());
        return {true, {}, {}};
    }
    [[nodiscard]] Result moveToTrash(const QString& path) override {
        if (files.remove(path) == 0)
            return {false, QStringLiteral("The item no longer exists."), {}};
        emit directoryChanged(QFileInfo(path).path());
        return {true, {}, {}};
    }
    [[nodiscard]] Result makeDirectory(const QString& path) override {
        if (files.contains(path + '/'))
            return {false, QStringLiteral("An item with this name already exists."), {}};
        files.insert(path + '/', {});
        emit directoryChanged(QFileInfo(path).path());
        return {true, {}, {}};
    }
    void showDirectories(const QStringList& directories) override { shown = directories; }
};

QStringList rowNames(const QAbstractItemModel* model, const QModelIndex& parent = {}) {
    QStringList names;
    for (int row = 0; row < model->rowCount(parent); ++row)
        names.append(model->index(row, 0, parent).data().toString());
    return names;
}

} // namespace

// ADR 0144 phase 3: the Explorer and the editor's document of a folder on another machine.
class MachineFilesTest final : public QObject {
    Q_OBJECT

  private slots:
    // Another machine's paths keep its own separators in every Source Control hint.
    void sourceControlHintsKeepTheMachinesSeparators() {
        FakeMachine machine;
        GitChangesPanel panel;
        panel.setFileSystem(&machine);
        GitSnapshot snapshot;
        snapshot.repositoryRoot = QStringLiteral("/srv/repo");
        snapshot.branch = QStringLiteral("develop");
        snapshot.files = {{QStringLiteral("docs/guides/notes.md"), {}, u'.', u'M'}};
        panel.setSnapshot(snapshot);
        QCOMPARE(panel.findChild<QLabel*>("sourceControlBranch")->toolTip(),
                 QStringLiteral("/srv/repo"));
        auto* tree = panel.findChild<QTreeWidget*>("sourceControlFiles");
        QVERIFY(tree);
        const auto* folder = tree->topLevelItem(0)->child(0);
        QCOMPARE(folder->toolTip(0), QStringLiteral("docs/guides"));
        QCOMPARE(folder->child(0)->toolTip(0), QStringLiteral("/srv/repo/docs/guides/notes.md"));
    }

    // Discard asks first, names the machine for a new file, and passes the revision the menu was
    // opened on even when the list refreshes behind the question.
    void discardConfirmsBeforeAskingTheMachine() {
        FakeMachine machine;
        GitChangesPanel panel;
        panel.setFileSystem(&machine);
        GitSnapshot snapshot;
        snapshot.repositoryRoot = QStringLiteral("/srv/repo");
        const auto entry = [](const QString& path, QChar index, QChar state,
                              const QString& revision) {
            GitFileStatus status;
            status.path = path;
            status.indexCode = index;
            status.worktreeCode = state;
            status.untracked = state == u'?';
            status.revision = revision;
            return status;
        };
        snapshot.files = {entry("notes.md", u'.', u'M', "r-1"),
                          entry("fresh.md", u'?', u'?', "r-2"), entry("folder.md", u'.', u'M', {})};
        panel.setSnapshot(snapshot);
        panel.resize(320, 480);
        panel.show();
        auto* tree = panel.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
        QVERIFY(tree);
        QSignalSpy requested(&panel, &GitChangesPanel::discardRequested);
        QString question;
        bool enabled = false;
        const auto open = [&](const QString& name, const QMessageBox::StandardButton answer) {
            question.clear();
            enabled = false;
            QTreeWidgetItem* row = nullptr;
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->text(0) == name)
                    row = *it;
            if (row == nullptr)
                return false;
            QTimer::singleShot(0, &panel, [&, answer] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (menu == nullptr)
                    return;
                for (auto* action : menu->actions()) {
                    if (action->text() != QStringLiteral("Discard Changes"))
                        continue;
                    enabled = action->isEnabled();
                    if (!enabled)
                        break;
                    QTimer::singleShot(0, &panel, [&, answer] {
                        auto* dialog = panel.findChild<faifo::Dialog*>("messageDialog");
                        if (dialog == nullptr)
                            return;
                        for (const auto* label : dialog->findChildren<QLabel*>())
                            question += label->text() + u'\n';
                        for (auto& file : snapshot.files)
                            file.revision = QStringLiteral("later");
                        panel.setSnapshot(snapshot);
                        for (auto* button : dialog->findChildren<QAbstractButton*>())
                            if (button->property("standardButton").toInt() == int(answer)) {
                                button->click();
                                return;
                            }
                        // Never leave the question open: the test would wait for it.
                        dialog->reject();
                    });
                    action->trigger();
                    break;
                }
                menu->close();
            });
            emit tree->customContextMenuRequested(tree->visualItemRect(row).center());
            return true;
        };
        QVERIFY(open("folder.md", QMessageBox::Discard));
        QVERIFY(!enabled);
        QVERIFY(open("notes.md", QMessageBox::Cancel));
        QVERIFY(enabled);
        QVERIFY(question.contains("can't be undone"));
        QCOMPARE(requested.size(), 0);

        snapshot.files[1].revision = QStringLiteral("r-2");
        panel.setSnapshot(snapshot);
        QVERIFY(open("fresh.md", QMessageBox::Discard));
        QVERIFY2(question.contains("Trash on build-node"), qPrintable(question));
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.first().at(0).toString(), QStringLiteral("/srv/repo/fresh.md"));
        QCOMPARE(requested.first().at(1).toString(), QStringLiteral("r-2"));
    }

    // Waiting for the machine lets the window go on, and the tab being checked may close.
    void aTabThatClosesWhileItIsCheckedIsLeftAlone_data() {
        QTest::addColumn<bool>("reading");
        QTest::newRow("asked whether it changed") << false;
        QTest::newRow("reading it again") << true;
    }

    void aTabThatClosesWhileItIsCheckedIsLeftAlone() {
        QFETCH(bool, reading);
        FakeMachine machine;
        QTabWidget tabs;
        QList<EditorWidget*> editors;
        for (const QString path : {"/srv/repo/one.md", "/srv/repo/two.md"}) {
            machine.files.insert(path, "before\n");
            auto* editor = new EditorWidget;
            editor->document().setFileSystem(&machine);
            QVERIFY(editor->loadFile(path).ok);
            tabs.addTab(editor, path);
            editors.append(editor);
        }
        machine.files["/srv/repo/one.md"] = "after\n";
        machine.files["/srv/repo/two.md"] = "after\n";
        (reading ? machine.duringRead : machine.duringStat) = [&] { delete editors.first(); };
        disk_change::refreshCleanTabs(&tabs);
        QCOMPARE(tabs.count(), 1);
        QCOMPARE(editors.last()->text(), QByteArray("after\n"));
    }

    // A tab unloaded meanwhile stays unloaded, and reads its file when it is shown.
    void aTabUnloadedWhileItIsCheckedStaysUnloaded() {
        FakeMachine machine;
        machine.files.insert("/srv/repo/one.md", "before\n");
        QTabWidget tabs;
        auto* editor = new EditorWidget;
        editor->document().setFileSystem(&machine);
        QVERIFY(editor->loadFile("/srv/repo/one.md").ok);
        tabs.addTab(editor, "one.md");
        machine.files["/srv/repo/one.md"] = "after\n";
        machine.duringStat = [editor] { QVERIFY(editor->hibernate()); };
        disk_change::refreshCleanTabs(&tabs);
        QVERIFY(editor->isHibernated());
        QVERIFY(editor->refreshFromDisk().ok);
        QCOMPARE(editor->text(), QByteArray("after\n"));
    }

    void aDocumentReadsAndSavesThroughTheMachine() {
        FakeMachine machine;
        machine.files.insert("/srv/repo/notes.md", "one\n");
        Document document;
        document.setFileSystem(&machine);
        const auto loaded = document.load("/srv/repo/./notes.md");
        QVERIFY(loaded.ok);
        QCOMPARE(loaded.content, QByteArray("one\n"));
        // The machine's path, cleaned and never resolved against This Mac.
        QCOMPARE(document.filePath(), QString("/srv/repo/notes.md"));
        QVERIFY(document.existsOnDisk());
        QVERIFY(!document.changedOnDisk());

        // A save names what it replaces.
        QVERIFY(document.save("two\n").ok);
        QCOMPARE(machine.files.value("/srv/repo/notes.md"), QByteArray("two\n"));
        QCOMPARE(machine.expectations.last(), QString::fromLatin1(sha256("one\n")));

        // Someone changes the file on the machine: the next save refuses until the user chose
        // to overwrite.
        machine.files.insert("/srv/repo/notes.md", "theirs\n");
        QVERIFY(document.changedOnDisk());
        const auto refused = document.save("mine\n");
        QVERIFY(!refused.ok);
        QVERIFY(refused.error.contains("changed on the machine"));
        QCOMPARE(machine.files.value("/srv/repo/notes.md"), QByteArray("theirs\n"));
        document.overwriteOnNextSave();
        QVERIFY(document.save("mine\n").ok);
        QCOMPARE(machine.files.value("/srv/repo/notes.md"), QByteArray("mine\n"));
        QVERIFY(!document.changedOnDisk());

        // A copy keeps the machine; a removed file is reported gone.
        Document copy = document;
        QCOMPARE(copy.fileSystem(), &machine);
        machine.files.remove("/srv/repo/notes.md");
        QVERIFY(!document.existsOnDisk());
        QVERIFY(document.changedOnDisk());
        QVERIFY(!document.reload(document.filePath()).ok);
    }

    void theExplorerListsAndChangesTheMachinesFolder() {
        FakeMachine machine;
        machine.files.insert("/srv/repo/src/", {});
        machine.files.insert("/srv/repo/src/main.cpp", "int main() {}\n");
        machine.files.insert("/srv/repo/README.md", "# repo\n");
        machine.files.insert("/srv/repo/.env", "SECRET=1\n");
        ExplorerPanel panel;
        panel.setFileSystem(&machine);
        QSignalSpy opened(&panel, &ExplorerPanel::fileOpenRequested);
        QSignalSpy renamed(&panel, &ExplorerPanel::pathRenamed);
        // The folder is not on This Mac's disk; the panel takes it anyway.
        panel.setRootPath("/srv/repo");
        QCOMPARE(panel.rootPath(), QString("/srv/repo"));
        // Another machine's path keeps its own separators.
        QCOMPARE(panel.findChild<QWidget*>("explorerRoot")->toolTip(), QString("/srv/repo"));
        panel.resize(320, 480);
        panel.show();

        auto* tree = panel.findChild<QTreeView*>("explorerTree");
        QVERIFY(tree != nullptr);
        auto* model = tree->model();
        QVERIFY(qobject_cast<WorkspaceFileTreeModel*>(model) != nullptr);
        // Folders first; hidden entries only when asked for.
        QTRY_COMPARE(rowNames(model), (QStringList{"src", "README.md"}));

        const QModelIndex readme = model->index(1, 0);
        emit tree->clicked(readme);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.last().first().toString(), QString("/srv/repo/README.md"));

        const QModelIndex source = model->index(0, 0);
        emit tree->clicked(source);
        QVERIFY(tree->isExpanded(source));
        QTRY_COMPARE(rowNames(model, source), QStringList{"main.cpp"});

        // New File writes an empty file on the machine without replacing one, then opens it.
        tree->setCurrentIndex(source);
        panel.createEntry(false);
        auto* name = panel.findChild<QLineEdit*>("explorerNewEntryName");
        QVERIFY(name != nullptr);
        name->setText("main.cpp");
        emit name->returnPressed();
        QCOMPARE(machine.files.value("/srv/repo/src/main.cpp"), QByteArray("int main() {}\n"));
        QCOMPARE(opened.size(), 1);
        name->setText("util.h");
        emit name->returnPressed();
        QVERIFY(machine.files.contains("/srv/repo/src/util.h"));
        QCOMPARE(opened.last().first().toString(), QString("/srv/repo/src/util.h"));
        QTRY_COMPARE(rowNames(model, model->index(0, 0)), (QStringList{"main.cpp", "util.h"}));

        // An inline rename goes to the machine and is reported for open tabs.
        QVERIFY(model->setData(model->index(1, 0, model->index(0, 0)), "util.hpp", Qt::EditRole));
        QCOMPARE(renamed.size(), 1);
        QCOMPARE(renamed.last().at(0).toString(), QString("/srv/repo/src/util.h"));
        QCOMPARE(renamed.last().at(1).toString(), QString("/srv/repo/src/util.hpp"));
        QTRY_COMPARE(rowNames(model, model->index(0, 0)), (QStringList{"main.cpp", "util.hpp"}));
        // The folder stays expanded while it is listed again.
        QVERIFY(tree->isExpanded(model->index(0, 0)));

        // A change made on the machine shows after Refresh.
        machine.files.insert("/srv/repo/CHANGELOG.md", {});
        auto* explorerModel = qobject_cast<WorkspaceFileTreeModel*>(model);
        explorerModel->refresh();
        QTRY_COMPARE(rowNames(model), (QStringList{"src", "CHANGELOG.md", "README.md"}));
        explorerModel->setShowHidden(true);
        QTRY_VERIFY(rowNames(model).contains(".env"));
        QCOMPARE(rowNames(model).constFirst(), QString("src"));

        // Closing the folder leaves none of it, also when its last listing is still on its way.
        auto* root = panel.findChild<QWidget*>("explorerRoot");
        QVERIFY(root != nullptr && root->isVisible());
        explorerModel->refresh();
        panel.setRootPath({});
        QCOMPARE(panel.rootPath(), QString());
        QVERIFY(!root->isVisible() && !tree->isVisible());
        QCOMPARE(machine.shown, QStringList{});
        panel.findChild<QAbstractButton*>("refreshExplorer")->click();
        QTest::qWait(20);
        QCOMPARE(model->rowCount(), 0);
        QCOMPARE(machine.shown, QStringList{});
        panel.setRootPath("/srv/repo");
        QTRY_VERIFY(rowNames(model).contains("README.md"));
        QVERIFY(root->isVisible() && tree->isVisible());
    }

    // Changes made on the machine by someone else, as the machine's watch reports them.
    void reportedChangesKeepThePlaceInTheTree() {
        FakeMachine machine;
        machine.files.insert("/srv/repo/src/", {});
        machine.files.insert("/srv/repo/docs/", {});
        for (int index = 0; index < 100; ++index)
            machine.files.insert(QStringLiteral("/srv/repo/src/file%1.cpp").arg(index), {});
        ExplorerPanel panel;
        panel.setFileSystem(&machine);
        panel.setRootPath("/srv/repo");
        panel.resize(320, 300);
        panel.show();
        auto* tree = panel.findChild<QTreeView*>("explorerTree");
        QVERIFY(tree != nullptr);
        auto* model = qobject_cast<WorkspaceFileTreeModel*>(tree->model());
        QVERIFY(model != nullptr);
        QTRY_COMPARE(rowNames(model), (QStringList{"docs", "src"}));
        // Only the folders whose entries are in the tree are to be watched.
        QCOMPARE(machine.shown, QStringList{"/srv/repo"});
        tree->expand(model->index("/srv/repo/src"));
        QTRY_COMPARE(model->rowCount(model->index("/srv/repo/src")), 100);
        QCOMPARE(machine.shown, (QStringList{"/srv/repo", "/srv/repo/src"}));

        tree->setCurrentIndex(model->index("/srv/repo/src/file60.cpp"));
        tree->scrollTo(tree->currentIndex(), QAbstractItemView::PositionAtTop);
        const QModelIndex top = tree->indexAt({5, 5});
        const QString topPath = model->filePath(top);
        machine.files.insert("/srv/repo/src/zeta.cpp", {});
        machine.files.remove("/srv/repo/src/file99.cpp");
        emit machine.directoryChanged("/srv/repo/src");
        QTRY_VERIFY(model->index("/srv/repo/src/zeta.cpp").isValid());
        QVERIFY(!model->index("/srv/repo/src/file99.cpp").isValid());
        QCOMPARE(model->filePath(tree->currentIndex()), QString("/srv/repo/src/file60.cpp"));
        QCOMPARE(model->filePath(tree->indexAt({5, 5})), topPath);
        QVERIFY(tree->isExpanded(model->index("/srv/repo/src")));

        // A change that arrives while the folder is being listed is not lost.
        emit machine.directoryChanged("/srv/repo/src");
        machine.files.insert("/srv/repo/src/late.cpp", {});
        emit machine.directoryChanged("/srv/repo/src");
        QTRY_VERIFY(model->index("/srv/repo/src/late.cpp").isValid());

        // A folder nobody expanded is not listed for its changes.
        machine.listings = 0;
        emit machine.directoryChanged("/srv/repo/docs");
        QCOMPARE(machine.listings, 0);

        // After a reconnect every folder in the tree is read once.
        machine.files.remove("/srv/repo/docs/");
        emit machine.contentsUnknown();
        QTRY_COMPARE(rowNames(model), QStringList{"src"});
        QCOMPARE(machine.listings, 2);
    }
};

QTEST_MAIN(MachineFilesTest)
#include "MachineFilesTest.moc"
