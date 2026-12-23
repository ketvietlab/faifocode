#include "MachineImageStage.h"

#include "MachineAttachmentUpload.h"

#include <QUuid>

#include <utility>

namespace faifocode::remote {

MachineImageStage::MachineImageStage(MachineBackend* backend, QList<MachineImage> images,
                                     QObject* parent)
    : QObject(parent), backend_(backend), images_(std::move(images)) {
    connect(backend, &MachineBackend::connectionStateChanged, this, [this] {
        if (discarding_)
            takeBack();
        else if (!connected())
            fail({}, tr("The connection to this machine was lost."));
    });
    connect(backend, &QObject::destroyed, this, [this] {
        if (discarding_)
            finishDiscard(false);
        else
            fail({}, tr("The connection to this machine was lost."));
    });
}

MachineImageStage::~MachineImageStage() = default;

bool MachineImageStage::connected() const {
    return backend_ && backend_->connectionState() == MachineBackend::ConnectionState::Connected;
}

void MachineImageStage::setNewConversation(const QString& worktree, const QJsonObject& options) {
    worktree_ = worktree;
    options_ = options;
}

void MachineImageStage::start(const QString& sessionId, const qint64 generation) {
    sessionId_ = sessionId;
    generation_ = generation;
    if (sessionId_.isEmpty())
        prepare();
    else
        upload();
}

void MachineImageStage::prepare() {
    if (!connected()) {
        fail({}, tr("The connection to this machine was lost."));
        return;
    }
    preparing_ = true;
    const QPointer<MachineImageStage> guard(this);
    backend_->prepareSession(
        {{"client_request_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
         {"worktree_id", worktree_},
         {"options", options_}},
        [guard](const QJsonObject& result, const QString& error) {
            if (!guard)
                return;
            guard->preparing_ = false;
            const QString id = result.value("session_id").toString();
            if (error.isEmpty() && !id.isEmpty()) {
                guard->sessionId_ = id;
                guard->generation_ = result.value("session_generation").toInteger(1);
                guard->prepared_ = true;
            }
            if (guard->discarding_) {
                guard->takeBack();
                return;
            }
            if (!guard->prepared_) {
                guard->fail(
                    {}, error.isEmpty() ? tr("The machine did not open a conversation.") : error,
                    result.value("error_code").toString());
                return;
            }
            guard->upload();
        });
}

void MachineImageStage::upload() {
    committed_ = 0;
    attachmentIds_.clear();
    for (const MachineImage& image : std::as_const(images_)) {
        auto* upload = new MachineAttachmentUpload(backend_, sessionId_, generation_, this);
        uploads_.append(upload);
        attachmentIds_.append(upload->attachmentId());
        const QString key = image.key;
        connect(upload, &MachineAttachmentUpload::progress, this,
                [this, key](const qint64 acknowledged, const qint64 total) {
                    emit progress(key, acknowledged, total);
                });
        connect(upload, &MachineAttachmentUpload::finished, this,
                [this, upload, key](const QString&, const QString& error) {
                    if (ended_)
                        return;
                    if (error.isEmpty()) {
                        if (++committed_ < images_.size())
                            return;
                        // The machine keeps them from here, also through a reconnect.
                        ended_ = true;
                        emit ready();
                        return;
                    }
                    const QString code = upload->errorCode();
                    if (code == QLatin1String("session_not_found") && !prepared_ &&
                        !worktree_.isEmpty()) {
                        stopUploads();
                        staged_.clear();
                        prepare();
                        return;
                    }
                    fail(connected() ? key : QString(),
                         connected() ? error : tr("The connection to this machine was lost."),
                         code);
                });
    }
    staged_ = attachmentIds_;
    // An upload can fail while it starts, which replaces the list.
    const QList<MachineAttachmentUpload*> uploads = uploads_;
    for (qsizetype index = 0; index < uploads.size() && !ended_ && uploads_ == uploads; ++index)
        uploads.at(index)->start(images_.at(index).name, images_.at(index).mediaType,
                                 images_.at(index).bytes);
}

void MachineImageStage::stopUploads() {
    for (MachineAttachmentUpload* upload : std::exchange(uploads_, {})) {
        upload->disconnect(this);
        upload->deleteLater();
    }
}

void MachineImageStage::fail(const QString& key, const QString& error, const QString& code) {
    if (std::exchange(ended_, true))
        return;
    stopUploads();
    emit failed(key, error, code);
}

void MachineImageStage::release() {
    ended_ = true;
    stopUploads();
    deleteLater();
}

void MachineImageStage::discard() {
    if (std::exchange(discarding_, true))
        return;
    ended_ = true;
    stopUploads();
    images_.clear();
    takeBack();
}

void MachineImageStage::takeBack() {
    // A preparation still being answered may yet name a conversation to take back.
    if (takingBack_ || preparing_)
        return;
    if (!prepared_ && staged_.isEmpty()) {
        finishDiscard(false);
        return;
    }
    if (!connected())
        return;
    takingBack_ = true;
    const QPointer<MachineImageStage> guard(this);
    if (prepared_) {
        backend_->cancelPreparedSession(sessionId_, generation_,
                                        [guard](const QJsonObject&, const QString& error) {
                                            if (!guard)
                                                return;
                                            guard->takingBack_ = false;
                                            if (!error.isEmpty() && !guard->connected())
                                                return;
                                            if (error.isEmpty()) {
                                                // The daemon dropped its attachments with it.
                                                guard->finishDiscard(true);
                                                return;
                                            }
                                            guard->prepared_ = false;
                                            guard->takeBack();
                                        });
        return;
    }
    const QString id = staged_.constFirst();
    backend_->attachmentCommand(MachineBackend::AttachmentOperation::Cancel, sessionId_,
                                generation_, {{"attachment_id", id}, {"expected_revision", 1}},
                                [guard, id](const QJsonObject&, const QString& error) {
                                    if (!guard)
                                        return;
                                    guard->takingBack_ = false;
                                    if (!error.isEmpty() && !guard->connected())
                                        return;
                                    guard->staged_.removeAll(id);
                                    guard->takeBack();
                                });
}

void MachineImageStage::finishDiscard(const bool conversationGone) {
    if (!discarding_)
        return;
    if (backend_)
        disconnect(backend_, nullptr, this, nullptr);
    staged_.clear();
    prepared_ = false;
    emit discarded(conversationGone);
    deleteLater();
}

} // namespace faifocode::remote
