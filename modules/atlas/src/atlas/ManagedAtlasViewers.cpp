#include "atlas/ManagedAtlasViewers.h"

#include "FaifoDialog.h"
#include "atlas/AtlasProcess.h"
#include "atlas/AtlasRendererPermission.h"
#include "machine/MachineAtlasCopies.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTcpServer>
#include <QTimer>
#include <memory>

namespace faifocode {
namespace {

QProcessEnvironment environmentFor(const QString& cli) {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PATH"), QFileInfo(cli).absolutePath() +
                                                   QDir::listSeparator() +
                                                   environment.value(QStringLiteral("PATH")));
    return environment;
}

QStringList serveArguments(const AtlasDescriptor& served, const quint16 port) {
    return {QStringLiteral("serve"),  served.path,           QStringLiteral("--managed"),
            QStringLiteral("--port"), QString::number(port), QStringLiteral("--no-preload")};
}

} // namespace

ManagedAtlasViewers::ManagedAtlasViewers(QObject* parent) : QObject(parent) {}

ManagedAtlasViewers* ManagedAtlasViewers::instance() {
    static auto* registry = new ManagedAtlasViewers(QCoreApplication::instance());
    return registry;
}

QList<ManagedAtlasViewers::Viewer> ManagedAtlasViewers::viewers() const {
    QList<Viewer> result;
    for (const auto& entry : processes_)
        result.append(entry.viewer);
    return result;
}

int ManagedAtlasViewers::runningCount() const {
    int count = 0;
    for (const auto& entry : processes_)
        count += entry.viewer.state == State::Running;
    return count;
}

QString ManagedAtlasViewers::errorFor(const QString& atlasId) const {
    return errors_.value(atlasId);
}

void ManagedAtlasViewers::fail(const AtlasDescriptor& atlas, const QString& error) {
    errors_.insert(atlas.atlasId(), error);
    emit changed();
}

void ManagedAtlasViewers::open(const AtlasDescriptor& atlas, QWidget* anchor) {
    const QString id = atlas.atlasId();
    if (auto pending = permissions_.value(id)) {
        pending->raise();
        pending->setFocus();
        return;
    }
    permissions_.remove(id);
    if (auto existing = processes_.find(id); existing != processes_.end()) {
        if (existing->viewer.state == State::Running)
            QDesktopServices::openUrl(existing->viewer.url);
        return;
    }

    errors_.remove(id);
    const QString cli = AtlasProcess::cliPath();
    if (cli.isEmpty() || !QFileInfo::exists(cli)) {
        fail(atlas, tr("KetAtlas 0.6.1 or newer is required. Select or install the CLI first."));
        return;
    }
    if (atlas.onMachine()) {
        openOnMachine(atlas);
        return;
    }
    auto portProbe = std::make_shared<QTcpServer>();
    auto rendererProbe = std::make_shared<QTcpServer>();
    if (!portProbe->listen(QHostAddress::LocalHost, 0)) {
        fail(atlas, tr("Could not reserve a local viewer port."));
        return;
    }
    const bool rendererPortAvailable = rendererProbe->listen(QHostAddress::LocalHost, 0);
    const auto port = portProbe->serverPort();
    const auto rendererPort = rendererProbe->serverPort();
    const auto environment = environmentFor(cli);
    const auto permission = AtlasRendererPermission::read(atlas, environment, rendererPort);
    if (!permission.present || !permission.error.isEmpty() || !anchor || !rendererPortAvailable) {
        if (!permission.error.isEmpty())
            errors_.insert(id, permission.error);
        else if (permission.present && !rendererPortAvailable)
            errors_.insert(id, tr("Could not reserve a renderer port. Opening static content."));
        portProbe->close();
        rendererProbe->close();
        launch(atlas, cli, environment, port, rendererPort, nullptr);
        return;
    }
    auto* dialog = rendererPermissionDialog(anchor, permission);
    permissions_.insert(id, dialog);
    connect(dialog, &faifo::Dialog::finished, this,
            [this, atlas, cli, environment, port, rendererPort, permission, dialog, portProbe,
             rendererProbe](bool accepted) {
                if (permissions_.value(atlas.atlasId()) != dialog)
                    return; // Stop/revocation removes the pending request before rejecting it.
                permissions_.remove(atlas.atlasId());
                portProbe->close();
                rendererProbe->close();
                launch(atlas, cli, environment, port, rendererPort,
                       accepted ? &permission : nullptr);
                dialog->deleteLater();
            });
    connect(dialog, &QObject::destroyed, this, [this, id] {
        if (permissions_.contains(id) && permissions_.value(id).isNull())
            permissions_.remove(id);
    });
}

