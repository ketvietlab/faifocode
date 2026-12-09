#include "FaifoAppearance.h"
#include "FaifoCodeProductVersion.h"
#include "FaifoDialog.h"
#include "SshFixture.h"
#include "remote/LinuxConnectDialog.h"
#include "remote/LinuxMachineModel.h"
#include "remote/LinuxMachineRow.h"
#include "remote/LinuxSshMachines.h"
#include "ssh/SshDaemonInstaller.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshProcess.h"
#include <QAbstractButton>
#include <QApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <openssl/evp.h>
#include <openssl/pem.h>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;
namespace {
// Tiny loopback HTTP server for the real network downloader. The artifact is streamed from
// the task's complete cmake --install tree, not a copied executable or a fake daemon.
struct ReleaseServer : QTcpServer {
    QByteArray manifest;
    QByteArray signature;
    QString archive;
    int requests{0};
    EVP_PKEY* key{nullptr};
    DaemonReleaseChannel channel;
    explicit ReleaseServer(QObject* parent = nullptr) : QTcpServer(parent) {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    buffer->append(socket->readAll());
                    if (!buffer->contains("\r\n\r\n") || socket->property("answered").toBool())
                        return;
                    socket->setProperty("answered", true);
                    ++requests;
                    const auto path = buffer->split(' ').value(1);
                    if (path == "/manifest.json" || path == "/manifest.json.sig") {
                        const auto body = path.endsWith(".sig") ? signature : manifest;
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: " +
                                      QByteArray::number(body.size()) +
                                      "\r\nConnection: close\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    } else if (path == "/runtime.tar.gz") {
                        auto* file = new QFile(archive, socket);
                        if (!file->open(QIODevice::ReadOnly)) {
                            socket->abort();
                            return;
                        }
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: " +
                                      QByteArray::number(file->size()) +
                                      "\r\nConnection: close\r\n\r\n");
                        const auto pump = [socket, file] {
                            while (!file->atEnd() && socket->bytesToWrite() < 256 * 1024)
                                socket->write(file->read(65536));
                            if (file->atEnd() && socket->bytesToWrite() == 0)
                                socket->disconnectFromHost();
                        };
                        connect(socket, &QTcpSocket::bytesWritten, socket, pump);
                        pump();
                    } else {
                        socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
                        socket->disconnectFromHost();
                    }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    ~ReleaseServer() override { EVP_PKEY_free(key); }
    bool start() {
        const auto keyFile = qEnvironmentVariable("FAIFOCODE_T51_QA_KEY");
        QFile input(keyFile);
        if (!input.open(QIODevice::ReadOnly))
            return false;
        const auto pem = input.readAll();
        auto* bio = BIO_new_mem_buf(pem.constData(), int(pem.size()));
        key = PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
        BIO_free(bio);
        if (!key || !listen(QHostAddress::LocalHost, 0))
            return false;
        QByteArray publicKey(32, Qt::Uninitialized);
        size_t size = 32;
        if (EVP_PKEY_get_raw_public_key(key, reinterpret_cast<unsigned char*>(publicKey.data()),
                                        &size) != 1)
            return false;
        const auto origin = "http://127.0.0.1:" + QString::number(serverPort());
        channel = {QUrl(origin + "/manifest.json"), publicKey, FAIFOCODE_PRODUCT_VERSION,
                   "http://127.0.0.1:9", true};
        archive = qEnvironmentVariable("FAIFOCODE_T51_QA_ARCHIVE");
        QFile file(archive);
        QFile infoFile(qEnvironmentVariable("FAIFOCODE_T51_QA_INFO"));
        if (!file.open(QIODevice::ReadOnly) || !infoFile.open(QIODevice::ReadOnly))
            return false;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!hash.addData(&file))
            return false;
        const auto info = QJsonDocument::fromJson(infoFile.readAll()).object();
        if (info.value("control_url") != channel.controlUrl ||
            info.value("product_version") != channel.version)
            return false;
        const QJsonObject descriptor{
            {"schema", 1},
            {"product", "faifoengine"},
            {"version", channel.version},
            {"tag", "v" + channel.version},
            {"revision", info.value("build_revision")},
            {"control_url", channel.controlUrl},
            {"artifacts",
             QJsonArray{QJsonObject{{"os", "linux"},
                                    {"arch", "x86_64"},
                                    {"layout", "faifocode-runtime-v1"},
                                    {"bytes", file.size()},
                                    {"sha256", QString::fromLatin1(hash.result().toHex())},
                                    {"url", origin + "/runtime.tar.gz"}}}}};
        manifest = QJsonDocument(descriptor).toJson(QJsonDocument::Compact);
        auto* context = EVP_MD_CTX_new();
        signature.resize(64);
        size = 64;
        const bool ok =
            EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1 &&
            EVP_DigestSign(context, reinterpret_cast<unsigned char*>(signature.data()), &size,
                           reinterpret_cast<const unsigned char*>(manifest.constData()),
                           size_t(manifest.size())) == 1;
        EVP_MD_CTX_free(context);
        return ok;
    }
};

