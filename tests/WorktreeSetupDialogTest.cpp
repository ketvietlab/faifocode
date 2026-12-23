#include "app/WorktreeSetupDialog.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"
#include "app/WorktreeSetupForm.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QLayout>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtTest>

namespace {
// The daemon's side: answers previews for what was asked, keeps what was started and stopped.
struct Daemon {
    QJsonObject problem;
    QJsonObject job;
    QJsonObject startAnswer;
    QString content{"one"}; // of the configuration
    QStringList approvals;  // digests the person approved
    QString previewError;
    int completed{0};
    bool hasSetup{true};
    bool hasBuild{true};
    QString brokenBase;  // the branch `problem` is about; empty for every branch
    bool release{false}; // another branch to choose
    QList<QJsonObject> previews;
    QList<QJsonObject> starts;
    QList<QJsonObject> stops;
    QList<QJsonObject> revokes;
    QList<QJsonObject> statuses;

    static QString placeOf(const QJsonObject& asked) {
        const auto labels = asked.value("runs_on").toArray();
        return labels.isEmpty() ? QStringLiteral("here") : labels.first().toString();
    }
    [[nodiscard]] QStringList approvedAt(const QString& place) const {
        return approvals.filter(QRegularExpression('@' + QRegularExpression::escape(place) + '$'));
    }
    [[nodiscard]] QJsonArray places() const {
        QStringList found;
        for (const auto& digest : approvals)
            found.append(digest.section('@', 1));
        found.removeDuplicates();
        found.sort();
        QJsonArray result;
        for (const auto& place : std::as_const(found))
            result.append(place == "here" ? QJsonValue() : QJsonValue(QJsonArray{place}));
        return result;
    }
    [[nodiscard]] QJsonObject preview(const QJsonObject& asked) const {
        QJsonArray steps{QJsonObject{{"section", "setup"},
                                     {"name", "Install packages"},
                                     {"command", "npm ci"},
                                     {"directory", "web"},
                                     {"runs", true}},
                         QJsonObject{{"section", "setup"},
                                     {"name", "Generate code"},
                                     {"command", "sh scripts/generate.sh"},
                                     {"directory", "."},
                                     {"runs", true}}};
        const bool build = asked.value("build").toBool();
        if (!hasSetup)
            steps = {};
        // Every step of the file is approved, so every one is shown.
        if (hasBuild)
            steps.append(QJsonObject{{"section", "build"},
                                     {"name", "Build the app"},
                                     {"command", "npm run build"},
                                     {"directory", "web"},
                                     {"runs", build}});
        const auto labels = asked.value("runs_on").toArray();
        const QJsonObject main{{"ref", "refs/heads/main"},
                               {"label", "main"},
                               {"reason", "recorded"},
                               {"commit", "0123456789abcdef"}};
        const QJsonObject other{{"ref", "refs/heads/release"},
                                {"label", "release"},
                                {"reason", "main_checkout"},
                                {"commit", "fedcba9876543210"}};
        const auto base = asked.value("base_ref") == other.value("ref") && release ? other : main;
        const auto problem =
            this->problem.isEmpty() || brokenBase.isEmpty() || base.value("ref") == brokenBase
                ? this->problem
                : QJsonObject();
        const auto code = problem.value("code").toString();
        const auto state = code == "config_missing"   ? "missing"
                           : code == "config_invalid" ? "invalid"
                                                      : "ready";
        const auto place = placeOf(asked);
        const auto digest = problem.isEmpty() ? content + '@' + place : QString();
        QJsonObject reply{
            {"ok", true},
            {"worktree_path", "/work/app-feature"},
            {"branch", "feature/login"},
            {"context_revision", 3},
            {"machine", "studio"},
            {"config",
             QJsonObject{{"path", ".faifocode/worktree.yaml"}, {"state", state}, {"base", base}}},
            {"base_candidates", release ? QJsonArray{main, other} : QJsonArray{main}},
            {"has_setup", hasSetup},
            {"has_build", hasBuild},
            {"has_test", false},
            {"build", build},
            {"test", false},
            {"runs_on", labels.isEmpty() ? QJsonValue() : QJsonValue(labels)},
            {"steps", problem.isEmpty() ? steps : QJsonArray()},
            {"files", QJsonArray{"web/package-lock.json"}},
            {"finished", QJsonObject{{"completed", completed}, {"total", 2}}},
            {"digest", digest},
            {"approved", approvals.contains(digest)},
            {"approved_other", !approvals.contains(digest) && !approvedAt(place).isEmpty()},
            {"approved_places", places()}};
        if (!problem.isEmpty())
            reply.insert("problem", problem);
        else if (!hasSetup && !build)
            reply.insert("problem", QJsonObject{{"code", "no_setup"}, {"message", "No setup."}});
        if (!job.isEmpty())
            reply.insert("job", job);
        return reply;
    }
    faifocode::ExecutionWorktreeRequest request() {
        return [this](const QString& type, const QJsonObject& payload, auto done) {
            if (type == "session.setup.preview") {
                previews.append(payload);
                if (previewError.isEmpty())
                    done(preview(payload), {});
                else
                    done({}, previewError);
            } else if (type == "session.setup.start") {
                starts.append(payload);
                done(startAnswer.isEmpty() ? QJsonObject{{"ok", true}} : startAnswer, {});
            } else if (type == "session.setup.revoke") {
                revokes.append(payload);
                for (const auto& digest : approvedAt(placeOf(payload)))
                    approvals.removeAll(digest);
                done(preview(payload), {});
            } else if (type == "session.setup.stop") {
                stops.append(payload);
                job.insert("state", "stopping");
                done({{"ok", true}}, {});
            } else {
                statuses.append(payload);
                done({{"ok", true}, {"job", job}}, {});
            }
        };
    }
    static faifocode::runners::Requester runners(const QJsonArray& rows) {
        return [rows](const QString&, const QJsonObject&, auto done) {
            done({{"ok", true}, {"runners", rows}, {"complete", true}}, {});
        };
    }
};

template <typename T> T* find(QWidget& window, const char* name) {
    auto* found = window.findChild<T*>(name);
    if (!found)
        qFatal("no %s", name);
    return found;
}

} // namespace

