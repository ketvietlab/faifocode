// SPDX-License-Identifier: MPL-2.0
// The Attention page: question cards and their replies, rows, filters, empty and offline states,
// dismissing and marking read, and its layout at narrow widths, both themes and every zoom step.
// With FAIFOCODE_ATTENTION_CAPTURE set to a folder it saves the pages it checks.
#include "attention/AttentionPage.h"
#include "AttentionFixtures.h"
#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoSegmentedControl.h"
#include "FaifoStyle.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionPullRequests.h"
#include "ui/BundledFonts.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QMenu>
#include <QScopeGuard>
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

// The card or row of an entry that shows a fact.
QWidget* holder(QWidget& page, const QString& name, const QString& entry) {
    for (auto* widget : page.findChildren<QWidget*>(name))
        if (widget->property("entryKey").toString() == entry)
            return widget;
    return nullptr;
}

QWidget* card(QWidget& page, const QString& entry) { return holder(page, "attentionCard", entry); }

QWidget* row(QWidget& page, const QString& entry) { return holder(page, "attentionRow", entry); }

QAbstractButton* button(QWidget* in, const QString& name) {
    return in == nullptr ? nullptr : in->findChild<QAbstractButton*>(name);
}

QAbstractButton* reply(QWidget* in, const QString& id) {
    if (in != nullptr)
        for (auto* choice : in->findChildren<QAbstractButton*>("attentionReply"))
            if (choice->property("replyId").toString() == id)
                return choice;
    return nullptr;
}

QString words(QWidget* in, const QString& name) {
    const auto* label = in == nullptr ? nullptr : in->findChild<QLabel*>(name);
    return label == nullptr ? QString{} : label->text();
}

qsizetype cards(QWidget& page) { return page.findChildren<QWidget*>("attentionCard").size(); }

