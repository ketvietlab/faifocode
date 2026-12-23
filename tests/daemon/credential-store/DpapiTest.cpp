// The Windows credential backend against the real DPAPI of the test account. The records live in
// a temporary data directory and hold made-up values; no existing credential is read or changed.
#include "DaemonPaths.h"
#include "cloud/CredentialBackend.h"
#include "cloud/CredentialStore.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

using faifocode::daemon::CredentialBackend;
using faifocode::daemon::CredentialStore;
using faifocode::daemon::nativeCredentialBackend;
using faifocode::remote::DaemonPaths;

class DpapiTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QVERIFY(data_.isValid());
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", data_.path().toUtf8());
        // Every case writes below this; a lost override would reach the account's own records.
        QCOMPARE(DaemonPaths::dataDirectory(), data_.path());
    }

    void aRecordThatWasNeverWrittenIsMissing() {
        QByteArray value("stale");
        QString error;
        QCOMPARE(nativeCredentialBackend()->read(service(), &value, &error),
                 CredentialBackend::Result::Missing);
        QVERIFY(value.isEmpty());
    }

    void aRecordIsSealedReadBackAndReplaced() {
        const auto backend = nativeCredentialBackend();
        const auto name = service();
        // Bytes that are not text, with a null inside.
        const QByteArray first = QByteArray("fixture-value\0\xff\x01", 16).repeated(64);
        QString error;
        QVERIFY2(backend->write(name, first, &error), qPrintable(error));
        QByteArray value;
        QCOMPARE(backend->read(name, &value, &error), CredentialBackend::Result::Found);
        QCOMPARE(value, first);
        const auto sealed = contents(name);
        QVERIFY(!sealed.isEmpty());
        QVERIFY(!sealed.contains("fixture-value"));

        QVERIFY2(backend->write(name, "replacement", &error), qPrintable(error));
        QCOMPARE(backend->read(name, &value, &error), CredentialBackend::Result::Found);
        QCOMPARE(value, QByteArray("replacement"));
    }

    void damagedDataIsRefused_data() {
        QTest::addColumn<QString>("damage");
        for (const auto* damage : {"changed-byte", "truncated", "empty", "plain-text"})
            QTest::newRow(damage) << QString::fromLatin1(damage);
    }

    void damagedDataIsRefused() {
        QFETCH(QString, damage);
        const auto backend = nativeCredentialBackend();
        const auto name = service();
        QString error;
        QVERIFY2(backend->write(name, "fixture-value", &error), qPrintable(error));
        auto bytes = contents(name);
        QVERIFY(bytes.size() > 16);
        if (damage == "changed-byte")
            bytes.back() = static_cast<char>(bytes.back() ^ 0x5a);
        else if (damage == "truncated")
            bytes.truncate(bytes.size() / 2);
        else if (damage == "empty")
            bytes.clear();
        else
            bytes = "fixture-value";
        QVERIFY(replace(name, bytes));

        QByteArray value("stale");
        QCOMPARE(backend->read(name, &value, &error), CredentialBackend::Result::Error);
        QVERIFY(value.isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void theStoreRemovesOneAccountAndKeepsTheRest() {
        const auto name = service();
        const CredentialStore store(name, nativeCredentialBackend(), data_.filePath(name));
        QString error;
        QVERIFY2(store.write("first", "fixture-one", &error), qPrintable(error));
        QVERIFY2(store.write("second", "fixture-two", &error), qPrintable(error));
        QVERIFY2(store.remove("first", &error), qPrintable(error));
        // Another store reads the sealed record, not this one's cache.
        const CredentialStore reader(name, nativeCredentialBackend(), data_.filePath(name));
        QVERIFY(reader.read("first", &error).isEmpty());
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(reader.read("second", &error), QByteArray("fixture-two"));
    }

    // A record that cannot be opened is reported, never replaced by an empty one.
    void theStoreDoesNotOverwriteADamagedRecord() {
        const auto name = service();
        QString error;
        QVERIFY2(CredentialStore(name, nativeCredentialBackend(), data_.filePath(name))
                     .write("first", "fixture-one", &error),
                 qPrintable(error));
        QVERIFY(replace(name, "damaged"));
        const CredentialStore store(name, nativeCredentialBackend(), data_.filePath(name));
        QVERIFY(store.read("first", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(!store.write("second", "fixture-two", &error));
        QCOMPARE(contents(name), QByteArray("damaged"));
    }

  private:
    static QString service() {
        return "dev.faifocode.test." + QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    QString record(const QString& name) const {
        return data_.filePath("daemon/protected/" + name + ".dpapi");
    }
    QByteArray contents(const QString& name) const {
        QFile file(record(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }
    bool replace(const QString& name, const QByteArray& bytes) const {
        QFile file(record(name));
        return file.exists() && file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
               file.write(bytes) == bytes.size();
    }

    QTemporaryDir data_;
};

QTEST_GUILESS_MAIN(DpapiTest)
#include "DpapiTest.moc"
