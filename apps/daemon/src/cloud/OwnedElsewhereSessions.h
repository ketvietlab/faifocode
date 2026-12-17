#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QSet>
#include <QString>

namespace faifocode::daemon {

// A session the relay refuses as another machine's (`session_owned_by_other_machine`: an earlier
// enrollment of this Mac, or another account, holds it) stays refused while that machine owns it.
// Sending it in every heartbeat made each heartbeat one the relay refused in part, and the relay
// keeps no digest for those (UnchangedHeartbeat), so the whole snapshot went up every time.
// Heartbeats leave such a session out, and offer it again an hour after it was last refused in
// case it has moved here since. It stays refused meanwhile: its events and keys are not uploaded.
class OwnedElsewhereSessions final {
  public:
    static constexpr qint64 retryMilliseconds = 60 * 60 * 1000;

    // The sessions a heartbeat built at `now` leaves out.
    [[nodiscard]] QSet<QString> heldBack(qint64 now) const;
    // `snapshots` without the sessions in `held`.
    [[nodiscard]] static QJsonArray without(const QJsonArray& snapshots, const QSet<QString>& held);
    // A heartbeat request the relay accepted: the snapshots it carried and the answer. A session
    // it refused as another machine's is held back from now on; any other it carried is not.
    void note(const QJsonArray& sent, const QJsonValue& answer, qint64 now);
    // Forgets sessions the journal no longer holds.
    void retain(const QSet<QString>& sessions);
    void clear();

  private:
    QHash<QString, qint64> refusedAt_;
};

} // namespace faifocode::daemon
