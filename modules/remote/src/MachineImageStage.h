#pragma once

#include "MachineBackend.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QStringList>

namespace faifocode::remote {

class MachineAttachmentUpload;

// One image of a message, already read and in a format the daemon takes (PNG or JPEG).
struct MachineImage final {
    // The composer's name for it: its path on this computer, which never leaves it.
    QString key;
    QString name;
    QString mediaType;
    QByteArray bytes;
};

// The images of one message on their way to a machine's staging store (ADR 0007), as one unit:
// it is ready only when every image is committed, and the first failure stops the rest. The first
// message of a conversation gets its identity from session.prepare (ADR 0122) before any byte
// is sent. The owner ends it with release(), once the daemon took the message, or with discard(),
// which also takes back what was staged; both delete it.
class MachineImageStage final : public QObject {
    Q_OBJECT

  public:
    MachineImageStage(MachineBackend* backend, QList<MachineImage> images,
                      QObject* parent = nullptr);
    ~MachineImageStage() override;

    // Where a new conversation goes. An existing one that the daemon does not know (its first
    // message never got there) is prepared here too.
    void setNewConversation(const QString& worktree, const QJsonObject& options);
    // An empty session id starts a new conversation.
    void start(const QString& sessionId, qint64 generation);
    void release();
    // Cancels every attachment, and the conversation when it was only prepared. While the machine
    // is not connected this waits for it, so nothing stays behind in the conversation's quota.
    void discard();

    [[nodiscard]] QString sessionId() const { return sessionId_; }
    // The conversation exists only as a preparation until its first turn starts.
    [[nodiscard]] bool isPrepared() const { return prepared_; }
    // In the order of the images.
    [[nodiscard]] QStringList attachmentIds() const { return attachmentIds_; }

  signals:
    void progress(const QString& key, qint64 acknowledgedBytes, qint64 totalBytes);
    // Every image is committed. Nothing fails after this.
    void ready();
    // Once. `key` is empty when no single image is to blame; `code` is the daemon's, if any.
    void failed(const QString& key, const QString& error, const QString& code);
    // After discard(). True when a prepared conversation is gone from the machine, false when its
    // first turn had started after all, or when there was none.
    void discarded(bool conversationGone);

  private:
    [[nodiscard]] bool connected() const;
    void prepare();
    void upload();
    void stopUploads();
    void fail(const QString& key, const QString& error, const QString& code = {});
    void takeBack();
    void finishDiscard(bool conversationGone);

    QPointer<MachineBackend> backend_;
    QList<MachineImage> images_;
    QList<MachineAttachmentUpload*> uploads_;
    QStringList attachmentIds_;
    // Attachments the daemon may hold and discard() still has to cancel.
    QStringList staged_;
    QString sessionId_;
    qint64 generation_{1};
    QString worktree_;
    QJsonObject options_;
    int committed_{0};
    bool prepared_{false};
    bool preparing_{false};
    bool ended_{false};
    bool discarding_{false};
    bool takingBack_{false};
};

} // namespace faifocode::remote
