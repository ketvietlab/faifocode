#include "app/MachineFileSystem.h"
#include "core/Document.h"

#include <QCryptographicHash>
#include <QMap>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

using namespace faifocode;

namespace {

constexpr qint64 part = MachineFileSystem::partBytes;

QByteArray sha256(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

// The machine's side of fs.*, answering later as a daemon does. `lostAfter` drops the
// connection once that many requests were answered.
struct Machine final {
    QMap<QString, QByteArray> files;
    QStringList features{"fs/1", "fs.parts/1"};
    QStringList calls;
    int lostAfter{-1};
    QString refusedAsLate; // The request that arrives too late to run.
    std::function<void()> afterRead;
    QByteArray upload;
    QJsonObject uploadRequest;

    QJsonObject answer(const QString& type, const QJsonObject& payload) {
        const auto refused = [](const QString& code) {
            return QJsonObject{{"ok", false}, {"error_code", code}, {"error_message", code}};
        };
        if (type == refusedAsLate)
            return {{"ok", false},
                    {"error_code", "fs_expired"},
                    {"error_message", "It reached the machine too late."}};
        const QString path = payload.value("path").toString();
        const QByteArray content = files.value(path);
        const auto bytes =
            QByteArray::fromBase64(payload.value("content_base64").toString().toLatin1());
        const auto replace = [&](const QJsonObject& request, const QByteArray& next) {
            if (request.contains("expected_sha256") &&
                request.value("expected_sha256").toString().toLatin1() != sha256(content))
                return refused("conflict");
            files.insert(path, next);
            return QJsonObject{{"ok", true}, {"sha256", QString::fromLatin1(sha256(next))}};
        };
        if (type == "fs.read") {
            if (content.size() > part)
                return refused("too_large");
            return {{"ok", true},
                    {"content_base64", QString::fromLatin1(content.toBase64())},
                    {"sha256", QString::fromLatin1(sha256(content))}};
        }
        if (type == "fs.read_part") {
            const QString revision = QString::fromLatin1(sha256(content));
            if (payload.contains("revision") && payload.value("revision") != revision)
                return refused("changed");
            const qint64 offset = payload.value("offset").toInteger();
            const auto read = content.mid(offset, payload.value("length").toInteger(part));
            const QJsonObject reply{{"ok", true},
                                    {"content_base64", QString::fromLatin1(read.toBase64())},
                                    {"offset", offset},
                                    {"size", content.size()},
                                    {"eof", offset + read.size() == content.size()},
                                    {"revision", revision}};
            if (afterRead)
                afterRead();
            return reply;
        }
        if (type == "fs.write")
            return replace(payload, bytes);
        if (type == "fs.write_begin") {
            upload.clear();
            uploadRequest = payload;
            return {{"ok", true}, {"upload_id", "u1"}};
        }
        if (type == "fs.write_part") {
            upload += bytes;
            return {{"ok", true}};
        }
        if (type == "fs.write_commit")
            return replace(uploadRequest, upload);
        return {{"ok", true}};
    }

    std::unique_ptr<MachineFileSystem> fileSystem() {
        return std::make_unique<MachineFileSystem>(
            [this](const QString& type, const QJsonObject& payload,
                   const MachineFileSystem::Reply& reply) {
                calls.append(type);
                const bool lost = lostAfter >= 0 && calls.size() > lostAfter;
                QTimer::singleShot(0, qApp, [this, type, payload, reply, lost] {
                    if (lost) {
                        reply({}, "The connection was lost.");
                        return;
                    }
                    const auto result = answer(type, payload);
                    reply(result, result.value("error_message").toString());
                });
            },
            [this](const QString& feature) { return features.contains(feature); }, "build-node");
    }
};

} // namespace

// ADR 0144 "Large files travel in parts", on the window's side.
class MachineFileSystemTest final : public QObject {
    Q_OBJECT

  private slots:
    void aLargeFileOpensAndSavesInParts() {
        Machine machine;
        const QByteArray before = QByteArray(2 * part, 'a') + "end";
        machine.files.insert("/srv/repo/large.txt", before);
        const auto files = machine.fileSystem();
        QCOMPARE(files->maximumFileBytes(), MachineFileSystem::partsLimitBytes);
        // The window watches a file once it was read, however many parts that took.
        QSignalSpy used(files.get(), &MachineFileSystem::fileUsed);
        const auto read = files->read("/srv/repo/large.txt");
        QVERIFY2(read.ok, qPrintable(read.error));
        QCOMPARE(used.size(), 1);
        QCOMPARE(read.bytes, before);
        QCOMPARE(read.sha256, sha256(before));
        QCOMPARE(machine.calls.count("fs.read_part"), 3);

        QSignalSpy changes(files.get(), &MachineFileSystem::directoryChanged);
        const QByteArray after = QByteArray(part, 'b') + "changed";
        const auto saved = files->write("/srv/repo/large.txt", after, read.sha256, false);
        QVERIFY2(saved.ok, qPrintable(saved.error));
        QCOMPARE(saved.sha256, sha256(after));
        QCOMPARE(machine.files.value("/srv/repo/large.txt"), after);
        QCOMPARE(changes.size(), 1);
        // What the machine wrote meanwhile wins.
        QVERIFY(!files->write("/srv/repo/large.txt", before, read.sha256, false).ok);
        QCOMPARE(machine.files.value("/srv/repo/large.txt"), after);
        QCOMPARE(files->sample("/srv/repo/large.txt").bytes, after.first(8 * 1024));

        const auto refused = files->write(
            "/srv/repo/large.txt", QByteArray(files->maximumFileBytes() + 1, 'x'), {}, false);
        QVERIFY(!refused.ok);
        QVERIFY2(refused.error.contains("16 MiB"), qPrintable(refused.error));
    }