qsizetype rows(QWidget& page) { return page.findChildren<QWidget*>("attentionRow").size(); }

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
        board_ = std::make_unique<Board>();
        window_ = std::make_unique<QObject>();
        linux_ = std::make_unique<QObject>();
        sent_.clear();
        answered_ = nullptr;
    }

    void cleanup() {
        faifo::Appearance::instance().setZoom(1.0);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void questionsAreCardsAboveTheRows() {
        fill();
        Page page(*board_);
        show(page);
        QCOMPARE(cards(page), 2);
        QCOMPARE(rows(page), 4);
        QStringList titles;
        for (auto* title : page.findChildren<QLabel*>("attentionGroupTitle"))
            titles.append(title->text());
        QCOMPARE(titles, (QStringList{"Needs reply", "Needs review", "Unread results"}));
        QCOMPARE(words(&page, "attentionSummary"), "2 conversations wait for your reply.");
        // A conversation keeps its question card and its pull request.
        QVERIFY(card(page, "local/s1"));
        QVERIFY(row(page, "local/s1"));
        QCOMPARE(board_->total().needsReply, 2);
    }

    void filtersNarrowByGroupRepositoryAndMachine() {
        fill();
        Page page(*board_);
        show(page);
        auto* groups = page.findChild<faifo::SegmentedControl*>("attentionGroups");
        QVERIFY(groups);
        QCOMPARE(groups->options(),
                 (QStringList{"All", "Needs reply  2", "Needs review  2", "Unread results  2"}));
        emit groups->activated(2);
        QTRY_COMPARE(cards(page), 0);
        QCOMPARE(rows(page), 2);

        // /work/shop is on both machines: naming it picks the machine too.
        page.setFilter({.machineId = "kv", .repository = "/work/shop"});
        QCOMPARE(cards(page), 1);
        QCOMPARE(rows(page), 0);

        choose(page.findChild<QComboBox*>("attentionMachines"), 0);
        QTRY_COMPARE(cards(page), 2);
        page.setFilter({.repository = "/work/api", .group = Group::NeedsReply});
        QCOMPARE(cards(page), 0);
        QVERIFY(page.findChild<QWidget*>("attentionEmpty"));
        page.setFilter({.repository = "/work/nothing"});
        auto* clear = page.findChild<QAbstractButton*>("attentionClearFilters");
        QVERIFY(clear);
        clear->click();
        QTRY_COMPARE(cards(page), 2);
    }

    // Show in Attention can be pressed before the machine's engine has listed anything.
    void aMachineNotYetListedIsWaitedFor() {
        reviews({{"/work/shop", {conflicting(7, "a")}}, {"/work/api", {conflicting(8, "b")}}});
        board_->publish(window_.get(), local(), {});
        board_->pullRequests()->step();
        Page page(*board_);
        show(page);
        QVERIFY(cards(page) + rows(page) > 0);

        const Page::Filter wanted{.machineId = "kv", .repository = "/work/shop"};
        page.setFilter(wanted);
        QCOMPARE(page.filter(), wanted);
        QCOMPARE(cards(page), 0);
        QCOMPARE(rows(page), 0);
        QVERIFY(page.findChild<QWidget*>("attentionAwaited"));
        QVERIFY(page.findChild<QWidget*>("attentionClearFilters"));
        capture(page, "awaited");

        board_->publish(linux_.get(), remote(), {});
        QTRY_COMPARE(cards(page), 1);
        QCOMPARE(rows(page), 0);
        QCOMPARE(page.filter(), wanted);
        QVERIFY(!page.findChild<QWidget*>("attentionAwaited"));

        // Listed once, it now leaves like any other machine.
        board_->forget(linux_.get(), "kv");
        QTRY_VERIFY(page.filter().machineId.isEmpty());
        QVERIFY(page.filter().repository.isEmpty());
        QVERIFY(cards(page) + rows(page) > 0);
    }

    // The machine can leave again before the page is built for its arrival.
    void aMachineGoneBeforeTheRebuildTakesItsFilters() {
        Page page(*board_);
        show(page);
        page.setFilter({.machineId = "kv", .repository = "/work/shop"});
        board_->publish(linux_.get(), remote(), {});
        board_->forget(linux_.get(), "kv");
        QTRY_VERIFY(page.filter().machineId.isEmpty());
        QVERIFY(page.filter().repository.isEmpty());
        QVERIFY(!page.findChild<QWidget*>("attentionAwaited"));
    }

    // The same when it leaves right after it was chosen on the page.
    void aMachineGoneRightAfterItsChoiceTakesItsFilters() {
        fill();
        Page page(*board_);
        show(page);
        auto* machines = page.findChild<QComboBox*>("attentionMachines");
        QVERIFY(machines);
        choose(machines, machines->findData("kv"));
        board_->forget(linux_.get(), "kv");
        QTRY_VERIFY(page.filter().machineId.isEmpty());
        QVERIFY(!page.findChild<QWidget*>("attentionAwaited"));
    }

    void theWaitForAMachineCanBeGivenUp() {
        Page page(*board_);
        show(page);
        page.setFilter({.machineId = "kv", .repository = "/work/shop"});
        auto* clear = page.findChild<QAbstractButton*>("attentionClearFilters");
        QVERIFY(clear);
        clear->click();
        QTRY_VERIFY(!page.findChild<QWidget*>("attentionAwaited"));
        QCOMPARE(page.filter(), Page::Filter{});
        fill();
        QTRY_COMPARE(cards(page), 2);
    }

    // Naming a repository also picks its machine, which alone must not bring up a chooser.
    void oneMachineNeverShowsTheMachineChooser() {
        fill();
        Page page(*board_);
        show(page);
        page.setFilter({.machineId = "kv", .repository = "/work/shop"});
        QVERIFY(page.findChild<QWidget*>("attentionMachines"));
        board_->forget(linux_.get(), "kv");
        QTRY_VERIFY(!page.findChild<QWidget*>("attentionMachines"));
        QVERIFY(page.filter().machineId.isEmpty());
        QVERIFY(page.filter().repository.isEmpty());

        auto* repositories = page.findChild<QComboBox*>("attentionRepositories");
        QVERIFY(repositories);
        QVERIFY(repositories->count() > 1);
        choose(repositories, 1);
        QTRY_VERIFY(!page.filter().repository.isEmpty());
        QCOMPARE(page.filter().machineId, QStringLiteral("local"));
        QVERIFY(!page.findChild<QWidget*>("attentionMachines"));
    }

    void nothingWaiting() {
        Page page(*board_);
        show(page);
        QVERIFY(page.findChild<QWidget*>("attentionEmpty"));
        QVERIFY(!page.findChild<QWidget*>("attentionFilters"));
        QVERIFY(!page.findChild<QWidget*>("attentionClearFilters"));
        capture(page, "empty");
        board_->publish(window_.get(), local(), {});
        QTRY_VERIFY(!page.findChild<QWidget*>("attentionEmpty"));
        // One machine: there is nothing to pick between.
        QVERIFY(!page.findChild<QWidget*>("attentionMachines"));
    }

    // Offline: the last known entries stay and open, nothing is answered.
    void anOfflineMachineKeepsItsEntries() {
        publishQuestion();
        board_->publish(linux_.get(), remote(), {});
        board_->setOffline(window_.get(), "local");
        board_->setOffline(linux_.get(), "kv");
        Page page(*board_);
        show(page);
        QSignalSpy connections(&page, &Page::connectionsRequested);
        QCOMPARE(page.findChildren<QWidget*>("attentionOffline").size(), 2);
        QVERIFY(reply(card(page, "local/s1"), "open"));
        QVERIFY(!reply(card(page, "local/s1"), "open")->isEnabled());
        QVERIFY(!button(card(page, "local/s1"), "attentionMore"));
        page.findChild<QAbstractButton*>("attentionConnections")->click();
        QCOMPARE(connections.size(), 1);
        capture(page, "offline");
        publishQuestion();
        QTRY_VERIFY(reply(card(page, "local/s1"), "open")->isEnabled());
    }

    // Picking a reply shows the words; only Send reply sends them, once.
    void aReplyIsSentOnlyBySend() {
        publishQuestion();
        Page page(*board_);
        show(page);
        QCOMPARE(words(card(page, "local/s1"), "attentionQuestion"), "Open the pull request?");
        reply(card(page, "local/s1"), "open")->click();
        QTRY_VERIFY(button(card(page, "local/s1"), "attentionSend"));
        QVERIFY(words(card(page, "local/s1"), "attentionReplyText")
                    .contains("Please open the pull request"));
        QTRY_COMPARE(page.focusWidget(), button(card(page, "local/s1"), "attentionSend"));
        capture(page, "send");
        QTest::keyClick(page.focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!button(card(page, "local/s1"), "attentionSend"));
        QCOMPARE(sent_.size(), 0);
        reply(card(page, "local/s1"), "open")->click();
        QTRY_VERIFY(button(card(page, "local/s1"), "attentionSend"));
        button(card(page, "local/s1"), "attentionSend")->click();
        QCOMPARE(sent_, QStringList{"open"});
        QTRY_VERIFY(!button(card(page, "local/s1"), "attentionSend")->isEnabled());
        button(card(page, "local/s1"), "attentionSend")->click();
        QCOMPARE(sent_.size(), 1);
        answered_({});
        QTRY_COMPARE(cards(page), 0);
        QVERIFY(words(&page, "attentionDoneText").startsWith("Reply sent"));
    }

    void aFailureKeepsTheChoice() {
        publishQuestion();
        Page page(*board_);
        show(page);
        pickAndSend(page);
        answered_({"unreachable", "The engine did not answer."});
        QTRY_VERIFY(card(page, "local/s1")->findChild<QLabel*>("attentionError"));
        QVERIFY(words(card(page, "local/s1"), "attentionError").contains("did not answer"));
        QVERIFY(button(card(page, "local/s1"), "attentionSend")->isEnabled());
    }

    void aChangedQuestionIsNotAnswered() {
        publishQuestion();
        Page page(*board_);
        show(page);
        reply(card(page, "local/s1"), "open")->click();
        QTRY_VERIFY(button(card(page, "local/s1"), "attentionSend"));
        publishQuestion(2);
        QTRY_VERIFY(card(page, "local/s1")->findChild<QLabel*>("attentionNotice"));
        QVERIFY(!button(card(page, "local/s1"), "attentionSend"));
        QCOMPARE(sent_.size(), 0);
        // The engine can know before the list does.
        pickAndSend(page);
        answered_({"stale_decision", {}});
        QTRY_VERIFY(!button(card(page, "local/s1"), "attentionSend"));
        QVERIFY(card(page, "local/s1")->findChild<QLabel*>("attentionNotice"));
    }

    void aQuestionAnsweredElsewhereSaysSo() {
        publishQuestion();
        Page page(*board_);
        show(page);
        reply(card(page, "local/s1"), "open")->click();
        QTRY_VERIFY(button(card(page, "local/s1"), "attentionSend"));
        board_->publish(window_.get(), local(), {});
        board_->publish(window_.get(), quiet(), {}, actions());
        QTRY_VERIFY(words(&page, "attentionDoneText").contains("elsewhere"));
        QCOMPARE(sent_.size(), 0);
    }

    void aQuestionWithoutChoicesIsAnsweredInItsConversation() {
        fill();
        Page page(*board_);
        show(page);
        QSignalSpy opened(&page, &Page::openRequested);
        QVERIFY(!reply(card(page, "local/s1"), "open"));
        button(card(page, "local/s1"), "attentionOpen")->click();
        QCOMPARE(opened.takeFirst(), (QVariantList{"local/s1", "question", ""}));
    }

    void markAsDoneIsOfferedForAConversationsQuestion() {
        publishQuestion();
        Page page(*board_);
        show(page);
        button(card(page, "local/s1"), "attentionMore")->click();
        auto* menu = page.findChild<QMenu*>("attentionCardMenu");
        QVERIFY(menu);
        menu->actions().constFirst()->trigger();
        menu->close();
        QCOMPARE(sent_, QStringList{"done"});
        answered_({});
        QTRY_VERIFY(words(&page, "attentionDoneText").startsWith("Marked as done"));
    }

    void theNextQuestionAfterMarkAsDoneIsShown_data() {
        QTest::addColumn<bool>("named");
        QTest::newRow("engine-names-the-question") << true;
        QTest::newRow("engine-says-only-that-it-asked") << false;
    }

    void theNextQuestionAfterMarkAsDoneIsShown() {
        QFETCH(bool, named);
        const auto asks = [&](const int turn) {
            QVariantMap more{{"awaitingReply", true}};
            if (named)
                more.insert("openQuestion",
                            QVariantMap{{"turn_sequence", turn}, {"summary", "Carry on?"}});
            auto source = quiet();
            source.repositories[0].conversations = {conversation("s1", "Ship it", more)};
            board_->publish(window_.get(), source, {}, actions());
        };
        asks(3);
        Page page(*board_);
        show(page);
        button(card(page, "local/s1"), "attentionMore")->click();
        auto* menu = page.findChild<QMenu*>("attentionCardMenu");
        QVERIFY(menu);
        menu->actions().constFirst()->trigger();
        menu->close();
        answered_({});
        QTRY_COMPARE(cards(page), 0);
        // A named question is told apart at once; otherwise it has to have left the list.
        if (!named) {
            board_->publish(window_.get(), quiet(), {}, actions());
            QTest::qWait(20);
        }
        asks(4);
        QTRY_COMPARE(cards(page), 1);
        QVERIFY(!page.findChild<QLabel*>("attentionDoneText"));
    }

    void anOldQuestionSaysHowManyDaysItWaited() {
        const auto asked = QDateTime::currentDateTimeUtc().addDays(-3).toString(Qt::ISODate);
        publishQuestion(1, asked);
        Page page(*board_);
        show(page);
        QCOMPARE(words(card(page, "local/s1"), "attentionAge"), "Waiting 3 days");
    }

    // A conversation with several pull requests folds them into one row.
    void pullRequestsFoldAndOpen() {
        reviews({{"/work/shop", {conflicting(7, "a"), conflicting(8, "b")}}});
        board_->publish(window_.get(), quiet(), {});
        Page page(*board_);
        show(page);
        QTRY_COMPARE(rows(page), 1);
        QVERIFY(!page.findChild<QAbstractButton*>("attentionDismiss"));
        QCOMPARE(page.findChildren<QAbstractButton*>("attentionFact").size(), 0);
        button(row(page, "local/s1"), "attentionExpand")->click();
        QTRY_COMPARE(page.findChildren<QAbstractButton*>("attentionFact").size(), 2);
    }

    void resultsAreMarkedRead() {
        board_->publish(window_.get(), local(), {}, actions());
        Page page(*board_);
        show(page);
        button(row(page, "local/s3"), "attentionMarkRead")->click();
        QCOMPARE(sent_, QStringList{"read s3"});
        page.findChild<QAbstractButton*>("attentionMarkAllRead")->click();
        QCOMPARE(sent_.size(), 3);
    }

    // A change of the board keeps the keyboard on the same row and the reader's place.
    void aChangeKeepsFocusAndPlace() {
        fill();
        Page page(*board_);
        page.resize(900, 320);
        page.show();
        QVERIFY(QTest::qWaitForWindowActive(&page));
        button(row(page, "local/s3"), "attentionFact")->setFocus();
        page.scrollArea()->verticalScrollBar()->setValue(60);
        const int place = page.scrollArea()->verticalScrollBar()->value();
        auto source = remote();
        source.repositories[0].conversations.clear();
        board_->publish(linux_.get(), source, {});
        QTRY_COMPARE(cards(page), 1);
        QCOMPARE(page.scrollArea()->verticalScrollBar()->value(), place);
        QCOMPARE(page.focusWidget(), button(row(page, "local/s3"), "attentionFact"));
    }

    // A refresh keeps the picked reply, and a card that goes away hands the keyboard on.
    void aPickSurvivesARefreshAndFocusOutlivesItsCard() {
        board_->publish(linux_.get(), remote(), {});
        publishQuestion();
        Page page(*board_);
        page.resize(1000, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowActive(&page));
        reply(card(page, "local/s1"), "open")->click();
        QTRY_COMPARE(page.focusWidget(), button(card(page, "local/s1"), "attentionSend"));
        auto source = remote();
        source.repositories[0].conversations.append(
            conversation("s5", "Rename the flag", {{"needsInput", true}}));
        board_->publish(linux_.get(), source, {});
        QTRY_COMPARE(cards(page), 3);
        QTRY_COMPARE(page.focusWidget(), button(card(page, "local/s1"), "attentionSend"));
        QCOMPARE(sent_.size(), 0);

        board_->publish(window_.get(), quiet(), {}, actions());
        QTRY_COMPARE(cards(page), 2);
        QVERIFY(page.focusWidget());
        QVERIFY(page.focusWidget()->hasFocus());
        QVERIFY(page.isAncestorOf(page.focusWidget()));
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
        // With its actions, so the rows carry every button they can.
        board_->publish(window_.get(), local(), {}, actions());
        Page page(*board_);
        page.resize(width, 760);
        page.show();
        // Switched while the page is open, as a user does.
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
        appearance.setZoom(zoom);
        QTest::qWait(50);
        QCOMPARE(cards(page), 2);
        QCOMPARE(page.findChild<QWidget*>("attentionGroupSelect") != nullptr, width < 640 * zoom);
        const auto* content = page.scrollArea()->widget();
        QVERIFY2(content->width() <= page.scrollArea()->viewport()->width(),
                 qPrintable(QStringLiteral("%1 > %2").arg(content->width()).arg(page.width())));
        // Nothing leaves the card or row it is in, sideways or below.
        for (const QString& name :
             {QStringLiteral("attentionCard"), QStringLiteral("attentionRow")})
            for (auto* holds : page.findChildren<QWidget*>(name))
                for (auto* part : holds->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
                    QVERIFY2(holds->rect().contains(part->geometry()),
                             qPrintable(name + u' ' + part->objectName()));
        for (auto* age : page.findChildren<QLabel*>("attentionAge"))
            QVERIFY2(age->height() < 2 * age->fontMetrics().height() &&
                         age->width() >= age->sizeHint().width(),
                     qPrintable(age->text()));
        for (auto* control : page.findChild<QWidget*>("attentionFilters")
                                 ->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            QVERIFY(control->parentWidget()->rect().contains(control->geometry()));
        capture(page, QString::fromUtf8(QTest::currentDataTag()));
    }

    void longQuestionKeepsOneWeight_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<qreal>("zoom");
        for (const bool dark : {false, true})
            for (const int width : {400, 1000})
                for (const qreal zoom : {0.9, 1.0, 1.25})
                    QTest::addRow("long-%s-%d-%d", dark ? "dark" : "light", width,
                                  qRound(zoom * 100))
                        << width << dark << zoom;
    }

    // A real question runs to a few lines: it reads as plain text, and only the name stands out.
    void longQuestionKeepsOneWeight() {
        QFETCH(int, width);
        QFETCH(bool, dark);
        QFETCH(qreal, zoom);
        const QFont before = QApplication::font();
        const auto restore = qScopeGuard([before] { QApplication::setFont(before); });
        QVERIFY(registerBundledFonts().contains(QStringLiteral("Porto Faifo Sans")));
        QFont font(QStringLiteral("Porto Faifo Sans"));
        font.setPixelSize(13);
        QApplication::setFont(font);
        auto& appearance = faifo::Appearance::instance();
        appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
        appearance.setZoom(zoom);
        // With a pull request, so the page has all three of its groups.
        reviews({{"/work/shop", {conflicting(7, "a")}}});
        board_->publish(window_.get(), longQuestions(), {}, actions());
        board_->pullRequests()->step();
        Page page(*board_);
        page.resize(width, 1100);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QTest::qWait(50);
        capture(page, QString::fromUtf8(QTest::currentDataTag()));
        QCOMPARE(cards(page), 2);

        const auto typed = [&appearance](const QWidget* widget, const int size, const int weight) {
            return widget != nullptr &&
                   widget->font().pixelSize() == qRound(appearance.scaled(size)) &&
                   widget->font().weight() == weight;
        };
        QVERIFY(typed(page.findChild<QLabel*>("attentionTitle"), 18, QFont::DemiBold));
        const auto groups = page.findChildren<QLabel*>("attentionGroupTitle");
        QCOMPARE(groups.size(), 3);
        QVERIFY(!page.findChildren<QLabel*>("attentionFactTitle").isEmpty());
        QVERIFY(!page.findChildren<QLabel*>("attentionFactDetail").isEmpty());
        for (const auto* group : groups)
            QVERIFY(typed(group, 13, QFont::DemiBold));
        for (const auto* heading : page.findChildren<QLabel*>("attentionFactTitle"))
            QVERIFY(typed(heading, 13, QFont::Normal));
        for (const auto* detail : page.findChildren<QLabel*>("attentionFactDetail"))
            QVERIFY(typed(detail, 12, QFont::Normal));

        for (auto* holds : page.findChildren<QWidget*>("attentionCard")) {
            const auto* name = holds->findChild<QLabel*>("attentionEntryTitle");
            const auto* where = holds->findChild<QLabel*>("attentionEntryMeta");
            const auto* age = holds->findChild<QLabel*>("attentionAge");
            const auto* ask = holds->findChild<QLabel*>("attentionQuestion");
            const auto* more = holds->findChild<QLabel*>("attentionContext");
            QVERIFY(typed(name, 13, QFont::Medium));
            QVERIFY(typed(where, 12, QFont::Normal));
            QVERIFY(typed(age, 12, QFont::Normal));
            QVERIFY(typed(ask, 14, QFont::Normal));
            QVERIFY(typed(more, 13, QFont::Normal));
            const auto baseline = [](const QLabel* label) {
                const QFontMetrics metrics(label->font());
                const QRect area = label->contentsRect();
                return label->y() + area.y() + (area.height() - metrics.height()) / 2 +
                       metrics.ascent();
            };
            QCOMPARE(baseline(where), baseline(name));
            QCOMPARE(baseline(age), baseline(name));
            const int first = std::max({name->geometry().bottom(), where->geometry().bottom(),
                                        age->geometry().bottom()}) +
                              1;
            const int gap = ask->y() - first;
            QVERIFY2(gap >= 3 && gap <= 6, qPrintable(QString::number(gap)));
            for (const auto* text : {ask, more}) {
                QVERIFY(text->height() >= text->heightForWidth(text->width()));
                QVERIFY(holds->rect().contains(text->geometry()));
            }
            QVERIFY(more->y() > ask->geometry().bottom());
            for (auto* choice : holds->findChildren<QAbstractButton*>("attentionReply")) {
                const auto* label = choice->findChild<QLabel*>();
                if (label == nullptr)
                    continue; // Side by side they are kit buttons.
                const bool recommended = !choice->accessibleDescription().isEmpty();
                QVERIFY(typed(label, 13, recommended ? QFont::Medium : QFont::Normal));
                QVERIFY(choice->height() >= choice->heightForWidth(choice->width()));
            }
        }
    }

  private:
    // Made-up conversations whose questions are as long as real ones.
    static Source longQuestions() {
        const auto asked = [](const QString& summary, const QStringList& labels) {
            auto question = openQuestion(1, summary, QStringLiteral("2026-12-20T09:00:00Z"));
            question.insert("context", "Bản nháp đã chạy thử trên dữ liệu mẫu, chưa đụng dữ liệu "
                                       "của khách. Nếu chọn để sau thì đợt này vẫn phát hành "
                                       "đúng hẹn.");
            QVariantList choices;
            for (qsizetype i = 0; i < labels.size(); ++i)
                choices.append(QVariantMap{{"id", QString::number(i)},
                                           {"label", labels.at(i)},
                                           {"reply", labels.at(i)},
                                           {"recommended", i == 0}});
            question.insert("choices", choices);
            return QVariantMap{{"awaitingReply", true}, {"openQuestion", question}};
        };
        return {.machineId = "local",
                .machineName = "This Mac",
                .repositories = {repository(
                    "/work/shop",
                    {conversation(
                         "s1", "Gộp điểm thưởng khi khách đổi số điện thoại",
                         asked("Khi hai hồ sơ khách trùng nhau, mình nên cộng dồn điểm thưởng rồi "
                               "khóa hồ sơ cũ, hay giữ cả hai hồ sơ và để nhân viên cửa hàng tự "
                               "quyết định từng trường hợp tại quầy?",
                               {"Cộng dồn điểm rồi khóa hồ sơ cũ, ghi lại lịch sử",
                                "Giữ cả hai hồ sơ, nhân viên tự quyết tại quầy",
                                "Để sau, chỉ cảnh báo khi phát hiện trùng"})),
                     conversation(
                         "s2", "Đổi mẫu hóa đơn in nhiệt",
                         asked("Mẫu hóa đơn mới dài hơn khổ giấy cũ khoảng ba dòng. Bạn muốn bỏ "
                               "phần lời cảm ơn, thu nhỏ bảng hàng hóa, hay chấp nhận in dài hơn "
                               "một chút cho đến khi cửa hàng thay giấy?",
                               {"In dài hơn", "Bỏ lời cảm ơn", "Thu nhỏ bảng", "Để sau"})),
                     conversation("s3", "Viết tài liệu hoàn tiền", {{"seen", false}})})}};
    }
    static QJsonObject conflicting(const int number, const QString& head) {
        return {{"repository", "Acme/Shop"},
                {"number", number},
                {"title", QStringLiteral("Change %1").arg(number)},
                {"url", QStringLiteral("https://github.com/Acme/Shop/pull/%1").arg(number)},
                {"state", "open"},
                {"head_commit", head.repeated(40)},
                {"ci", "failed"},
                {"conflict", true}};
    }
    // What the daemon answers for each checkout, from the next publish of This Mac on.
    void reviews(const QHash<QString, QList<QJsonObject>>& byCheckout) {
        QHash<QString, QString> checkoutOf{{"s1", "/work/shop"}, {"s4", "/work/api"}};
        auto* tracker = board_->pullRequests();
        tracker->setCall([byCheckout, checkoutOf](const QString&, const QString& id,
                                                  PullRequestTracker::Reply reply) {
            QJsonArray rows;
            for (const QJsonObject& request : byCheckout.value(checkoutOf.value(id)))
                rows.append(request);
            reply({{"ok", true}, {"freshness", "current"}, {"rows", rows}}, {});
        });
        tracker->setReady(true);
    }
    static Source local() {
        return {
            .machineId = "local",
            .machineName = "This Mac",
            .repositories = {
                repository(
                    "/work/shop",
                    {conversation("s1", "Add a checkout step for gift cards and store credit",
                                  {{"needsInput", true},
                                   {"ownsWorktree", true},
                                   {"failedJobs", QVariantList{failedJob(
                                                      "job-1", "Run the full test suite", 9000)}}}),
                     conversation("s2", "Upgrade the payment library",
                                  {{"status", "Error: The model is not available"}})}),
                repository("/work/api",
                           {conversation("s3", "Document the refund endpoint", {{"seen", false}}),
                            conversation("s4", "Fix a flaky test",
                                         {{"seen", false}, {"executionPath", "/work/api"}})})}};
    }
    static Source remote() {
        return {.machineId = "kv",
                .machineName = "Build server",
                .repositories = {repository("/work/shop", {conversation("s1", "Move the images",
                                                                        {{"needsInput", true}})})}};
    }
    static Source quiet() {
        return {.machineId = "local",
                .machineName = "This Mac",
                .repositories = {repository("/work/shop", {conversation("s1", "Ship it")})}};
    }
    Board::Actions actions() {
        Board::Actions made;
        made.answer = [this](const Board::Destination&, const Reply& chosen, Board::Done done) {
            sent_.append(chosen.id);
            answered_ = std::move(done);
        };
        made.markDone = [this](const Board::Destination&, Board::Done done) {
            sent_.append("done");
            answered_ = std::move(done);
        };
        made.markRead = [this](const Entry& entry) { sent_.append("read " + entry.sessionId); };
        return made;
    }
    void publishQuestion(const int revision = 1,
                         const QString& askedAt = QStringLiteral("2026-12-20T09:00:00Z")) {
        auto source = quiet();
        source.repositories[0].conversations = {conversation(
            "s1", "Ship it",
            {{"awaitingReply", true},
             {"openQuestion", openQuestion(revision, "Open the pull request?", askedAt)}})};
        board_->publish(window_.get(), source, {}, actions());
    }
    static void pickAndSend(Page& page) {
        QTRY_VERIFY(reply(card(page, "local/s1"), "open"));
        reply(card(page, "local/s1"), "open")->click();
        QTRY_VERIFY(button(card(page, "local/s1"), "attentionSend"));
        button(card(page, "local/s1"), "attentionSend")->click();
    }
    void fill() {
        reviews({{"/work/shop", {conflicting(7, "a")}}, {"/work/api", {conflicting(8, "b")}}});
        board_->publish(window_.get(), local(), {});
        // The tracker reads one checkout at a time; its timer would take the next in 5 seconds.
        board_->pullRequests()->step();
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
    QStringList sent_;
    Board::Done answered_;
};

QTEST_MAIN(AttentionPageTest)
#include "AttentionPageTest.moc"