void ManagedAtlasViewers::openOnMachine(const AtlasDescriptor& atlas) {
    const QString id = atlas.atlasId();
    const auto copy = MachineAtlasCopies::instance()->open(atlas);
    ProcessEntry entry;
    entry.viewer.atlas = atlas;
    entry.copy = copy;
    processes_.insert(id, entry);
    connect(copy.get(), &MachineAtlasCopy::changed, this, [this, id] { launchCopy(id); });
    // A copy another view made may have failed before; its next try reports back here.
    if (!copy->ready() && !copy->problem().isEmpty())
        copy->refresh();
    emit changed();
    launchCopy(id);
}

void ManagedAtlasViewers::launchCopy(const QString& id) {
    const auto entry = processes_.constFind(id);
    if (entry == processes_.cend() || entry->process != nullptr || !entry->copy)
        return;
    const auto copy = entry->copy;
    const auto atlas = entry->viewer.atlas;
    if (!copy->ready() || copy->served().path.isEmpty()) {
        if (const auto problem = copy->problem(); !problem.isEmpty())
            finish(id, nullptr, problem);
        return;
    }
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        finish(id, nullptr, tr("Could not reserve a local viewer port."));
        return;
    }
    const auto port = probe.serverPort();
    probe.close();
    const auto cli = AtlasProcess::cliPath();
    auto arguments = serveArguments(copy->served(), port);
    arguments.append(QStringLiteral("--read-only"));
    start(atlas, copy->served(), cli, environmentFor(cli), arguments);
}

void ManagedAtlasViewers::launch(const AtlasDescriptor& atlas, const QString& cli,
                                 const QProcessEnvironment& environment, quint16 port,
                                 quint16 rendererPort, const AtlasRendererPermission* permission) {
    const auto current = AtlasIndex::readManifest(atlas.path, atlas.workspaceRoot);
    if (current.path.isEmpty() || current.path != atlas.path ||
        current.directory != atlas.directory) {
        fail(atlas, tr("The Atlas path changed. Open it again from its worktree."));
        return;
    }
    auto arguments = serveArguments(atlas, port);
    // No event-loop boundary may intervene between this recheck and starting the CLI.
    if (permission) {
        const auto latest = AtlasRendererPermission::read(atlas, environment, rendererPort);
        if (latest == *permission && latest.error.isEmpty()) {
            arguments.append({QStringLiteral("--renderer"), QStringLiteral("--html-port"),
                              QString::number(rendererPort)});
        } else {
            errors_.insert(atlas.atlasId(),
                           tr("The renderer contract or path changed. Opening static "
                              "content; open again to review a new renderer launch."));
        }
    }
    start(atlas, atlas, cli, environment, arguments);
}

