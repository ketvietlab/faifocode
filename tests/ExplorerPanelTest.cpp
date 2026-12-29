#include "workspace/ExplorerPanel.h"
#include "FaifoAppearance.h"
#include "FaifoAvatar.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoProfile.h"
#include "FaifoSidebarTree.h"
#include "FaifoTokens.h"
#include "SidebarDestinations.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"
#include "workspace/AttentionBell.h"
#include "workspace/SymbolIcons.h"

#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"
#include "ui/TypeScale.h"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMetaObject>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest>

#include <algorithm>

class ExplorerPanelTest final : public QObject {
    Q_OBJECT

  private slots:
    void loadsOnlyAfterReceivingARoot();
    void opensFilesFromTheTree();
    void togglesFoldersFromTheTree();
    void switchesActivityModes();
    void countsWaitingBesideTheBell();
    void bellOutweighsItsCount();
    void bellAnswersTheKeyboardAndKeepsFocus();
    void bellFitsTheNarrowestSidebar();
    void identityNamesTheSignedInAccount();
    void collapsesAndPreviewsRepositoryConversations();
    void conversationStatusMarksUnreadCompletionAndRotatesWorkingIcon();
    void runningAgentTurnNamesItsSender();
    void ordersRepositoryConversationsByLatestTurnAcrossWorktrees();
    void ordersRepositoriesByNameRegardlessOfConversationActivity();
    void scalesSidebarTypeWithInterfaceZoom();
    void drawsNoTagsAndUsesAuthoritativeStorageWarning();
};