class WorktreeSetupDialogTest final : public QObject {
    Q_OBJECT
  private slots:
    // As in the app, the theme manager exists before any dialog.
    void initTestCase() {
        // Its own settings and theme file: tests that run beside each other would otherwise
        // switch each other's theme.
        QVERIFY(settings_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        theme_ = std::make_unique<faifocode::ThemeManager>(*qApp, nullptr, settings_.path());
    }
    void cleanupTestCase() { theme_.reset(); }
    void init() {
        window_ = std::make_unique<QWidget>();
        window_->resize(900, 820);
        window_->show();
    }
    void cleanup() { window_.reset(); }

    void nothingIsChosenOrStartedForThePerson() {
        Daemon daemon;
        open(daemon);
        QVERIFY(!button("worktreeSetupHere")->isChecked());
        QVERIFY(!button("worktreeSetupRunner")->isChecked());
        QVERIFY(!button("worktreeSetupStart")->isEnabled());
        QVERIFY(!shown("worktreeSetupCommands"));
        QVERIFY(daemon.starts.isEmpty());
        look("1-choose-place");
    }

    void theExactCommandsAreReadBeforeTheyRun() {
        Daemon daemon;
        open(daemon);
        button("worktreeSetupHere")->click();
        const auto commands = find<faifo::TextArea>(*window_, "worktreeSetupCommands")->text();
        QVERIFY(commands.contains("npm ci"));
        QVERIFY(commands.contains("in web"));
        QVERIFY(commands.contains("sh scripts/generate.sh"));
        const auto source = find<QLabel>(*window_, "worktreeSetupSource")->text();
        for (const auto* fact : {".faifocode/worktree.yaml", "012345678", "studio", "app-feature"})
            QVERIFY2(source.contains(fact), qPrintable(source));
        QVERIFY(source.contains("from main at"));
        // The build is approved with the rest, and said not to run now.
        QVERIFY(commands.contains("npm run build") && commands.contains("not this time"));
        QVERIFY(find<QLabel>(*window_, "worktreeSetupFiles")->text().contains("package-lock.json"));
        const auto* approval = find<faifo::Banner>(*window_, "worktreeSetupApproval");
        QVERIFY(approval->message().contains("every worktree of this repository"));
        QVERIFY(approval->message().contains("no sandbox") &&
                approval->message().contains("your account"));
        QVERIFY(!shown("worktreeSetupWithdraw"));
        auto* start = button("worktreeSetupStart");
        QCOMPARE(start->text(), QStringLiteral("Approve and set up"));
        QVERIFY(!start->isEnabled());
        button("worktreeSetupRead")->click();
        QVERIFY(start->isEnabled());
        look("2-approve-here");
        // What the user must tick is in view without scrolling. The room above the usual window is
        // for a font that wraps a line or two more.
        window_->resize(900, 880);
        const auto* read = button("worktreeSetupRead");
        QTRY_COMPARE(read->visibleRegion().boundingRect(), read->rect());
        // The approval is for the file: building as well needs no other.
        button("worktreeSetupBuild")->click();
        QVERIFY(button("worktreeSetupRead")->isChecked());
        QVERIFY(!find<faifo::TextArea>(*window_, "worktreeSetupCommands")
                     ->text()
                     .contains("not this time"));
        // Another file is.
        daemon.content = "two";
        button("worktreeSetupBuild")->click();
        QVERIFY(!start->isEnabled());
        QVERIFY(!button("worktreeSetupRead")->isChecked());
        button("worktreeSetupRead")->click();
        button("worktreeSetupBuild")->click();
        start->click();
        QCOMPARE(daemon.starts.size(), 1);
        const auto sent = daemon.starts.first();
        QCOMPARE(sent.value("digest").toString(), QStringLiteral("two@here"));
        QCOMPARE(sent.value("approve").toBool(), true);
        QCOMPARE(sent.value("build").toBool(), true);
        QCOMPARE(sent.value("expected_context_revision").toInt(), 3);
        QVERIFY(!sent.contains("runs_on"));
        QVERIFY(!sent.value("client_request_id").toString().isEmpty());
        QCOMPARE(started_, 1);
        QTRY_VERIFY(!window_->findChild<faifo::Dialog*>("worktreeSetupDialog"));
    }

    // Approved once, a click starts it, in any worktree of the repository, until it is withdrawn.
    void aStoredApprovalIsUsedAndCanBeWithdrawn() {
        Daemon daemon;
        daemon.approvals = {"one@here"};
        open(daemon, {runner("run_aaaaaaaaaaaa", "forge", "idle")});
        button("worktreeSetupHere")->click();
        const auto* approval = find<faifo::Banner>(*window_, "worktreeSetupApproval");
        QCOMPARE(approval->title(), QStringLiteral("You approved these commands"));
        QVERIFY(!shown("worktreeSetupRead") && shown("worktreeSetupWithdraw"));
        QCOMPARE(button("worktreeSetupStart")->text(), QStringLiteral("Set up"));
        QVERIFY(button("worktreeSetupStart")->isEnabled());
        look("11-approved");
        // A Runner is another place.
        button("worktreeSetupRunner")->click();
        QVERIFY(shown("worktreeSetupRead") && !shown("worktreeSetupWithdraw"));
        button("worktreeSetupHere")->click();
        button("worktreeSetupWithdraw")->click();
        QCOMPARE(daemon.revokes.size(), 1);
        QVERIFY(!daemon.revokes.first().contains("runs_on"));
        QCOMPARE(approval->title(), QStringLiteral("You have not approved these commands yet"));
        QVERIFY(shown("worktreeSetupRead") && !shown("worktreeSetupWithdraw"));
        QVERIFY(!button("worktreeSetupStart")->isEnabled());
        QVERIFY(daemon.starts.isEmpty());
    }

    // The file changed, and the version approved before would still run if it came back.
    void anEarlierVersionCanStillBeWithdrawn() {
        Daemon daemon;
        daemon.approvals = {"one@here", "one@os:linux"};
        daemon.content = "two";
        open(daemon, {runner("run_aaaaaaaaaaaa", "forge", "idle")});
        QVERIFY(held().isEmpty());
        const auto* approval = find<faifo::Banner>(*window_, "worktreeSetupApproval");
        for (const auto* place : {"worktreeSetupHere", "worktreeSetupRunner"}) {
            button(place)->click();
            QCOMPARE(approval->title(),
                     QStringLiteral("The commands changed since you approved them"));
            QVERIFY(approval->message().contains("earlier approved version can still run"));
            QVERIFY(shown("worktreeSetupRead") && shown("worktreeSetupWithdraw"));
            QVERIFY(button("worktreeSetupWithdraw")->isEnabled());
            QVERIFY(!button("worktreeSetupStart")->isEnabled());
            QVERIFY(held().isEmpty());
        }
        button("worktreeSetupWithdraw")->click();
        QCOMPARE(daemon.revokes.size(), 1);
        QCOMPARE(daemon.revokes.last().value("runs_on").toArray(), QJsonArray{"os:linux"});
        QCOMPARE(daemon.approvals, QStringList{"one@here"});
        QCOMPARE(approval->title(), QStringLiteral("You have not approved these commands yet"));
        QVERIFY(shown("worktreeSetupRead") && !shown("worktreeSetupWithdraw"));
        button("worktreeSetupHere")->click();
        button("worktreeSetupWithdraw")->click();
        QVERIFY(!daemon.revokes.last().contains("runs_on"));
        QVERIFY(daemon.approvals.isEmpty() && !shown("worktreeSetupWithdraw"));
        QVERIFY(daemon.starts.isEmpty());
    }

    // No commands to show, or a setup at work: what was approved is still listed, by its place.
    void anApprovalCanBeWithdrawnWhenNothingCanBeChosen_data() {
        QTest::addColumn<QString>("why");
        for (const auto* why : {"config_missing", "config_invalid", "directory_missing", "live"})
            QTest::newRow(why) << QString(why);
    }
    void anApprovalCanBeWithdrawnWhenNothingCanBeChosen() {
        QFETCH(QString, why);
        Daemon daemon;
        daemon.approvals = {"one@here", "one@os:linux"};
        if (why == "live")
            daemon.job = {{"task_id", "job-1"},
                          {"state", "queued"},
                          {"live", true},
                          {"progress", QJsonObject()}};
        else
            daemon.problem = {{"code", why}, {"message", "It cannot be used."}};
        open(daemon); // no Runner is paired any more
        QVERIFY(!button("worktreeSetupWithdraw")->isVisible());
        auto rows = held();
        QCOMPARE(rows.size(), 2);
        QVERIFY(rows.at(0)->title().contains("studio"));
        QVERIFY(rows.at(1)->title().contains("os:linux"));
        look("12-earlier-approval-" + QString(why).replace('_', '-'));
        withdrawIn(rows.at(1))->click();
        QCOMPARE(daemon.revokes.last().value("runs_on").toArray(), QJsonArray{"os:linux"});
        QCOMPARE(daemon.approvals, QStringList{"one@here"});
        rows = held();
        QCOMPARE(rows.size(), 1);
        QVERIFY(rows.first()->title().contains("studio"));
        withdrawIn(rows.first())->click();
        QCOMPARE(daemon.revokes.size(), 2);
        QVERIFY(!daemon.revokes.last().contains("runs_on"));
        QVERIFY(daemon.approvals.isEmpty() && held().isEmpty());
        QVERIFY(daemon.starts.isEmpty() && daemon.stops.isEmpty());
    }

    // The scroll bar takes width, which wraps the text into more lines. It still goes away once
    // everything fits without it.
    void theScrollBarDoesNotKeepItselfNeeded() {
        auto* form = new faifocode::WorktreeSetupForm;
        auto* layout = new QVBoxLayout(form);
        auto* label = new QLabel(QStringLiteral("some words to wrap ").repeated(20), form);
        label->setWordWrap(true);
        layout->addWidget(label);
        faifocode::WorktreeSetupScroll scroll(form);
        const int bar = scroll.verticalScrollBar()->sizeHint().width();
        int wide = 300;
        while (wide < 600 && layout->heightForWidth(wide) == layout->heightForWidth(wide - bar))
            ++wide;
        const int tall = layout->heightForWidth(wide);
        QVERIFY(tall < layout->heightForWidth(wide - bar));
        scroll.resize(wide, tall - 20);
        scroll.show();
        QTRY_VERIFY(scroll.verticalScrollBar()->isVisible());
        scroll.resize(wide, tall);
        QTRY_VERIFY(!scroll.verticalScrollBar()->isVisible());
        QCOMPARE(form->size(), QSize(wide, tall));
    }

    // A larger interface in the same window scrolls: the buttons stay in the card and the
    // approval can be reached.
    void everyZoomStepKeepsTheApprovalReachable() {
        auto& appearance = faifo::Appearance::instance();
        const auto restore =
            qScopeGuard([&appearance, zoom = appearance.zoom()] { appearance.setZoom(zoom); });
        Daemon daemon;
        open(daemon);
        button("worktreeSetupHere")->click();
        auto* dialog = find<faifo::Dialog>(*window_, "worktreeSetupDialog");
        auto* scroll = dialog->card()->findChild<QScrollArea*>();
        QVERIFY(scroll);
        for (const qreal zoom : {0.8, 1.0, 1.25, 1.5}) {
            appearance.setZoom(zoom);
            QTest::qWait(80);
            const auto card = dialog->card()->rect();
            for (const auto* name : {"worktreeSetupStart", "worktreeSetupCancel"}) {
                auto* footer = button(name);
                QVERIFY2(
                    card.contains(QRect(footer->mapTo(dialog->card(), QPoint()), footer->size())),
                    qPrintable(QStringLiteral("%1 at %2").arg(name).arg(zoom)));
            }
            auto* read = button("worktreeSetupRead");
            // The card takes its new size over a few turns of the event loop.
            const bool reached = QTest::qWaitFor([&] {
                scroll->ensureWidgetVisible(read);
                const QRect seen(read->mapTo(scroll->viewport(), QPoint()), read->size());
                return scroll->viewport()->rect().contains(seen);
            });
            QVERIFY2(reached, qPrintable(QString::number(zoom)));
            QVERIFY(scroll->horizontalScrollBar()->maximum() == 0);
        }
    }

    void aRunnerIsChosenByItsLabelAndABusyPoolWaits() {
        Daemon daemon;
        open(daemon, {runner("run_aaaaaaaaaaaa", "forge", "busy")});
        button("worktreeSetupRunner")->click();
        QCOMPARE(daemon.previews.last().value("runs_on").toArray().size(), 1);
        bool waits = false;
        for (const auto* label : window_->findChildren<QLabel*>())
            waits = waits || (label->isVisible() &&
                              label->text().contains("does not run on this machine instead"));
        QVERIFY(waits);
        QCOMPARE(button("worktreeSetupStart")->text(), QStringLiteral("Approve and send"));
        button("worktreeSetupRead")->click();
        look("3-approve-runner");
        button("worktreeSetupStart")->click();
        QCOMPARE(daemon.starts.first().value("runs_on").toArray(),
                 (QJsonArray{find<QComboBox>(*window_, "worktreeSetupLabel")->currentText()}));
    }
    void withoutAPairedRunnerOnlyThisMachineIsOffered() {
        Daemon daemon;
        open(daemon);
        QVERIFY(!button("worktreeSetupRunner")->isEnabled());
        QVERIFY(button("worktreeSetupHere")->isEnabled());
    }

    void anApprovalThatNoLongerHoldsIsAskedAgain() {
        Daemon daemon;
        open(daemon);
        button("worktreeSetupHere")->click();
        button("worktreeSetupRead")->click();
        daemon.approvals = {"one@here"};
        daemon.content = "two";
        daemon.startAnswer = {
            {"ok", false}, {"error_code", "approval_changed"}, {"preview", daemon.preview({})}};
        button("worktreeSetupStart")->click();
        QCOMPARE(started_, 0);
        QVERIFY(!button("worktreeSetupRead")->isChecked());
        QVERIFY(!button("worktreeSetupStart")->isEnabled());
        QCOMPARE(find<faifo::Banner>(*window_, "worktreeSetupApproval")->title(),
                 QStringLiteral("The commands changed since you approved them"));
        look("4-changed");
        daemon.startAnswer = {};
        button("worktreeSetupRead")->click();
        button("worktreeSetupStart")->click();
        QCOMPARE(daemon.starts.last().value("digest").toString(), QStringLiteral("two@here"));
    }

    void aFailedRunSaysWhereAndIsTriedAgain() {
        Daemon daemon;
        daemon.completed = 1;
        daemon.approvals = {"one@here"};
        daemon.job = {{"state", "failed"},
                      {"live", false},
                      {"progress", QJsonObject{{"outcome", "failed"},
                                               {"name", "Generate code"},
                                               {"step", 2},
                                               {"total", 2},
                                               {"exit_code", 3}}}};
        open(daemon);
        const auto* notice = find<faifo::Banner>(*window_, "worktreeSetupNotice");
        QVERIFY(notice->isVisible());
        QVERIFY(notice->message().contains("Generate code"));
        QVERIFY(notice->message().contains("code 3"));
        button("worktreeSetupHere")->click();
        // The commands were approved before; the click is the intent.
        QVERIFY(!shown("worktreeSetupRead"));
        look("5-failed");
        button("worktreeSetupFresh")->click();
        button("worktreeSetupStart")->click();
        QCOMPARE(daemon.starts.first().value("fresh").toBool(), true);
    }

    void aLiveSetupIsShownAndCanBeStopped() {
        Daemon daemon;
        daemon.job = {
            {"task_id", "t"},
            {"state", "running"},
            {"live", true},
            {"progress", QJsonObject{{"name", "Install packages"}, {"step", 1}, {"total", 2}}}};
        open(daemon);
        const auto* notice = find<faifo::Banner>(*window_, "worktreeSetupNotice");
        QVERIFY2(notice->title().contains("Step 1 of 2"), qPrintable(notice->title()));
        QVERIFY(!shown("worktreeSetupStart"));
        QVERIFY(!shown("worktreeSetupHere"));
        look("6-running");
        button("worktreeSetupStop")->click();
        QCOMPARE(daemon.stops.first().value("task_id").toString(), QStringLiteral("t"));
        QVERIFY(!button("worktreeSetupStop")->isEnabled());
        daemon.job = {{"task_id", "t"}, {"state", "cancelled"}, {"live", false}};
        QTRY_VERIFY_WITH_TIMEOUT(shown("worktreeSetupHere"), 10000);
    }

    void aMissingOrBrokenConfigurationIsExplained() {
        {
            Daemon daemon;
            daemon.problem = {{"code", "config_missing"}, {"message", "main has none."}};
            open(daemon);
            const auto* notice = find<faifo::Banner>(*window_, "worktreeSetupNotice");
            QVERIFY(notice->message().contains(".faifocode/worktree.yaml"));
            QVERIFY(!shown("worktreeSetupHere"));
            QVERIFY(!button("worktreeSetupStart")->isEnabled());
            look("7-no-configuration");
        }
        cleanup();
        init();
        {
            // What a daemon on Windows answers for this machine.
            Daemon daemon;
            daemon.problem = {{"code", "unsupported_platform"}, {"message", "Needs /bin/sh."}};
            open(daemon);
            const auto* notice = find<faifo::Banner>(*window_, "worktreeSetupNotice");
            QCOMPARE(notice->title(), QStringLiteral("Commands cannot run here"));
            QCOMPARE(notice->message(), QStringLiteral("Needs /bin/sh."));
            QVERIFY(!button("worktreeSetupStart")->isEnabled());
        }
        cleanup();
        init();
        Daemon daemon;
        daemon.problem = {
            {"code", "config_invalid"}, {"message", "“version” must be 1."}, {"line", 4}};
        open(daemon);
        const auto* notice = find<faifo::Banner>(*window_, "worktreeSetupNotice");
        QVERIFY2(notice->message().contains("line 4"), qPrintable(notice->message()));
        look("8-invalid-configuration");
        // Corrected on the branch and read again.
        daemon.problem = {};
        button("worktreeSetupReload")->click();
        QVERIFY(shown("worktreeSetupHere"));
    }
    // The branch that was picked first may lack what another one has.
    void anotherBranchCanBeChosenWhenOneHasNoUsableConfiguration() {
        for (const auto* code : {"config_missing", "config_invalid"}) {
            Daemon daemon;
            daemon.release = true;
            daemon.problem = {{"code", code}, {"message", "Not on main."}};
            daemon.brokenBase = "refs/heads/main";
            open(daemon);
            QVERIFY(!shown("worktreeSetupHere"));
            QVERIFY(shown("worktreeSetupBase"));
            if (code == QLatin1String("config_missing"))
                look("9-another-branch");
            auto* base = find<QComboBox>(*window_, "worktreeSetupBase");
            QCOMPARE(base->currentText(), QStringLiteral("main"));
            base->setCurrentIndex(1);
            emit base->activated(1);
            QCOMPARE(daemon.previews.last().value("base_ref").toString(),
                     QStringLiteral("refs/heads/release"));
            QVERIFY(shown("worktreeSetupHere"));
            button("worktreeSetupHere")->click();
            QCOMPARE(base->currentText(), QStringLiteral("release"));
            QVERIFY(find<QLabel>(*window_, "worktreeSetupSource")->text().contains("fedcba987"));
            cleanup();
            init();
        }
    }
    void aConfigurationWithOnlyABuildOffersIt() {
        Daemon daemon;
        daemon.hasSetup = false;
        open(daemon);
        QVERIFY(shown("worktreeSetupHere"));
        QVERIFY(shown("worktreeSetupBuild"));
        QCOMPARE(button("worktreeSetupBuild")->text(), QStringLiteral("Build"));
        button("worktreeSetupHere")->click();
        QVERIFY(!shown("worktreeSetupCommands"));
        QVERIFY(!button("worktreeSetupStart")->isEnabled());
        look("10-only-a-build");
        button("worktreeSetupBuild")->click();
        QVERIFY(find<faifo::TextArea>(*window_, "worktreeSetupCommands")
                    ->text()
                    .contains("npm run build"));
        button("worktreeSetupRead")->click();
        QCOMPARE(button("worktreeSetupStart")->text(), QStringLiteral("Approve and run"));
        button("worktreeSetupStart")->click();
        QCOMPARE(daemon.starts.first().value("build").toBool(), true);
    }
    void aBuildThatAnotherBranchLacksIsDropped() {
        Daemon daemon;
        open(daemon);
        button("worktreeSetupHere")->click();
        button("worktreeSetupBuild")->click();
        daemon.hasBuild = false;
        button("worktreeSetupHere")->click();
        QVERIFY(!button("worktreeSetupBuild")->isChecked());
        QCOMPARE(daemon.previews.last().value("build").toBool(), false);
    }
    // Every request names the job it was opened for.
    void tryingAJobAgainStaysWithThatJob() {
        Daemon daemon;
        daemon.job = {{"task_id", "newer"}, {"state", "running"}, {"live", true}};
        open(daemon, {}, "earlier");
        button("worktreeSetupStop")->click();
        daemon.job = {{"task_id", "newer"}, {"state", "cancelled"}, {"live", false}};
        QTRY_VERIFY_WITH_TIMEOUT(shown("worktreeSetupHere"), 10000);
        button("worktreeSetupHere")->click();
        button("worktreeSetupRead")->click();
        button("worktreeSetupStart")->click();
        QCOMPARE(daemon.starts.size(), 1);
        QVERIFY(!daemon.statuses.isEmpty());
        for (const auto& sent : daemon.previews + daemon.starts + daemon.stops + daemon.statuses)
            QCOMPARE(sent.value("setup_task_id").toString(), QStringLiteral("earlier"));
    }
    void aDaemonThatCannotAnswerIsSaidWithARetry() {
        Daemon daemon;
        daemon.previewError = "Start a conversation before choosing its execution worktree.";
        open(daemon);
        QVERIFY(find<faifo::Banner>(*window_, "worktreeSetupNotice")
                    ->message()
                    .contains("Start a conversation"));
        daemon.previewError.clear();
        button("worktreeSetupReload")->click();
        QVERIFY(shown("worktreeSetupHere"));
    }

  private:
    static QJsonObject runner(const QString& id, const QString& name, const QString& state) {
        return {{"runner_id", id},
                {"name", name},
                {"os", "linux"},
                {"arch", "x86_64"},
                {"labels", QJsonArray{"os:linux"}},
                {"state", state},
                {"pinned", true},
                {"paired_with_this_machine", true}};
    }
    void open(Daemon& daemon, const QJsonArray& runners = {}, const QString& taskId = {}) {
        started_ = 0;
        faifocode::showWorktreeSetupDialog(window_.get(), daemon.request(),
                                           Daemon::runners(runners), taskId,
                                           [this] { ++started_; });
        QVERIFY(find<faifo::Dialog>(*window_, "worktreeSetupDialog")->isVisible());
    }
    // Both themes on the open dialog: its text follows, and it scrolls only when the window is
    // too short. FAIFOCODE_SETUP_CAPTURE_DIR saves what each looks like.
    void look(const QString& name) {
        using Mode = faifocode::ThemeManager::Mode;
        const auto dir = qEnvironmentVariable("FAIFOCODE_SETUP_CAPTURE_DIR");
        for (const auto mode : {Mode::Dark, Mode::Light}) {
            theme_->setMode(mode);
            auto* dialog = find<faifo::Dialog>(*window_, "worktreeSetupDialog");
            const bool light = mode == Mode::Light;
            // Every text follows the theme.
            const auto behind = [&]() -> QString {
                for (const auto* label : dialog->card()->findChildren<QLabel*>()) {
                    if (!label->isVisible() || !label->isEnabled() || label->text().isEmpty())
                        continue;
                    const auto lightness =
                        label->palette().color(QPalette::Active, QPalette::WindowText).lightness();
                    if (light ? lightness >= 150 : lightness <= 105)
                        return label->text();
                }
                return {};
            };
            QTRY_COMPARE(behind(), QString());
            // The dialog fits what it shows: no text or button is cut off.
            const auto cut = [&]() -> QString {
                for (const auto* label : dialog->card()->findChildren<QLabel*>()) {
                    if (!label->isVisible() || label->text().isEmpty())
                        continue;
                    const int needed = label->hasHeightForWidth()
                                           ? label->heightForWidth(label->width())
                                           : label->sizeHint().height();
                    if (label->height() < needed)
                        return QStringLiteral("text %1: %2 of %3")
                            .arg(label->text())
                            .arg(label->height())
                            .arg(needed);
                }
                for (const auto* each : dialog->card()->findChildren<QAbstractButton*>()) {
                    QSize needed = each->minimumSizeHint();
                    if (each->hasHeightForWidth())
                        needed.setHeight(each->heightForWidth(each->width()));
                    if (each->isVisible() &&
                        (each->width() < needed.width() || each->height() < needed.height()))
                        return QStringLiteral("button %1: %2x%3 of %4x%5")
                            .arg(each->text())
                            .arg(each->width())
                            .arg(each->height())
                            .arg(needed.width())
                            .arg(needed.height());
                }
                return {};
            };
            QTRY_COMPARE(cut(), QString());
            const auto* scroll = dialog->card()->findChild<QScrollArea*>();
            QVERIFY(scroll);
            QTRY_VERIFY2(scroll->verticalScrollBar()->maximum() == 0 ||
                             dialog->card()->height() > window_->height() - 80,
                         qPrintable(name));
            // Nor is it taller than that.
            const auto spare = [&] {
                return scroll->viewport()->height() -
                       scroll->widget()->layout()->heightForWidth(scroll->viewport()->width());
            };
            QTRY_VERIFY2(spare() <= 1, qPrintable(QStringLiteral("%1: %2").arg(name).arg(spare())));
            // The scroll bar is there exactly when the content is taller than the room for it, and
            // the content has all of its height.
            const auto scrolls = [&]() -> QString {
                const auto* form = scroll->widget();
                const QSize room = scroll->maximumViewportSize();
                const int needed = form->layout()->heightForWidth(room.width());
                const bool bar = scroll->verticalScrollBar()->isVisible();
                if (bar == (needed > room.height()) &&
                    form->height() >= form->layout()->heightForWidth(form->width()))
                    return {};
                return QStringLiteral("%1: %2 needed, %3 given, room for %4, scroll bar %5")
                    .arg(name)
                    .arg(needed)
                    .arg(form->height())
                    .arg(room.height())
                    .arg(bar);
            };
            QTRY_VERIFY2(scrolls().isEmpty(), qPrintable(scrolls()));
            if (!dir.isEmpty()) {
                QDir().mkpath(dir);
                QVERIFY(window_->grab().save(
                    QStringLiteral("%1/%2-%3.png").arg(dir, name, light ? "light" : "dark")));
            }
        }
    }
    QAbstractButton* button(const char* name) { return find<QAbstractButton>(*window_, name); }
    bool shown(const char* name) { return find<QWidget>(*window_, name)->isVisible(); }
    // The approvals listed by their place, top to bottom.
    QList<faifo::Banner*> held() {
        QList<faifo::Banner*> found;
        for (auto* row : window_->findChildren<faifo::Banner*>("worktreeSetupHeld"))
            if (row->isVisible())
                found.append(row);
        return found;
    }
    static QAbstractButton* withdrawIn(faifo::Banner* row) {
        return find<QAbstractButton>(*row, "worktreeSetupHeldWithdraw");
    }

    QTemporaryDir settings_;
    std::unique_ptr<faifocode::ThemeManager> theme_;
    std::unique_ptr<QWidget> window_;
    int started_{0};
};

QTEST_MAIN(WorktreeSetupDialogTest)
#include "WorktreeSetupDialogTest.moc"
