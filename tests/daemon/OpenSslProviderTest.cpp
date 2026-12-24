// Its own executable: what a Qt hash costs depends on what used OpenSSL first in the process, so
// nothing here may use OpenSSL before the program's first call does.
#include "cloud/OpenSslProvider.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QtTest>

#include <algorithm>
#include <limits>

using namespace faifocode::control_crypto;

namespace {
constexpr int hashes = 1'500;

// Nanoseconds for one hash, from the best of three rounds so a busy machine does not decide.
template <typename Hash> qint64 cost(const Hash& hash) {
    qint64 least = std::numeric_limits<qint64>::max();
    for (int round = 0; round < 3; ++round) {
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < hashes; ++i)
            hash(QByteArray::number(i));
        least = std::min(least, timer.nsecsElapsed());
    }
    return std::max<qint64>(least / hashes, 1);
}
} // namespace

class OpenSslProviderTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() { QVERIFY(keepDefaultProviderLoaded()); }

    // Where Qt hashes with OpenSSL, separate hashes without the held provider cost hundreds of
    // times what one reused object does, and more with every hash made.
    void separateHashesCostAboutWhatAReusedObjectDoes() {
        const qint64 separate = cost([](const QByteArray& data) {
            (void)QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        });
        // Made after the separate hashes: while it lives, it holds the provider itself.
        QCryptographicHash object(QCryptographicHash::Sha256);
        const qint64 reused = cost([&object](const QByteArray& data) {
            object.reset();
            object.addData(data);
            (void)object.result();
        });
        QVERIFY2(separate < reused * 30,
                 qPrintable(QStringLiteral("separate %1 ns, reused object %2 ns per hash")
                                .arg(separate)
                                .arg(reused)));
    }

    void askingAgainKeepsTheSameAnswer() { QVERIFY(keepDefaultProviderLoaded()); }
};

QTEST_GUILESS_MAIN(OpenSslProviderTest)
#include "OpenSslProviderTest.moc"