void ExplorerPanelTest::loadsOnlyAfterReceivingARoot() {
    faifocode::ExplorerPanel explorer;
    QCOMPARE(explorer.rootPath(), QString());

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(QDir(directory.path()).mkdir(QStringLiteral("nested")));
    QFile file(directory.filePath(QStringLiteral("readme.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("FaifoCode"), 9);
    file.close();

    explorer.setRootPath(directory.path());
    QCOMPARE(explorer.rootPath(), directory.path());
    QCOMPARE(explorer.findChild<QWidget*>(QStringLiteral("explorerRoot"))->toolTip(),
             QDir::toNativeSeparators(directory.path()));

    auto* tree = explorer.findChild<QTreeView*>(QStringLiteral("explorerTree"));
    QVERIFY(tree != nullptr);
    auto* model = qobject_cast<QFileSystemModel*>(tree->model());
    QVERIFY(model != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount(tree->rootIndex()) >= 2, 3000);
    QVERIFY(model->index(file.fileName()).isValid());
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

void ExplorerPanelTest::identityNamesTheSignedInAccount() {
    faifocode::ActivityBar bar;
    auto* identity = bar.findChild<QToolButton*>(QStringLiteral("productIdentityButton"));
    auto* name = bar.findChild<QLabel*>(QStringLiteral("productIdentityName"));
    auto* subtitle = bar.findChild<QLabel*>(QStringLiteral("productIdentitySubtitle"));
    auto* avatar = bar.findChild<faifo::Avatar*>(QStringLiteral("productIdentityAvatar"));
    QVERIFY(identity && name && subtitle && avatar);
    QCOMPARE(name->text(), QStringLiteral("FaifoCode"));
    QCOMPARE(subtitle->text(), QStringLiteral("Personal workspace"));
    QCOMPARE(avatar->initials(), QStringLiteral("KP"));
    // The button draws no text of its own: a QToolButton would centre it.
    QVERIFY(identity->text().isEmpty());
    // remote.status names the account (ADR 0109); the name is plain text.
    bar.setAccount(QStringLiteral("Minh & Lan"));
    QCOMPARE(name->text(), QStringLiteral("Minh & Lan"));
    QCOMPARE(name->textFormat(), Qt::PlainText);
    QCOMPARE(identity->accessibleName(), QStringLiteral("Minh & Lan Personal workspace"));
    QCOMPARE(avatar->initials(), faifo::Avatar::initialsOf(QStringLiteral("Minh & Lan")));
    bar.setAccount(QStringLiteral("Minh Tran"));
    QCOMPARE(avatar->initials(), QStringLiteral("MT"));
    QCOMPARE(identity->toolTip(), QStringLiteral("Minh Tran"));
    // Both lines start after the avatar, as in the mock, not centred in the button.
    bar.resize(faifocode::ActivityBar::kWidth, 600);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    QTRY_VERIFY(name->width() > 0);
    QVERIFY(name->x() > avatar->geometry().right());
    QCOMPARE(subtitle->x(), name->x());
    QVERIFY(name->x() - avatar->geometry().right() < 16);
    // A long name ends in "…" inside the button and never widens the sidebar.
    const QString longName(60, QLatin1Char('W'));
    bar.setAccount(longName);
    QVERIFY2(name->text().endsWith(QChar(0x2026)), qPrintable(name->text()));
    QVERIFY(name->fontMetrics().horizontalAdvance(name->text()) <= name->width());
    QCOMPARE(identity->toolTip(), longName);
    // The default width, or what the top band needs where that is more.
    QCOMPARE(bar.width(), qMax(faifocode::ActivityBar::kWidth, bar.narrowestSidebarWidth()));
    // So does the second line, where wider fonts or a narrower sidebar leave it too little room.
    QFont large = subtitle->font();
    large.setPixelSize(large.pixelSize() * 2);
    subtitle->setFont(large);
    QTRY_VERIFY2(subtitle->text().endsWith(QChar(0x2026)), qPrintable(subtitle->text()));
    QVERIFY2(subtitle->fontMetrics().horizontalAdvance(subtitle->text()) <= subtitle->width(),
             qPrintable(QStringLiteral("%1 is %2 px in %3")
                            .arg(subtitle->text())
                            .arg(subtitle->fontMetrics().horizontalAdvance(subtitle->text()))
                            .arg(subtitle->width())));
    QVERIFY(identity->accessibleName().endsWith(QStringLiteral(" Personal workspace")));
    // Signing out returns to the product name.
    bar.setAccount({});
    QCOMPARE(name->text(), QStringLiteral("FaifoCode"));
    QCOMPARE(avatar->initials(), QStringLiteral("KP"));
}

void ExplorerPanelTest::switchesActivityModes() {
    faifocode::ActivityBar bar;
    QSignalSpy requested(&bar, &faifocode::ActivityBar::modeRequested);
    QVERIFY(bar.findChild<QToolButton*>(QStringLiteral("atlasActivityButton")) == nullptr);
    // Files and changes left the sidebar for the View menu; Connections is beside the account.
    for (const char* removed : {"agentWorkspaceActivityButton", "explorerActivityButton",
                                "sourceControlActivityButton", "remoteActivityButton"})
        QVERIFY(bar.findChild<QAbstractButton*>(QString::fromLatin1(removed)) == nullptr);
    auto* connections = sidebar_destinations::connectionsButton(bar);
    QVERIFY(connections != nullptr);
    // Signed out, as here, it is there all the same.
    QVERIFY(!connections->isHidden());
    QCOMPARE(connections->accessibleName(), QStringLiteral("Connections"));
    QCOMPARE(connections->toolTip(), QStringLiteral("Connections"));
    QCOMPARE(connections->focusPolicy(), Qt::TabFocus);
    QVERIFY(!connections->isChecked());

    QSignalSpy closeRequested(&bar, &faifocode::ActivityBar::connectionsCloseRequested);
    auto* menu = bar.findChild<QMenu*>(QStringLiteral("productUserMenu"));
    QVERIFY(menu);
    QVERIFY(sidebar_destinations::openConnections(bar));
    QVERIFY(!menu->isVisible());
    QCOMPARE(bar.mode(), faifocode::ActivityBar::Mode::Remote);
    QVERIFY(connections->isChecked());
    QCOMPARE(requested.count(), 1);
    QCOMPARE(requested.last().first().value<faifocode::ActivityBar::Mode>(),
             faifocode::ActivityBar::Mode::Remote);
    // A click on the lit button asks to leave; the page's own state puts it out.
    connections->click();
    QCOMPARE(closeRequested.count(), 1);
    QCOMPARE(requested.count(), 1);
    QVERIFY(connections->isChecked());

    // The shell's mode moves the light without asking again.
    for (const auto mode :
         {faifocode::ActivityBar::Mode::SourceControl, faifocode::ActivityBar::Mode::AgentWorkspace,
          faifocode::ActivityBar::Mode::Atlas, faifocode::ActivityBar::Mode::Settings}) {
        bar.setMode(mode);
        QVERIFY(!connections->isChecked());
    }
    bar.setMode(faifocode::ActivityBar::Mode::Remote);
    QVERIFY(connections->isChecked());
    QCOMPARE(requested.count(), 1);

    // Under Attention it is out, and a click opens Connections again rather than leaving it.
    bar.setAttentionShown(true);
    QVERIFY(!connections->isChecked());
    connections->click();
    QCOMPARE(requested.count(), 2);
    QCOMPARE(closeRequested.count(), 1);
    bar.setAttentionShown(false);

    // The keyboard does what a click does.
    for (const Qt::Key key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Enter})
        QTest::keyClick(connections, key);
    QCOMPARE(closeRequested.count(), 4);

    // Repository > conversation; each conversation names the worktree it runs in.
    const QVariantList conversations = {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("thread-1")},
                    {QStringLiteral("title"), QStringLiteral("Refine navigation")},
                    {QStringLiteral("status"), QStringLiteral("Completed")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("selected"), true},
                    {QStringLiteral("lastTurnStartedAt"), 20},
                    {QStringLiteral("path"), QStringLiteral("/repo/develop")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("thread-2")},
                    {QStringLiteral("title"), QStringLiteral("Review startup")},
                    {QStringLiteral("status"), QStringLiteral("Reasoning")},
                    {QStringLiteral("running"), true},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("lastTurnStartedAt"), 10},
                    {QStringLiteral("path"), QStringLiteral("/repo/feature")}}};
    QSignalSpy conversationRequested(&bar, &faifocode::ActivityBar::conversationRequested);
    QSignalSpy conversationMenuRequested(&bar,
                                         &faifocode::ActivityBar::conversationContextMenuRequested);
    QSignalSpy repositoryActivation(&bar, &faifocode::ActivityBar::repositoryActivationRequested);
    QSignalSpy newConversation(&bar, &faifocode::ActivityBar::newConversationRequested);
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, conversations},
                         {QStringLiteral("/other"), QStringLiteral("other"), false, {}}});
    QVERIFY(bar.findChildren<QToolButton*>(QStringLiteral("productWorktreeButton")).isEmpty());
    const auto groups =
        bar.findChildren<QAbstractButton*>(QStringLiteral("productRepositoryGroupButton"));
    QCOMPARE(groups.size(), 2);
    QCOMPARE(groups.at(0)->accessibleName(), QStringLiteral("other"));
    QCOMPARE(groups.at(1)->accessibleName(), QStringLiteral("repo"));
    QVERIFY(groups.at(1)->property("activeRepository").toBool());
    const auto rows =
        bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton"));
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0)->height(), rows.at(0)->sizeHint().height());
    QVERIFY(rows.at(0)->isChecked());
    QVERIFY(!rows.at(1)->isChecked());
    // The state in words, then the worktree.
    QVERIFY(rows.at(0)->accessibleDescription().startsWith(QStringLiteral("Completed")));
    QCOMPARE(rows.at(1)->accessibleDescription(), QStringLiteral("Working, feature"));
    QCOMPARE(rows.at(1)->toolTip(), QStringLiteral("Review startup\nWorking\nfeature"));

    rows.at(1)->click();
    QCOMPARE(conversationRequested.count(), 1);
    QCOMPARE(conversationRequested.constFirst().at(0).toString(), QStringLiteral("/repo/feature"));
    QCOMPARE(conversationRequested.constFirst().at(1).toString(), QStringLiteral("thread-2"));
    QVERIFY(!rows.at(1)->isChecked());
    QCOMPARE(rows.at(0)->contextMenuPolicy(), Qt::CustomContextMenu);
    QVERIFY(QMetaObject::invokeMethod(rows.at(0), "customContextMenuRequested",
                                      Q_ARG(QPoint, QPoint(4, 4))));
    QCOMPARE(conversationMenuRequested.count(), 1);
    QCOMPARE(conversationMenuRequested.constFirst().at(0).toString(),
             QStringLiteral("/repo/develop"));
    QCOMPARE(conversationMenuRequested.constFirst().at(1).toString(), QStringLiteral("thread-1"));

    // Repositories without conversations open their folder; there is no collapse icon.
    QVERIFY(bar.findChildren<QLabel*>(QStringLiteral("productRepositoryCollapsedIcon")).isEmpty());
    groups.at(0)->click();
    QCOMPARE(repositoryActivation.count(), 1);
    QCOMPARE(repositoryActivation.constFirst().constFirst().toString(), QStringLiteral("/other"));

    // Every repository offers a new conversation on hover and names itself in the request.
    const auto create =
        bar.findChildren<QAbstractButton*>(QStringLiteral("productNewConversationButton"));
    QCOMPARE(create.size(), 2);
    QVERIFY(create.constFirst()->isHidden());
    create.at(0)->click();
    QCOMPARE(newConversation.count(), 1);
    QCOMPARE(newConversation.constFirst().constFirst().toString(), QStringLiteral("/other"));

    // Double-clicking a conversation asks to rename that conversation in its own worktree.
    QSignalSpy renameRequested(&bar, &faifocode::ActivityBar::conversationRenameRequested);
    QTest::mouseDClick(rows.at(1), Qt::LeftButton);
    QCOMPARE(renameRequested.count(), 1);
    QCOMPARE(renameRequested.constFirst().at(0).toString(), QStringLiteral("/repo/feature"));
    QCOMPARE(renameRequested.constFirst().at(1).toString(), QStringLiteral("thread-2"));

    // Quota is gone from the sidebar; Settings lives in the user menu.
    QVERIFY(bar.findChild<QProgressBar*>(QStringLiteral("productQuotaProgress")) == nullptr);
    QVERIFY(bar.findChild<QToolButton*>(QStringLiteral("productSettingsButton")) == nullptr);
    QSignalSpy settingsRequested(&bar, &faifocode::ActivityBar::settingsRequested);
    auto* settingsAction = bar.findChild<QAction*>(QStringLiteral("productSettingsAction"));
    QVERIFY(settingsAction);
    settingsAction->trigger();
    QCOMPARE(settingsRequested.count(), 1);

    // The sidebar is resizable within its bounds.
    QSignalSpy widthChanged(&bar, &faifocode::ActivityBar::sidebarWidthChanged);
    bar.setSidebarWidth(1000);
    QCOMPARE(bar.width(), faifocode::ActivityBar::kMaxWidth);
    bar.setSidebarWidth(10);
    QCOMPARE(bar.width(), qMax(faifocode::ActivityBar::kMinWidth, bar.narrowestSidebarWidth()));
    QCOMPARE(widthChanged.count(), 2);

    // Interface zoom scales the shown width and keeps the unscaled choice.
    // A width with room to spare, so what the top band needs does not decide what is shown.
    const int roomy = 300;
    faifocode::ThemeManager theme(*qApp);
    bar.setSidebarWidth(roomy);
    widthChanged.clear();
    const int large = 125;
    bar.applyZoom(large);
    const int scaled = faifocode::InterfaceZoomMetrics::geometry(roomy, large);
    QVERIFY(scaled > roomy);
    QCOMPARE(bar.width(), scaled);
    QCOMPARE(bar.sidebarWidth(), roomy);
    QCOMPARE(widthChanged.count(), 1);
    QCOMPARE(widthChanged.last().first().toInt(), scaled);
    bar.applyZoom(faifocode::InterfaceZoomMetrics::defaultPercent);
    QCOMPARE(bar.width(), roomy);

    // In a window narrower than 1600 points the sidebar gives up 15% and keeps the chosen width;
    // from 1600 it shows all of it.
    QWidget window;
    window.resize(1200, 700);
    auto* hosted = new faifocode::ActivityBar(&window);
    hosted->setSidebarWidth(roomy);
    const int narrowWidth = qRound(roomy * faifocode::ActivityBar::kNarrowFactor);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_COMPARE(hosted->width(), narrowWidth);
    QCOMPARE(hosted->widthFactor(), faifocode::ActivityBar::kNarrowFactor);
    window.resize(faifocode::ActivityBar::kWideWindow, 700);
    QTRY_COMPARE(hosted->width(), roomy);
    QCOMPARE(hosted->sidebarWidth(), roomy);
    window.resize(1200, 700);
    QTRY_COMPARE(hosted->width(), narrowWidth);
    // Never so narrow that the bell runs under the toggle.
    hosted->setSidebarWidth(faifocode::ActivityBar::kMinWidth);
    auto* toggle = hosted->titleBand()->sidebarToggle();
    auto* bell = hosted->findChild<faifocode::AttentionBell*>();
    QVERIFY(bell);
    QTRY_COMPARE(bell->size(), bell->sizeHint());
    QVERIFY(bell->mapTo(hosted, QPoint()).x() >=
            toggle->mapTo(hosted, QPoint(toggle->width(), 0)).x() + 4);
    QCOMPARE(hosted->width(),
             std::max({qRound(faifocode::ActivityBar::kMinWidth * 0.85),
                       qRound(hosted->titleBand()->toggleRight()) + 10 + bell->widestWidth(),
                       hosted->layout()->minimumSize().width()}));
}

