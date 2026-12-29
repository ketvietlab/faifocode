// The parts of New team's form: columns that drop as it narrows, fields with an info button, and
// the members table with a context limit for each role. Run with QT_QPA_PLATFORM=offscreen.
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "teams/TeamContextLimitField.h"
#include "teams/TeamContextLimits.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamMembersFields.h"

#include <QApplication>
#include <QJsonObject>
#include <QLabel>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QToolTip>
#include <QtTest>

using namespace faifocode;

namespace {

QRect in(const QWidget* widget, const QWidget* root) {
    return {widget->mapTo(root, QPoint(0, 0)), widget->size()};
}

void choose(TeamContextLimitField* limit, const QString& label) {
    const int index = limit->choice()->findText(label);
    QVERIFY2(index >= 0, qPrintable(label));
    limit->choice()->setCurrentIndex(index);
}

void type(TeamContextLimitField* limit, const QString& tokens) {
    limit->choice()->setCurrentIndex(limit->choice()->count() - 1);
    limit->field()->setText(tokens);
}

QString rowNote(const TeamMembersFields& members, const char* role) {
    auto* note = members.findChild<QLabel*>(QStringLiteral("teamMemberNote_") + role);
    return note->isHidden() ? QString{} : note->text();
}

} // namespace

class TeamFormFieldsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }
    void init() { faifo::Appearance::instance().setZoom(1.0); }

    void columnsDropAsTheFormNarrows_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<qreal>("zoom");
        QTest::addColumn<int>("columns");
        QTest::newRow("wide") << 852 << 1.0 << 4;
        QTest::newRow("medium") << 600 << 1.0 << 2;
        QTest::newRow("narrow") << 340 << 1.0 << 1;
        QTest::newRow("wide, large") << 852 << 1.5 << 2;
    }
    void columnsDropAsTheFormNarrows() {
        QFETCH(int, width);
        QFETCH(qreal, zoom);
        QFETCH(int, columns);
        faifo::Appearance::instance().setZoom(zoom);
        QWidget form;
        auto* grid = new TeamFieldGrid(&form);
        QList<TeamField*> cells;
        for (const int span : {1, 1, 2, 2, 1, 1}) {
            cells.append(new TeamField(QStringLiteral("Label %1").arg(cells.size()),
                                       new faifo::TextField, true));
            grid->add(cells.last(), span);
        }
        QCOMPARE(grid->columns(width), columns);
        form.resize(width, grid->heightForWidth(width));
        form.show();
        QVERIFY(QTest::qWaitForWindowExposed(&form));
        for (int i = 0; i < cells.size(); ++i) {
            QVERIFY(form.rect().contains(cells.at(i)->geometry()));
            for (int j = 0; j < i; ++j)
                QVERIFY(!cells.at(i)->geometry().intersects(cells.at(j)->geometry()));
        }
        // The first two share a row only when there is more than one column.
        QCOMPARE(cells.at(0)->y() == cells.at(1)->y(), columns > 1);
        QCOMPARE(cells.at(0)->y() == cells.at(2)->y(), columns == 4);
        if (columns == 4)
            QCOMPARE(cells.at(2)->x(), cells.at(4)->x());
    }

    void fieldShowsItsErrorInPlaceOfHelp() {
        auto* control = new faifo::TextField;
        TeamField field(QStringLiteral("Automatic turns"), control, false);
        QCOMPARE(field.note(), QString{});
        field.setHelp(QStringLiteral("0 for no limit"));
        field.setError(QStringLiteral("Type a number."));
        QCOMPARE(field.note(), QStringLiteral("Type a number."));
        QCOMPARE(control->accessibleDescription(), QStringLiteral("Type a number."));
        field.setError({});
        QCOMPARE(field.note(), QStringLiteral("0 for no limit"));
    }

    void keyboardOpensTheInfo() {
        QWidget form;
        auto* grid = new TeamFieldGrid(&form);
        auto* before = new faifo::TextField;
        auto* control = new faifo::TextField;
        grid->add(new TeamField(QStringLiteral("Name"), before, true));
        auto* field = new TeamField(QStringLiteral("Goal"), control, true);
        field->setInfo(QStringLiteral("About the goal"), QStringLiteral("What the team is for."));
        grid->add(field);
        form.resize(700, 120);
        form.show();
        form.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&form));
        before->setFocus();
        QTest::keyClick(before, Qt::Key_Tab);
        QWidget* info = QApplication::focusWidget();
        QCOMPARE(info->accessibleName(), QStringLiteral("About the goal"));
        QCOMPARE(info->accessibleDescription(), QStringLiteral("What the team is for."));
        QTRY_VERIFY(QToolTip::isVisible());
        QVERIFY(QToolTip::text().contains(QStringLiteral("What the team is for.")));
        QTest::keyClick(info, Qt::Key_Tab);
        QCOMPARE(QApplication::focusWidget(), control);
        QTRY_VERIFY(!QToolTip::isVisible());
    }

    void newTeamStartsFromTheDefaults() {
        TeamMembersFields members;
        QCOMPARE(members.developers(), 2);
        QCOMPARE(members.reviewers(), 1);
        QCOMPARE(members.total(), 4);
        QCOMPARE(members.limits(), (QJsonObject{{"leader_compact_tokens", 150000},
                                                {"reviewer_compact_tokens", 0},
                                                {"context_reset_tokens", 0}}));
    }

    void keepsWhatIsChosenAndTyped() {
        TeamMembersFields members;
        choose(members.limit("leader"), QStringLiteral("Native"));
        type(members.limit("developer"), QStringLiteral("175,000"));
        type(members.limit("reviewer"), QStringLiteral("250000"));
        QVERIFY(members.checkLimits());
        QCOMPARE(members.limits(), (QJsonObject{{"leader_compact_tokens", 0},
                                                {"reviewer_compact_tokens", 250000},
                                                {"context_reset_tokens", 175000}}));
    }

    void saysWhatIsWrongUnderItsRow() {
        TeamMembersFields members;
        members.resize(852, members.heightForWidth(852));
        members.show();
        members.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&members));
        type(members.limit("developer"), QStringLiteral("5000"));
        QVERIFY(!members.checkLimits());
        QVERIFY(!rowNote(members, "developer").isEmpty());
        QCOMPARE(rowNote(members, "developer"), members.limit("developer")->error());
        QCOMPARE(rowNote(members, "leader"), QString{});
        QVERIFY(members.limit("developer")->field()->hasFocus());
        // The engine's word about the agent comes before it, and leaves on its own.
        members.setAgentError(QStringLiteral("developer"), QStringLiteral("No such model."));
        QCOMPARE(rowNote(members, "developer"), QStringLiteral("No such model."));
        members.setAgentError(QStringLiteral("developer"), {});
        QCOMPARE(rowNote(members, "developer"), members.limit("developer")->error());
    }

    void aTeamWithoutAReviewerKeepsTheDefault() {
        TeamMembersFields members;
        type(members.limit("reviewer"), QStringLiteral("5"));
        QVERIFY(!members.checkLimits());
        QSignalSpy counted(&members, &TeamMembersFields::countChanged);
        members.findChild<faifo::Select*>("teamReviewerCount")->setCurrentIndex(0);
        QCOMPARE(counted.count(), 1);
        QCOMPARE(members.total(), 3);
        QVERIFY(!members.agentButton("reviewer")->isEnabled());
        QVERIFY(!members.limit("reviewer")->isEnabled());
        QCOMPARE(rowNote(members, "reviewer"), QStringLiteral("No reviewer: the leader reviews"));
        QVERIFY(members.checkLimits());
        QCOMPARE(members.limits().value("reviewer_compact_tokens").toInt(-1), 0);
        // What was typed is there again with a reviewer.
        members.findChild<faifo::Select*>("teamReviewerCount")->setCurrentIndex(1);
        QVERIFY(!members.checkLimits());
    }

    void anOlderEngineTakesNoLimits() {
        TeamDirectory teams;
        QSignalSpy changed(&teams, &TeamDirectory::contextLimitsSupportChanged);
        QVERIFY(!teams.contextLimitsSupported());
        teams.setContextLimitsSupported(true);
        teams.setContextLimitsSupported(true);
        QCOMPARE(changed.count(), 1);

        TeamMembersFields members;
        type(members.limit("leader"), QStringLiteral("5"));
        members.setLimitsSupported(false);
        QVERIFY(members.limits().isEmpty());
        QVERIFY(members.checkLimits());
        auto* note = members.findChild<QLabel*>("teamContextNote");
        QVERIFY(note->text().contains(QStringLiteral("Update FaifoEngine")));
        for (const char* role : {"leader", "developer", "reviewer"}) {
            QVERIFY(!members.limit(role)->isEnabled());
            QCOMPARE(members.limit(role)->choice()->currentText(), QStringLiteral("Not available"));
            QVERIFY(members.agentButton(role)->isEnabled());
        }
        members.setLimitsSupported(true);
        QVERIFY(members.limit("developer")->isEnabled());
        QCOMPARE(members.limits().value("leader_compact_tokens").toInt(), 150000);
    }

    void anAlertSaysTheLeadersLimitWaitsForPlanning() {
        TeamMembersFields members;
        auto* alert = members.findChild<faifo::Banner*>("teamLeaderAfterPlanning");
        QVERIFY(alert);
        // An engine without the rule promises nothing.
        QVERIFY(alert->isHidden());
        const int without = members.heightForWidth(560);
        members.setLeaderAfterPlanning(true);
        QVERIFY(!alert->isHidden());
        QVERIFY(members.heightForWidth(560) > without);
        members.limit("leader")->load(0);
        members.setLimitsSupported(false);
        QVERIFY(alert->isHidden());
    }

    void membersFit_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<qreal>("zoom");
        QTest::addColumn<bool>("handover");
        QTest::newRow("handover, wide") << 852 << 1.0 << true;
        QTest::newRow("handover, medium") << 660 << 1.0 << true;
        QTest::newRow("handover, narrow") << 340 << 1.0 << true;
        QTest::newRow("handover, large") << 852 << 1.5 << true;
        QTest::newRow("wide") << 852 << 1.0 << false;
        QTest::newRow("medium") << 560 << 1.0 << false;
        QTest::newRow("narrow") << 340 << 1.0 << false;
        QTest::newRow("large") << 852 << 1.5 << false;
        QTest::newRow("narrow, large") << 560 << 1.5 << false;
    }
    void membersFit() {
        QFETCH(int, width);
        QFETCH(qreal, zoom);
        QFETCH(bool, handover);
        faifo::Appearance::instance().setZoom(zoom);
        TeamMembersFields members;
        members.setHandoverSupported(handover);
        if (handover)
            type(members.handover(), QStringLiteral("5"));
        for (const char* role : {"leader", "developer", "reviewer"}) {
            members.setAgentText(role, QStringLiteral("Claude Opus 5.6 · Extra high"));
            type(members.limit(role), QStringLiteral("5"));
        }
        members.checkLimits();
        members.resize(width, members.heightForWidth(width));
        members.show();
        QVERIFY(QTest::qWaitForWindowExposed(&members));
        members.resize(width, members.heightForWidth(width));
        QTest::qWait(20);
        const QList<QWidget*> children = members.findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
        for (int i = 0; i < children.size(); ++i) {
            const QWidget* child = children.at(i);
            if (!child->isVisible())
                continue;
            const QString what = child->objectName() + ' ' + child->accessibleName();
            QVERIFY2(members.rect().contains(in(child, &members)), qPrintable(what));
            for (int j = 0; j < i; ++j)
                if (children.at(j)->isVisible())
                    QVERIFY2(
                        !child->geometry().intersects(children.at(j)->geometry()),
                        qPrintable(what + QStringLiteral(" over ") + children.at(j)->objectName()));
            if (const auto* label = qobject_cast<const QLabel*>(child)) {
                if (label->wordWrap())
                    QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                             qPrintable(label->text()));
                else
                    QVERIFY2(label->width() >= label->sizeHint().width(),
                             qPrintable(label->text()));
            }
        }
    }

    void tabFollowsTheRows() {
        for (const int width : {852, 340}) {
            TeamMembersFields members;
            members.resize(width, members.heightForWidth(width));
            members.show();
            members.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&members));
            members.findChild<QWidget*>("teamMembersInfo")->setFocus();
            QList<QWidget*> expected;
            if (width == 852)
                expected.append(members.findChild<QWidget*>("teamContextInfo"));
            expected << members.agentButton("leader") << members.limit("leader")->choice()
                     << members.findChild<QWidget*>("teamDeveloperCount")
                     << members.agentButton("developer") << members.limit("developer")->choice()
                     << members.findChild<QWidget*>("teamReviewerCount")
                     << members.agentButton("reviewer") << members.limit("reviewer")->choice();
            for (QWidget* next : std::as_const(expected)) {
                QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
                QVERIFY2(QApplication::focusWidget() == next,
                         qPrintable(QStringLiteral("%1, not %2")
                                        .arg(QApplication::focusWidget()->objectName(),
                                             next->objectName())));
            }
        }
    }
};

QTEST_MAIN(TeamFormFieldsTest)
#include "TeamFormFieldsTest.moc"