QAbstractButton* button(QWidget* dialog, const char* name) {
    return dialog->findChild<QAbstractButton*>(QString::fromLatin1(name));
}
void isolate(SshFixture& fixture) {
    // sshd overrides HOME/XDG for this QA connection only; no OS user, sudo, real account
    // directory or shared daemon is touched. Every child uses a loopback-only runtime.
    fixture.extraServerEnvironment =
        QStringLiteral(" HOME=%1 XDG_CONFIG_HOME=%1/config XDG_DATA_HOME=%1/data "
                       "XDG_RUNTIME_DIR=%1/runtime "
                       "FAIFOCODE_DAEMON_DATA_DIR=%1/data/Ketsuite/FaifoCode "
                       "FAIFOCODE_CONTROL_URL=http://127.0.0.1:9")
            .arg(fixture.dir.path());
}
} // namespace

class SshInstallUiTest final : public QObject {
    Q_OBJECT
    void rejectedRelease(bool missingKey) {
        if (qEnvironmentVariableIsEmpty("FAIFOCODE_T51_QA_KEY"))
            QSKIP("Set task-local QA inputs for the Linux-host proof.");
        ReleaseServer server;
        QVERIFY(server.start());
        SshFixture fixture;
        isolate(fixture);
        QVERIFY2(fixture.start(true, false), qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        auto channel = server.channel;
        if (missingKey)
            channel.publicKey.clear();
        else
            server.signature[0] = char(server.signature[0] ^ 1);
        const auto options = fixture.options();
        LinuxMachineModel model;
        LinuxSshMachines machines(
            &model, fixture.path("machines.json"),
            [options](const SshTarget& target) -> std::unique_ptr<SshLink> {
                return std::make_unique<SshTunnelLink>(target, options);
            },
            nullptr, channel);
        QWidget anchor;
        anchor.resize(900, 900);
        anchor.show();
        QSignalSpy offered(&model, &LinuxMachineModel::daemonInstallOffered);
        QSignalSpy failed(&model, &LinuxMachineModel::sshFailed);
        QSignalSpy consent(&model, &LinuxMachineModel::daemonConsentRequested);
        auto* dialog = openLinuxConnectDialog(&anchor, &model, nullptr, {});
        dialog->findChild<QLineEdit*>("linuxSshHost")->setText("fixture");
        button(dialog, "linuxSshConnect")->click();
        QTRY_COMPARE_WITH_TIMEOUT(offered.size(), 1, patience);
        QCOMPARE(button(dialog, "linuxDaemonReviewInstall")->isEnabled(), !missingKey);
        // Also call the controller intent directly: disabling a button is not a trust gate.
        model.requestDaemonReview("fixture", "install");
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, patience);
        QCOMPARE(consent.size(), 0);
        QCOMPARE(server.requests, missingKey ? 0 : 2);
        QVERIFY(!QFileInfo::exists(fixture.path(".local/opt/faifocode")));
        QVERIFY(!QFileInfo::exists(fixture.path("daemon.sock")));
        const auto message = failed.first().at(2).toString();
        QVERIFY(message.contains(missingKey ? "no trusted release channel" : "signature"));
        dialog->reject();
        QTest::qWait(100);
    }
  private slots:
    void explicitConsentRouting_data() {
        QTest::addColumn<bool>("accepted");
        QTest::newRow("decline") << false;
        QTest::newRow("confirm") << true;
    }
    void explicitConsentRouting() {
        QFETCH(bool, accepted);
        // Always-on production dialog wiring, no sshd, release key or QA artifact needed.
        LinuxMachineModel model;
        model.setBackendsAttached(true);
        QWidget anchor;
        anchor.resize(900, 900);
        anchor.show();
        auto* dialog = openLinuxConnectDialog(&anchor, &model, nullptr, {});
        QSignalSpy review(&model, &LinuxMachineModel::daemonReviewRequested);
        QSignalSpy decisions(&model, &LinuxMachineModel::daemonInstallDecided);
        dialog->findChild<QLineEdit*>("linuxSshHost")->setText("fixture");
        button(dialog, "linuxSshConnect")->click();
        emit model.daemonInstallOffered("fixture", true);
        QVERIFY(button(dialog, "linuxDaemonConfirm")->isHidden());
        button(dialog, "linuxDaemonReviewInstall")->click();
        QCOMPARE(review.size(), 1);
        QCOMPARE(review.first().at(0).toString(), QString("fixture"));
        QCOMPARE(decisions.size(), 0);
        emit model.daemonConsentRequested("another-host", "Not this account");
        QVERIFY(button(dialog, "linuxDaemonConfirm")->isHidden());
        emit model.daemonConsentRequested("fixture", "Verified release; confirm account changes");
        QVERIFY(button(dialog, "linuxDaemonConfirm")->isVisible());
        QVERIFY(button(dialog, "linuxSshConnect")->isHidden());
        button(dialog, accepted ? "linuxDaemonConfirm" : "linuxDaemonDecline")->click();
        QCOMPARE(decisions.size(), 1);
        QCOMPARE(decisions.first().at(0).toString(), QString("fixture"));
        QCOMPARE(decisions.first().at(1).toBool(), accepted);
        dialog->reject();
    }
    void missingKeyNeverDownloads() { rejectedRelease(true); }
    void tamperedManifestNeverInstalls() { rejectedRelease(false); }