void ExplorerPanelTest::countsWaitingBesideTheBell() {
    faifocode::ActivityBar bar;
    auto* bell = bar.findChild<faifocode::AttentionBell*>(QStringLiteral("sidebarAttention"));
    QVERIFY(bell);
    QVERIFY(bell->parentWidget() == bar.titleBand());
    const QList<QPair<int, QString>> counts = {{0, QString()}, {1, "1"},     {87, "87"},
                                               {99, "99"},     {100, "99+"}, {1234, "99+"},
                                               {0, QString()}};
    for (const auto& [total, shown] : counts) {
        bar.setAttention(total);
        QCOMPARE(bell->text(), shown);
        const QString said = total == 0   ? QStringLiteral("Nothing waits for you")
                             : total == 1 ? QStringLiteral("1 waiting for you")
                                          : QStringLiteral("%1 waiting for you").arg(total);
        QCOMPARE(bell->accessibleDescription(), said);
        QCOMPARE(bell->toolTip(), QStringLiteral("Attention: ") + said);
        QCOMPARE(bell->accessibleName(), QStringLiteral("Attention"));
        QCOMPARE(bell->size(), bell->sizeHint());
        QVERIFY(bell->width() <= bell->widestWidth());
    }

    // The number stands in a chip filled with the accent, lit bell or not; zero has none.
    const auto reset =
        qScopeGuard([] { faifo::Appearance::instance().setMode(faifo::Appearance::Mode::System); });
    for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
        faifo::Appearance::instance().setMode(mode);
        const QColor accent =
            faifo::Tokens::color(u"accent", faifo::Appearance::instance().theme());
        const auto filled = [bell, accent] {
            const QImage image = bell->grab().toImage();
            int pixels = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    pixels += image.pixelColor(x, y) == accent ? 1 : 0;
            return pixels;
        };
        for (const bool lit : {false, true}) {
            bar.setAttentionShown(lit);
            bar.setAttention(0);
            QCOMPARE(filled(), 0);
            bar.setAttention(87);
            QVERIFY(filled() > 100);
        }
        bar.setAttentionShown(false);
    }
}

