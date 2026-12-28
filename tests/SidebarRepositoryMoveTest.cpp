// T-58: repositories dragged, or moved from their menu, into the user's order. Pinned ones move
// among the pinned ones, the others among the others, and the order is kept on this computer.
// Offscreen, with settings in a temporary INI file and synthetic data only. The drags are the
// events a drag delivers: a real one would hold the test in the system's drag loop.
#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAction>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QLayout>
#include <QMenu>
#include <QMimeData>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using faifocode::SidebarRepository;
using faifocode::SidebarRepositoryList;

namespace {

// Qt 6.12 deprecates the QPoint constructors of the drag events; 6.11 has no other.
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

const auto kOrder = QStringLiteral("sidebar/repositoryOrder");
const auto kPinned = QStringLiteral("sidebar/pinnedRepositories");

QVariantMap conversation(const QString& id, const qint64 startedAt) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("sessionId"), id},
            {QStringLiteral("title"), id},
            {QStringLiteral("started"), true},
            {QStringLiteral("seen"), true},
            {QStringLiteral("path"), QStringLiteral("/work/") + id},
            {QStringLiteral("lastTurnStartedAt"), startedAt}};
}

QWidget* groupOf(const SidebarRepositoryList& list, const QString& path) {
    for (auto* group : list.findChildren<QWidget*>(QStringLiteral("productRepositoryGroup")))
        if (group->property("repositoryPath").toString() == path)
            return group;
    return nullptr;
}

faifo::SidebarRepositoryHeader* headerOf(const SidebarRepositoryList& list, const QString& path) {
    return groupOf(list, path)
        ->findChild<faifo::SidebarRepositoryHeader*>(
            QStringLiteral("productRepositoryGroupButton"));
}

// The groups as laid out, top to bottom.
QStringList shownOrder(const SidebarRepositoryList& list) {
    QStringList paths;
    for (int index = 0; index < list.layout()->count(); ++index) {
        QWidget* widget = list.layout()->itemAt(index)->widget();
        if (widget != nullptr && widget->objectName() == QStringLiteral("productRepositoryGroup"))
            paths << widget->property("repositoryPath").toString();
    }
    return paths;
}

bool lineShown(const SidebarRepositoryList& list) {
    auto* line = list.findChild<QWidget*>(QStringLiteral("productRepositoryDropLine"));
    return line != nullptr && !line->isHidden();
}

int lineCentre(const SidebarRepositoryList& list) {
    return list.findChild<QWidget*>(QStringLiteral("productRepositoryDropLine"))
        ->geometry()
        .center()
        .y();
}

std::unique_ptr<QMimeData> dragOf(const QString& path) {
    auto data = std::make_unique<QMimeData>();
    data->setData(SidebarRepositoryList::kRepositoryMimeType, path.toUtf8());
    return data;
}