void ManagedAtlasViewers::start(const AtlasDescriptor& atlas, const AtlasDescriptor& served,
                                const QString& cli, const QProcessEnvironment& environment,
                                const QStringList& arguments) {
    const QString id = atlas.atlasId();
    const auto command = AtlasProcess::launchCommand(cli);
    if (!command) {
        const auto error =
            tr("%1 is an npm shim and the ketatlas package next to it was not found. "
               "Reinstall it with npm install -g ketatlas or select its executable.")
                .arg(cli);
        if (processes_.contains(id))
            finish(id, nullptr, error);
        else
            fail(atlas, error);
        return;
    }
    auto* process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setWorkingDirectory(served.directory);
    process->setProcessEnvironment(environment);
    auto* timeout = new QTimer(process);
    timeout->setSingleShot(true);
    timeout->setInterval(20000);
    auto& entry = processes_[id]; // A machine's Atlas is listed since its copy began.
    entry.viewer.atlas = atlas;
    entry.process = process;
    entry.timeout = timeout;
    connect(timeout, &QTimer::timeout, this, [this, id, process] {
        finish(id, process, tr("KetAtlas did not become ready within 20 seconds."));
        process->kill();
    });
    connect(process, &QProcess::readyReadStandardOutput, this, [this, id] { consumeOutput(id); });
    connect(process, &QProcess::errorOccurred, this,
            [this, id, process](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart)
                    finish(id, process, process->errorString());
            });
    connect(process, &QProcess::finished, this,
            [this, id, process](int exitCode, QProcess::ExitStatus) {
                if (!processes_.contains(id))
                    return;
                const auto entry = processes_.value(id);
                const auto output =
                    QString::fromUtf8(entry.diagnosticTail + entry.output).right(500);
                const auto error = entry.viewer.state == State::Starting
                                       ? output.contains(QStringLiteral("--managed"))
                                             ? tr("KetAtlas 0.6.1 or newer is required. Open Edit "
                                                  "to install or select it.")
                                             : tr("KetAtlas stopped before opening. %1").arg(output)
                                   : exitCode == 0 ? QString{}
                                                   : tr("KetAtlas viewer exited unexpectedly.");
                finish(id, process, error);
            });
    process->start(command->program, command->leadingArguments + arguments);
    timeout->start();
    emit changed();
}

void ManagedAtlasViewers::consumeOutput(const QString& id) {
    auto it = processes_.find(id);
    if (it == processes_.end())
        return;
    it->output.append(it->process->readAllStandardOutput());
    if (it->output.size() > 32768)
        it->output = it->output.right(32768);
    while (true) {
        const auto end = it->output.indexOf('\n');
        if (end < 0)
            break;
        const QByteArray line = it->output.left(end);
        it->output.remove(0, end + 1);
        it->diagnosticTail.append(line + '\n');
        if (it->diagnosticTail.size() > 2048)
            it->diagnosticTail = it->diagnosticTail.right(2048);
        const auto message = QJsonDocument::fromJson(line).object();
        if (message.value(QStringLiteral("type")) == QStringLiteral("ready")) {
            const QUrl url(message.value(QStringLiteral("url")).toString());
            if (url.scheme() != QStringLiteral("http") ||
                url.host() != QStringLiteral("127.0.0.1")) {
                auto* process = it->process;
                finish(id, process, tr("KetAtlas returned an invalid local viewer URL."));
                process->kill();
                return;
            }
            it->timeout->stop();
            it->viewer.state = State::Running;
            it->viewer.url = url;
            if (!QDesktopServices::openUrl(url)) {
                auto* process = it->process;
                finish(id, process, tr("Could not open the viewer in your browser."));
                process->kill();
                return;
            }
            emit changed();
            return; // A listener may stop this process and invalidate the iterator.
        }
    }
}

void ManagedAtlasViewers::stop(const QString& atlasId) {
    const QString id = atlasId;
    if (auto dialog = permissions_.take(id)) {
        dialog->reject();
        dialog->deleteLater();
    }
    auto it = processes_.find(id);
    if (it == processes_.end() || it->viewer.state == State::Stopping)
        return;
    if (it->process == nullptr) { // Still waiting for its copy.
        finish(id, nullptr);
        return;
    }
    it->viewer.state = State::Stopping;
    it->process->write("{\"type\":\"stop\"}\n");
    it->process->waitForBytesWritten(100);
    auto* process = it->process;
    QTimer::singleShot(3000, process, [process] {
        if (process->state() != QProcess::NotRunning)
            process->kill();
    });
    emit changed();
}

void ManagedAtlasViewers::finish(const QString& id, QProcess* process, const QString& error) {
    auto it = processes_.find(id);
    if (it == processes_.end() || it->process != process)
        return;
    if (it->timeout)
        it->timeout->stop();
    if (it->copy)
        disconnect(it->copy.get(), nullptr, this, nullptr);
    // The caller may name the entry's own key, and may be running in a signal of the copy.
    const QString finished = id;
    const auto copy = it->copy;
    processes_.erase(it);
    if (!error.isEmpty())
        errors_.insert(finished, error);
    if (process)
        process->deleteLater();
    emit changed();
}

} // namespace faifocode