void ExplorerPanelTest::bellOutweighsItsCount() {
    const auto reset = qScopeGuard([] {
        faifo::Appearance::instance().setZoom(1.0);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::System);
    });
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    faifocode::AttentionBell bell;
    for (const int zoom : {80, 90, 100, 125, 150, 200}) {
        const qreal factor = faifocode::InterfaceZoomMetrics::factor(zoom);
        faifo::Appearance::instance().setZoom(factor);
        QCOMPARE(bell.recipe().iconSize, 18);
        QCOMPARE(bell.recipe().fontPixels, 10);
        const auto theme = faifo::Appearance::instance().theme();
        const QColor accent = faifo::Tokens::color(u"accent", theme);
        for (const int count : {1, 12, 100}) {
            bell.setCount(count);
            bell.resize(bell.sizeHint());
            const QImage image = bell.grab().toImage();
            const qreal ratio = image.devicePixelRatio();
            QRect chip;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) == accent)
                        chip |= QRect(x, y, 1, 1);
            const QByteArray at = QStringLiteral("zoom %1, count %2, chip %3x%4")
                                      .arg(zoom)
                                      .arg(count)
                                      .arg(chip.width())
                                      .arg(chip.height())
                                      .toUtf8();
            const qreal height = qRound(faifo::Appearance::scale(15, factor)) * ratio;
            QVERIFY2(qAbs(chip.height() - height) <= 2, at.constData());
            if (count == 1)
                QVERIFY2(qAbs(chip.width() - chip.height()) <= 2, at.constData());
            else
                QVERIFY2(chip.width() > chip.height(), at.constData());
            // Whole, beside the bell and not over it.
            const qreal icon = qRound(faifo::Appearance::scale(18, factor)) * ratio;
            const qreal gap = faifo::Appearance::scale(4, factor) * ratio;
            QVERIFY2(chip.right() < image.width() - 1, at.constData());
            QVERIFY2(chip.left() >= icon + gap, at.constData());
            // The bell drawn, not only its box, is larger than the 16 px one it replaces.
            const QColor page = image.pixelColor(1, image.height() / 2);
            const auto inkOf = [page](const QImage& drawn, int right) {
                QRect ink;
                for (int y = 0; y < drawn.height(); ++y)
                    for (int x = 0; x < right; ++x)
                        if (qAbs(drawn.pixelColor(x, y).lightness() - page.lightness()) > 40)
                            ink |= QRect(x, y, 1, 1);
                return ink;
            };
            const int former = qRound(faifo::Appearance::scale(16, factor));
            QImage reference(image.size(), image.format());
            reference.setDevicePixelRatio(ratio);
            reference.fill(page);
            QPainter(&reference)
                .drawPixmap(QPointF(1, 1),
                            faifo::Icons::pixmap(u"bell", former, ratio, bell.recipe().text));
            const QRect drawn = inkOf(image, chip.left() - 1);
            const QRect before = inkOf(reference, reference.width());
            qInfo() << at << "bell ink" << drawn.size() << "at 16 px" << before.size();
            if (zoom >= 100) {
                QVERIFY2(drawn.width() > before.width(), at.constData());
                QVERIFY2(drawn.height() > before.height(), at.constData());
            }
            // The digits stand in the middle of the chip.
            QRect digits;
            const QColor ink = faifo::Tokens::color(u"on-accent", theme);
            const QRectF inside = QRectF(chip).adjusted(2, 2, -2, -2);
            QPainterPath pill; // The round ends leave the page, as light as the ink, outside.
            pill.addRoundedRect(inside, inside.height() / 2, inside.height() / 2);
            for (int y = chip.top(); y <= chip.bottom(); ++y)
                for (int x = chip.left(); x <= chip.right(); ++x)
                    if (pill.contains(QPointF(x + 0.5, y + 0.5)) &&
                        qAbs(image.pixelColor(x, y).lightness() - ink.lightness()) < 40)
                        digits |= QRect(x, y, 1, 1);
            QVERIFY2(!digits.isNull(), at.constData());
            QVERIFY2(qAbs(digits.center().y() - chip.center().y()) <= 1.5 * ratio, at.constData());
            QVERIFY2(qAbs(digits.center().x() - chip.center().x()) <= 1.5 * ratio, at.constData());
        }
    }
}

void ExplorerPanelTest::bellAnswersTheKeyboardAndKeepsFocus() {
    QWidget window;
    window.resize(900, 600);
    auto* bar = new faifocode::ActivityBar(&window);
    auto* typing = new QLineEdit(&window);
    typing->move(400, 100);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto* bell = bar->findChild<faifocode::AttentionBell*>();
    QVERIFY(bell);
    QCOMPARE(bell->focusPolicy(), Qt::TabFocus);
    QSignalSpy requested(bar, &faifocode::ActivityBar::attentionRequested);
    typing->setFocus();
    QTest::mouseClick(bell, Qt::LeftButton);
    QCOMPARE(requested.count(), 1);
    QCOMPARE(window.focusWidget(), typing);
    // The page, not the click, lights it.
    QVERIFY(!bell->isChecked());

    bell->setFocus(Qt::TabFocusReason);
    for (const Qt::Key key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Enter})
        QTest::keyClick(bell, key);
    QCOMPARE(requested.count(), 4);
    QVERIFY(!bell->isChecked());

    auto* connections = sidebar_destinations::connectionsButton(*bar);
    QVERIFY(connections);
    bar->setMode(faifocode::ActivityBar::Mode::Remote);
    bar->setAttentionShown(true);
    QVERIFY(bell->isChecked() && !connections->isChecked());
    bar->setAttentionShown(false);
    QVERIFY(!bell->isChecked() && connections->isChecked());
}