    void anEmptyFileOpens() {
        Machine machine;
        machine.files.insert("/srv/repo/empty", {});
        const auto files = machine.fileSystem();
        const auto read = files->read("/srv/repo/empty");
        QVERIFY2(read.ok, qPrintable(read.error));
        QCOMPARE(read.sha256, sha256({}));
    }

    void aLostConnectionLeavesTheFileAsItWas() {
        const QByteArray before(2 * part, 'a');
        for (int answered = 0; answered < 4; ++answered) {
            Machine machine;
            machine.files.insert("/srv/repo/large.txt", before);
            machine.lostAfter = answered;
            const auto files = machine.fileSystem();
            const auto saved =
                files->write("/srv/repo/large.txt", QByteArray(2 * part, 'b'), {}, false);
            QVERIFY(!saved.ok);
            QCOMPARE(saved.error, QString("The connection was lost."));
            QCOMPARE(machine.files.value("/srv/repo/large.txt"), before);
        }
        Machine machine;
        machine.files.insert("/srv/repo/large.txt", before);
        machine.lostAfter = 1;
        const auto read = machine.fileSystem()->read("/srv/repo/large.txt");
        QVERIFY(!read.ok);
        QVERIFY(read.bytes.isEmpty());
    }

    void aSaveThatIsTooLateKeepsTheUnsavedText() {
        for (const QString step :
             {"fs.write", "fs.write_begin", "fs.write_part", "fs.write_commit"}) {
            Machine machine;
            machine.files.insert("/srv/repo/file.txt", "before");
            const auto files = machine.fileSystem();
            Document document;
            document.setFileSystem(files.get());
            QVERIFY(document.load("/srv/repo/file.txt").ok);
            document.setModified(true);
            const QByteArray text(step == "fs.write" ? 10 : 2 * part, 'b');
            machine.refusedAsLate = step;
            const auto refused = document.save(text);
            QVERIFY(!refused.ok);
            QVERIFY2(refused.error.contains("It reached the machine too late."),
                     qPrintable(refused.error));
            QVERIFY(document.isModified());
            QCOMPARE(machine.files.value("/srv/repo/file.txt"), QByteArray("before"));
            // Trying again saves it.
            machine.refusedAsLate.clear();
            QVERIFY(document.save(text).ok);
            QVERIFY(!document.isModified());
            QCOMPARE(machine.files.value("/srv/repo/file.txt"), text);
        }
    }

    void aFileThatChangesBetweenPartsDoesNotOpen() {
        Machine machine;
        machine.files.insert("/srv/repo/large.txt", QByteArray(2 * part, 'a'));
        machine.afterRead = [&machine] {
            machine.files.insert("/srv/repo/large.txt", QByteArray(2 * part, 'b'));
        };
        const auto read = machine.fileSystem()->read("/srv/repo/large.txt");
        QVERIFY(!read.ok);
        QCOMPARE(read.error, QString("changed"));
    }

    void anOlderDaemonKeepsItsLimitAndSaysWhy() {
        Machine machine;
        machine.features = {"fs/1"};
        machine.files.insert("/srv/repo/small.txt", "small");
        machine.files.insert("/srv/repo/large.txt", QByteArray(part + 1, 'a'));
        const auto files = machine.fileSystem();
        QCOMPARE(files->maximumFileBytes(), part);
        QCOMPARE(files->read("/srv/repo/small.txt").bytes, QByteArray("small"));
        for (const QString& error :
             {files->read("/srv/repo/large.txt").error,
              files->write("/srv/repo/small.txt", QByteArray(part + 1, 'b'), {}, false).error}) {
            QVERIFY2(error.contains("512 KiB"), qPrintable(error));
            QVERIFY2(error.contains("newer FaifoEngine on build-node"), qPrintable(error));
        }
        QCOMPARE(machine.files.value("/srv/repo/small.txt"), QByteArray("small"));
        for (const auto& type : std::as_const(machine.calls))
            QVERIFY(type == "fs.read" || type == "fs.write");
    }
};

QTEST_GUILESS_MAIN(MachineFileSystemTest)
#include "MachineFileSystemTest.moc"
