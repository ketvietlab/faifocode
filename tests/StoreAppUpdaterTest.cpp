// ADR 2026-12-08: the Store package updates from inside FaifoCode and waits for running work.
#include "update/StoreAppUpdater.h"

#include "RelaunchScript.h"
#include "StoreDeadline.h"
#include "StoreUpdateFakes.h"

#include <QTemporaryDir>
#include <QtTest>

using faifocode::StoreAppUpdater;
using faifocode::StoreUpdateHost;
using store_fakes::Result;

namespace {

// The updater with a fake Store, helper and application, all writing into one list of calls.
struct Rig final {
    Rig() {
        auto fakeStore = std::make_unique<store_fakes::FakeStore>(&calls);
        auto fakeHelper = std::make_unique<store_fakes::FakeRelauncher>(&calls);
        store = fakeStore.get();
        helper = fakeHelper.get();
        updater = std::make_unique<StoreAppUpdater>(
            std::move(fakeStore), std::move(fakeHelper),
            std::make_unique<faifocode::store::UpdatePreferences>(directory.filePath("u.ini")));
        StoreUpdateHost host;
        host.holdEngine = [this](bool probe, std::function<void(bool, const QString&)> done) {
            calls.append(probe ? "ask engine" : "hold engine");
            if (!probe && !holdError.isEmpty()) {
                done(false, holdError);
                return;
            }
            done(busy.isEmpty(), busy);
        };
        host.finishEngine = [this](std::function<void()> done) {
            calls.append("finish engine");
            done();
        };
        host.releaseEngine = [this] { calls.append("release engine"); };
        host.suspendEngineStart = [this](bool suspended) {
            calls.append(suspended ? "no engine start" : "engine may start");
        };
        host.saveDocuments = [this] {
            calls.append("save documents");
            return saved;
        };
        host.setInstalling = [](bool) {};
        host.window = [] { return quintptr{1}; };
        host.otherInstances = [this] { return others; };
        host.reopenAfterUpdate = [this](bool reopen) {
            calls.append(reopen ? "Windows may reopen" : "Windows must not reopen");
        };
        host.openStore = [] {};
        host.quit = [this] { calls.append("quit"); };
        updater->setHost(std::move(host));
    }

    // Checks, downloads and forgets the calls that took.
    void reachReady() {
        updater->checkForUpdates();
        calls.clear();
    }

    QTemporaryDir directory;
    QStringList calls;
    store_fakes::FakeStore* store{nullptr};
    store_fakes::FakeRelauncher* helper{nullptr};
    std::unique_ptr<StoreAppUpdater> updater;
    QString busy;
    // What the hold itself answers, when the question before it was answered "free".
    QString holdError;
    bool saved{true};
    int others{0};
};

faifocode::store::RelaunchRequest request() {
    faifocode::store::RelaunchRequest request;
    request.processId = 42;
    request.processStarted = 133'000'000'000'000'000ULL;
    request.readyEvent = "Local\\FaifoCode.Relaunch.42";
    request.packageName = "Example.FaifoCode";
    request.packageFamily = "Example.FaifoCode_abcdefghjkmnp";
    request.applicationId = "FaifoCode";
    request.engineAlias = "faifoctl.exe";
    request.packageVersion = "2.0.1.0";
    request.packagePath = "C:\\Program Files\\WindowsApps\\Example %1 $x";
    return request;
}

} // namespace

class StoreAppUpdaterTest final : public QObject {
    Q_OBJECT

  private slots:
    void downloadsInTheBackgroundAndOffersTheRestart() {
        Rig rig;
        rig.updater->checkForUpdates();
        QCOMPARE(rig.calls, QStringList({"check", "download"}));
        QCOMPARE(rig.updater->pendingVersion(), QString("9.9.9"));
        QVERIFY(rig.updater->pendingVersionDownloaded());
        QVERIFY(rig.updater->lastUpdateCheck().isValid());
    }

    void leavesTheDownloadToTheUser() {
        Rig rig;
        rig.updater->setAutomaticallyDownloadsUpdates(false);
        rig.updater->checkForUpdates();
        QCOMPARE(rig.calls, QStringList{"check"});
        QVERIFY(!rig.updater->pendingVersionDownloaded());
        // The next press downloads.
        rig.updater->checkForUpdates();
        QCOMPARE(rig.calls, QStringList({"check", "download"}));
        QVERIFY(rig.updater->pendingVersionDownloaded());
    }

    void saysWhenTheStoreCannotBeAsked() {
        Rig rig;
        rig.store->found = {};
        rig.updater->checkForUpdates();
        QVERIFY(!rig.updater->errorText().isEmpty());
        QVERIFY(rig.updater->pendingVersion().isEmpty());
        QVERIFY(rig.updater->canCheckForUpdates());
    }