void ExplorerPanelTest::bellFitsTheNarrowestSidebar() {
    // A drag saves the width: into a folder of this test's, never the machine's own settings.
    QTemporaryDir settings;
    QVERIFY(settings.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    const auto reset = qScopeGuard([] {
        faifocode::TitleBand::setWindowButtonsRight(0);
        faifo::Appearance::instance().setZoom(1.0);
    });
    // Without and with the macOS window buttons, which full screen hides again.
    for (const qreal buttons : {0.0, 70.0}) {
        faifocode::TitleBand::setWindowButtonsRight(buttons);
        QWidget window;
        window.resize(1200, 700);
        auto* bar = new faifocode::ActivityBar(&window);
        bar->setSidebarWidth(faifocode::ActivityBar::kMinWidth);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // As tall as its window, as in the app: at 200% the column needs more than it starts with.
        bar->resize(bar->width(), window.height());
        auto* bell = bar->findChild<faifocode::AttentionBell*>();
        auto* toggle = bar->titleBand()->sidebarToggle();
        auto* connections = sidebar_destinations::connectionsButton(*bar);
        auto* identity = bar->findChild<QToolButton*>(QStringLiteral("productIdentityButton"));
        auto* name = bar->findChild<QLabel*>(QStringLiteral("productIdentityName"));
        QVERIFY(connections && identity && name);
        bar->setAccount(QStringLiteral("An account name far longer than the row"));
        // A saved width the band does not fit is shown wider, and a drag starts from what is
        // shown: no part of it does nothing, and it stops where the band needs.
        const int narrowest = bar->narrowestSidebarWidth();
        QVERIFY(narrowest >= faifocode::ActivityBar::kMinWidth);
        // The window is narrower than 1600 points, so the saved width shows at 85%.
        const auto shownAs = [bar](int saved) { return qRound(saved * bar->widthFactor()); };
        QVERIFY(qAbs(bar->width() - shownAs(narrowest)) <= 1);
        auto* handle = bar->findChild<QWidget*>(QStringLiteral("productSidebarResizeHandle"));
        QVERIFY(handle);
        const auto pointer = [handle](QEvent::Type type, int x, Qt::MouseButtons held) {
            QMouseEvent event(type, QPointF(1, 1), QPointF(x, 1),
                              type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, held,
                              Qt::NoModifier);
            QCoreApplication::sendEvent(handle, &event);
        };
        const int before = bar->width();
        pointer(QEvent::MouseButtonPress, 500, Qt::LeftButton);
        pointer(QEvent::MouseMove, 520, Qt::LeftButton);
        QVERIFY(qAbs(bar->width() - (before + 20)) <= 1);
        pointer(QEvent::MouseMove, 200, Qt::LeftButton);
        QVERIFY(qAbs(bar->width() - before) <= 1);
        pointer(QEvent::MouseButtonRelease, 200, Qt::NoButton);
        QVERIFY(bar->sidebarWidth() >= narrowest);
        // What the band costs, for the record; a little over the default without window buttons.
        qInfo() << "narrowest sidebar at 100%, window buttons end" << buttons << "->" << before
                << "bell" << bell->widestWidth();
        if (buttons == 0.0)
            QVERIFY(before <= 210);
        for (const int zoom : {80, 90, 100, 125, 150, 200}) {
            faifo::Appearance::instance().setZoom(faifocode::InterfaceZoomMetrics::factor(zoom));
            bar->applyZoom(zoom);
            for (const bool shown : {true, false}) {
                bar->titleBand()->setWindowButtonsShown(shown);
                bar->setAttention(0);
                QCoreApplication::processEvents();
                const int width = bar->width();
                bar->setAttention(100);
                QCoreApplication::processEvents();
                QCOMPARE(bar->width(), width);
                QCOMPARE(bell->size(), bell->sizeHint());
                const int bellLeft = bell->mapTo(bar, QPoint()).x();
                QVERIFY(bellLeft + bell->width() <= bar->width());
                QVERIFY(bellLeft >= toggle->mapTo(bar, QPoint(toggle->width(), 0)).x());
                // The account row: the name elided, Connections whole beside it.
                QTRY_COMPARE(connections->size(), connections->sizeHint());
                QVERIFY(connections->mapTo(bar, QPoint(connections->width(), 0)).x() <=
                        bar->width());
                QVERIFY(identity->mapTo(bar, QPoint(identity->width(), 0)).x() <=
                        connections->mapTo(bar, QPoint()).x());
                QVERIFY2(name->text().endsWith(QChar(0x2026)), qPrintable(name->text()));
                QVERIFY(name->fontMetrics().horizontalAdvance(name->text()) <= name->width());
            }
        }
        // The interface zoom is the process's: the tests that follow start at 100%.
        faifo::Appearance::instance().setZoom(1.0);
        bar->applyZoom(faifocode::InterfaceZoomMetrics::defaultPercent);
    }
}

void ExplorerPanelTest::collapsesAndPreviewsRepositoryConversations() {
    QTemporaryDir settings;
    QVERIFY(settings.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

    QVariantList conversations;
    for (int index = 0; index < 9; ++index) {
        conversations.append(QVariantMap{{"id", QStringLiteral("thread-%1").arg(index)},
                                         {"title", QStringLiteral("Conversation %1").arg(index)},
                                         {"status", QStringLiteral("Completed")},
                                         {"started", true},
                                         {"selected", index == 6},
                                         {"running", index == 5},
                                         {"lastTurnStartedAt", 100 - index},
                                         {"path", QStringLiteral("/repo/develop")}});
    }
    faifocode::ActivityBar bar;
    const auto present = [&bar](const QVariantList& listed) {
        bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, listed},
                             {QStringLiteral("/other"), QStringLiteral("other"), false, {}}});
    };
    present(conversations);
    // The five newest, then the running and the selected conversation further down, are built
    // until "Show 2 more" adds the rest. Those two are added: they never take one of the five.
    QCOMPARE(bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton")).size(),
             7);
    const auto visibleIds = [&bar] {
        QSet<QString> ids;
        for (auto* row :
             bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton"))) {
            if (row->isVisibleTo(&bar))
                ids.insert(row->property("conversationId").toString());
        }
        return ids;
    };
    QSet<QString> shown;
    for (int index = 0; index < 7; ++index)
        shown.insert(QStringLiteral("thread-%1").arg(index));
    QCOMPARE(visibleIds(), shown);

    // Opening another conversation moves no row: the one left keeps its place, the five stay.
    const auto row = [&bar](const QString& id) -> QAbstractButton* {
        for (auto* found :
             bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton")))
            if (found->property("conversationId").toString() == id && found->isVisibleTo(&bar))
                return found;
        return nullptr;
    };
    QPointer<QAbstractButton> fourth = row(QStringLiteral("thread-4"));
    QPointer<QAbstractButton> left = row(QStringLiteral("thread-6"));
    QVERIFY(fourth && left);
    const auto reselect = [&conversations](const QString& id) {
        QVariantList listed;
        for (QVariant value : std::as_const(conversations)) {
            QVariantMap conversation = value.toMap();
            conversation.insert("selected", conversation.value("id").toString() == id);
            listed.append(conversation);
        }
        return listed;
    };
    present(reselect({})); // the switch passes through a refresh with nothing selected
    present(reselect(QStringLiteral("thread-0")));
    QCOMPARE(visibleIds(), shown);
    QCOMPARE(row(QStringLiteral("thread-4")), fourth.data());
    QCOMPARE(row(QStringLiteral("thread-6")), left.data());

    auto* showMore =
        bar.findChild<QAbstractButton*>(QStringLiteral("productShowMoreConversations"));
    QVERIFY(showMore);
    QVERIFY(!showMore->isHidden());
    QCOMPARE(showMore->text(), QStringLiteral("Show 2 more"));
    showMore->click();
    QCOMPARE(visibleIds().size(), 9);
    QVERIFY(showMore->isHidden());

    const auto groups =
        bar.findChildren<QAbstractButton*>(QStringLiteral("productRepositoryGroupButton"));
    QCOMPARE(groups.size(), 2);
    QCOMPARE(groups.at(0)->accessibleName(), QStringLiteral("other"));
    QCOMPARE(groups.at(1)->accessibleName(), QStringLiteral("repo"));
    QSignalSpy activation(&bar, &faifocode::ActivityBar::repositoryActivationRequested);
    groups.at(1)->click();
    QCOMPARE(activation.count(), 0);
    QCOMPARE(visibleIds().size(), 0);
    QVERIFY(groups.at(1)->accessibleDescription().startsWith(QStringLiteral("Collapsed, ")));
    QCOMPARE(QSettings().value(QStringLiteral("sidebar/collapsedRepositories")).toStringList(),
             QStringList{QStringLiteral("/repo")});
    groups.at(1)->click();
    QCOMPARE(activation.count(), 0);
    // Folding ends "Show more"; the conversations opened or running keep their rows.
    QCOMPARE(visibleIds(), shown);
    QVERIFY(groups.at(1)->accessibleDescription().startsWith(QStringLiteral("Expanded, ")));
    groups.at(0)->click();
    QCOMPARE(activation.count(), 1);
    QCOMPARE(activation.constFirst().constFirst().toString(), QStringLiteral("/other"));
}

