// SPDX-License-Identifier: MPL-2.0
// The Attention page: groups, filters, empty and offline states, opening and dismissing, and
// its layout at narrow widths, both themes and every zoom step. With
// FAIFOCODE_ATTENTION_CAPTURE set to a folder it saves the pages it checks.
#include "attention/AttentionPage.h"
#include "AttentionFixtures.h"
#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoStyle.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionRow.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::attention;
using namespace faifocode::attention::fixtures;

namespace {

QAbstractButton* fact(QWidget& page, const QString& entry, const QString& id) {
    for (auto* row : page.findChildren<QWidget*>("attentionEntry"))
        if (row->property("entryKey").toString() == entry)
            for (auto* button : row->findChildren<QAbstractButton*>("attentionFact"))
                if (button->property("factId").toString() == id)
                    return button;
    return nullptr;
}

qsizetype entries(QWidget& page) { return page.findChildren<QWidget*>("attentionEntry").size(); }

void choose(QComboBox* select, const int index) {
    select->setCurrentIndex(index);
    emit select->activated(index);
}

} // namespace

class AttentionPageTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_->path());
        QSettings().setValue("attention/since", 500);
        board_ = std::make_unique<Board>();
        window_ = std::make_unique<QObject>();
        linux_ = std::make_unique<QObject>();
    }

    void cleanup() {
        faifo::Appearance::instance().setZoom(1.0);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void groupsAreInOrderAndAnEntryKeepsAllItsFacts() {
        fill();
        Page page(*board_);
        show(page);
        QCOMPARE(entries(page), 5);
        QList<int> order;
        for (auto* panel : page.findChildren<QWidget*>("attentionGroup"))
            order.append(panel->property("group").toInt());
        QCOMPARE(order, (QList<int>{0, 1, 2}));
        QVERIFY(fact(page, "local/s1", "question"));
        QVERIFY(fact(page, "local/s1", "job/job-1"));
    }

    void filtersNarrowByGroupRepositoryAndMachine() {
        fill();
        Page page(*board_);
        show(page);
        auto* groups = page.findChild<faifo::SegmentedControl*>("attentionGroups");
        QVERIFY(groups);
        emit groups->activated(2);
        QTRY_COMPARE(entries(page), 1);
        QVERIFY(fact(page, "local/s2", "error@1000"));

        // /work/shop is on both machines: naming it picks the machine too.
        page.setFilter({.machineId = "kv", .repository = "/work/shop"});
        QCOMPARE(entries(page), 1);
        QVERIFY(fact(page, "kv/s1", "question"));

        choose(page.findChild<QComboBox*>("attentionMachines"), 0);
        QTRY_COMPARE(entries(page), 5);
        page.setFilter({.repository = "/work/api", .group = Group::NeedsReply});
        QCOMPARE(entries(page), 0);
        auto* clear = page.findChild<QAbstractButton*>("attentionClearFilters");
        QVERIFY(clear);
        clear->click();
        QTRY_COMPARE(entries(page), 5);
    }

    void nothingWaiting() {
        Page page(*board_);
        show(page);
        QVERIFY(page.findChild<QWidget*>("attentionEmpty"));
        QVERIFY(!page.findChild<QWidget*>("attentionClearFilters"));
        capture(page, "empty");
        board_->publish(window_.get(), local(), {});
        QTRY_VERIFY(!page.findChild<QWidget*>("attentionEmpty"));
    }

    // Offline: the last known entries stay and open, nothing is put away, and the page says so.
    void anOfflineMachineKeepsItsEntries() {
        fill();
        board_->setOffline(linux_.get(), "kv");
        Page page(*board_);
        show(page);
        QSignalSpy connections(&page, &Page::connectionsRequested);
        QVERIFY(page.findChild<QWidget*>("attentionOffline"));
        QCOMPARE(entries(page), 5);
        page.findChild<QAbstractButton*>("attentionConnections")->click();
        QCOMPARE(connections.size(), 1);
        capture(page, "offline");
        board_->setOffline(window_.get(), "local");
        QTRY_COMPARE(page.findChildren<QWidget*>("attentionOffline").size(), 2);
        for (auto* dismiss : page.findChildren<QAbstractButton*>("attentionDismiss"))
            QVERIFY(!dismiss->isEnabled());
        board_->publish(linux_.get(), remote(), {});
        board_->publish(window_.get(), local(), {});
        QTRY_VERIFY(!page.findChild<QWidget*>("attentionOffline"));
    }

    void aFactOpensItselfAndTheKeyboardWorks() {
        fill();
        Page page(*board_);
        show(page);
        QSignalSpy opened(&page, &Page::openRequested);
        fact(page, "local/s1", "job/job-1")->click();
        QCOMPARE(opened.takeFirst(), (QVariantList{"local/s1", "job/job-1", ""}));
        auto* question = fact(page, "local/s1", "question");
        question->setFocus();
        QTest::keyClick(question, Qt::Key_Space);
        QCOMPARE(opened.takeFirst(), (QVariantList{"local/s1", "question", ""}));
        QCOMPARE(entries(page), 5);
    }

    // A change of the board keeps the keyboard on the same fact and the reader's place.
    void aChangeKeepsFocusAndPlace() {
        fill();
        Page page(*board_);
        page.resize(900, 320);
        page.show();
        QVERIFY(QTest::qWaitForWindowActive(&page));
        fact(page, "local/s2", "error@1000")->setFocus();
        page.scrollArea()->verticalScrollBar()->setValue(60);
        const int place = page.scrollArea()->verticalScrollBar()->value();
        auto source = remote();
        source.repositories[0].conversations.clear();
        board_->publish(linux_.get(), source, {});
        QTRY_COMPARE(entries(page), 4);
        QCOMPARE(page.scrollArea()->verticalScrollBar()->value(), place);
        QCOMPARE(page.focusWidget(), fact(page, "local/s2", "error@1000"));
    }

    void dismissingAFailureLeavesTheQuestion() {
        fill();
        Page page(*board_);
        show(page);
        fact(page, "local/s1", "job/job-1")
            ->findChild<QAbstractButton*>("attentionDismiss")
            ->click();
        QTRY_VERIFY(!fact(page, "local/s1", "job/job-1"));
        QVERIFY(fact(page, "local/s1", "question"));
        QVERIFY(
            !fact(page, "local/s1", "question")->findChild<QAbstractButton*>("attentionDismiss"));
    }

    void narrowThemesAndZoom_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<qreal>("zoom");
        for (const bool dark : {false, true})
            for (const int width : {360, 1000})
                for (const qreal zoom : {0.9, 1.0, 1.25})
                    QTest::addRow("%s-%d-%d", dark ? "dark" : "light", width, qRound(zoom * 100))
                        << width << dark << zoom;
    }

    void narrowThemesAndZoom() {
        QFETCH(int, width);
        QFETCH(bool, dark);
        QFETCH(qreal, zoom);
        auto& appearance = faifo::Appearance::instance();
        fill();
        Page page(*board_);
        page.resize(width, 760);
        page.show();
        // Switched while the page is open, as a user does.
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
        appearance.setZoom(zoom);
        QTest::qWait(50);
        QCOMPARE(entries(page), 5);
        QCOMPARE(page.findChild<QWidget*>("attentionGroupSelect") != nullptr, width < 640 * zoom);
        const auto* content = page.scrollArea()->widget();
        QVERIFY2(content->width() <= page.scrollArea()->viewport()->width(),
                 qPrintable(QStringLiteral("%1 > %2").arg(content->width()).arg(page.width())));
        // Nothing leaves the row it is in, sideways or below.
        for (auto* button : page.findChildren<QWidget*>("attentionFact")) {
            for (auto* part : button->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
                QVERIFY2(button->rect().contains(part->geometry()), qPrintable(part->objectName()));
        }
        for (auto* control : page.findChild<QWidget*>("attentionFilters")
                                 ->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            QVERIFY(control->parentWidget()->rect().contains(control->geometry()));
        capture(page, QString::fromUtf8(QTest::currentDataTag()));
    }

    // A pull request of a shared checkout asks which conversation, and opens the chosen one.
    void aSharedPullRequestAsksWhichConversation() {
        Entry entry{.key = "local/pull/acme/shop#4",
                    .machineId = "local",
                    .title = "Acme/Shop #4",
                    .choices = {{"s1", "One"}, {"s2", "Two"}},
                    .facts = {{.kind = Kind::PullRequest, .id = "pull/acme/shop#4", .title = "x"}}};
        EntryRow row(entry, true, false, nullptr);
        row.resize(500, 120);
        row.show();
        QSignalSpy opened(&row, &EntryRow::opened);
        row.findChild<QAbstractButton*>("attentionFact")->click();
        auto* menu = row.findChild<QMenu*>("attentionChoices");
        QVERIFY(menu);
        QCOMPARE(opened.size(), 0);
        menu->actions().at(1)->trigger();
        QCOMPARE(opened.takeFirst(),
                 (QVariantList{"local/pull/acme/shop#4", "pull/acme/shop#4", "s2"}));
        menu->close();
    }

  private:
    static Source local() {
        return {
            .machineId = "local",
            .machineName = "This Mac",
            .repositories = {
                repository(
                    "/work/shop",
                    {conversation("s1", "Add a checkout step for gift cards and store credit",
                                  {{"needsInput", true},
                                   {"failedJobs", QVariantList{failedJob(
                                                      "job-1", "Run the full test suite", 9000)}}}),
                     conversation("s2", "Upgrade the payment library",
                                  {{"status", "Error: The model is not available"}})}),
                repository("/work/api",
                           {conversation("s3", "Document the refund endpoint", {{"seen", false}}),
                            conversation("s4", "Fix a flaky test", {{"seen", false}})})}};
    }
    static Source remote() {
        return {.machineId = "kv",
                .machineName = "Build server",
                .repositories = {repository("/work/shop", {conversation("s1", "Move the images",
                                                                        {{"needsInput", true}})})}};
    }
    void fill() {
        board_->publish(window_.get(), local(), {});
        board_->publish(linux_.get(), remote(), {});
    }
    static void show(Page& page) {
        page.resize(1000, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QTest::qWait(20);
    }
    static void capture(Page& page, const QString& name) {
        const auto folder = qEnvironmentVariable("FAIFOCODE_ATTENTION_CAPTURE");
        if (folder.isEmpty())
            return;
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(page.grab().save(QDir(folder).filePath(name + ".png")));
    }

    std::unique_ptr<QTemporaryDir> directory_;
    std::unique_ptr<QObject> window_;
    std::unique_ptr<QObject> linux_;
    std::unique_ptr<Board> board_;
};

QTEST_MAIN(AttentionPageTest)
#include "AttentionPageTest.moc"
