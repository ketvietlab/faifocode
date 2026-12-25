#include "agent/AgentImageSend.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentSessionState.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderDisplay.h"
#include "agent/ProviderRuntimeStatus.h"

#include "DaemonClient.h"
#include "DaemonMachineBackend.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QTimer>
#include <QtConcurrentRun>

#include <utility>

// Images of a message to a remote host (ADR 0144). The daemon there cannot read this computer's
// files, so the images go to its staging store when the message is sent (ADR 0007, ADR 0122) and
// the message follows with their ids. Until the daemon has taken the message the composer keeps
// the draft, and a failure of any image keeps the whole message back.
namespace faifocode {

using remote::MachineBackend;
using remote::MachineImage;
using remote::MachineImageStage;

namespace {

constexpr int maximumImages = 5;
constexpr qint64 mebibyte = 1024 * 1024;
constexpr qint64 maximumImageBytes = 20 * mebibyte;
constexpr qint64 maximumMessageBytes = 40 * mebibyte;

struct LoadedImage final {
    MachineImage image;
    QString error;
};

// What the provider's adapter on the machine passes on. It drops a larger image from the
// message, so one is refused here instead.
qint64 imageLimit(const QString& provider, const bool steering) {
    if (provider == QStringLiteral("cursor") || provider == QStringLiteral("copilot") ||
        provider == QStringLiteral("antigravity") || provider == QStringLiteral("grok"))
        return 4 * mebibyte;
    if (steering && provider != QStringLiteral("claude"))
        return 16 * mebibyte;
    return maximumImageBytes;
}

LoadedImage loadImage(const QString& path, const qint64 limit, const QString& provider) {
    LoadedImage loaded;
    loaded.image.key = path;
    const QFileInfo info(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        loaded.error = QStringLiteral("%1 can no longer be read.").arg(info.fileName());
        return loaded;
    }
    if (file.size() > maximumImageBytes) {
        loaded.error = QStringLiteral("%1 is over 20 MB.").arg(info.fileName());
        return loaded;
    }
    QByteArray bytes = file.read(maximumImageBytes + 1);
    if (bytes.isEmpty() || file.error() != QFileDevice::NoError) {
        loaded.error = QStringLiteral("%1 can no longer be read.").arg(info.fileName());
        return loaded;
    }
    QString name = info.fileName();
    QBuffer source(&bytes);
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source);
    const QByteArray format = reader.format();
    if (format == "png" || format == "jpeg" || format == "jpg") {
        loaded.image.mediaType =
            format == "png" ? QStringLiteral("image/png") : QStringLiteral("image/jpeg");
    } else {
        // The staging store takes PNG and JPEG only.
        reader.setAutoTransform(true);
        const QImage decoded = reader.read();
        QByteArray encoded;
        QBuffer target(&encoded);
        target.open(QIODevice::WriteOnly);
        if (decoded.isNull() || !decoded.save(&target, "PNG")) {
            loaded.error = QStringLiteral("%1 could not be converted to PNG.").arg(info.fileName());
            return loaded;
        }
        source.close();
        bytes = encoded;
        name = info.completeBaseName() + QStringLiteral(".png");
        loaded.image.mediaType = QStringLiteral("image/png");
    }
    if (bytes.size() > limit) {
        loaded.error = limit < maximumImageBytes
                           ? QStringLiteral("%1 is too large: %2 takes images up to %3 MB here.")
                                 .arg(info.fileName(), provider_display::name(provider))
                                 .arg(limit / mebibyte)
                           : QStringLiteral("%1 is over 20 MB as a PNG.").arg(info.fileName());
        return loaded;
    }
    // The staging store holds names up to 255 characters; the end keeps the extension.
    loaded.image.name = name.right(255);
    loaded.image.bytes = bytes;
    return loaded;
}

QString draftKept(const QString& reason) {
    return QStringLiteral("%1 Your draft has been kept.").arg(reason);
}

} // namespace

bool isImageAttachment(const QVariantMap& attachment) {
    return attachment.value(QStringLiteral("image")).toBool() ||
           QImageReader(attachment.value(QStringLiteral("path")).toString()).canRead();
}

remote::DaemonMachineBackend* AgentSessionManager::machineBackend() {
    if (!machineBackend_ && server_->daemonClient())
        machineBackend_ = new remote::DaemonMachineBackend(
            server_->daemonClient(), QStringLiteral("machine"), MachineBackend::Route::Ssh, this);
    return machineBackend_;
}