void ExplorerPanelTest::conversationStatusMarksUnreadCompletionAndRotatesWorkingIcon() {
    faifocode::ActivityBar bar;
    const QVariantList conversations{
        QVariantMap{{QStringLiteral("id"), QStringLiteral("seen")},
                    {QStringLiteral("title"), QStringLiteral("Already read")},
                    {QStringLiteral("status"), QStringLiteral("Completed")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("seen"), true},
                    {QStringLiteral("selected"), true},
                    {QStringLiteral("path"), QStringLiteral("/repo/develop")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("persisted")},
                    {QStringLiteral("title"), QStringLiteral("Read before relaunch")},
                    {QStringLiteral("status"), QStringLiteral("Completed")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("seen"), true},
                    {QStringLiteral("path"), QStringLiteral("/repo/persisted")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("unread")},
                    {QStringLiteral("title"), QStringLiteral("Background result")},
                    {QStringLiteral("status"), QStringLiteral("Completed")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("seen"), false},
                    {QStringLiteral("path"), QStringLiteral("/repo/feature")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("working")},
                    {QStringLiteral("title"), QStringLiteral("In progress")},
                    {QStringLiteral("status"), QStringLiteral("Working")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("running"), true},
                    {QStringLiteral("path"), QStringLiteral("/repo/topic")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("waiting")},
                    {QStringLiteral("title"), QStringLiteral("Awaiting reply")},
                    {QStringLiteral("status"), QStringLiteral("Waiting for your answer…")},
                    {QStringLiteral("started"), true},
                    {QStringLiteral("running"), true},
                    {QStringLiteral("path"), QStringLiteral("/repo/waiting")}}};
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, conversations}});

    const auto rows =
        bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton"));
    const auto statusFor = [&rows](const QString& id) {
        const auto row = std::find_if(rows.cbegin(), rows.cend(), [&id](QAbstractButton* button) {
            return button->property("conversationId").toString() == id;
        });
        return row == rows.cend() ? nullptr : qobject_cast<faifo::SidebarRow*>(*row);
    };
    auto* seen = statusFor(QStringLiteral("seen"));
    auto* persisted = statusFor(QStringLiteral("persisted"));
    auto* unread = statusFor(QStringLiteral("unread"));
    auto* working = statusFor(QStringLiteral("working"));
    auto* waiting = statusFor(QStringLiteral("waiting"));
    QVERIFY(seen);
    QVERIFY(persisted);
    QVERIFY(unread);
    QVERIFY(working);
    QVERIFY(waiting);
    QVERIFY(!seen->property("unread").toBool());
    QVERIFY(!persisted->property("unread").toBool());
    QVERIFY(unread->property("unread").toBool());
    QCOMPARE(working->status(), faifo::ConversationStatus::Working);
    QCOMPARE(waiting->status(), faifo::ConversationStatus::NeedsInput);
    const auto unreadRow = std::find_if(rows.cbegin(), rows.cend(), [](QAbstractButton* button) {
        return button->property("conversationId").toString() == QStringLiteral("unread");
    });
    QVERIFY(unreadRow != rows.cend());
    (*unreadRow)->click();
    QVERIFY(!unread->property("unread").toBool());

    // A later daemon projection can clear the read marker after a background turn.
    QVariantList refreshed = conversations;
    refreshed[2] = QVariantMap{{QStringLiteral("id"), QStringLiteral("unread")},
                               {QStringLiteral("title"), QStringLiteral("Background result")},
                               {QStringLiteral("status"), QStringLiteral("Completed")},
                               {QStringLiteral("started"), true},
                               {QStringLiteral("seen"), false},
                               {QStringLiteral("path"), QStringLiteral("/repo/feature")}};
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, refreshed}});
    QVERIFY(statusFor(QStringLiteral("unread"))->property("unread").toBool());
}

void ExplorerPanelTest::runningAgentTurnNamesItsSender() {
    faifocode::ActivityBar bar;
    QVariantMap woken{{QStringLiteral("id"), QStringLiteral("woken")},
                      {QStringLiteral("title"), QStringLiteral("Sidebar")},
                      {QStringLiteral("number"), QStringLiteral("1093")},
                      {QStringLiteral("agentTurnNumber"), QStringLiteral("4821")},
                      {QStringLiteral("agentTurnTitle"), QStringLiteral("Release checklist")},
                      {QStringLiteral("started"), true},
                      {QStringLiteral("running"), true},
                      {QStringLiteral("path"), QStringLiteral("/repo/sidebar")}};
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, {woken}}});
    const auto row = [&bar] {
        return bar.findChild<QAbstractButton*>(QStringLiteral("productConversationButton"));
    };
    QVERIFY(row());
    auto* conversation = qobject_cast<faifo::SidebarRow*>(row());
    QVERIFY(conversation);
    QCOMPARE(conversation->number(), QStringLiteral("1093"));
    faifocode::ThemeManager theme(*qApp);
    bar.applyZoom();
    bar.resize(bar.width(), 400);
    bar.show();
    const auto capture = qEnvironmentVariable("FAIFOCODE_SIDEBAR_CAPTURE");
    if (!capture.isEmpty())
        QVERIFY(bar.grab().save(capture));
    QVERIFY(conversation->stateText().contains(QStringLiteral("from #4821")));
    QVERIFY(row()->toolTip().contains(QStringLiteral("Message from #4821 · Release checklist")));
    // The label belongs to the running turn; it goes when the turn ends.
    woken.insert(QStringLiteral("running"), false);
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, {woken}}});
    QVERIFY(!qobject_cast<faifo::SidebarRow*>(row())->stateText().contains("from #"));
    QVERIFY(!row()->toolTip().contains(QStringLiteral("#4821")));
}

