#pragma once

#include "transport/FrameCodec.h"
#include "transport/SendPacing.h"
#include <QObject>
#include <limits>
#include <memory>

namespace faifocode::daemon::transport {
// All methods and signals live on the daemon thread. Implementations marshal native callbacks.
class PeerLink : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    void setDiagnosticEpoch(qint64 value) { diagnosticEpoch_ = value; }
    qint64 diagnosticEpoch() const { return diagnosticEpoch_; }
    virtual bool send(const Packet& packet) = 0;
    virtual quint64 buffered(Channel channel) const = 0;
    // A paced link takes event pages only as its budget allows and never has them queued: a
    // refused page is read again from the same cursor. Other links take what their buffer holds.
    virtual bool paced() const { return false; }
    // Bytes of messages a paced link may take now.
    virtual qsizetype allowance() { return std::numeric_limits<qsizetype>::max(); }
    virtual void pace(std::shared_ptr<SendPacing>) {}
    virtual void close() = 0;
    // Why the link ended, from a fixed set of words that is safe to log; empty while it is open
    // and for a link that has no more to say than that it closed.
    QString closeReason() const { return closeReason_; }

  signals:
    void opened();
    void received(Channel channel, const QByteArray& bytes, bool binary);
    void closed();
    void writable();

  protected:
    // The first reason stays: what follows it is only the rest of the link going down.
    void noteCloseReason(const QString& reason) {
        if (closeReason_.isEmpty())
            closeReason_ = reason;
    }

  private:
    QString closeReason_;
    qint64 diagnosticEpoch_{0};
};
} // namespace faifocode::daemon::transport
