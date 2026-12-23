// REQUIRE_LOCAL_JOBS() may skip a test only for a capability the machine lacks. A check that
// breaks must fail the test, or it would hide a real error behind a skip.
#include "LocalJobSupport.h"

#include <QTemporaryDir>

#include <csignal>

using namespace local_jobs;

namespace {

constexpr auto victimAnswer = "FAIFOCODE_TEST_LOCAL_JOBS_ANSWER";

bool writeFile(const QString& path, const QByteArray& text, const bool executable = false) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size())
        return false;
    return !executable || file.setPermissions(file.permissions() | QFile::ExeOwner);
}

// A hierarchy whose service domain is `/service`, with none of the kernel's files below it.
struct Hierarchy {
    QTemporaryDir directory;
    QString root = directory.path();
    QString service = root + "/service";
    QString membership = root + "/membership";
    bool create() const {
        return QDir().mkdir(service) && writeFile(service + "/cgroup.procs", {}) &&
               writeFile(membership, "0::/service\n");
    }
    Answer ask() const { return delegatedDomain({}, root, membership); }
};

} // namespace

// Run by the test below in a process of its own.
class Victim final : public QObject {
    Q_OBJECT
  private slots:
    void startsAJob() {
        const auto kind = qgetenv(victimAnswer);
        REQUIRE_LOCAL_JOBS_GIVEN((Answer{kind == "missing" ? "a capability" : "",
                                         kind == "broken" ? "a check died" : ""}));
        qInfo("the job test ran");
    }
};

class LocalJobSupportTest final : public QObject {
    Q_OBJECT

  private slots:
    void namespaceStepsTellARefusalFromAFailure_data() {
        QTest::addColumn<void*>("steps");
        QTest::addColumn<bool>("missing");
        QTest::addColumn<bool>("broken");
        const auto row = [](const char* name, NamespaceStep (*steps)(), bool missing, bool broken) {
            QTest::newRow(name) << reinterpret_cast<void*>(steps) << missing << broken;
        };
        using Step = NamespaceStep;
        row("allowed", [] { return Step{Step::Mount, 0}; }, false, false);
        row("denied-create", [] { return Step{Step::Create, EPERM}; }, true, false);
        row("limited-to-none", [] { return Step{Step::Create, ENOSPC}; }, true, false);
        row("denied-map", [] { return Step{Step::Map, EACCES}; }, true, false);
        row("denied-mount", [] { return Step{Step::Mount, EACCES}; }, true, false);
        row("out-of-memory", [] { return Step{Step::Create, ENOMEM}; }, false, true);
        row("malformed-map", [] { return Step{Step::Map, EINVAL}; }, false, true);
        row(
            "killed",
            []() -> Step {
                raise(SIGKILL);
                return {};
            },
            false, true);
        row("exited-early", []() -> Step { _exit(EPERM); }, false, true);
    }
    void namespaceStepsTellARefusalFromAFailure() {
        QFETCH(void*, steps);
        QFETCH(bool, missing);
        QFETCH(bool, broken);
        const auto answer = namespaces(reinterpret_cast<NamespaceStep (*)()>(steps));
        QVERIFY2(!answer.missing.isEmpty() == missing, qPrintable(answer.missing));
        QVERIFY2(!answer.broken.isEmpty() == broken, qPrintable(answer.broken));
    }

    void aNamespaceCheckThatCannotForkIsBroken() {
        const auto answer = namespaces(enterNamespaces, []() -> pid_t {
            errno = EAGAIN;
            return -1;
        });
        QVERIFY(answer.missing.isEmpty());
        QVERIFY2(answer.broken.contains(QStringLiteral("errno=%1").arg(EAGAIN)),
                 qPrintable(answer.broken));
    }