bool AgentSessionManager::refuseImages(const SessionPtr& session, const ImageSendPtr& send) {
    // While the machine is asked again its last answer decides nothing; continueImageSend waits.
    if (providerStatus_->isChecking() ||
        !providerStatus_->refuses(send->provider, QStringLiteral("images")))
        return false;
    failImageSend(session, draftKept(QStringLiteral("%1 on this machine does not take images. "
                                                    "Remove them or choose another provider.")
                                         .arg(provider_display::name(send->provider))));
    return true;
}

void AgentSessionManager::beginImageSend(const SessionPtr& session, const ImageSendPtr& send) {
    session->imageSend = send;
    auto* backend = machineBackend();
    const bool firstMessage = session->threadId.isEmpty();
    if (!backend || backend->connectionState() != MachineBackend::ConnectionState::Connected) {
        failImageSend(session, draftKept(QStringLiteral("This machine is not connected.")));
        return;
    }
    if (refuseImages(session, send))
        return;
    if (!backend->supports(MachineBackend::Feature::Attachments)) {
        failImageSend(session, draftKept(QStringLiteral(
                                   "Update FaifoEngine on this machine to send images.")));
        return;
    }
    if (firstMessage && !backend->supports(MachineBackend::Feature::SessionPreparation)) {
        failImageSend(session,
                      draftKept(QStringLiteral(
                          "Update FaifoEngine on this machine to send images in the first message "
                          "of a conversation, or send that message without them.")));
        return;
    }
    QStringList paths;
    for (const QVariant& attachment : std::as_const(send->attachments))
        if (isImageAttachment(attachment.toMap()))
            paths.append(attachment.toMap().value(QStringLiteral("path")).toString());
    if (paths.size() > maximumImages) {
        failImageSend(session,
                      draftKept(QStringLiteral("A message takes up to 5 images. Remove some.")),
                      paths.at(maximumImages));
        return;
    }
    for (const QString& path : std::as_const(paths))
        send->images.insert(path, {});
    publishImageSend(session);

    // Up to 40 MB from disk, some of it decoded and encoded again.
    auto* watcher = new QFutureWatcher<QList<LoadedImage>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, session, send, watcher] {
        watcher->deleteLater();
        if (session->imageSend != send)
            return;
        qint64 total = 0;
        QList<MachineImage> images;
        for (const LoadedImage& loaded : watcher->result()) {
            if (!loaded.error.isEmpty()) {
                failImageSend(session, draftKept(loaded.error), loaded.image.key);
                return;
            }
            total += loaded.image.bytes.size();
            send->images[loaded.image.key].total = loaded.image.bytes.size();
            images.append(loaded.image);
        }
        if (total > maximumMessageBytes) {
            failImageSend(session, draftKept(QStringLiteral("The images of one message can be up "
                                                            "to 40 MB together. Remove some.")));
            return;
        }
        auto* stage = new MachineImageStage(machineBackend(), images, this);
        send->stage = stage;
        stageImages(session, send);
    });
    watcher->setFuture(QtConcurrent::run(
        [paths, provider = send->provider, limit = imageLimit(send->provider, send->steering)] {
            QList<LoadedImage> loaded;
            for (const QString& path : paths)
                loaded.append(loadImage(path, limit, provider));
            return loaded;
        }));
}

