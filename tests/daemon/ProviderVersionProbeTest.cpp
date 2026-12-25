#include "providers/compat/ProviderVersionProbe.h"
#include "BinaryStdio.h"
#include "providers/ProgramLaunch.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <optional>

using namespace faifocode::daemon::compat;

namespace {
Policy fixturePolicy() {
    Policy result;
    result.provider = "codex";
    result.name = "Codex fixture";
    result.minimum = parseVersion("0.142.1");
    result.newestTested = parseVersion("0.150.0");
    result.tested = {"0.150.0"};
    return result;
}

int emitVersion(const QString& mode, const QString& marker) {
    makeStdioBinary();
    QFile output;
    QFile errors;
    if (!output.open(stdout, QIODevice::WriteOnly, QFile::DontCloseHandle) ||
        !errors.open(stderr, QIODevice::WriteOnly, QFile::DontCloseHandle))
        return 11;
    if (mode == "empty")
        return 0;
    if (mode == "timeout") {
        QThread::msleep(ProviderVersionProbe::timeoutMs + 2000);
        return 0;
    }
    if (mode == "stdin-eof") {
        QFile input;
        if (!input.open(stdin, QIODevice::ReadOnly, QFile::DontCloseHandle) ||
            !input.readAll().isEmpty())
            return 12;
    }
    const QByteArray banner = mode == "older" ? "codex-cli 0.120.0\n" : "codex-cli 0.150.0\n";
    if (output.write(banner) != banner.size())
        return 13;
    if (mode == "exact" || mode == "oversized") {
        const QByteArray padding((mode == "exact" ? 4096 : 4097) - banner.size(), ' ');
        if (output.write(padding) != padding.size())
            return 14;
    }
    if (mode == "stderr-overflow") {
        if (!output.flush() || errors.write(QByteArray(4096, 'x')) != 4096 || !errors.flush())
            return 15;
    }
    if (mode == "flood") {
        const QByteArray chunk(64 * 1024, 'x');
        for (int i = 0; i < 1024; ++i)
            if (output.write(chunk) != chunk.size())
                return 16;
        if (!output.flush())
            return 17;
        QFile done(marker);
        if (!done.open(QIODevice::WriteOnly) || done.write("completed") != 9)
            return 18;
    }
    if (!output.flush())
        return 19;
    return mode == "nonzero" ? 7 : 0;
}
} // namespace

