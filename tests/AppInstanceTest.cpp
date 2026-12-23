#include "app/AppInstance.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using faifocode::AppInstance;
using faifocode::LaunchRequest;

namespace {

const QString key = QStringLiteral("test-profile");

// Runs this executable as another launch of the app: "hold" stays the running app and prints
// each request, "launch" reports its role and ends.
int otherProcess(const QStringList& arguments) {
    AppInstance instance(arguments.at(3), key);
    const auto role = instance.start({arguments.mid(4), QStringLiteral("token-1")});
    QTextStream out(stdout);
    out << (role == AppInstance::Role::Primary     ? "primary"
            : role == AppInstance::Role::Forwarded ? "forwarded"
                                                   : "refused")
        << Qt::endl;
    if (arguments.at(2) == QStringLiteral("launch"))
        return 0;
    instance.setHandler([&out](const LaunchRequest& request) {
        out << "request " << request.paths.join(QLatin1Char('|')) << Qt::endl;
    });
    return QCoreApplication::exec();
}

std::unique_ptr<QProcess> run(const QString& mode, const QString& directory,
                              const QStringList& paths = {}) {
    auto process = std::make_unique<QProcess>();
    process->start(QCoreApplication::applicationFilePath(),
                   QStringList{QStringLiteral("--other-process"), mode, directory} + paths);
    return process;
}

QByteArray line(QProcess& process) {
    while (!process.canReadLine() && process.waitForReadyRead(10'000)) {
    }
    return process.readLine().trimmed();
}

// waitForFinished() alone is false for a process that has already ended.
bool ended(QProcess& process) {
    return (process.state() == QProcess::NotRunning || process.waitForFinished(10'000)) &&
           process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

} // namespace

class AppInstanceTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() { directory_ = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/fci-XXXXXX"); }

    void aSecondLaunchHandsItsPathsToTheRunningApp() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        QList<LaunchRequest> requests;
        app.setHandler([&requests](const LaunchRequest& request) { requests.append(request); });

        const QString folder = directory_->path() + QStringLiteral("/a folder, é");
        auto second = run(QStringLiteral("launch"), directory_->path(), {folder});
        QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, 10'000);
        QCOMPARE(line(*second), QByteArray("forwarded"));
        QVERIFY(ended(*second));
        // macOS spells the accent as a character of its own.
        QCOMPARE(requests.constFirst().paths.size(), 1);
        QCOMPARE(requests.constFirst().paths.constFirst().normalized(QString::NormalizationForm_C),
                 folder);
        QCOMPARE(requests.constFirst().activationToken, QStringLiteral("token-1"));

        // Without a path it still reaches the app, which then raises its window.
        auto third = run(QStringLiteral("launch"), directory_->path());
        QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, 10'000);
        QVERIFY(requests.constLast().paths.isEmpty());
        QVERIFY(ended(*third));
    }

    // Two quick clicks: the second launch asks while the first is still building its window.
    void aLaunchDuringStartupWaitsForTheHandler() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        auto second = run(QStringLiteral("launch"), directory_->path());
        QVERIFY(second->waitForStarted());
        QTest::qSleep(300);
        int requests = 0;
        app.setHandler([&requests](const LaunchRequest&) { ++requests; });
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 10'000);
        QCOMPARE(line(*second), QByteArray("forwarded"));
        QVERIFY(ended(*second));
    }

    void aKilledAppDoesNotBlockTheNextLaunch() {
        auto first = run(QStringLiteral("hold"), directory_->path());
        QCOMPARE(line(*first), QByteArray("primary"));
        first->kill(); // SIGKILL: nothing in it can clean up.
        QVERIFY(first->waitForFinished(10'000));
        // What it left behind is still there.
        const auto left =
            QDir(directory_->path()).entryList({"*.sock", "*.lock"}, QDir::Files | QDir::System);
        QCOMPARE(left.size(), 2);

        AppInstance next(directory_->path(), key);
        QCOMPARE(next.start({}), AppInstance::Role::Primary);
        int requests = 0;
        next.setHandler([&requests](const LaunchRequest&) { ++requests; });
        auto later = run(QStringLiteral("launch"), directory_->path());
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 10'000);
        QCOMPARE(line(*later), QByteArray("forwarded"));
        QVERIFY(ended(*later));
    }

    // The lock is held, so this launch must never become a second app.
    void anAppThatDoesNotAnswerIsReported() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        // No handler and no event loop: a hung app. Same process, so a second lock conflicts too.
        AppInstance second(directory_->path(), key);
        QElapsedTimer waited;
        waited.start();
        QCOMPARE(second.start({}, 400), AppInstance::Role::NotResponding);
        QVERIFY(waited.elapsed() >= 400);
        QVERIFY(waited.elapsed() < 5'000);
    }

    // A cold start took up to 32 seconds; the launch used to give up after 10.
    void aSlowStartStillGetsTheRequest() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        auto second = run(QStringLiteral("launch"), directory_->path());
        QVERIFY(second->waitForStarted());
        QVERIFY(!second->waitForFinished(11'000));
        QCOMPARE(second->state(), QProcess::Running);
        int requests = 0;
        app.setHandler([&requests](const LaunchRequest&) { ++requests; });
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 10'000);
        QCOMPARE(line(*second), QByteArray("forwarded"));
        QVERIFY(ended(*second));
    }

    void aLaunchTakesOverWhenTheOtherEndsUnanswered() {
        auto app = std::make_unique<AppInstance>(directory_->path(), key);
        QCOMPARE(app->start({}), AppInstance::Role::Primary);
        auto second = run(QStringLiteral("launch"), directory_->path());
        QVERIFY(second->waitForStarted());
        QVERIFY(!second->waitForFinished(500));
        app.reset();
        QCOMPARE(line(*second), QByteArray("primary"));
        QVERIFY(ended(*second));
    }

    void withoutARuntimeDirectoryTheAppsOwnIsUsed() {
        const QString data = directory_->filePath(QStringLiteral("data/app"));
        QCOMPARE(AppInstance::directory(directory_->path(), data), directory_->path());
        QVERIFY(!QFileInfo::exists(data));
        for (const auto& runtime : {QString(), QStringLiteral("."), directory_->filePath("gone")})
            QCOMPARE(AppInstance::directory(runtime, data), data);
        QVERIFY(QFileInfo(data).isDir());
        QCOMPARE(AppInstance::directory({}, {}), QString());
    }

    // An empty directory once meant the working directory: two launches, two locks.
    void aRelativeDirectoryIsNotUsed() {
        const auto previous = QDir::currentPath();
        QVERIFY(QDir::setCurrent(directory_->path()));
        AppInstance none(QString(), key);
        AppInstance relative(QStringLiteral("."), key);
        const auto noneRole = none.start({});
        const auto relativeRole = relative.start({});
        QVERIFY(QDir::setCurrent(previous));
        QCOMPARE(noneRole, AppInstance::Role::Unavailable);
        QCOMPARE(relativeRole, AppInstance::Role::Unavailable);
        QVERIFY(QDir(directory_->path())
                    .entryList(QDir::Files | QDir::System | QDir::NoDotAndDotDot)
                    .isEmpty());
    }

    // A data directory in a home is long; a socket's path may have 103 characters on macOS.
    void aLongDataDirectoryHasRoomForTheSocket() {
        const QString parent = directory_->path() + QLatin1Char('/');
        QVERIFY(parent.size() < 75);
        const QString data = parent + QString(75 - parent.size(), QLatin1Char('d'));
        AppInstance app(AppInstance::directory({}, data), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        AppInstance second(data, key);
        QCOMPARE(second.start({}, 100), AppInstance::Role::NotResponding);
    }

    void aDirectoryWithoutRoomForTheSocketKeepsNoLock() {
        // Longer than a socket's path may be, so listening fails after the lock was taken.
        const QString deep = directory_->filePath(QString(120, QLatin1Char('d')));
        QVERIFY(QDir().mkpath(deep));
        AppInstance app(deep, key);
        AppInstance second(deep, key);
        QCOMPARE(app.start({}), AppInstance::Role::Unavailable);
        QCOMPARE(second.start({}), AppInstance::Role::Unavailable);
    }

    void anotherProfileIsAnotherApp() {
        AppInstance app(directory_->path(), key);
        AppInstance other(directory_->path(), QStringLiteral("other"));
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        QCOMPARE(other.start({}), AppInstance::Role::Primary);
    }

    void onlyThisUserCanReachIt() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        const auto files = QDir(directory_->path())
                               .entryInfoList({"*.sock", "*.lock"}, QDir::Files | QDir::System);
        QCOMPARE(files.size(), 2);
        for (const auto& file : files)
            QVERIFY2(!(file.permissions() & (QFile::ReadGroup | QFile::WriteGroup |
                                             QFile::ReadOther | QFile::WriteOther)),
                     qPrintable(file.fileName()));
    }

    void aMalformedRequestIsDropped() {
        AppInstance app(directory_->path(), key);
        QCOMPARE(app.start({}), AppInstance::Role::Primary);
        QList<LaunchRequest> requests;
        app.setHandler([&requests](const LaunchRequest& request) { requests.append(request); });
        const auto socketPath =
            QDir(directory_->path()).entryInfoList({"*.sock"}, QDir::Files | QDir::System);
        QCOMPARE(socketPath.size(), 1);
        QLocalSocket garbage;
        garbage.connectToServer(socketPath.constFirst().absoluteFilePath());
        QVERIFY(garbage.waitForConnected(1'000));
        garbage.write("not json\n");
        QTRY_COMPARE(garbage.state(), QLocalSocket::UnconnectedState);
        // Relative paths mean another directory here than in the launcher: they are not opened.
        QLocalSocket relative;
        relative.connectToServer(socketPath.constFirst().absoluteFilePath());
        QVERIFY(relative.waitForConnected(1'000));
        relative.write("{\"paths\":[\"etc\",\"/tmp\"]}\n");
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.constFirst().paths, QStringList{QStringLiteral("/tmp")});
    }

    void argumentsBecomeAbsolutePaths() {
        QVERIFY(QDir(directory_->path()).mkdir(QStringLiteral("repo")));
        const auto previous = QDir::currentPath();
        QVERIFY(QDir::setCurrent(directory_->path()));
        const auto paths = AppInstance::existingPaths(
            {QStringLiteral("repo"), QStringLiteral("--flag"), QString(), QStringLiteral("gone")});
        const auto expected = QDir::current().absoluteFilePath(QStringLiteral("repo"));
        QVERIFY(QDir::setCurrent(previous));
        QCOMPARE(paths, QStringList{expected});
    }

  private:
    std::unique_ptr<QTemporaryDir> directory_;
};

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    if (app.arguments().value(1) == QStringLiteral("--other-process"))
        return otherProcess(app.arguments());
    AppInstanceTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "AppInstanceTest.moc"