    void installsNothingWhileWorkRunsAndLeavesTheRestartToTheUser() {
        Rig rig;
        rig.updater->setRetryInterval(10);
        rig.reachReady();
        rig.busy = "1 agent turn is running.";
        rig.updater->restartToUpdate();
        QCOMPARE(rig.updater->waitingReason(), rig.busy);
        QCOMPARE(rig.calls, QStringList{"ask engine"});

        rig.busy.clear();
        QTRY_VERIFY(rig.updater->waitingReason().isEmpty());
        QVERIFY(!rig.calls.contains("install"));
        QVERIFY(!rig.calls.contains("hold engine"));
    }

    void waitsForOtherWindowsToBeClosed() {
        Rig rig;
        rig.reachReady();
        rig.others = 1;
        rig.updater->restartToUpdate();
        QVERIFY(!rig.updater->waitingReason().isEmpty());
        QVERIFY(rig.calls.isEmpty());
    }

    void keepsEverythingWhenTheUserKeepsAnUnsavedDocument() {
        Rig rig;
        rig.reachReady();
        rig.saved = false;
        rig.updater->restartToUpdate();
        QCOMPARE(rig.calls, QStringList({"ask engine", "save documents"}));
        QVERIFY(!rig.updater->installing());
        QVERIFY(rig.updater->canCheckForUpdates());
    }

    void installsAfterTheHelperWatchesAndQuits() {
        Rig rig;
        rig.reachReady();
        rig.updater->restartToUpdate();
        QCOMPARE(rig.calls, QStringList({"ask engine", "save documents", "hold engine",
                                         "helper for app", "Windows must not reopen",
                                         "no engine start", "install", "finish engine", "quit"}));
    }

    void installsNothingWithoutAHelper() {
        Rig rig;
        rig.reachReady();
        rig.helper->ready = false;
        rig.updater->restartToUpdate();
        QVERIFY(!rig.calls.contains("install"));
        QVERIFY(rig.calls.contains("release engine"));
        QVERIFY(!rig.updater->errorText().isEmpty());
        QVERIFY(!rig.updater->installing());
    }

    // What Windows 11 24H2 does while another process of the package runs (0x80073D02).
    void keepsWorkingWhenTheInstallFails() {
        Rig rig;
        rig.updater->setRetryInterval(10);
        rig.reachReady();
        rig.store->installed = Result::Failed;
        rig.updater->restartToUpdate();
        QVERIFY(rig.calls.endsWith("Windows may reopen"));
        QVERIFY(rig.calls.contains("helper cancelled"));
        QVERIFY(rig.calls.contains("release engine"));
        QVERIFY(rig.calls.contains("engine may start"));
        QVERIFY(!rig.calls.contains("quit"));
        QVERIFY(rig.updater->offersStorePage());
        QVERIFY(!rig.updater->errorText().isEmpty());
        QTest::qWait(50);
        QCOMPARE(rig.calls.count("install"), 1);
    }

    void sayingNoToWindowsIsNotAFailure() {
        Rig rig;
        rig.reachReady();
        rig.store->installed = Result::Cancelled;
        rig.updater->restartToUpdate();
        QVERIFY(rig.calls.contains("release engine"));
        QVERIFY(rig.updater->errorText().isEmpty());
        QVERIFY(!rig.updater->offersStorePage());
        // It still says what happened, until the next try.
        QVERIFY(rig.updater->noticeText().contains("cancelled, so nothing was installed"));
        rig.store->installed = Result::Done;
        rig.updater->restartToUpdate();
        QVERIFY(rig.updater->noticeText().isEmpty());
        QVERIFY(rig.calls.contains("quit"));
    }

    void saysWhenWindowsDoesNotAnswerAndLetsNothingGo() {
        Rig rig;
        rig.reachReady();
        rig.store->hangs = true;
        rig.updater->restartToUpdate();
        QVERIFY(rig.updater->overdueText().isEmpty());
        QTRY_VERIFY(rig.updater->overdueText().contains("Windows has not answered"));
        QCOMPARE(rig.store->patience, faifocode::store::windowPatience);
        // The engine stays held and the one helper stays ready to open FaifoCode.
        QVERIFY(rig.updater->installing());
        QCOMPARE(rig.calls.count("cancel asked"), 1);
        QCOMPARE(rig.calls.count("helper for app"), 1);
        QVERIFY(!rig.calls.contains("helper cancelled"));
        QVERIFY(!rig.calls.contains("release engine"));
        QVERIFY(!rig.calls.contains("quit"));
        // A late answer is still the answer.
        rig.store->answerInstall(Result::Cancelled);
        QVERIFY(rig.updater->overdueText().isEmpty());
        QVERIFY(!rig.updater->installing());
        QCOMPARE(rig.calls.count("release engine"), 1);
    }