void ExplorerPanelTest::ordersRepositoryConversationsByLatestTurnAcrossWorktrees() {
    faifocode::ActivityBar bar;
    const auto conversation = [](const QString& id, const QString& path, const qint64 startedAt) {
        return QVariantMap{
            {QStringLiteral("id"), id},        {QStringLiteral("title"), id},
            {QStringLiteral("started"), true}, {QStringLiteral("seen"), true},
            {QStringLiteral("path"), path},    {QStringLiteral("lastTurnStartedAt"), startedAt}};
    };
    const auto order = [&bar] {
        QStringList ids;
        for (auto* row :
             bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton")))
            ids << row->property("conversationId").toString();
        return ids;
    };
    // Projected worktree by worktree; `legacy` has no recorded turn and keeps its place last.
    QVariantList conversations{
        conversation(QStringLiteral("alpha"), QStringLiteral("/repo/a"), 20),
        conversation(QStringLiteral("legacy"), QStringLiteral("/repo/a"), 0),
        conversation(QStringLiteral("beta"), QStringLiteral("/repo/b"), 30),
        conversation(QStringLiteral("gamma"), QStringLiteral("/repo/b"), 10)};
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, conversations}});
    QCOMPARE(order(), (QStringList{QStringLiteral("beta"), QStringLiteral("alpha"),
                                   QStringLiteral("gamma"), QStringLiteral("legacy")}));

    // A new message in `gamma` starts a turn and moves it to the top of the repository.
    conversations[3] = conversation(QStringLiteral("gamma"), QStringLiteral("/repo/b"), 40);
    bar.setRepositories({{QStringLiteral("/repo"), QStringLiteral("repo"), true, conversations}});
    QCOMPARE(order(), (QStringList{QStringLiteral("gamma"), QStringLiteral("beta"),
                                   QStringLiteral("alpha"), QStringLiteral("legacy")}));
}

void ExplorerPanelTest::ordersRepositoriesByNameRegardlessOfConversationActivity() {
    faifocode::ActivityBar bar;
    const auto conversation = [](const QString& id, const QString& title, const qint64 startedAt) {
        return QVariantMap{{QStringLiteral("id"), id},
                           {QStringLiteral("title"), title},
                           {QStringLiteral("started"), true},
                           {QStringLiteral("seen"), true},
                           {QStringLiteral("path"), QStringLiteral("/work/") + id},
                           {QStringLiteral("lastTurnStartedAt"), startedAt}};
    };
    const auto repositoryOrder = [&bar] {
        QStringList paths;
        for (auto* group : bar.findChildren<QWidget*>(QStringLiteral("productRepositoryGroup")))
            paths << group->property("repositoryPath").toString();
        return paths;
    };
    const auto conversationOrder = [&bar] {
        QStringList ids;
        for (auto* row :
             bar.findChildren<QAbstractButton*>(QStringLiteral("productConversationButton")))
            ids << row->property("conversationId").toString();
        return ids;
    };
    // Repository names determine group order even with newer turns or active selection.
    // Conversations still follow recency within each group.
    bar.setRepositories({{QStringLiteral("/work/sample-project"),
                          QStringLiteral("sample-project"),
                          true,
                          {conversation(QStringLiteral("crm"), QStringLiteral("CRM"), 10)}},
                         {QStringLiteral("/work/zeta"), QStringLiteral("zeta"), false, {}},
                         {QStringLiteral("/work/faifocode"),
                          QStringLiteral("FaifoCode"),
                          false,
                          {conversation(QStringLiteral("untitled-b"), QStringLiteral("b draft"), 0),
                           conversation(QStringLiteral("untitled-a"), QStringLiteral("A draft"), 0),
                           conversation(QStringLiteral("sidebar"), QStringLiteral("Sidebar"), 30)}},
                         {QStringLiteral("/work/atlas"), QStringLiteral("atlas"), false, {}}});
    QCOMPARE(repositoryOrder(),
             (QStringList{QStringLiteral("/work/atlas"), QStringLiteral("/work/faifocode"),
                          QStringLiteral("/work/sample-project"), QStringLiteral("/work/zeta")}));
    QCOMPARE(conversationOrder(),
             (QStringList{QStringLiteral("sidebar"), QStringLiteral("untitled-a"),
                          QStringLiteral("untitled-b"), QStringLiteral("crm")}));
}