void AgentSessionManager::stageImages(const SessionPtr& session, const ImageSendPtr& send) {
    MachineImageStage* stage = send->stage;
    connect(stage, &MachineImageStage::progress, this,
            [this, session, send](const QString& path, const qint64 sent, const qint64 total) {
                if (session->imageSend != send)
                    return;
                send->images[path] = {sent, total};
                publishImageSend(session);
            });
    connect(stage, &MachineImageStage::ready, this, [this, session, send, stage] {
        if (session->imageSend != send)
            return;
        // The stage is done, so from here to the submission a lost connection is noticed here.
        connect(machineBackend(), &MachineBackend::connectionStateChanged, stage,
                [this, session, send](const MachineBackend::ConnectionState state) {
                    if (session->imageSend == send && !send->submitting &&
                        state != MachineBackend::ConnectionState::Connected)
                        failImageSend(session, draftKept(QStringLiteral(
                                                   "The connection to this machine was lost.")));
                });
        send->waitUntil = QDeadlineTimer(imageSendWait_);
        continueImageSend(session, send);
    });
    connect(stage, &MachineImageStage::failed, this,
            [this, session, send](const QString& path, const QString& error, const QString& code) {
                if (session->imageSend != send)
                    return;
                QString reason = error;
                if (code == QStringLiteral("provider_unavailable"))
                    reason = QStringLiteral("Update FaifoEngine on this machine to send images to "
                                            "%1 in the first message of a conversation, or send "
                                            "that message without them.")
                                 .arg(provider_display::name(send->provider));
                else if (code == QStringLiteral("attachment_draft_limit"))
                    reason = QStringLiteral("This conversation already has as many unsent images "
                                            "on the machine as it can hold. They are removed "
                                            "within a day.");
                else if (!path.isEmpty())
                    reason = QStringLiteral("%1 could not be sent to this machine: %2")
                                 .arg(QFileInfo(path).fileName(), error);
                failImageSend(session, draftKept(reason), path);
            });
    if (!send->steering) {
        // As dispatchTurn would send them, which a prepared conversation's first turn omits.
        QJsonObject chosen;
        if (send->model.isEmpty())
            applyModelOverride(chosen, true);
        else
            chosen.insert(QStringLiteral("model"), send->model);
        if (!send->effort.isEmpty())
            chosen.insert(QStringLiteral("effort"), send->effort);
        stage->setNewConversation(session->path,
                                  CodexAppServer::daemonTurnOptions(
                                      chosen.value(QStringLiteral("model")).toString(),
                                      chosen.value(QStringLiteral("effort")).toString(),
                                      CodexAppServer::permissionParams(send->permission, true)
                                          .value(QStringLiteral("sandboxPolicy"))
                                          .toObject()
                                          .value(QStringLiteral("type"))
                                          .toString(),
                                      send->provider));
    }
    stage->start(session->threadId, session->threadId.isEmpty()
                                        ? 1
                                        : server_->daemonSessionGeneration(session->threadId));
}

void AgentSessionManager::continueImageSend(const SessionPtr& session, const ImageSendPtr& send) {
    if (session->imageSend != send)
        return;
    if (!conversationsByPath_.value(session->path).contains(session) || session->archived) {
        failImageSend(session, draftKept(QStringLiteral("This conversation is no longer open.")));
        return;
    }
    // The machine may have said only now what its provider takes.
    if (refuseImages(session, send))
        return;
    // Opening the conversation again meanwhile reads its history; the message waits for that,
    // and for the machine to say what its provider takes.
    const bool readingHistory =
        session->attaching ||
        (!session->historyLoaded && session->historyLoading && !session->historyRefreshingLatest);
    const bool checking = providerStatus_->isChecking();
    if (checking || (!send->steering && readingHistory)) {
        // What the machine said earlier may no longer hold, so nothing goes on the strength of it.
        if (send->waitUntil.hasExpired()) {
            failImageSend(
                session,
                draftKept(checking
                              ? QStringLiteral("This machine did not say whether %1 takes images. "
                                               "Try again.")
                                    .arg(provider_display::name(send->provider))
                              : QStringLiteral("This machine did not finish loading the "
                                               "conversation. Try again.")));
            return;
        }
        QTimer::singleShot(100, this, [this, session, send] { continueImageSend(session, send); });
        return;
    }
    send->submitting = true;
    publishImageSend(session);
    if (send->steering) {
        steerTo(session, session->path, send->prompt, send->attachments, send->displayText, send);
        return;
    }
    // The daemon did not know the conversation this message was meant for, so it has a new one.
    if (send->stage && send->stage->isPrepared() && !session->threadId.isEmpty())
        forgetThread(session);
    const QString error = submitTo(session, send->prompt, send->options, send->attachments, send);
    if (!error.isEmpty())
        failImageSend(session, draftKept(error));
}

void AgentSessionManager::acceptImageSend(const SessionPtr& session) {
    const ImageSendPtr send = std::exchange(session->imageSend, {});
    if (!send)
        return;
    if (send->stage)
        send->stage->release();
    emit imageSendAccepted(session->path, session->id, send->attachments);
    publishImageSend(session);
}

bool AgentSessionManager::stopImageSend(const SessionPtr& session, const QString& error) {
    const ImageSendPtr send = session->imageSend;
    if (!send || send->steering || !send->submitting)
        return false;
    removeLocalUserMessage(session, send->clientMessageId);
    session->pendingPrompt.clear();
    session->turnId.clear();
    session->cancelRequested = false;
    updateState(session, QStringLiteral("Message not sent"), false);
    failImageSend(session, draftKept(error), {}, send->unconfirmed);
    return true;
}