    void asksAgainAfterASlowCheck() {
        Rig rig;
        rig.updater->setRetryInterval(10);
        rig.reachReady();
        rig.busy = "1 agent turn is running.";
        rig.updater->restartToUpdate();
        QVERIFY(!rig.updater->waitingReason().isEmpty());
        rig.busy.clear();
        // The retry comes due while the Store has not answered.
        rig.store->slow = true;
        rig.updater->checkForUpdates();
        QTest::qWait(60);
        QVERIFY(!rig.updater->waitingReason().isEmpty());
        rig.store->answerCheck();
        QTRY_VERIFY(rig.updater->waitingReason().isEmpty());
    }

    void releasesAHoldWhoseAnswerWasLost() {
        Rig rig;
        rig.reachReady();
        rig.holdError = "FaifoEngine did not answer in time.";
        rig.updater->restartToUpdate();
        QCOMPARE(rig.calls,
                 QStringList({"ask engine", "save documents", "hold engine", "release engine"}));
        QCOMPARE(rig.updater->waitingReason(), rig.holdError);
        QVERIFY(!rig.updater->installing());
        QVERIFY(rig.updater->canCheckForUpdates());
    }

    void anOverdueInstallIsCancelledAndStillAwaited() {
        using faifocode::store::Overdue;
        QObject context;
        int cancelled = 0;
        QList<std::optional<int>> answers;
        const auto settle = faifocode::store::awaited<int>(
            &context, std::chrono::milliseconds(10), Overdue::CancelAndWait,
            [&cancelled] { ++cancelled; },
            [&answers](std::optional<int> value) { answers.append(value); });
        QTRY_COMPARE(cancelled, 1);
        QTest::qWait(30);
        // Windows has not said it ended, so FaifoEngine stays held.
        QVERIFY(answers.isEmpty());
        settle(7);
        settle(8);
        QCOMPARE(answers, QList<std::optional<int>>{7});
    }

    void anOverdueCheckIsGivenUp() {
        using faifocode::store::Overdue;
        QObject context;
        int cancelled = 0;
        QList<std::optional<int>> answers;
        const auto settle = faifocode::store::awaited<int>(
            &context, std::chrono::milliseconds(10), Overdue::GiveUp, [&cancelled] { ++cancelled; },
            [&answers](std::optional<int> value) { answers.append(value); });
        QTRY_COMPARE(answers, QList<std::optional<int>>{std::nullopt});
        settle(7);
        QCOMPARE(answers.size(), 1);
        QCOMPARE(cancelled, 0);
    }

    // However long the Store takes, the helper is still there to open FaifoCode again.
    void theHelperWaitsForAsLongAsTheInstallTakes() {
        const auto script = faifocode::store::relaunchScript(request());
        QVERIFY(script.has_value());
        QVERIFY(script->contains("\n$target.WaitForExit()\n"));
        QVERIFY(!script->contains("exitSeconds"));
    }

    void onlyTheStorePackageAsksTheStore() {
        // Developer builds and the ZIP: no Store, no helper.
        QVERIFY(!faifocode::store::runsFromStorePackage());
        QVERIFY(!faifocode::store::createStoreUpdates());
    }

    void readsThePackageVersionBack() {
        using faifocode::store::newerProductVersion;
        QCOMPARE(newerProductVersion(1, 59, 0, "0.58.4"), QString("0.59.0"));
        QCOMPARE(newerProductVersion(1, 58, 4, "0.58.4"), QString());
        QCOMPARE(newerProductVersion(0, 1, 0, "0.0.1"), QString());
    }

    void writesNoHelperScriptForAValueThatCouldLeaveItsQuotes() {
        const auto script = faifocode::store::relaunchScript(request());
        QVERIFY(script.has_value());
        QVERIFY(!script->contains(u'"'));
        QVERIFY(script->contains("$location = 'C:\\Program Files\\WindowsApps\\Example %1 $x'"));
        for (const QString& path : {QString("C:\\a'; calc; '"), QString("C:\\a\" -x"),
                                    QStringLiteral("C:\\a\u2019b"), QString("C:\\a\nb")}) {
            auto hostile = request();
            hostile.packagePath = path;
            QVERIFY2(!faifocode::store::relaunchScript(hostile), qPrintable(path));
        }
        auto hostile = request();
        hostile.packageFamily = "x'; calc; '_abcdefghjkmnp";
        QVERIFY(!faifocode::store::relaunchScript(hostile));
        hostile = request();
        hostile.processId = 0;
        QVERIFY(!faifocode::store::relaunchScript(hostile));
    }
};

QTEST_GUILESS_MAIN(StoreAppUpdaterTest)
#include "StoreAppUpdaterTest.moc"