    void aDomainThatIsNotDelegatedIsMissing() {
        if (geteuid() == 0)
            QSKIP("Root may write to every directory.");
        const Hierarchy hierarchy;
        QVERIFY(hierarchy.create());
        QVERIFY(QFile::setPermissions(hierarchy.service, QFile::ReadOwner | QFile::ExeOwner));
        const auto answer = hierarchy.ask();
        QVERIFY(QFile::setPermissions(hierarchy.service,
                                      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY2(answer.broken.isEmpty(), qPrintable(answer.broken));
        QVERIFY2(answer.missing.contains("not delegated"), qPrintable(answer.missing));
    }

    void aDomainWithoutCgroupKillIsMissing() {
        const Hierarchy hierarchy;
        QVERIFY(hierarchy.create());
        const auto answer = hierarchy.ask();
        QVERIFY2(answer.broken.isEmpty(), qPrintable(answer.broken));
        QVERIFY2(answer.missing.contains("cgroup.kill"), qPrintable(answer.missing));
        QVERIFY(!QFile::exists(hierarchy.service + "/check"));
    }

    // `mkdir` and `rmdir` stand in for the kernel, which fills a new cgroup and empties it.
    void onlyACgroupTypeThatWasReadCanBeMissing_data() {
        QTest::addColumn<QByteArray>("type");
        QTest::addColumn<bool>("missing");
        QTest::addColumn<bool>("broken");
        QTest::newRow("domain") << QByteArray("echo domain >") << false << false;
        QTest::newRow("threaded") << QByteArray("echo threaded >") << true << false;
        QTest::newRow("invalid") << QByteArray("echo domain invalid >") << true << false;
        QTest::newRow("unreadable") << QByteArray("/bin/mkdir") << false << true;
        QTest::newRow("absent") << QByteArray(": ") << false << true;
        QTest::newRow("empty") << QByteArray(": >") << false << true;
    }
    void onlyACgroupTypeThatWasReadCanBeMissing() {
        QFETCH(QByteArray, type);
        QFETCH(bool, missing);
        QFETCH(bool, broken);
        const Hierarchy hierarchy;
        QVERIFY(hierarchy.create());
        const QString tools = hierarchy.root + "/tools";
        QVERIFY(QDir().mkdir(tools));
        QVERIFY(writeFile(tools + "/mkdir",
                          "#!/bin/sh\n/bin/mkdir \"$1\" && : > \"$1/cgroup.kill\" && " + type +
                              " \"$1/cgroup.type\"\n",
                          true));
        QVERIFY(writeFile(tools + "/rmdir", "#!/bin/sh\nexec /bin/rm -r \"$1\"\n", true));
        const auto answer = delegatedDomain({"/usr/bin/env", "PATH=" + tools + ":/usr/bin:/bin"},
                                            hierarchy.root, hierarchy.membership);
        QVERIFY2(!answer.missing.isEmpty() == missing, qPrintable(answer.missing));
        QVERIFY2(!answer.broken.isEmpty() == broken, qPrintable(answer.broken));
        QVERIFY(!missing || answer.missing.contains("not a domain"));
        QVERIFY(!QFile::exists(hierarchy.service + "/check"));
    }

    void aCgroupCheckThatBreaksIsBroken() {
        const Hierarchy hierarchy;
        QVERIFY(hierarchy.create());
        const Hierarchy withoutProcs;
        QVERIFY(withoutProcs.create());
        QVERIFY(QFile::remove(withoutProcs.service + "/cgroup.procs"));
        const QString absent = hierarchy.root + "/absent";
        const QList<Answer> answers{
            delegatedDomain({}, absent, hierarchy.membership),
            delegatedDomain({}, hierarchy.root, absent),
            withoutProcs.ask(),
            delegatedDomain({"/bin/sh", "-c", "exit 1"}),
            delegatedDomain({"/bin/sh", "-c", "kill -9 $$"}),
            delegatedDomain({absent}),
        };
        for (const auto& answer : answers) {
            QVERIFY2(answer.missing.isEmpty(), qPrintable(answer.missing));
            QVERIFY(!answer.broken.isEmpty());
        }
    }

    void theUserManagerCheckTellsAbsentFromBroken() {
        QTemporaryDir directory;
        const auto manager = [&directory](const QByteArray& body) {
            const QString path = directory.filePath("systemctl");
            return writeFile(path, "#!/bin/sh\n" + body + "\n", true) ? userManager(path)
                                                                      : Answer{"unwritten", {}};
        };
        QVERIFY(userManager(directory.filePath("absent")).missing.contains("not installed"));
        QVERIFY(manager("exit 0").capable());
        const auto absent = manager("echo 'Failed to connect to bus: No medium found' >&2; exit 1");
        QVERIFY(absent.broken.isEmpty());
        QVERIFY2(absent.missing.contains("user manager"), qPrintable(absent.missing));
        for (const QByteArray& body : {QByteArray("exit 1"), QByteArray("kill -9 $$")}) {
            const auto broken = manager(body);
            QVERIFY2(broken.missing.isEmpty(), qPrintable(broken.missing));
            QVERIFY(!broken.broken.isEmpty());
        }
    }

    // The macro itself, in a test process of its own.
    void onlyALackingCapabilitySkips_data() {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<bool>("required");
        QTest::addColumn<QByteArray>("result");
        QTest::newRow("capable") << QByteArray("capable") << false << QByteArray("PASS   : Victim");
        QTest::newRow("missing") << QByteArray("missing") << false << QByteArray("SKIP   : Victim");
        QTest::newRow("missing-required")
            << QByteArray("missing") << true << QByteArray("FAIL!  : Victim");
        QTest::newRow("broken") << QByteArray("broken") << false << QByteArray("FAIL!  : Victim");
        QTest::newRow("broken-required")
            << QByteArray("broken") << true << QByteArray("FAIL!  : Victim");
    }
    void onlyALackingCapabilitySkips() {
        QFETCH(QByteArray, answer);
        QFETCH(bool, required);
        QFETCH(QByteArray, result);
        QProcess victim;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(victimAnswer, answer);
        environment.insert("FAIFOCODE_REQUIRE_LOCAL_JOBS", required ? "1" : "");
        victim.setProcessEnvironment(environment);
        victim.start(QCoreApplication::applicationFilePath(), {"startsAJob"});
        QVERIFY(victim.waitForFinished(30'000));
        const auto output = victim.readAllStandardOutput();
        QVERIFY2(output.contains(result + "::startsAJob"), output.constData());
        QCOMPARE(output.contains("the job test ran"), answer == "capable");
        QCOMPARE(victim.exitCode() != 0, result.startsWith("FAIL"));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    if (qEnvironmentVariableIsSet(victimAnswer)) {
        Victim victim;
        return QTest::qExec(&victim, argc, argv);
    }
    LocalJobSupportTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "LocalJobSupportTest.moc"