// Drags `path` over `target` at `position`; whether the drop would be taken there.
bool dragOver(QWidget* target, const QString& path, const QPoint& position) {
    const auto data = dragOf(path);
    QDragEnterEvent enter(DragPoint(position), Qt::MoveAction, data.get(), Qt::LeftButton,
                          Qt::NoModifier);
    QCoreApplication::sendEvent(target, &enter);
    QDragMoveEvent move(DragPoint(position), Qt::MoveAction, data.get(), Qt::LeftButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(target, &move);
    return move.isAccepted();
}

void dropOn(QWidget* target, const QString& path, const QPoint& position) {
    const auto data = dragOf(path);
    dragOver(target, path, position);
    QDropEvent drop(position, Qt::MoveAction, data.get(), Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(target, &drop);
}

// In list coordinates: the upper half of a group drops before it, the lower half after it.
QPoint before(const SidebarRepositoryList& list, const QString& path) {
    return {20, groupOf(list, path)->geometry().top() + 2};
}
QPoint after(const SidebarRepositoryList& list, const QString& path) {
    return {20, groupOf(list, path)->geometry().bottom() - 2};
}

void menuMove(SidebarRepositoryList& list, const QString& path, const char* action) {
    const std::unique_ptr<QMenu> menu(list.createRepositoryMenu(path, &list));
    QVERIFY(menu);
    auto* move = menu->findChild<QAction*>(QString::fromLatin1(action));
    QVERIFY(move);
    QVERIFY(move->isEnabled());
    move->trigger();
}

bool menuOffers(SidebarRepositoryList& list, const QString& path, const char* action) {
    const std::unique_ptr<QMenu> menu(list.createRepositoryMenu(path, &list));
    auto* move = menu->findChild<QAction*>(QString::fromLatin1(action));
    return move != nullptr && move->isEnabled();
}

} // namespace

class SidebarRepositoryMoveTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<QTemporaryDir> settings_;
    std::unique_ptr<QTemporaryDir> folders_;
    QString alpha_, beta_, delta_, gamma_;

    QString folder(const QString& name) {
        const QString path = QDir(folders_->path()).filePath(name);
        QDir().mkpath(path);
        return QFileInfo(path).canonicalFilePath();
    }

    static SidebarRepository repository(const QString& path, const qint64 startedAt = 1) {
        const QString name = QFileInfo(path).fileName();
        return {.path = path,
                .name = name,
                .conversations = {conversation(name + QStringLiteral("-1"), startedAt)},
                .pinnable = true};
    }

    [[nodiscard]] QVector<SidebarRepository> all() const {
        return {repository(alpha_), repository(beta_), repository(delta_), repository(gamma_)};
    }

    static std::unique_ptr<SidebarRepositoryList>
    shown(const QVector<SidebarRepository>& repositories) {
        auto list = std::make_unique<SidebarRepositoryList>();
        list->resize(260, 600);
        list->setRepositories(repositories);
        list->show();
        QCoreApplication::processEvents();
        return list;
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }

    void init() {
        // Never the user's preferences (D-17): an INI file in a folder of this test.
        settings_ = std::make_unique<QTemporaryDir>();
        folders_ = std::make_unique<QTemporaryDir>();
        QVERIFY(settings_->isValid() && folders_->isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_->path());
        QSettings().clear();
        faifo::Appearance::instance().setZoom(1.0);
        alpha_ = folder(QStringLiteral("alpha"));
        beta_ = folder(QStringLiteral("beta"));
        delta_ = folder(QStringLiteral("delta"));
        gamma_ = folder(QStringLiteral("gamma"));
    }

    void anUnmovedListStaysByNameAndStoresNothing() {
        const auto list = shown(all());
        QCOMPARE(shownOrder(*list), (QStringList{alpha_, beta_, delta_, gamma_}));
        // Dropped where it already is, from either side.
        dropOn(list.get(), beta_, before(*list, beta_));
        dropOn(list.get(), beta_, before(*list, delta_));
        QCOMPARE(shownOrder(*list), (QStringList{alpha_, beta_, delta_, gamma_}));
        QVERIFY(!QSettings().contains(kOrder));
        QVERIFY(!QSettings().contains(kPinned));
    }

    void aDraggedOrderOutlivesActivityAndRestarts() {
        const QString epsilon = folder(QStringLiteral("epsilon"));
        const QString aardvark = folder(QStringLiteral("aardvark"));
        {
            const auto list = shown(all());
            QVERIFY(dragOver(list.get(), gamma_, before(*list, beta_)));
            QVERIFY(lineShown(*list));
            QVERIFY(std::abs(lineCentre(*list) - groupOf(*list, beta_)->geometry().top()) <= 1);
            QWidget* moved = groupOf(*list, gamma_);
            dropOn(list.get(), gamma_, before(*list, beta_));
            QVERIFY(!lineShown(*list));
            QCOMPARE(shownOrder(*list), (QStringList{alpha_, gamma_, beta_, delta_}));
            // The group itself moved, with everything under it.
            QCOMPARE(groupOf(*list, gamma_), moved);
            // Activity reorders conversations, never repositories.
            auto busy = all();
            busy[2] = repository(delta_, 9000);
            list->setRepositories(busy);
            QCOMPARE(shownOrder(*list), (QStringList{alpha_, gamma_, beta_, delta_}));
        }
        // After a restart, with one repository away and two new ones.
        const auto list = shown(
            {repository(epsilon), repository(alpha_), repository(delta_), repository(gamma_)});
        QCOMPARE(shownOrder(*list), (QStringList{alpha_, gamma_, delta_, epsilon}));
        // A later new one goes after the earlier, whatever its name.
        list->setRepositories({repository(aardvark), repository(epsilon), repository(alpha_),
                               repository(beta_), repository(delta_), repository(gamma_)});
        QCOMPARE(shownOrder(*list),
                 (QStringList{alpha_, gamma_, beta_, delta_, epsilon, aardvark}));
    }

    void pinnedAndUnpinnedRepositoriesKeepToTheirGroups() {
        QSettings().setValue(kPinned, QStringList{delta_, beta_});
        const auto list = shown(all());
        QCOMPARE(shownOrder(*list), (QStringList{delta_, beta_, alpha_, gamma_}));
        // Across the boundary: no line, no drop, either way.
        QVERIFY(!dragOver(list.get(), delta_, after(*list, gamma_)));
        QVERIFY(!lineShown(*list));
        QVERIFY(!dragOver(list.get(), gamma_, before(*list, delta_)));
        QVERIFY(!lineShown(*list));
        dropOn(list.get(), delta_, after(*list, gamma_));
        dropOn(list.get(), gamma_, before(*list, delta_));
        QCOMPARE(shownOrder(*list), (QStringList{delta_, beta_, alpha_, gamma_}));

        // Among the pinned ones the pins change, and nothing else is stored.
        dropOn(list.get(), beta_, before(*list, delta_));
        QCOMPARE(shownOrder(*list), (QStringList{beta_, delta_, alpha_, gamma_}));
        QCOMPARE(QSettings().value(kPinned).toStringList(), (QStringList{beta_, delta_}));
        QVERIFY(!QSettings().contains(kOrder));

        // Among the others the pins stay.
        dropOn(list.get(), gamma_, before(*list, alpha_));
        QCOMPARE(shownOrder(*list), (QStringList{beta_, delta_, gamma_, alpha_}));
        QCOMPARE(QSettings().value(kPinned).toStringList(), (QStringList{beta_, delta_}));
        // Unpinned, a repository is new to the others: it joins their end.
        list->setRepositoryPinned(beta_, false);
        QCOMPARE(shownOrder(*list), (QStringList{delta_, gamma_, alpha_, beta_}));
    }

    // A window still showing a pin that another one took away must not pin it again.
    void arrangingPinsDoesNotRestoreOneUnpinnedElsewhere() {
        QSettings().setValue(kPinned, QStringList{alpha_, beta_, gamma_});
        const auto first = shown(all());
        const auto second = shown(all());
        first->setRepositoryPinned(alpha_, false);
        dropOn(second.get(), gamma_, before(*second, beta_));
        QCOMPARE(QSettings().value(kPinned).toStringList(), (QStringList{gamma_, beta_}));
        QCOMPARE(shownOrder(*second), (QStringList{gamma_, beta_, alpha_, delta_}));
    }

    void theMenuMovesUpAndDown() {
        const auto list = shown(all());
        QVERIFY(!menuOffers(*list, alpha_, "productRepositoryMoveUpAction"));
        QVERIFY(!menuOffers(*list, gamma_, "productRepositoryMoveDownAction"));
        menuMove(*list, gamma_, "productRepositoryMoveUpAction");
        QCOMPARE(shownOrder(*list), (QStringList{alpha_, beta_, gamma_, delta_}));
        menuMove(*list, alpha_, "productRepositoryMoveDownAction");
        QCOMPARE(shownOrder(*list), (QStringList{beta_, alpha_, gamma_, delta_}));
        QCOMPARE(QSettings().value(kOrder).toStringList(), shownOrder(*list));
    }

    void nothingMovesWhileFilteringAndAClickStillFolds() {
        const auto list = shown(all());
        list->setFilterText(QStringLiteral("a"));
        QVERIFY(!list->canDragRepository(alpha_));
        QVERIFY(!dragOver(list.get(), gamma_, before(*list, alpha_)));
        QVERIFY(!lineShown(*list));
        QVERIFY(!menuOffers(*list, beta_, "productRepositoryMoveUpAction"));
        list->setFilterText({});
        QVERIFY(list->canDragRepository(alpha_));

        auto* header = headerOf(*list, alpha_);
        const bool expanded = header->isExpanded();
        QTest::mouseClick(header, Qt::LeftButton, Qt::NoModifier, header->nameRect().center());
        QCOMPARE(headerOf(*list, alpha_)->isExpanded(), !expanded);

        // Leaving, as Escape does, takes the line away and changes nothing.
        QVERIFY(dragOver(list.get(), gamma_, before(*list, alpha_)));
        QVERIFY(lineShown(*list));
        QDragLeaveEvent leave;
        QCoreApplication::sendEvent(list.get(), &leave);
        QVERIFY(!lineShown(*list));
        QCOMPARE(shownOrder(*list), (QStringList{alpha_, beta_, delta_, gamma_}));
    }

    // A team's folder takes conversations; a repository dragged over it goes to the list.
    void aRepositoryDropsOverATeamFolder() {
        auto repositories = all();
        repositories[0].teams = {{.id = QStringLiteral("1"),
                                  .name = QStringLiteral("Go"),
                                  .members = {conversation(QStringLiteral("lead"), 5)}}};
        const auto list = shown(repositories);
        auto* folder = list->findChild<QWidget*>(QStringLiteral("productTeamFolder"));
        QVERIFY(folder);
        dropOn(folder, gamma_, {4, 2});
        QCOMPARE(shownOrder(*list), (QStringList{gamma_, alpha_, beta_, delta_}));
        QVERIFY(!folder->property("dropping").toBool());
    }

    void aDragNearTheEdgeScrollsALongList() {
        QScrollArea area;
        area.setFrameShape(QFrame::NoFrame);
        area.setWidgetResizable(true);
        auto* list = new SidebarRepositoryList;
        area.setWidget(list);
        area.resize(260, 90);
        list->setRepositories(all());
        area.show();
        QVERIFY(QTest::qWaitForWindowExposed(&area));
        QVERIFY(area.verticalScrollBar()->maximum() > 0);
        dragOver(list, alpha_, {20, area.viewport()->height() - 2});
        QTRY_COMPARE(area.verticalScrollBar()->value(), area.verticalScrollBar()->maximum());
        QVERIFY(lineShown(*list));
        dragOver(list, alpha_, {20, area.verticalScrollBar()->value() + 2});
        QTRY_COMPARE(area.verticalScrollBar()->value(), 0);
    }

    // FAIFOCODE_REPOSITORY_DRAG_SHOTS saves the sidebar during a drag, light and dark.
    void theDropLineShowsInLightAndDark() {
        const QString shots = qEnvironmentVariable("FAIFOCODE_REPOSITORY_DRAG_SHOTS");
        faifocode::ThemeManager theme(*qApp);
        for (const bool dark : {false, true}) {
            theme.setMode(dark ? faifocode::ThemeManager::Mode::Dark
                               : faifocode::ThemeManager::Mode::Light);
            faifocode::ActivityBar bar;
            bar.applyZoom();
            bar.resize(faifocode::ActivityBar::kWidth, 600);
            bar.setRepositories(all());
            bar.show();
            QVERIFY(QTest::qWaitForWindowExposed(&bar));
            auto* list = bar.repositoryList();
            QVERIFY(dragOver(list, gamma_, before(*list, beta_)));
            QVERIFY(lineShown(*list));
            if (!shots.isEmpty()) {
                QDir().mkpath(shots);
                QVERIFY(bar.grab().save(QDir(shots).filePath(
                    dark ? QStringLiteral("drag-dark.png") : QStringLiteral("drag-light.png"))));
            }
        }
    }
};

QTEST_MAIN(SidebarRepositoryMoveTest)
#include "SidebarRepositoryMoveTest.moc"