void AgentSessionManager::failImageSend(const SessionPtr& session, const QString& error,
                                        const QString& image, const bool unconfirmed) {
    const ImageSendPtr send = std::exchange(session->imageSend, {});
    if (!send)
        return;
    QString shown = error;
    if (unconfirmed) {
        shown = draftKept(QStringLiteral("The connection was lost while the message was being "
                                         "sent. If it does not appear in the conversation, send "
                                         "it again."));
        if (!send->steering)
            session->unconfirmedImageSend = send;
    }
    withdrawStage(session, send);
    QVariantMap images;
    if (!image.isEmpty())
        images.insert(image, QVariantMap{{QStringLiteral("error"), shown}});
    emit imageSendChanged(session->path, session->id,
                          {{QStringLiteral("active"), false},
                           {QStringLiteral("error"), shown},
                           {QStringLiteral("images"), images}});
}

void AgentSessionManager::acceptUnconfirmedImageSend(const SessionPtr& session,
                                                     const QString& clientMessageId) {
    if (clientMessageId.isEmpty())
        return;
    if (session->imageSend && session->imageSend->clientMessageId == clientMessageId) {
        acceptImageSend(session);
        return;
    }
    if (!session->unconfirmedImageSend ||
        session->unconfirmedImageSend->clientMessageId != clientMessageId)
        return;
    const ImageSendPtr send = std::exchange(session->unconfirmedImageSend, {});
    emit imageSendAccepted(session->path, session->id, send->attachments);
    publishImageSend(session);
}

void AgentSessionManager::cancelImageSend(const QString& worktreePath) {
    const SessionPtr session = sessions_.value(normalizedPath(worktreePath));
    if (session && session->imageSend && !session->imageSend->submitting)
        dropImageSend(session);
}

void AgentSessionManager::dropImageSend(const SessionPtr& session) {
    const ImageSendPtr send = std::exchange(session->imageSend, {});
    if (!send)
        return;
    withdrawStage(session, send);
    publishImageSend(session);
}

void AgentSessionManager::withdrawStage(const SessionPtr& session, const ImageSendPtr& send) {
    MachineImageStage* stage = send->stage;
    if (!stage)
        return;
    if (stage->isPrepared() && session->threadId == stage->sessionId()) {
        // Its first turn was refused or never confirmed. Only the daemon knows whether the
        // conversation exists now; until it says so nothing else goes there.
        session->preparationSettling = true;
        connect(stage, &MachineImageStage::discarded, this,
                [this, session, id = stage->sessionId()](const bool conversationGone) {
                    session->preparationSettling = false;
                    if (!conversationGone || session->threadId != id)
                        return;
                    session->unconfirmedImageSend.reset();
                    forgetThread(session);
                });
    }
    stage->discard();
}

void AgentSessionManager::forgetThread(const SessionPtr& session) {
    sessionsByThread_.remove(session->threadId);
    server_->forgetDaemonSession(session->threadId);
    session->threadId.clear();
    session->readyInProcess = false;
    persistWorkspace(session->path);
}

void AgentSessionManager::publishImageSend(const SessionPtr& session) {
    const ImageSendPtr& send = session->imageSend;
    if (!send) {
        emit imageSendChanged(session->path, session->id, {});
        return;
    }
    qint64 sent = 0;
    qint64 total = 0;
    QVariantMap images;
    for (auto it = send->images.cbegin(); it != send->images.cend(); ++it) {
        sent += it->sent;
        total += it->total;
        images.insert(it.key(), QVariantMap{{QStringLiteral("progress"),
                                             it->total > 0 ? double(it->sent) / it->total : 0.0}});
    }
    // One 32 KB chunk of a large message is not worth a repaint.
    const int percent = send->submitting ? 101 : total > 0 ? int(sent * 100 / total) : 0;
    if (percent == send->shownPercent)
        return;
    send->shownPercent = percent;
    // Text files are read only when the message goes, so the composer has to know them too.
    QStringList files;
    for (const QVariant& attachment : std::as_const(send->attachments))
        files.append(attachment.toMap().value(QStringLiteral("path")).toString());
    emit imageSendChanged(
        session->path, session->id,
        {{QStringLiteral("active"), true},
         {QStringLiteral("phase"),
          send->submitting ? QStringLiteral("submitting") : QStringLiteral("uploading")},
         {QStringLiteral("progress"), total > 0 ? double(sent) / total : 0.0},
         {QStringLiteral("files"), files},
         {QStringLiteral("images"), images}});
}

} // namespace faifocode
