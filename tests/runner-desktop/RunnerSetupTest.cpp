#include "RunnerDesktopRig.h"

#include <QCoreApplication>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTest>

using namespace runner_desktop_test;
namespace state = faifocode::daemon::runner::jobs::state;
namespace placement = faifocode::daemon::runner::jobs::placement;
namespace cleanup = faifocode::daemon::runner::jobs::cleanup;

namespace {
constexpr char configuration[] = R"(version: 1
timeout_minutes: 3
setup:
  outputs:
    - made
  steps:
    - name: Prepare
      run: sh scripts/prepare.sh
    - name: Install
      run: sh scripts/install.sh
build:
  steps:
    - name: Compile
      run: cat made/tool src/module.txt
)";
constexpr char install[] = "echo ran-install\necho tool-made > made/tool\n";

QMap<QString, QByteArray> files(const QByteArray& installScript = install) {
    return {{".faifocode/worktree.yaml", configuration},
            {".gitignore", "made\n"},
            {"scripts/prepare.sh", "echo ran-committed\nmkdir -p made\n"},
            {"scripts/install.sh", installScript},
            {"src/module.txt", "module-one\n"}};
}

bool write(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

QJsonObject jobOf(Rig& rig) {
    return rig.desktop->setup(QStringLiteral("status")).value("job").toObject();
}
QString outcomeOf(Rig& rig) {
    return jobOf(rig).value("progress").toObject().value("outcome").toString();
}

// Previews the setup for the paired runner, approves exactly that and starts it: the task id, or
// empty with the answer in the log.
QString begin(Rig& rig, const bool fresh = false) {
    static int requests = 0;
    QJsonObject payload{{"runs_on", QJsonArray::fromStringList(Rig::defaultRunsOn())},
                        {"build", true},
                        {"fresh", fresh}};
    const QJsonObject preview = rig.desktop->setup(QStringLiteral("preview"), payload);
    payload.insert("digest", preview.value("digest"));
    payload.insert("approve", true);
    payload.insert("client_request_id", QStringLiteral("setup-%1").arg(++requests));
    const QJsonObject started = rig.desktop->setup(QStringLiteral("start"), payload);
    const QString task = started.value("job").toObject().value("task_id").toString();
    if (task.isEmpty())
        qWarning() << "setup refused" << preview << started;
    return task;
}
} // namespace

// On-demand worktree setup on the real faifocode-runner: the session host's own setup commands,
// the snapshot, the containment and the workspace the runner keeps between jobs. The same rig and
// conditions as RunnerDesktopTest.
class RunnerSetupTest final : public QObject {
    Q_OBJECT

  private:
    QStringList m_unitsBefore;

    static void verifyClean(Rig& rig, const QList<QByteArray>& markers, const QStringList& units) {
        const QString problem =
            rig.leftovers(markers, units, {"ran-install", "tool-made", "module-one"});
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
    }