    void cancelAtReadyRollsBackWithoutRequestingAConnection() {
        if (qEnvironmentVariableIsEmpty("FAIFOCODE_T51_QA_KEY"))
            QSKIP("Set task-local QA inputs for the Linux-host proof.");
        ReleaseServer server;
        QVERIFY(server.start());
        SshFixture fixture;
        isolate(fixture);
        QVERIFY2(fixture.start(true, false), qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QFile::remove(fixture.path("local.token"));
        SshTunnel tunnel({"fixture", {}, 0}, fixture.options());
        tunnel.open();
        QTRY_COMPARE_WITH_TIMEOUT(tunnel.state(), SshTunnel::State::DaemonSocketMissing, patience);
        SshDaemonInstaller installer(&tunnel, server.channel);
        QSignalSpy consent(&installer, &SshDaemonInstaller::consentRequested);
        QSignalSpy finished(&installer, &SshDaemonInstaller::finished);
        QSignalSpy connection(&installer, &SshDaemonInstaller::connectionRequested);
        connect(&installer, &SshDaemonInstaller::progress, this, [&](const QString&) {
            if (installer.state() == SshDaemonInstaller::State::Connecting)
                installer.cancel();
        });
        installer.review();
        QTRY_COMPARE_WITH_TIMEOUT(consent.size(), 1, patience);
        installer.confirm(true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 120000);
        QCOMPARE(finished.first().first().toBool(), false);
        QCOMPARE(installer.state(), SshDaemonInstaller::State::Cancelled);
        QCOMPARE(connection.size(), 0);
        QVERIFY(!QFileInfo::exists(fixture.path(".local/opt/faifocode")));
        QVERIFY(!QFileInfo::exists(fixture.path("data")));
        QVERIFY(!QFileInfo::exists(fixture.path("local.token")));
        QVERIFY(!QFileInfo::exists(fixture.path("daemon.sock")));
        tunnel.close();
        QTest::qWait(100);
    }
    void signedInstallDeclineConnectAndUninstallOnIsolatedProfile() {
        if (qEnvironmentVariableIsEmpty("FAIFOCODE_T51_QA_KEY"))
            QSKIP("Set the documented task-local QA key/archive/info to run the Linux-host proof.");
        ReleaseServer server;
        QVERIFY2(server.start(),
                 "The QA key, loopback-only full runtime or manifest fixture is unavailable.");
        SshFixture fixture;
        isolate(fixture);
        QVERIFY2(fixture.start(true, false), qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        const auto qaHome = runTool(
            "ssh", fixture.options().sshArguments + batchOptions(10) +
                       QStringList{"-o", "UserKnownHostsFile=" + fixture.path("user_known_hosts"),
                                   "fixture", "printf '%s' \"$HOME\""});
        QVERIFY2(qaHome == fixture.dir.path().toUtf8(),
                 "QA SSH HOME was not isolated; refusing to run the installation proof.");
        QFile::remove(fixture.path("local.token"));
        const auto stopOwnedDaemon = qScopeGuard([&fixture] {
            if (!QFileInfo::exists(fixture.path("daemon.sock")))
                return;
            QProcess stop;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("HOME", fixture.dir.path());
            env.insert("XDG_DATA_HOME", fixture.path("data"));
            env.insert("FAIFOCODE_DAEMON_DATA_DIR", fixture.path("data/Ketsuite/FaifoCode"));
            stop.setProcessEnvironment(env);
            stop.start(FAIFOCODE_TEST_CTL, {"--socket", fixture.path("daemon.sock"), "--token-file",
                                            fixture.path("local.token"), "--timeout", "5", "call",
                                            "daemon.stop_if_idle", "{}"});
            stop.waitForFinished(10000);
        });
        const auto root = fixture.path(".local/opt/faifocode");
        const auto options = fixture.options();
        LinuxMachineModel model;
        LinuxSshMachines machines(
            &model, fixture.path("machines.json"),
            [options](const SshTarget& target) -> std::unique_ptr<SshLink> {
                return std::make_unique<SshTunnelLink>(target, options);
            },
            nullptr, server.channel);
        QWidget anchor;
        anchor.resize(900, 900);
        anchor.show();
        QSignalSpy offered(&model, &LinuxMachineModel::daemonInstallOffered);
        QSignalSpy consent(&model, &LinuxMachineModel::daemonConsentRequested);
        QSignalSpy failed(&model, &LinuxMachineModel::sshFailed);
        QSignalSpy connected(&model, &LinuxMachineModel::sshConnected);
        QSignalSpy uninstalled(&model, &LinuxMachineModel::daemonOperationFinished);
        QSignalSpy notices(&machines, &LinuxSshMachines::notice);
        connect(&model, &LinuxMachineModel::sshFailed, this,
                [](const QString&, LinuxMachine::Error, const QString& message) {
                    qInfo().noquote() << "QA installer failure:" << message;
                });
        const auto open = [&](bool manage = false) {
            auto* dialog = openLinuxConnectDialog(&anchor, &model, nullptr, {},
                                                  LinuxConnectMode::Ssh, {}, manage);
            auto* host = dialog->findChild<QLineEdit*>("linuxSshHost");
            host->setText("fixture");
            button(dialog, "linuxSshConnect")->click();
            return QPointer<faifo::Dialog>(dialog);
        };
        auto decline = open();
        QTRY_COMPARE_WITH_TIMEOUT(offered.size(), 1, patience);
        QVERIFY(!QFileInfo::exists(root));
        button(decline, "linuxDaemonReviewInstall")->click();
        QTRY_VERIFY_WITH_TIMEOUT(consent.size() == 1 || !failed.isEmpty(), patience);
        QCOMPARE(consent.size(), 1);
        QVERIFY(!QFileInfo::exists(root)); // Review performs no installation writes.
        model.requestRemove("ssh:fixture");
        QCOMPARE(notices.size(), 1);
        QVERIFY(machines.backend("ssh:fixture"));
        button(decline, "linuxDaemonDecline")->click();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, patience);
        QVERIFY(!QFileInfo::exists(root));
        QCOMPARE(server.requests, 2); // Manifest + signature, no artifact on declined consent.
        decline->reject();
        QTest::qWait(20);

        auto install = open();
        QTRY_COMPARE_WITH_TIMEOUT(offered.size(), 2, patience);
        button(install, "linuxDaemonReviewInstall")->click();
        QTRY_COMPARE_WITH_TIMEOUT(consent.size(), 2, patience);
        const auto evidence = qEnvironmentVariable("FAIFOCODE_T51_QA_EVIDENCE");
        if (!evidence.isEmpty()) {
            QDir().mkpath(evidence);
            for (const auto mode :
                 {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
                faifo::Appearance::instance().setMode(mode);
                QTest::qWait(100);
                const auto* label = install->findChild<QLabel*>("linuxDaemonInstallDescription");
                QVERIFY(label);
                const auto needed = label->fontMetrics().boundingRect(
                    QRect(0, 0, label->width(), 10000), Qt::TextWordWrap, label->text());
                QVERIFY(label->height() >= needed.height());
                const auto capture = install->grab();
                const auto point = label->mapTo(install, QPoint(-2, label->height() / 2));
                const auto background =
                    capture.toImage().pixelColor(qRound(point.x() * capture.devicePixelRatio()),
                                                 qRound(point.y() * capture.devicePixelRatio()));
                const auto luminance = [](const QColor& color) {
                    const auto linear = [](double value) {
                        return value <= .04045 ? value / 12.92
                                               : std::pow((value + .055) / 1.055, 2.4);
                    };
                    return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) +
                           .0722 * linear(color.blueF());
                };
                const auto foreground = luminance(label->palette().color(QPalette::WindowText));
                const auto surface = luminance(background);
                QVERIFY((std::max(foreground, surface) + .05) /
                            (std::min(foreground, surface) + .05) >=
                        4.5);
                const auto filename = mode == faifo::Appearance::Mode::Dark
                                          ? "install-consent-dark.png"
                                          : "install-consent-light.png";
                QVERIFY(capture.save(QDir(evidence).filePath(filename)));
            }
            faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        }
        button(install, "linuxDaemonConfirm")->click();
        QTRY_COMPARE_WITH_TIMEOUT(connected.size(), 1, 120000);
        QVERIFY(QFileInfo::exists(root + "/ssh-install.json"));
        QVERIFY(QFileInfo(root + "/current").isSymLink());
        QCOMPARE(model.machines().size(), 1);
        QCOMPARE(model.machines().first().state, LinuxMachine::State::Connected);
        qInfo("QA proof: signed full runtime -> verified SSH -> authenticated daemon.hello -> "
              "Connected; same UID, isolated HOME/XDG, loopback-only control URL.");
        QVERIFY(fixture.unhijacked());

        // A stopped managed runtime starts without downloading a release again.
        const auto requestsBeforeStart = server.requests;
        QProcess stop;
        auto stopEnvironment = QProcessEnvironment::systemEnvironment();
        stopEnvironment.insert("FAIFOCODE_DAEMON_DATA_DIR",
                               fixture.path("data/Ketsuite/FaifoCode"));
        stop.setProcessEnvironment(stopEnvironment);
        stop.start(FAIFOCODE_TEST_CTL, {"--socket", fixture.path("daemon.sock"), "--token-file",
                                        fixture.path("local.token"), "--timeout", "5", "call",
                                        "daemon.stop_if_idle", "{}"});
        QVERIFY(stop.waitForFinished(10000));
        QCOMPARE(stop.exitCode(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(fixture.path("daemon.sock")), patience);
        auto* stoppedBackend = machines.backend(model.machines().first().id);
        QVERIFY(stoppedBackend);
        QTRY_VERIFY_WITH_TIMEOUT(stoppedBackend->connectionState() !=
                                     remote::MachineBackend::ConnectionState::Connected,
                                 patience);
        stoppedBackend->disconnectFromHost();
        auto restart = open(true);
        QTRY_COMPARE_WITH_TIMEOUT(offered.size(), 3, patience);
        button(restart, "linuxDaemonStart")->click();
        QTRY_COMPARE_WITH_TIMEOUT(consent.size(), 3, patience);
        button(restart, "linuxDaemonConfirm")->click();
        QTRY_VERIFY_WITH_TIMEOUT(connected.size() == 2 || failed.size() > 1, patience);
        QCOMPARE(connected.size(), 2);
        QCOMPARE(server.requests, requestsBeforeStart);

        QPointer<faifo::Dialog> uninstall;
        connect(&model, &LinuxMachineModel::daemonManagementPrompted, this,
                [&](const QString& host) {
                    if (host == "fixture")
                        uninstall = open(true);
                });
        showLinuxMachineDetails(model.machines().first().id, &model, &anchor);
        auto* details = anchor.findChild<faifo::Dialog*>("linuxMachineDetailsDialog");
        QVERIFY(details);
        auto* manage = button(details, "linuxDetailsManageDaemon");
        QVERIFY(manage);
        manage->click();
        QTRY_COMPARE_WITH_TIMEOUT(offered.size(), 4, patience);
        QVERIFY(uninstall);
        button(uninstall, "linuxDaemonUninstall")->click();
        QTRY_COMPARE_WITH_TIMEOUT(consent.size(), 4, patience);
        button(uninstall, "linuxDaemonConfirm")->click();
        QTRY_COMPARE_WITH_TIMEOUT(uninstalled.size(), 1, patience);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo(root + "/current").isSymLink(), patience);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(root + "/ssh-install.json"), patience);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(fixture.path("daemon.sock")), patience);
        QVERIFY(QFileInfo::exists(fixture.path("local.token"))); // User data/credential retained.
        qInfo("QA proof: idle-only authenticated uninstall removed managed runtime and activation; "
              "user data retained. No OS user, sudo, service or relay registration.");
        if (uninstall)
            uninstall->reject();
        auto* keptBackend = machines.backend(model.machines().first().id);
        QVERIFY(keptBackend);
        keptBackend->disconnectFromHost();
        const auto sshStopped = [keptBackend] {
            for (auto* process : keptBackend->installationTunnel()->findChildren<QProcess*>())
                if (process->state() != QProcess::NotRunning)
                    return false;
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sshStopped(), 5000);
        QTest::qWait(20); // Drain deleteLater before fixture removal.
    }
};
QTEST_MAIN(SshInstallUiTest)
#include "SshInstallUiTest.moc"