class ProviderVersionProbeTest final : public QObject {
    Q_OBJECT
  private slots:
    void acceptsOnlySuccessfulBoundedOutput_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("accepted");
        for (const QString& mode : {"valid", "exact", "stdin-eof", "oversized", "stderr-overflow",
                                    "flood", "nonzero", "empty", "timeout"})
            QTest::newRow(qPrintable(mode))
                << mode << (mode == "valid" || mode == "exact" || mode == "stdin-eof");
    }
    void acceptsOnlySuccessfulBoundedOutput() {
        QFETCH(QString, mode);
        QFETCH(bool, accepted);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString marker = directory.filePath("flood-completed");
        const QString executable = QCoreApplication::applicationFilePath();
        int invocations = 0;
        ProviderVersionProbe probe(fixturePolicy(), [&](const QString& path) {
            ++invocations;
            return ProviderVersionProbe::Invocation{path, {"--probe-fixture", mode, marker}};
        });
        std::optional<Runtime> result;
        int callbacks = 0;
        probe.check(executable, [&](const Runtime& value) {
            ++callbacks;
            result = value;
        });
        QTRY_VERIFY_WITH_TIMEOUT(result.has_value(), ProviderVersionProbe::timeoutMs + 3000);
        QCOMPARE(callbacks, 1);
        QCOMPARE(result->executable, executable);
        QCOMPARE(result->status, accepted ? SupportStatus::Supported : SupportStatus::Unknown);
        QCOMPARE(probe.cached(executable).has_value(), accepted);
#if !defined(Q_OS_WIN) // QProcess drains the pipe in a thread, so a producer finishes first.
        if (mode == "flood")
            QVERIFY(!QFile::exists(marker));
#endif
        mode = "valid";
        result.reset();
        probe.check(executable, [&](const Runtime& value) {
            ++callbacks;
            result = value;
        });
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->status, SupportStatus::Supported);
        QCOMPARE(result->version, QString("0.150.0"));
        QCOMPARE(callbacks, 2);
        QCOMPARE(invocations, accepted ? 1 : 2);
    }
    // A cut or failed download must answer, and say the CLI cannot be used.
    void aFileThatCannotBeStartedIsReportedMissing_data() {
        QTest::addColumn<QByteArray>("bytes");
        // Windows reads the header first, so it knows these two files are broken.
        QTest::addColumn<bool>("knownBroken");
#if defined(Q_OS_WIN)
        constexpr bool headerIsChecked = true;
#else
        constexpr bool headerIsChecked = false;
#endif
        QTest::newRow("not a program") << QByteArray("not run") << headerIsChecked;
        QTest::newRow("empty") << QByteArray() << headerIsChecked;
#if defined(Q_OS_WIN)
        // A program header with the rest cut off: only the launch can tell.
        QFile self(QCoreApplication::applicationFilePath());
        QVERIFY(self.open(QIODevice::ReadOnly));
        QTest::newRow("cut program") << self.read(4096) << false;
#endif
    }

    void aFileThatCannotBeStartedIsReportedMissing() {
        QFETCH(const QByteArray, bytes);
        QFETCH(const bool, knownBroken);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
#if defined(Q_OS_WIN)
        const QString path = directory.filePath(QStringLiteral("codex.exe"));
#else
        const QString path = directory.filePath(QStringLiteral("codex"));
#endif
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

        ProviderVersionProbe probe(fixturePolicy());
        std::optional<Runtime> result;
        probe.check(path, [&result](const Runtime& runtime) { result = runtime; });
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->status, SupportStatus::Missing);
        QCOMPARE(result->executable, path);
        QVERIFY(result->blocksLaunch());
        QCOMPARE(result->toJson().value(QStringLiteral("start_failure")).toString(),
                 knownBroken ? QStringLiteral("broken_file") : QStringLiteral("launch"));
        QVERIFY2(result->message.startsWith(QStringLiteral("Codex fixture could not be started: ")),
                 qPrintable(result->message));
        // Only a file known to be broken is told to be installed again outright: another
        // failure may pass on the next Check again.
        qInfo().noquote() << result->message;
        QCOMPARE(result->message.endsWith(QStringLiteral(". Install it again.")), knownBroken);
        QCOMPARE(result->message.endsWith(QStringLiteral("if this continues.")), !knownBroken);
        // Not cached: the file may be replaced by a working one at any time.
        QVERIFY(!probe.cached(path));
    }

    // A wrapper path cmd.exe cannot take: the builder says why, and that is what is shown.
    void aRefusedLaunchReportsItsReasonWithoutStartingAnything() {
        const QString reason = QStringLiteral("This path cannot be passed to the command wrapper.");
        ProviderVersionProbe probe(fixturePolicy(), [&reason](const QString&) {
            return ProviderVersionProbe::Invocation{{}, {}, {}, nullptr, reason};
        });
        const QString path = QCoreApplication::applicationFilePath();
        std::optional<Runtime> result;
        probe.check(path, [&result](const Runtime& runtime) { result = runtime; });
        // Answered before returning: there is no process to wait for.
        QVERIFY(result.has_value());
        QCOMPARE(result->status, SupportStatus::Missing);
        QCOMPARE(result->executable, path);
        QCOMPARE(result->message, reason);
        QCOMPARE(result->toJson().value(QStringLiteral("start_failure")).toString(),
                 QStringLiteral("launch"));
        QVERIFY(result->blocksLaunch());
        QVERIFY(!probe.cached(path));
    }

    void concurrentExecutablesKeepTheirOwnResults() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString firstPath = directory.filePath("first-cli");
        const QString secondPath = directory.filePath("second-cli");
        for (const QString& path : {firstPath, secondPath}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("fixture"), 7);
        }
        int invocations = 0;
        ProviderVersionProbe probe(fixturePolicy(), [&](const QString& path) {
            ++invocations;
            return ProviderVersionProbe::Invocation{
                QCoreApplication::applicationFilePath(),
                {"--probe-fixture", path == firstPath ? "valid" : "older", "unused"}};
        });
        std::optional<Runtime> first, second, joined;
        probe.check(firstPath, [&](const Runtime& value) { first = value; });
        probe.check(secondPath, [&](const Runtime& value) { second = value; });
        probe.check(secondPath, [&](const Runtime& value) { joined = value; });
        QTRY_VERIFY(first && second && joined);
        QCOMPARE(first->executable, firstPath);
        QCOMPARE(first->status, SupportStatus::Supported);
        QCOMPARE(second->executable, secondPath);
        QCOMPARE(second->status, SupportStatus::Outdated);
        QCOMPARE(second->version, QString("0.120.0"));
        QCOMPARE(joined->executable, secondPath);
        QCOMPARE(joined->version, second->version);
        QCOMPARE(invocations, 2);
    }
    void replacementDuringProbeGetsASeparateResult() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("changing-cli");
        const auto replace = [&](const QByteArray& value) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   file.write(value) == value.size();
        };
        QVERIFY(replace("valid"));
        int invocations = 0;
        ProviderVersionProbe probe(fixturePolicy(), [&](const QString& executable) {
            ++invocations;
            QFile file(executable);
            const bool current = file.open(QIODevice::ReadOnly) && file.readAll() == "valid";
            return ProviderVersionProbe::Invocation{
                QCoreApplication::applicationFilePath(),
                {"--probe-fixture", current ? "valid" : "older", "unused"}};
        });
        std::optional<Runtime> first, updated;
        probe.check(path, [&](const Runtime& value) { first = value; });
        QVERIFY(replace("replaced-version"));
        probe.check(path, [&](const Runtime& value) { updated = value; });
        QTRY_VERIFY(first && updated);
        QCOMPARE(first->version, QString("0.150.0"));
        QCOMPARE(updated->version, QString("0.120.0"));
        QCOMPARE(invocations, 2);
        const auto cached = probe.cached(path);
        QVERIFY(cached);
        QCOMPARE(cached->version, updated->version);
    }
};

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() == 4 && args[1] == "--probe-fixture")
        return emitVersion(args[2], args[3]);
    ProviderVersionProbeTest test;
    // As in the engine: a broken program fails its launch instead of waiting on a dialog.
    faifocode::daemon::returnLaunchFailuresToCaller();
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "ProviderVersionProbeTest.moc"
