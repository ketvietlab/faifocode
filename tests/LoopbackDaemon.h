// SPDX-License-Identifier: MPL-2.0
// A real faifoengine behind SshFixture's loopback sshd, shared by the machine window tests.
#pragma once

#include "FakeCodex.h"
#include "SshFixture.h"

#include <QDir>
#include <QFile>
#include <QMap>
#include <QProcess>
#include <QtTest>

namespace faifocode::remote::ssh::testing {

inline QByteArray readToken(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray{};
}

// A real faifoengine on the fixture's socket, with FakeCodex as its provider. The other providers
// point at files that do not exist, so the daemon never runs a CLI or sidecar this computer has.
class LoopbackDaemon {
  public:
    explicit LoopbackDaemon(const SshFixture& fixture) : fixture_(fixture) {}
    ~LoopbackDaemon() { stop(); }

    bool start() {
        if (!QFile::exists(fixture_.path("fake-codex")) &&
            !writeFakeCodex(fixture_.path("fake-codex"), fixture_.path("provider.log")))
            return false;
        const QString data = fixture_.path("data");
        QFile::remove(fixture_.path("local.token"));
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", data);
        for (auto it = variables.cbegin(); it != variables.cend(); ++it)
            environment.insert(it.key(), it.value());
        process_.setProcessEnvironment(environment);
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process_.start(FAIFOCODE_TEST_DAEMON,
                       {"--socket", fixture_.path("daemon.sock"), "--state",
                        QDir(data).filePath("daemon/journal.sqlite3"), "--token-file",
                        fixture_.path("local.token"), "--codex", fixture_.path("fake-codex"),
                        "--claude", fixture_.path("no-claude"), "--cursor",
                        fixture_.path("no-cursor"), "--copilot", fixture_.path("no-copilot"),
                        "--antigravity", fixture_.path("no-antigravity")});
        fixture_.own(process_);
        if (!process_.waitForStarted(5000))
            return false;
        const bool ready = QTest::qWaitFor(
            [this] {
                return QFile::exists(fixture_.path("daemon.sock")) &&
                       !readToken(fixture_.path("local.token")).isEmpty();
            },
            patience);
        if (!ready)
            qWarning() << "The daemon is not ready:" << process_.state() << process_.exitStatus()
                       << process_.exitCode() << "socket"
                       << QFile::exists(fixture_.path("daemon.sock"));
        return ready;
    }

    void stop() {
        if (process_.state() == QProcess::NotRunning)
            return;
        process_.terminate();
        if (!process_.waitForFinished(5000))
            process_.kill();
        process_.waitForFinished(5000);
    }

    // What the machine's environment has beside this computer's, such as TZ or PATH.
    QMap<QString, QString> variables;

  private:
    const SshFixture& fixture_;
    QProcess process_;
};

} // namespace faifocode::remote::ssh::testing