  private slots:
    void initTestCase() {
        QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_PRODUCT_VERSION));
        if (const QString reason = skipReason(); !reason.isEmpty())
            QSKIP(qPrintable(reason));
        QVERIFY(QFileInfo(QStringLiteral(FAIFOCODE_RUNNER_PATH)).isExecutable());
        QVERIFY(QFileInfo(QStringLiteral(FAIFOCODE_JOB_EXECUTOR_PATH)).isExecutable());
        m_unitsBefore = jobUnits();
    }

    // 180 s: setup and build run on the runner with the worktree as it is, not here. The next job
    // finds the finished setup in the kept workspace and builds the worktree as it is then.
    void setsUpOnTheRunnerAndReusesIt() {
        const Limit limit(180'000);
        Rig rig(QStringLiteral("repo-1"));
        QVERIFY(rig.ready());
        const QString runnerId = rig.pairAndRun();
        QVERIFY(!runnerId.isEmpty());
        const QString repo =
            rig.repository(files(), {{"scripts/prepare.sh", "echo ran-modified\nmkdir -p made\n"}});
        QVERIFY(!repo.isEmpty());

        const QString first = begin(rig);
        QVERIFY(!first.isEmpty());
        auto record = rig.waitTerminal(first, 90'000);
        QVERIFY(record);
        QByteArray output = rig.desktop->output(first);
        QVERIFY2(record->state == state::completed, output.constData());
        QCOMPARE(record->cleanupStatus, cleanup::verified);
        QCOMPARE(record->runner ? record->runner->runnerId : QString(), runnerId);
        QVERIFY2(output.contains("reused 0/2"), output.constData());
        QVERIFY(output.contains("ran-modified\n") && !output.contains("ran-committed"));
        QVERIFY(output.contains("ran-install\n"));
        QVERIFY(output.contains("tool-made\nmodule-one\n"));
        QCOMPARE(outcomeOf(rig), QStringLiteral("done"));
        QVERIFY(!QFileInfo::exists(repo + "/made"));

        const QString second = begin(rig);
        QVERIFY(!second.isEmpty());
        record = rig.waitTerminal(second, 60'000);
        QVERIFY(record);
        output = rig.desktop->output(second);
        QVERIFY2(record->state == state::completed, output.constData());
        QVERIFY2(output.contains("reused 2/2"), output.constData());
        QVERIFY(!output.contains("ran-"));
        QVERIFY(output.contains("tool-made\nmodule-one\n"));

        QVERIFY(write(repo + "/src/module.txt", "module-two\n"));
        const QString third = begin(rig);
        QVERIFY(!third.isEmpty());
        record = rig.waitTerminal(third, 60'000);
        QVERIFY(record);
        output = rig.desktop->output(third);
        QVERIFY2(record->state == state::completed, output.constData());
        QVERIFY2(output.contains("reused 2/2"), output.constData());
        QVERIFY(!output.contains("ran-"));
        QVERIFY(output.contains("tool-made\nmodule-two\n"));

        const QString fresh = begin(rig, true);
        QVERIFY(!fresh.isEmpty());
        record = rig.waitTerminal(fresh, 60'000);
        QVERIFY(record);
        output = rig.desktop->output(fresh);
        QVERIFY2(record->state == state::completed, output.constData());
        QVERIFY2(output.contains("reused 0/2"), output.constData());
        QVERIFY(output.contains("ran-modified\n") && output.contains("ran-install\n"));
        verifyClean(rig, {}, m_unitsBefore);
        QVERIFY(limit.within());
    }

    // 120 s each: the record the runner keeps loses its end, as with a full disk, or gets zeros,
    // as after a crash. Nothing counts as done. Its own scenario: the Relay lets a runner connect
    // only so often in a minute.
    void aDamagedRecordIsNotReused_data() {
        QTest::addColumn<int>("cut");
        QTest::addColumn<int>("zeros");
        QTest::newRow("cut short") << 1 << 0;
        QTest::newRow("zeros after it") << 0 << 32;
    }
    void aDamagedRecordIsNotReused() {
        QFETCH(int, cut);
        QFETCH(int, zeros);
        const Limit limit(120'000);
        Rig rig(QStringLiteral("repo-1"));
        QVERIFY(rig.ready());
        QVERIFY(!rig.pairAndRun().isEmpty());
        QVERIFY(!rig.repository(files()).isEmpty());
        const QString first = begin(rig);
        QVERIFY(!first.isEmpty());
        auto record = rig.waitTerminal(first, 60'000);
        QVERIFY(record);
        QByteArray output = rig.desktop->output(first);
        QVERIFY2(record->state == state::completed, output.constData());

        QStringList records;
        QDirIterator kept(rig.runner->workDirectory(), {".setup-state"}, QDir::Files | QDir::Hidden,
                          QDirIterator::Subdirectories);
        while (kept.hasNext())
            records.append(kept.next());
        QCOMPARE(records.size(), 1);
        // A file made longer is filled with zeros.
        const qint64 size = QFileInfo(records.first()).size();
        QVERIFY(QFile::resize(records.first(), size - cut + zeros));
        QCOMPARE(QFileInfo(records.first()).size(), size - cut + zeros);

        const QString second = begin(rig);
        QVERIFY(!second.isEmpty());
        record = rig.waitTerminal(second, 60'000);
        QVERIFY(record);
        output = rig.desktop->output(second);
        QVERIFY2(record->state == state::completed, output.constData());
        QVERIFY2(output.contains("reused 0/2"), output.constData());
        QVERIFY(output.contains("ran-install\n"));
        verifyClean(rig, {}, m_unitsBefore);
        QVERIFY(limit.within());
    }

    // 120 s: a failed step ends the job before the build, and trying again goes on at that step.
    void goesOnAtTheStepThatFailed() {
        const Limit limit(120'000);
        Rig rig(QStringLiteral("repo-1"));
        QVERIFY(rig.ready());
        QVERIFY(!rig.pairAndRun().isEmpty());
        // It fails once and leaves that in an output: the approved files stay the same.
        QVERIFY(!rig.repository(files(QByteArray("[ -e made/tried ] || { : > made/tried; "
                                                 "echo ran-broken; exit 7; }\n") +
                                      install))
                     .isEmpty());
        const QString first = begin(rig);
        QVERIFY(!first.isEmpty());
        auto record = rig.waitTerminal(first, 90'000);
        QVERIFY(record);
        QByteArray output = rig.desktop->output(first);
        QVERIFY2(record->state == state::failed, output.constData());
        QCOMPARE(record->reason, QStringLiteral("exit_code"));
        QCOMPARE(record->exitCode, std::optional<qint64>(7));
        QVERIFY(output.contains("ran-broken\n") && !output.contains("module-one"));
        QCOMPARE(outcomeOf(rig), QStringLiteral("failed"));

        const QString second = begin(rig);
        QVERIFY(!second.isEmpty());
        record = rig.waitTerminal(second, 60'000);
        QVERIFY(record);
        output = rig.desktop->output(second);
        QVERIFY2(record->state == state::completed, output.constData());
        QVERIFY2(output.contains("reused 1/2"), output.constData());
        QVERIFY(!output.contains("ran-committed") && output.contains("ran-install\n"));
        QVERIFY(output.contains("tool-made\nmodule-one\n"));
        verifyClean(rig, {}, m_unitsBefore);
        QVERIFY(limit.within());
    }

    // 90 s: stopping the setup ends its processes on the runner.
    void stopsOnTheRunner() {
        const Limit limit(90'000);
        Rig rig(QStringLiteral("repo-1"));
        QVERIFY(rig.ready());
        QVERIFY(!rig.pairAndRun().isEmpty());
        const QByteArray marker = sleepMarker();
        QVERIFY(!rig.repository(files("echo ran-install\nexec sleep " + marker + '\n')).isEmpty());
        const QString task = begin(rig);
        QVERIFY(!task.isEmpty());
        QVERIFY(rig.waitOutput(task, "ran-install\n", 60'000));
        QVERIFY(QTest::qWaitFor([&] { return processesWith(marker) == 1; }, 10'000));
        QVERIFY(
            rig.desktop->setup(QStringLiteral("stop"), {{"task_id", task}}).value("ok").toBool());
        const auto record = rig.waitTerminal(task, 30'000);
        QVERIFY(record);
        QCOMPARE(record->state, state::cancelled);
        QCOMPARE(record->cleanupStatus, cleanup::verified);
        QVERIFY(!rig.desktop->output(task).contains("module-one"));
        verifyClean(rig, {marker}, m_unitsBefore);
        QVERIFY(limit.within());
    }

    // 90 s: a setup whose approval was withdrawn while it waited for the runner does not run.
    void runsNothingOnceItsApprovalIsWithdrawn() {
        const Limit limit(90'000);
        Rig rig(QStringLiteral("repo-1"));
        QVERIFY(rig.ready());
        QVERIFY(!rig.pairAndRun().isEmpty());
        QVERIFY(!rig.repository(files()).isEmpty());
        QVERIFY(rig.runner->stop(10'000));
        const QString task = begin(rig);
        QVERIFY(!task.isEmpty());
        QVERIFY(QTest::qWaitFor(
            [&] {
                const auto waiting = rig.desktop->record(task);
                return waiting && waiting->placement == placement::relayQueued;
            },
            20'000));
        QVERIFY(rig.desktop
                    ->setup(QStringLiteral("revoke"),
                            {{"runs_on", QJsonArray::fromStringList(Rig::defaultRunsOn())}})
                    .value("ok")
                    .toBool());
        QVERIFY(rig.runner->startRun());
        const auto record = rig.waitTerminal(task, 60'000);
        QVERIFY(record);
        QCOMPARE(record->state, state::failed);
        QCOMPARE(record->reason, QStringLiteral("approval_withdrawn"));
        QCOMPARE(rig.desktop->output(task), QByteArray());
        verifyClean(rig, {}, m_unitsBefore);
        QVERIFY(limit.within());
    }
};

QTEST_GUILESS_MAIN(RunnerSetupTest)
#include "RunnerSetupTest.moc"
