#include "atlas/AtlasProcess.h"
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QVersionNumber>
#include <algorithm>

namespace faifocode {
namespace {
constexpr int maxStartAttempts = 3;
QMutex claimedPortsMutex;
QSet<quint16> claimedPorts;

bool isAddressInUse(const QByteArray& output) {
    return output.contains("EADDRINUSE") || output.contains("Address already in use") ||
           output.contains("address already in use");
}
} // namespace

AtlasProcess::AtlasProcess(QObject* parent) : QObject(parent) {
    process_.setProcessChannelMode(QProcess::MergedChannels);
    timeout_.setSingleShot(true);
    timeout_.setInterval(20000);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        stop();
        emit failed(tr("KetAtlas did not become ready within 20 seconds."));
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this,
            [this, outputStartsAtLineBoundary = true]() mutable {
                // launchAttempt clears the buffer; the next output begins a new attempt.
                if (output_.isEmpty())
                    outputStartsAtLineBoundary = true;
                output_.append(process_.readAllStandardOutput());
                if (output_.size() > 32768) {
                    const auto removed = output_.size() - 32768;
                    outputStartsAtLineBoundary = output_.at(removed - 1) == '\n';
                    output_ = output_.right(32768);
                }
                if (ready_ || stopping_ || port_ == 0)
                    return;
                static const QRegularExpression address(
                    QStringLiteral("^KetAtlas: (http://127\\.0\\.0\\.1:[0-9]+)/?[\\t ]*\\r?\\n"),
                    QRegularExpression::MultilineOption);
                auto matches = address.globalMatch(QString::fromUtf8(output_));
                while (matches.hasNext()) {
                    const auto match = matches.next();
                    // Trimming a long log line must not turn its suffix into a banner.
                    if (match.capturedStart() == 0 && !outputStartsAtLineBoundary)
                        continue;
                    const QUrl endpoint(match.captured(1));
                    if (!endpoint.isValid() || endpoint.port() != port_)
                        continue;
                    ready_ = true;
                    timeout_.stop();
                    emit ready(endpoint);
                    return;
                }
            });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (!stopping_ && error == QProcess::FailedToStart) {
            timeout_.stop();
            releasePort();
            emit failed(process_.errorString());
        }
    });
    connect(&process_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        timeout_.stop();
        if (stopping_)
            return;
        if (!ready_ && startAttempts_ < maxStartAttempts && isAddressInUse(output_)) {
            const quint64 retryGeneration = generation_;
            QTimer::singleShot(0, this, [this, retryGeneration] {
                if (!stopping_ && generation_ == retryGeneration)
                    launchAttempt();
            });
            return;
        }
        releasePort();
        emit failed(tr("KetAtlas stopped.\n%1").arg(QString::fromUtf8(output_).right(2000)));
    });
}
AtlasProcess::~AtlasProcess() { stop(); }

QString AtlasProcess::cliPath() {
    const auto override = qEnvironmentVariable("FAIFOCODE_KETATLAS_CLI",
                                               QSettings().value("atlas/cliPath").toString());
    if (!override.isEmpty())
        return override;
    return QStandardPaths::findExecutable("ketatlas", toolSearchPaths());
}

std::optional<tool_locations::Command> AtlasProcess::launchCommand(const QString& cli) {
    return tool_locations::npmCliCommand(cli, QStringLiteral("ketatlas"),
                                         QStringLiteral("ketatlas"));
}

QStringList AtlasProcess::toolSearchPaths() {
    auto paths = QProcessEnvironment::systemEnvironment().value("PATH").split(QDir::listSeparator(),
                                                                              Qt::SkipEmptyParts);
#if defined(Q_OS_WIN)
    // npm's global bin and the Node installer, which are on PATH only after a new login.
    paths << tool_locations::commonToolDirectories();
    return paths;
#else
    paths << "/opt/homebrew/bin" << "/usr/local/bin";
#endif
    const QDir nvm(QDir::homePath() + "/.nvm/versions/node");
    auto versions = nvm.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    // By number, so v26.12.1 comes before v26.7.0 and v24 before v9.
    std::stable_sort(versions.begin(), versions.end(), [](const QString& a, const QString& b) {
        return QVersionNumber::fromString(a.mid(1)) > QVersionNumber::fromString(b.mid(1));
    });
    for (const auto& version : versions)
        paths.append(nvm.filePath(version + "/bin"));
    return paths;
}

void AtlasProcess::start(const AtlasDescriptor& atlas, const bool readOnly) {
    stop();
    readOnly_ = readOnly;
    atlas_ = atlas;
    startAttempts_ = 0;
    launchAttempt();
}

void AtlasProcess::launchAttempt() {
    const auto cli = cliPath();
    if (cli.isEmpty() || !QFileInfo::exists(cli)) {
        emit failed(tr("KetAtlas CLI was not found. Install ketatlas with Node.js 22+ or select "
                       "its executable."));
        return;
    }
    const auto command = launchCommand(cli);
    if (!command) {
        emit failed(tr("%1 is an npm shim and the ketatlas package next to it was not found. "
                       "Reinstall it with npm install -g ketatlas or select its executable.")
                        .arg(cli));
        return;
    }
    QString portError;
    if (!claimPort(portError)) {
        emit failed(portError);
        return;
    }
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PATH", QFileInfo(cli).absolutePath() + QDir::listSeparator() +
                                   environment.value("PATH"));
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(atlas_.directory);
    output_.clear();
    ready_ = false;
    stopping_ = false;
    ++startAttempts_;
    QStringList arguments{"serve",          atlas_.path, "--root",
                          atlas_.directory, "--port",    QString::number(port_)};
    if (readOnly_)
        arguments.append(QStringLiteral("--read-only"));
    process_.start(command->program, command->leadingArguments + arguments);
    timeout_.start();
}

bool AtlasProcess::claimPort(QString& error) {
    releasePort();
    for (int attempt = 0; attempt < 8; ++attempt) {
        QTcpServer reservation;
        if (!reservation.listen(QHostAddress::LocalHost, 0)) {
            error = reservation.errorString();
            return false;
        }
        const quint16 candidate = reservation.serverPort();
        QMutexLocker locker(&claimedPortsMutex);
        if (claimedPorts.contains(candidate))
            continue;
        claimedPorts.insert(candidate);
        port_ = candidate;
        return true;
    }
    error = tr("Could not reserve a unique local port for KetAtlas.");
    return false;
}

void AtlasProcess::releasePort() {
    if (port_ == 0)
        return;
    const QMutexLocker locker(&claimedPortsMutex);
    claimedPorts.remove(port_);
    port_ = 0;
}

void AtlasProcess::stop() {
    ++generation_;
    stopping_ = true;
    timeout_.stop();
    if (process_.state() != QProcess::NotRunning) {
        process_.terminate();
        if (!process_.waitForFinished(1000)) {
            process_.kill();
            process_.waitForFinished(1000);
        }
    }
    releasePort();
    ready_ = false;
}
} // namespace faifocode