void ExplorerPanelTest::drawsNoTagsAndUsesAuthoritativeStorageWarning() {
    faifocode::ActivityBar bar;
    bar.resize(260, 680);
    bar.show();
    const QVariantList conversations{
        QVariantMap{{"id", "one"},
                    {"title", "One"},
                    {"tags", QVariantList{QVariantMap{{"label", "UI"}, {"color", "#3377cc"}}}}},
        QVariantMap{{"id", "two"},
                    {"title", "Two"},
                    {"tags", QVariantList{QVariantMap{{"label", "Review"}}}}}};
    bar.setRepositories({{"/synthetic", "Repo", true, conversations}});
    // ADR 0117: no tag filter above the repositories and no user tag on a row, even when the
    // metadata still carries one.
    QVERIFY(!bar.findChild<QWidget*>("sidebarTagFilter"));
    const auto rows = bar.findChildren<faifo::SidebarRow*>("productConversationButton");
    QCOMPARE(rows.size(), 2);
    for (auto* row : rows) {
        QTRY_VERIFY(row->isVisible());
        QVERIFY(!row->accessibleDescription().contains(QStringLiteral("Review")));
    }
    auto* warning = bar.findChild<QWidget*>("sidebarStorageWarning");
    QVERIFY(warning && !warning->isVisible());
    bar.setStorageStatus({{"ok", true},
                          {"status", QVariantMap{{"warning", true},
                                                 {"over_limit", true},
                                                 {"database_page_bytes", 9'000'000'000LL},
                                                 {"limit_bytes", 5'000'000'000LL}}}});
    QVERIFY(warning->isVisible());
    // The mock's banner text; the banner itself opens Settings → Storage.
    auto* banner = warning->findChild<faifo::Banner*>();
    QCOMPARE(banner->title(), QString("Journal is 9.0 GB"));
    QCOMPARE(banner->message(), QString("Over its 5 GB limit"));
    // The banner's text keeps its tone inside the clickable wrapper, as in the mock.
    for (auto* label : banner->findChildren<QLabel*>())
        QCOMPARE(label->palette().color(label->foregroundRole()),
                 label->palette().color(QPalette::WindowText));
    QSignalSpy opened(&bar, &faifocode::ActivityBar::settingsSectionRequested);
    QTest::mouseClick(warning->findChild<QAbstractButton*>("sidebarStorageSettings"),
                      Qt::LeftButton);
    QCOMPARE(opened.size(), 1);
    QCOMPARE(opened.first().first().toString(), QString("storage"));
    const auto capture = qEnvironmentVariable("FAIFOCODE_STORAGE_SIDEBAR_CAPTURE");
    if (!capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(bar.grab().save(capture));
    }
    bar.setStorageStatus({{"ok", false}, {"status", QVariantMap{{"warning", true}}}});
    QVERIFY(!warning->isVisible());
    bar.setStorageStatus({{"ok", true}, {"status", QVariantMap{{"warning", false}}}});
    QVERIFY(!warning->isVisible());
    // Under 5 GB free on the disk warns on its own.
    bar.setStorageStatus(
        {{"ok", true},
         {"status", QVariantMap{{"warning", false},
                                {"low_disk", true},
                                {"filesystem_available_bytes", 3'200'000'000LL}}}});
    QVERIFY(warning->isVisible());
    QCOMPARE(banner->title(), QString("Disk space is low"));
    QCOMPARE(banner->message(), QString("3.2 GB free · journal writes may fail"));
    bar.setStorageStatus({{"ok", true},
                          {"status", QVariantMap{{"warning", true},
                                                 {"database_page_bytes", 4'100'000'000LL},
                                                 {"limit_bytes", 5'000'000'000LL}}}});
    QCOMPARE(banner->message(), QString("Near its 5 GB limit"));
}

void ExplorerPanelTest::scalesSidebarTypeWithInterfaceZoom() {
    const auto& profile = faifo::Profile::current();
    QCOMPARE(faifocode::TypeScale::pixels(faifocode::TypeStep::Body, 100),
             qRound(profile.buttonFontPixels));
    QCOMPARE(faifocode::TypeScale::pixels(faifocode::TypeStep::Body, 125),
             faifocode::InterfaceZoomMetrics::scale(qRound(profile.buttonFontPixels), 125));
    QCOMPARE(faifocode::TypeScale::pixels(faifocode::TypeStep::Reading, 125),
             faifocode::InterfaceZoomMetrics::scale(qRound(profile.readingPixels), 125));

    // The sidebar builds no style sheet (#402): its type follows the zoom through fonts, and
    // its colours come from faifo::Tokens at the theme shown.
    faifocode::ActivityBar bar;
    QVERIFY(bar.styleSheet().isEmpty());
    auto* name = bar.findChild<QLabel*>(QStringLiteral("productIdentityName"));
    auto* subtitle = bar.findChild<QLabel*>(QStringLiteral("productIdentitySubtitle"));
    auto* machine = bar.findChild<QComboBox*>(QStringLiteral("productMachineSelect"));
    QVERIFY(name && subtitle && machine);
    const auto caption = [](int zoom) {
        return faifocode::TypeScale::pixels(faifocode::TypeStep::Caption, zoom);
    };
    bar.applyZoom(faifocode::InterfaceZoomMetrics::defaultPercent);
    QCOMPARE(name->font().pixelSize(), caption(100));
    QCOMPARE(machine->font().pixelSize(), caption(100));
    QCOMPARE(subtitle->font().pixelSize(),
             faifocode::TypeScale::pixels(faifocode::TypeStep::Micro, 100));
    bar.applyZoom(125);
    QCOMPARE(name->font().pixelSize(), caption(125));
    QCOMPARE(machine->font().pixelSize(), caption(125));
    QVERIFY(caption(125) > caption(100));
    bar.applyZoom(100);
    QCOMPARE(name->font().pixelSize(), caption(100));

    auto& appearance = faifo::Appearance::instance();
    const auto mode = appearance.mode();
    for (const auto shown : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
        appearance.setMode(shown);
        const auto theme = appearance.theme();
        QCOMPARE(name->palette().color(QPalette::WindowText),
                 faifo::Tokens::color(u"text-main", theme));
        QCOMPARE(subtitle->palette().color(QPalette::WindowText),
                 faifo::Tokens::color(u"text-muted", theme));
        QCOMPARE(bar.grab().toImage().pixelColor(2, bar.height() / 2),
                 faifo::Tokens::color(u"sidebar-bg", theme));
    }
    QVERIFY(faifo::Tokens::color(u"text-main", faifo::Theme::Light) !=
            faifo::Tokens::color(u"text-main", faifo::Theme::Dark));
    appearance.setMode(mode);

    // The thin scroll bar's handle is clear at rest and takes its token colour while scrolling.
    auto* scroll = bar.findChild<QScrollArea*>(QStringLiteral("productSidebarContext"));
    QVERIFY(scroll);
    auto* scrollBar = scroll->verticalScrollBar();
    const QString clear = QStringLiteral("border-radius: 2px; background: transparent; }");
    QVERIFY(scrollBar->styleSheet().contains(clear));
    scrollBar->setRange(0, 100);
    scrollBar->setValue(10);
    QVERIFY(scrollBar->property("scrolling").toBool());
    QVERIFY(!scrollBar->styleSheet().contains(clear));
    QVERIFY(scrollBar->styleSheet().contains(
        faifo::Tokens::color(u"text-disabled", appearance.theme()).name(QColor::HexArgb)));
    QTRY_VERIFY(scrollBar->styleSheet().contains(clear));

    // A colour scheme reaches the sidebar through the kit's token overrides.
    const auto shown = appearance.theme();
    const QColor schemed(QStringLiteral("#123456"));
    const auto clearOverrides = qScopeGuard([&] { appearance.clearColorOverrides(shown); });
    QVERIFY(
        appearance.setColorOverrides(shown, {{QStringLiteral("sidebar-bg"), schemed}}).isEmpty());
    QCOMPARE(bar.grab().toImage().pixelColor(2, bar.height() / 2), schemed);
}

QTEST_MAIN(ExplorerPanelTest)
#include "ExplorerPanelTest.moc"
